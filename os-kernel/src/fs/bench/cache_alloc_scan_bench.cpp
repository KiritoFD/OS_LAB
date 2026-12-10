// Focused benchmark for grouped, word-at-a-time block-allocation scans. The
// official cache tests and the earlier allocation-hint benchmark stay unchanged.
extern "C" {
#include <common/bitmap.h>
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
    usize operations;
    usize reads;
    usize writes;
};

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "cache_alloc_scan_bench: %s\n", message);
        std::exit(1);
    }
}

Result measure_sequential(usize total, usize batch_size)
{
    constexpr usize log_size = OP_MAX_NUM_BLOCKS + 8;
    initialize(log_size, total);
    std::vector<usize> allocated;
    allocated.reserve(total);

    mock.read_count = 0;
    mock.write_count = 0;
    const auto start = Clock::now();
    for (usize base = 0; base < total; base += batch_size) {
        OpContext ctx;
        bcache.begin_op(&ctx);
        const usize count = std::min(batch_size, total - base);
        for (usize i = 0; i < count; i++) {
            const usize bno = bcache.alloc(&ctx);
            require(bno < sblock.num_blocks, "allocated block out of range");
            allocated.push_back(bno);
        }
        bcache.end_op(&ctx);
    }
    const auto stop = Clock::now();

    std::sort(allocated.begin(), allocated.end());
    require(std::adjacent_find(allocated.begin(), allocated.end()) == allocated.end(),
            "sequential allocation returned a duplicate block");
    return {std::chrono::duration<double, std::milli>(stop - start).count(), total,
            mock.read_count.load(), mock.write_count.load()};
}

Result measure_tail_reuse(usize initial, usize rounds)
{
    constexpr usize log_size = OP_MAX_NUM_BLOCKS + 8;
    initialize(log_size, initial + rounds);
    std::vector<usize> allocated;
    allocated.reserve(initial);

    for (usize base = 0; base < initial; base += 5) {
        OpContext ctx;
        bcache.begin_op(&ctx);
        const usize count = std::min((usize)5, initial - base);
        for (usize i = 0; i < count; i++)
            allocated.push_back(bcache.alloc(&ctx));
        bcache.end_op(&ctx);
    }

    mock.read_count = 0;
    mock.write_count = 0;
    const auto start = Clock::now();
    for (usize round = 0; round < rounds; round++) {
        usize bno = allocated.back();
        allocated.pop_back();

        OpContext free_ctx;
        bcache.begin_op(&free_ctx);
        bcache.free(&free_ctx, bno);
        bcache.end_op(&free_ctx);

        OpContext alloc_ctx;
        bcache.begin_op(&alloc_ctx);
        bno = bcache.alloc(&alloc_ctx);
        bcache.end_op(&alloc_ctx);
        require(mock.inspect(bno)[0] == 0, "reused block is not zeroed");
        allocated.push_back(bno);
    }
    const auto stop = Clock::now();

    std::sort(allocated.begin(), allocated.end());
    require(std::adjacent_find(allocated.begin(), allocated.end()) == allocated.end(),
            "tail reuse returned a duplicate live block");
    return {std::chrono::duration<double, std::milli>(stop - start).count(), rounds,
            mock.read_count.load(), mock.write_count.load()};
}

Result measure_full_scan(usize blocks, usize rounds)
{
    constexpr usize log_size = OP_MAX_NUM_BLOCKS + 8;
    double milliseconds = 0.0;
    usize reads = 0;
    usize writes = 0;

    for (usize round = 0; round < rounds; round++) {
        initialize_mock(log_size, blocks);
        const usize num_bitmap_blocks =
            (sblock.num_blocks + BIT_PER_BLOCK - 1) / BIT_PER_BLOCK;
        for (usize i = 0; i < num_bitmap_blocks; i++)
            std::fill(mock.inspect(sblock.bitmap_start + i),
                      mock.inspect(sblock.bitmap_start + i) + BLOCK_SIZE, 0xff);

        // Only the final valid bit is free. Reinitializing the cache before
        // every timed allocation resets the hint, so each round performs a
        // genuine full-table scan rather than a one-bit tail reuse.
        const usize tail = sblock.num_blocks - 1;
        auto *bitmap = reinterpret_cast<BitmapCell *>(
            mock.inspect(sblock.bitmap_start + tail / BIT_PER_BLOCK));
        bitmap_clear(bitmap, tail % BIT_PER_BLOCK);
        init_bcache(&sblock, &device);

        mock.read_count = 0;
        mock.write_count = 0;
        const auto start = Clock::now();
        OpContext ctx;
        bcache.begin_op(&ctx);
        const usize bno = bcache.alloc(&ctx);
        bcache.end_op(&ctx);
        const auto stop = Clock::now();

        require(bno == tail, "full scan returned the wrong block");
        require(mock.inspect(tail)[0] == 0, "full-scan allocation was not zeroed");
        require(mock.inspect_log_header()->num_blocks == 0,
                "log header was not cleared");
        milliseconds += std::chrono::duration<double, std::milli>(stop - start).count();
        reads += mock.read_count.load();
        writes += mock.write_count.load();
    }

    return {milliseconds, rounds, reads, writes};
}

void print_result(const char *name, const Result &result)
{
    std::printf("%s: %.3f ms, %.3f us/op, reads=%zu writes=%zu\n", name,
                result.milliseconds,
                result.milliseconds * 1000.0 / static_cast<double>(result.operations),
                result.reads, result.writes);
}

} // namespace

int main()
{
    print_result("alloc_sequential", measure_sequential(1024, 5));
    print_result("alloc_tail_reuse", measure_tail_reuse(1024, 512));
    // Stay just below a four-bitmap-block boundary so the mock layout's
    // data-block-only bitmap count remains sufficient while the final block is
    // still partial.
    print_result("alloc_full_scan",
                 measure_full_scan(BIT_PER_BLOCK * 4 - 128, 128));
    return 0;
}
