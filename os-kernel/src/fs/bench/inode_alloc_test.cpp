// Correctness tests for inode allocation scan hints and concurrent allocation.
// The official inode_test.cpp remains unchanged.
extern "C" {
#include <fs/inode.h>
}

#include "../test/mock/block_device.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "inode_alloc_test: %s\n", message);
        std::exit(1);
    }
}

void initialize_fs(usize count)
{
    constexpr usize log_size = OP_MAX_NUM_BLOCKS + 8;
    constexpr usize data_blocks = 64;
    sblock.log_start = 2;
    sblock.num_log_blocks = 1 + log_size;
    sblock.inode_start = sblock.log_start + sblock.num_log_blocks;
    sblock.num_inodes = count;
    const usize inode_blocks = (count + INODE_PER_BLOCK - 1) / INODE_PER_BLOCK;
    sblock.bitmap_start = sblock.inode_start + inode_blocks;
    sblock.num_data_blocks = data_blocks;
    sblock.num_blocks = sblock.bitmap_start + 1 + data_blocks;
    mock.initialize(sblock);
    device.read = stub_read;
    device.write = stub_write;
    init_bcache(&sblock, &device);
}

InodeEntry *entry_at(usize ino)
{
    return reinterpret_cast<InodeEntry *>(
               mock.inspect(sblock.inode_start + ino / INODE_PER_BLOCK)) +
           ino % INODE_PER_BLOCK;
}

void fill_inodes(InodeType type)
{
    for (usize block = 0; block * INODE_PER_BLOCK < sblock.num_inodes; block++) {
        auto *entries = reinterpret_cast<InodeEntry *>(
            mock.inspect(sblock.inode_start + block));
        for (usize slot = 0; slot < INODE_PER_BLOCK; slot++) {
            const usize ino = block * INODE_PER_BLOCK + slot;
            if (ino >= sblock.num_inodes)
                break;
            std::memset(&entries[slot], 0, sizeof(InodeEntry));
            entries[slot].type = ino == ROOT_INODE_NO ? INODE_DIRECTORY : type;
            entries[slot].num_links = entries[slot].type == INODE_INVALID ? 0 : 1;
        }
    }
    init_inodes(&sblock, &bcache);
}

void mark_free(usize ino)
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    Block *block = bcache.acquire(sblock.inode_start + ino / INODE_PER_BLOCK);
    auto *entry = reinterpret_cast<InodeEntry *>(block->data) + ino % INODE_PER_BLOCK;
    entry->type = INODE_INVALID;
    bcache.sync(&ctx, block);
    bcache.release(block);
    bcache.end_op(&ctx);
}

usize allocate_one()
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    const usize ino = inodes.alloc(&ctx, INODE_REGULAR);
    bcache.end_op(&ctx);
    return ino;
}

void release_one(usize ino)
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *inode = inodes.get(ino);
    inodes.lock(inode);
    inode->entry.num_links = 0;
    inodes.sync(&ctx, inode, true);
    inodes.unlock(inode);
    inodes.put(&ctx, inode);
    bcache.end_op(&ctx);
}

void require_unique(const std::vector<usize> &inodes)
{
    auto sorted = inodes;
    std::sort(sorted.begin(), sorted.end());
    require(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end(),
            "duplicate live inode");
}

void test_wrap_and_exact_reuse()
{
    constexpr usize count = 300;
    initialize_fs(count);
    fill_inodes(INODE_REGULAR);
    entry_at(count - 1)->type = INODE_INVALID;

    // Consume the tail to publish the wrap sentinel, then free a noncontiguous
    // set. Allocation must reuse exactly that set, including low numbers.
    require(allocate_one() == count - 1, "initial tail allocation failed");
    const std::vector<usize> freed = {2, 3, 37, count / 2, count - 2, count - 1};
    for (usize ino : freed)
        mark_free(ino);

    std::vector<usize> reused;
    for (usize i = 0; i < freed.size(); i++)
        reused.push_back(allocate_one());
    std::sort(reused.begin(), reused.end());
    require(reused == freed, "scan did not reuse exactly the freed inode set");
    for (usize ino : reused) {
        const auto *entry = entry_at(ino);
        require(entry->type == INODE_REGULAR && entry->num_links == 0 &&
                    entry->num_bytes == 0 && entry->indirect == 0,
                "reused inode was not zero-initialized");
    }
}

void test_block_boundaries()
{
    constexpr usize count = INODE_PER_BLOCK * 2 + 5;
    initialize_fs(count);
    fill_inodes(INODE_REGULAR);
    const std::vector<usize> freed = {1, INODE_PER_BLOCK - 1, INODE_PER_BLOCK,
                                      INODE_PER_BLOCK + 1, count - 1};
    for (usize ino : freed)
        mark_free(ino);

    // Exercise the first/last slot of a full block, the next block's first
    // slots, and the final partial block without changing wraparound order.
    for (usize expected : freed)
        require(allocate_one() == expected, "block-boundary scan changed order");
}

void test_concurrent_alloc_and_free()
{
    constexpr usize count = 512;
    constexpr usize workers = 4;
    constexpr usize rounds = 8;

    for (usize round = 0; round < rounds; round++) {
        initialize_fs(count);
        fill_inodes(INODE_INVALID);
        std::vector<usize> live(count - ROOT_INODE_NO - 1);
        std::vector<std::thread> threads;
        for (usize worker = 0; worker < workers; worker++) {
            threads.emplace_back([&, worker] {
                const usize begin = worker * live.size() / workers;
                const usize end = (worker + 1) * live.size() / workers;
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
                const usize begin = worker * live.size() / workers;
                const usize end = (worker + 1) * live.size() / workers;
                for (usize i = begin; i < end; i++)
                    release_one(live[i]);
            });
        }
        for (auto &thread : threads)
            thread.join();

        std::vector<usize> reused(live.size());
        threads.clear();
        for (usize worker = 0; worker < workers; worker++) {
            threads.emplace_back([&, worker] {
                const usize begin = worker * live.size() / workers;
                const usize end = (worker + 1) * live.size() / workers;
                for (usize i = begin; i < end; i++)
                    reused[i] = allocate_one();
            });
        }
        for (auto &thread : threads)
            thread.join();
        require_unique(reused);
        std::sort(live.begin(), live.end());
        std::sort(reused.begin(), reused.end());
        require(reused == live, "concurrent reallocation changed the live set");
    }
}

} // namespace

int main()
{
    test_wrap_and_exact_reuse();
    test_block_boundaries();
    test_concurrent_alloc_and_free();
    std::printf("inode_alloc_test: OK\n");
    return 0;
}
