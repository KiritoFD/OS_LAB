// Focused benchmark for block-allocation bitmap scans. The official cache
// tests remain unchanged; this harness checks both speed and allocation data.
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
        std::fprintf(stderr, "%s\n", message);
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
        const usize first_new = allocated.size();
        for (usize i = 0; i < count; i++) {
            const usize bno = bcache.alloc(&ctx);
            require(bno < sblock.num_blocks, "allocated block out of range");
            allocated.push_back(bno);
        }
        bcache.end_op(&ctx);
        for (usize i = first_new; i < allocated.size(); i++) {
            if (mock.inspect(allocated[i])[0] != 0) {
                std::fprintf(stderr, "allocated block %zu is not zeroed (byte=%u)\n",
                             allocated[i], mock.inspect(allocated[i])[0]);
                std::exit(1);
            }
        }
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

    // Build a populated bitmap. The final allocation is the tail block that
    // the reuse phase repeatedly frees and immediately allocates again.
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

Result measure_scan(usize blocks, usize rounds)
{
    constexpr usize log_size = OP_MAX_NUM_BLOCKS + 8;
    initialize_mock(log_size, blocks);

    // Prepare a nearly full bitmap directly in the mock backing store. Only
    // the final data block is free, so a zero-based scan must visit every bit.
    const usize bitmap_block = sblock.bitmap_start;
    std::fill(mock.inspect(bitmap_block), mock.inspect(bitmap_block) + BLOCK_SIZE, 0xff);
    const usize tail = sblock.num_blocks - 1;
    auto *bitmap = reinterpret_cast<BitmapCell *>(mock.inspect(bitmap_block));
    bitmap_clear(bitmap, tail % BIT_PER_BLOCK);
    init_bcache(&sblock, &device);

    mock.read_count = 0;
    mock.write_count = 0;
    const auto start = Clock::now();
    OpContext ctx;
    bcache.begin_op(&ctx);
    for (usize round = 0; round < rounds; round++) {
        const usize bno = bcache.alloc(&ctx);
        require(bno == tail, "full-bitmap scan returned the wrong block");
        bcache.free(&ctx, bno);
    }
    bcache.end_op(&ctx);
    const auto stop = Clock::now();

    require(!bitmap_get(bitmap, tail % BIT_PER_BLOCK), "tail block remained allocated");
    require(mock.inspect_log_header()->num_blocks == 0, "log header was not cleared");
    return {std::chrono::duration<double, std::milli>(stop - start).count(), rounds,
            mock.read_count.load(), mock.write_count.load()};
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
    const auto sequential = measure_sequential(1024, 5);
    const auto reuse = measure_tail_reuse(1024, 512);
    const auto scan = measure_scan(4000, 2000);
    print_result("alloc_sequential", sequential);
    print_result("alloc_tail_reuse", reuse);
    print_result("alloc_full_scan", scan);
    return 0;
}
