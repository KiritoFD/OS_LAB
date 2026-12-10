// Targeted correctness tests for the advisory block-allocation hint. A stale
// hint may change search order, but must never change the set of live blocks.
extern "C" {
#include <fs/cache.h>
}

#include "../test/mock/block_device.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

namespace {

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "cache_alloc_test: %s\n", message);
        std::exit(1);
    }
}

usize allocate_one()
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    const usize bno = bcache.alloc(&ctx);
    bcache.end_op(&ctx);
    return bno;
}

void free_one(usize bno)
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    bcache.free(&ctx, bno);
    bcache.end_op(&ctx);
}

void require_unique(const std::vector<usize> &blocks)
{
    auto sorted = blocks;
    std::sort(sorted.begin(), sorted.end());
    require(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end(),
            "duplicate live block");
}

void test_wrap_and_exact_reuse()
{
    constexpr usize count = 300;
    initialize(OP_MAX_NUM_BLOCKS + 8, count);
    std::vector<usize> live;
    for (usize i = 0; i < count; i++)
        live.push_back(allocate_one());
    require_unique(live);

    // Free the final block first to force wrap, then non-contiguous low and
    // middle blocks. The next allocations must return exactly this free set.
    std::vector<usize> freed = {live.back(), live.front(), live[count / 2]};
    for (usize i = 7; i < count; i += 11)
        freed.push_back(live[i]);
    std::sort(freed.begin(), freed.end());
    freed.erase(std::unique(freed.begin(), freed.end()), freed.end());
    for (usize bno : freed)
        free_one(bno);

    std::vector<usize> reused;
    for (usize i = 0; i < freed.size(); i++)
        reused.push_back(allocate_one());
    std::sort(reused.begin(), reused.end());
    require(reused == freed, "allocation did not reuse exactly the freed set");
    for (usize bno : reused)
        require(mock.inspect(bno)[0] == 0, "reused block was not zeroed");
}

void test_word_and_block_boundaries()
{
    constexpr usize count = BIT_PER_BLOCK * 2 + 70;
    initialize(OP_MAX_NUM_BLOCKS + 8, count);
    std::vector<usize> live;
    live.reserve(count);
    for (usize i = 0; i < count; i++)
        live.push_back(allocate_one());
    require_unique(live);

    // Cover both sides of 64-bit cell and 4096-bit bitmap-block boundaries,
    // plus the final partial cell of the last bitmap block.
    std::vector<usize> freed = {
        BIT_PER_BLOCK - 1, BIT_PER_BLOCK, BIT_PER_BLOCK + 63,
        BIT_PER_BLOCK + 64, BIT_PER_BLOCK * 2 - 1, BIT_PER_BLOCK * 2,
        sblock.num_blocks - 65, sblock.num_blocks - 2, sblock.num_blocks - 1,
    };
    std::sort(freed.begin(), freed.end());
    for (usize bno : freed) {
        require(std::find(live.begin(), live.end(), bno) != live.end(),
                "boundary test target is not an allocated data block");
        free_one(bno);
    }

    // The lowered hint starts at the smallest freed block, so grouped word
    // scanning must preserve this exact order across every boundary.
    std::vector<usize> reused;
    for (usize i = 0; i < freed.size(); i++) {
        const usize got = allocate_one();
        if (got != freed[i])
            std::fprintf(stderr, "boundary allocation %zu: expected %zu, got %zu\n",
                         i, freed[i], got);
        reused.push_back(got);
    }
    require(reused == freed, "word/block boundary scan changed allocation order");
    for (usize bno : reused)
        require(mock.inspect(bno)[0] == 0, "boundary reuse was not zeroed");
}

void test_concurrent_free_reallocate()
{
    constexpr usize count = 256;
    constexpr usize workers = 4;
    constexpr usize rounds = 12;

    for (usize round = 0; round < rounds; round++) {
        initialize(OP_MAX_NUM_BLOCKS + 8, count);
        std::vector<usize> live(count);
        std::vector<std::thread> threads;
        for (usize worker = 0; worker < workers; worker++) {
            threads.emplace_back([&, worker] {
                const usize begin = worker * count / workers;
                const usize end = (worker + 1) * count / workers;
                for (usize i = begin; i < end; i++)
                    live[i] = allocate_one();
            });
        }
        for (auto &thread : threads)
            thread.join();
        require_unique(live);

        threads.clear();
        for (usize worker = 0; worker < workers; worker++) {
            threads.emplace_back([&, worker] {
                const usize begin = worker * count / workers;
                const usize end = (worker + 1) * count / workers;
                for (usize i = begin; i < end; i++)
                    free_one(live[i]);
            });
        }
        for (auto &thread : threads)
            thread.join();

        std::vector<usize> reused(count);
        threads.clear();
        for (usize worker = 0; worker < workers; worker++) {
            threads.emplace_back([&, worker] {
                const usize begin = worker * count / workers;
                const usize end = (worker + 1) * count / workers;
                for (usize i = begin; i < end; i++)
                    reused[i] = allocate_one();
            });
        }
        for (auto &thread : threads)
            thread.join();
        require_unique(reused);
        std::sort(reused.begin(), reused.end());
        std::sort(live.begin(), live.end());
        require(reused == live, "concurrent reallocation changed the live set");
    }
}

} // namespace

int main()
{
    test_wrap_and_exact_reuse();
    test_word_and_block_boundaries();
    test_concurrent_free_reallocate();
    std::printf("cache_alloc_test: OK\n");
    return 0;
}
