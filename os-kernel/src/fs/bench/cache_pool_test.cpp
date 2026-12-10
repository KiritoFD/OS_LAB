// Independent lifecycle tests for the bounded cache transaction object pool.
// The official cache_test.cpp and its assertions remain unchanged.
extern "C" {
#include <fs/cache.h>
#include <kernel/mem.h>
}

#include "../test/mock/block_device.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

std::atomic<usize> alloc_calls{0};
std::atomic<usize> free_calls{0};
std::atomic<usize> live_allocs{0};
std::atomic<bool> fail_next_alloc{false};

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "cache_pool_test: %s\n", message);
        std::exit(1);
    }
}

void reset_counts()
{
    alloc_calls = 0;
    free_calls = 0;
    fail_next_alloc = false;
}

usize allocation_count()
{
    return alloc_calls.load();
}

usize free_count()
{
    return free_calls.load();
}

void warm_blocks(const std::vector<usize> &blocks)
{
    for (usize block_no : blocks) {
        Block *block = bcache.acquire(block_no);
        block->data[0] = 0;
        bcache.release(block);
    }
}

void write_transaction(const std::vector<usize> &blocks, u8 value)
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    for (usize block_no : blocks) {
        Block *block = bcache.acquire(block_no);
        block->data[0] = value;
        bcache.sync(&ctx, block);
        bcache.release(block);
    }
    bcache.end_op(&ctx);
}

void require_value(usize block_no, u8 value)
{
    require(mock.inspect(block_no)[0] == value, "committed block value mismatch");
}

void test_sequential_reuse()
{
    constexpr usize rounds = 1000;
    initialize(OP_MAX_NUM_BLOCKS + 8, 256);
    const usize first = sblock.num_blocks - OP_MAX_NUM_BLOCKS;
    std::vector<usize> blocks;
    for (usize i = 0; i < OP_MAX_NUM_BLOCKS; i++)
        blocks.push_back(first + i);
    warm_blocks(blocks);

    reset_counts();
    for (usize i = 0; i < rounds; i++) {
        OpContext ctx;
        bcache.begin_op(&ctx);
        bcache.end_op(&ctx);
    }
    require(allocation_count() == 1 && free_count() == 0,
            "empty transactions did not reuse one CacheOp");

    reset_counts();
    for (usize i = 0; i < rounds; i++)
        write_transaction({first}, static_cast<u8>(i));
    require(allocation_count() == 1 && free_count() == 0,
            "one-block transactions did not reuse one LogRecord");
    require_value(first, static_cast<u8>(rounds - 1));

    reset_counts();
    for (usize i = 0; i < rounds; i++)
        write_transaction(blocks, static_cast<u8>(i));
    require(allocation_count() == OP_MAX_NUM_BLOCKS - 1 && free_count() == 0,
            "ten-block transactions did not reuse the log pool");
    for (usize block_no : blocks)
        require_value(block_no, static_cast<u8>(rounds - 1));

    reset_counts();
    OpContext ctx;
    bcache.begin_op(&ctx);
    Block *block = bcache.acquire(first);
    for (usize i = 0; i < rounds; i++) {
        block->data[0] = static_cast<u8>(i);
        bcache.sync(&ctx, block);
    }
    bcache.release(block);
    bcache.end_op(&ctx);
    require(allocation_count() == 0 && free_count() == 0,
            "local absorption allocated after the pool was warm");
    require_value(first, static_cast<u8>(rounds - 1));

    std::printf("sequential_reuse: empty=1 one_block=1 ten_block=%zu steady=0\n",
                OP_MAX_NUM_BLOCKS - 1);
}

void test_concurrent_reuse()
{
    constexpr usize workers = 8;
    constexpr usize blocks_per_worker = 2;
    constexpr usize rounds = 100;
    initialize(OP_MAX_NUM_BLOCKS + 8, 256);
    const usize first = sblock.num_blocks - workers * blocks_per_worker;
    std::vector<std::vector<usize>> blocks(workers);
    for (usize worker = 0; worker < workers; worker++)
        for (usize i = 0; i < blocks_per_worker; i++)
            blocks[worker].push_back(first + worker * blocks_per_worker + i);
    for (const auto &set : blocks)
        warm_blocks(set);

    // Force every worker to own one operation and its records simultaneously,
    // so the free lists are populated before the measured phase.
    {
        std::atomic<usize> ready{0};
        std::vector<std::thread> threads;
        for (usize worker = 0; worker < workers; worker++) {
            threads.emplace_back([&, worker] {
                OpContext ctx;
                bcache.begin_op(&ctx);
                for (usize block_no : blocks[worker]) {
                    Block *block = bcache.acquire(block_no);
                    block->data[0] = static_cast<u8>(worker + 1);
                    bcache.sync(&ctx, block);
                    bcache.release(block);
                }
                ready.fetch_add(1);
                while (ready.load() != workers)
                    std::this_thread::yield();
                bcache.end_op(&ctx);
            });
        }
        for (auto &thread : threads)
            thread.join();
    }

    reset_counts();
    std::atomic<usize> ready{0};
    std::atomic<bool> start{false};
    std::vector<std::thread> threads;
    for (usize worker = 0; worker < workers; worker++) {
        threads.emplace_back([&, worker] {
            ready.fetch_add(1);
            while (!start.load())
                std::this_thread::yield();
            for (usize round = 0; round < rounds; round++)
                write_transaction(blocks[worker],
                                  static_cast<u8>(round + worker + 1));
        });
    }
    while (ready.load() != workers)
        std::this_thread::yield();
    start = true;
    for (auto &thread : threads)
        thread.join();

    require(allocation_count() == 0 && free_count() == 0,
            "warm concurrent transactions still entered the heap allocator");
    for (usize worker = 0; worker < workers; worker++)
        for (usize block_no : blocks[worker])
            require_value(block_no,
                          static_cast<u8>(rounds - 1 + worker + 1));
    std::printf("concurrent_reuse: workers=%zu rounds=%zu allocs=0 frees=0\n",
                workers, rounds);
}

