// Reproducible microbenchmarks for the logging block cache. This uses the
// same mock device and synchronization implementation as the official tests;
// it does not modify their test cases or timing assumptions.
extern "C" {
#include <fs/cache.h>
}

#include "../test/mock/block_device.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

struct Result {
    double milliseconds;
    usize reads;
    usize writes;
};

Result measure_transactions(usize blocks_per_op, usize rounds)
{
    constexpr usize log_size = OP_MAX_NUM_BLOCKS + 8;
    constexpr usize data_blocks = 512;
    initialize(log_size, data_blocks);

    const usize first = sblock.num_blocks - blocks_per_op;
    std::vector<usize> blocks;
    for (usize i = 0; i < blocks_per_op; i++)
        blocks.push_back(first + i);

    // Warm the data and bitmap pages so the benchmark measures commit cost,
    // rather than one-time cache population.
    for (usize bno : blocks) {
        Block *b = bcache.acquire(bno);
        b->data[0] = 0;
        bcache.release(b);
    }

    mock.read_count = 0;
    mock.write_count = 0;
    const auto start = Clock::now();
    for (usize round = 0; round < rounds; round++) {
        OpContext ctx;
        bcache.begin_op(&ctx);
        for (usize i = 0; i < blocks_per_op; i++) {
            Block *b = bcache.acquire(blocks[i]);
            b->data[0] = static_cast<u8>(round);
            bcache.sync(&ctx, b);
            bcache.release(b);
        }
        bcache.end_op(&ctx);
    }
    const auto stop = Clock::now();

    // Validate the final committed value through the mock backing store.
    for (usize bno : blocks) {
        if (mock.inspect(bno)[0] != static_cast<u8>(rounds - 1)) {
            std::fprintf(stderr, "cache benchmark data mismatch\n");
            std::exit(1);
        }
    }
    return {std::chrono::duration<double, std::milli>(stop - start).count(),
            mock.read_count.load(), mock.write_count.load()};
}

Result measure_hot_lookup(usize rounds)
{
    constexpr usize working_set = EVICTION_THRESHOLD;
    initialize(OP_MAX_NUM_BLOCKS + 8, 256);
    const usize first = sblock.num_blocks - working_set;
    for (usize i = 0; i < working_set; i++) {
        Block *b = bcache.acquire(first + i);
        bcache.release(b);
    }

    mock.read_count = 0;
    mock.write_count = 0;
    const auto start = Clock::now();
    for (usize i = 0; i < rounds; i++) {
        // A fixed stride visits every hot block, defeating a single-entry
        // front-of-list shortcut and making lookup cost observable.
        Block *b = bcache.acquire(first + (i * 7) % working_set);
        bcache.release(b);
    }
    const auto stop = Clock::now();
    return {std::chrono::duration<double, std::milli>(stop - start).count(),
            mock.read_count.load(), mock.write_count.load()};
}

void print_result(const char *name, const Result &result, usize operations)
{
    std::printf("%s: %.3f ms, %.3f us/op, reads=%zu writes=%zu\n", name,
                result.milliseconds,
                result.milliseconds * 1000.0 / static_cast<double>(operations),
                result.reads, result.writes);
}

} // namespace

int main()
{
    const auto txn1 = measure_transactions(1, 20000);
    const auto txn10 = measure_transactions(OP_MAX_NUM_BLOCKS, 5000);
    const auto hot = measure_hot_lookup(300000);
    print_result("txn_1block", txn1, 20000);
    print_result("txn_10blocks", txn10, 5000);
    print_result("hot_lookup", hot, 300000);
    return 0;
}
