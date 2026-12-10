// Stress cache ownership handoff while a working set larger than the cache
// forces eviction. The official cache_test.cpp remains unchanged.
extern "C" {
#include <fs/cache.h>
}

#include "../test/mock/block_device.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

namespace {

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "cache_handoff_test: %s\n", message);
        std::exit(1);
    }
}

u8 pattern(usize block_no, usize offset)
{
    return static_cast<u8>((block_no * 131U + offset * 17U) & 0xffU);
}

void verify_block(Block *block, usize block_no)
{
    require(block->block_no == block_no, "acquired the wrong block");
    require(__atomic_load_n(&block->acquired, __ATOMIC_RELAXED),
            "acquired flag is false while the block is owned");
    require(__atomic_load_n(&block->users, __ATOMIC_RELAXED) > 0,
            "owner is not included in the user count");
    require(block->valid, "block was not loaded");
    for (usize offset = 0; offset < 32; offset++) {
        if (block->data[offset] != pattern(block_no, offset)) {
            std::fprintf(stderr,
                         "cache_handoff_test: data mismatch block=%zu offset=%zu\n",
                         block_no, offset);
            std::exit(1);
        }
    }
}

} // namespace

int main()
{
    constexpr usize workers = 8;
    constexpr usize rounds = 4000;
    constexpr usize working_set = EVICTION_THRESHOLD * 5;
    initialize(OP_MAX_NUM_BLOCKS + 8, working_set);

    const usize first = sblock.num_blocks - working_set;
    for (usize i = 0; i < working_set; i++) {
        u8 *data = mock.inspect(first + i);
        for (usize offset = 0; offset < 32; offset++)
            data[offset] = pattern(first + i, offset);
    }

    std::atomic<bool> start{false};
    std::atomic<usize> failures{0};
    std::vector<std::thread> threads;
    for (usize worker = 0; worker < workers; worker++) {
        threads.emplace_back([&, worker] {
            while (!start.load(std::memory_order_acquire))
                std::this_thread::yield();
            for (usize round = 0; round < rounds; round++) {
                const usize index = (round * workers + worker) % working_set;
                const usize block_no = first + index;
                Block *block = bcache.acquire(block_no);
                if (block->block_no != block_no || !block->valid ||
                    block->data[0] != pattern(block_no, 0) ||
                    !__atomic_load_n(&block->acquired, __ATOMIC_RELAXED) ||
                    __atomic_load_n(&block->users, __ATOMIC_RELAXED) == 0) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
                // Widen the handoff window so waiters and evictors overlap.
                if ((round + worker) % 32 == 0)
                    std::this_thread::yield();
                bcache.release(block);
            }
        });
    }

    start.store(true, std::memory_order_release);
    for (auto &thread : threads)
        thread.join();
    require(failures.load() == 0, "concurrent ownership or data check failed");

    // Re-read every block after the concurrent eviction churn. This catches a
    // block freed while a waiter still intended to acquire it.
    for (usize i = 0; i < working_set; i++) {
        Block *block = bcache.acquire(first + i);
        verify_block(block, first + i);
        bcache.release(block);
    }
    require(bcache.get_num_cached_blocks() <= EVICTION_THRESHOLD,
            "cache exceeded its eviction threshold");
    std::printf("cache_handoff_test: OK\n");
    return 0;
}