void test_pool_bounds()
{
    constexpr usize operations = 40;
    constexpr usize blocks_per_operation = 4;
    initialize(OP_MAX_NUM_BLOCKS + 8, 256);
    const usize first = sblock.num_blocks - blocks_per_operation;
    std::vector<usize> blocks;
    for (usize i = 0; i < blocks_per_operation; i++)
        blocks.push_back(first + i);
    warm_blocks(blocks);
    const usize cache_blocks_live = live_allocs.load();

    auto wave = [&](u8 value) {
        std::vector<OpContext> contexts(operations);
        for (auto &ctx : contexts)
            bcache.begin_op(&ctx);
        for (auto &ctx : contexts) {
            for (usize block_no : blocks) {
                Block *block = bcache.acquire(block_no);
                block->data[0] = value;
                bcache.sync(&ctx, block);
                bcache.release(block);
            }
        }
        for (auto &ctx : contexts)
            bcache.end_op(&ctx);
        for (usize block_no : blocks)
            require_value(block_no, value);
    };

    reset_counts();
    wave(0x31);
    require(allocation_count() == operations + operations * blocks_per_operation,
            "first overflow wave allocation count mismatch");
    require(free_count() == (operations - 32) +
                               (operations * blocks_per_operation - 128),
            "first overflow wave did not release objects above pool limits");
    require(live_allocs.load() == cache_blocks_live + 32 + 128,
            "first overflow wave retained an unexpected number of objects");
    std::printf("pool_bounds: wave1_allocs=%zu frees=%zu live=%zu\n",
                allocation_count(), free_count(), live_allocs.load());

    reset_counts();
    wave(0x52);
    require(allocation_count() == (operations - 32) +
                               (operations * blocks_per_operation - 128),
            "second overflow wave allocation count mismatch");
    require(free_count() == allocation_count(),
            "second overflow wave grew retained pool storage");
    require(live_allocs.load() == cache_blocks_live + 32 + 128,
            "second overflow wave changed the bounded live set");
    std::printf("pool_bounds: wave2_allocs=%zu frees=%zu live=%zu\n",
                allocation_count(), free_count(), live_allocs.load());
}

void test_allocation_failure()
{
    initialize(OP_MAX_NUM_BLOCKS + 8, 256);
    const usize first = sblock.num_blocks - 2;
    const usize second = first + 1;
    warm_blocks({first, second});

    fail_next_alloc = true;
    bool panicked = false;
    try {
        OpContext ctx;
        bcache.begin_op(&ctx);
    } catch (const Panic &) {
        panicked = true;
    }
    require(panicked, "CacheOp allocation failure did not panic");
    write_transaction({first}, 0x71);
    require_value(first, 0x71);

    reset_counts();
    OpContext ctx;
    bcache.begin_op(&ctx);
    Block *block = bcache.acquire(first);
    block->data[0] = 0x82;
    bcache.sync(&ctx, block);
    bcache.release(block);

    // The first record reuses the warm pool. The second distinct block must
    // allocate and observes the injected failure.
    fail_next_alloc = true;
    block = bcache.acquire(second);
    block->data[0] = 0x83;
    panicked = false;
    try {
        bcache.sync(&ctx, block);
    } catch (const Panic &) {
        panicked = true;
    }
    bcache.release(block);
    require(panicked, "LogRecord allocation failure did not panic");
    bcache.end_op(&ctx);
    write_transaction({first, second}, 0x93);
    require_value(first, 0x93);
    require_value(second, 0x93);
    std::printf("allocation_failure: recovered=OK\n");
}

void run_test(const char *name, void (*test)())
{
    pid_t child = fork();
    require(child >= 0, "fork failed");
    if (child == 0) {
        test();
        std::exit(0);
    }
    int status;
    require(waitpid(child, &status, 0) == child, "waitpid failed");
    require(WIFEXITED(status) && WEXITSTATUS(status) == 0, name);
}

} // namespace

extern "C" {

void *kalloc(unsigned long long size)
{
    alloc_calls.fetch_add(1);
    if (fail_next_alloc.exchange(false))
        return nullptr;
    void *object = std::malloc(static_cast<size_t>(size));
    if (object != nullptr)
        live_allocs.fetch_add(1);
    return object;
}

void kfree(void *object)
{
    if (object != nullptr) {
        free_calls.fetch_add(1);
        require(live_allocs.load() > 0, "kfree underflow");
        live_allocs.fetch_sub(1);
    }
    std::free(object);
}

} // extern "C"

int main()
{
    run_test("sequential_reuse", test_sequential_reuse);
    run_test("concurrent_reuse", test_concurrent_reuse);
    run_test("pool_bounds", test_pool_bounds);
    run_test("allocation_failure", test_allocation_failure);
    std::puts("cache_pool_test: OK");
    return 0;
}
