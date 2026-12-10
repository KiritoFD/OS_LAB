// Focused benchmark for batched inode block release. Cache wrappers expose
// deterministic acquire/sync counts in addition to elapsed time and device I/O.
extern "C" {
#include <fs/inode.h>
}

#include "../test/mock/block_device.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

usize acquire_count;
usize release_count;
usize sync_count;
usize free_count;
usize free_many_count;
usize bitmap_sync_count;
usize inode_sync_count;
BlockCache counted_cache;

Block *counted_acquire(usize block_no)
{
    acquire_count++;
    return bcache.acquire(block_no);
}

void counted_release(Block *block)
{
    release_count++;
    bcache.release(block);
}

bool is_inode_block(usize block_no)
{
    usize inode_blocks =
        (sblock.num_inodes + INODE_PER_BLOCK - 1) / INODE_PER_BLOCK;
    return block_no >= sblock.inode_start &&
           block_no < sblock.inode_start + inode_blocks;
}

bool is_bitmap_block(usize block_no)
{
    usize bitmap_blocks =
        (sblock.num_blocks + BIT_PER_BLOCK - 1) / BIT_PER_BLOCK;
    return block_no >= sblock.bitmap_start &&
           block_no < sblock.bitmap_start + bitmap_blocks;
}

void counted_sync(OpContext *ctx, Block *block)
{
    sync_count++;
    if (is_bitmap_block(block->block_no))
        bitmap_sync_count++;
    if (is_inode_block(block->block_no))
        inode_sync_count++;
    bcache.sync(ctx, block);
}

void counted_free(OpContext *ctx, usize block_no)
{
    free_count++;
    bcache.free(ctx, block_no);
}

void counted_free_many(OpContext *ctx, const usize *block_nos, usize count)
{
    free_many_count++;
    bcache.free_many(ctx, block_nos, count);
}

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "inode_clear_bench: %s\n", message);
        std::exit(1);
    }
}

void reset_counts()
{
    acquire_count = release_count = sync_count = free_count = free_many_count = 0;
    bitmap_sync_count = inode_sync_count = 0;
    mock.read_count = 0;
    mock.write_count = 0;
}

void initialize_fs()
{
    constexpr usize log_size = OP_MAX_NUM_BLOCKS + 8;
    constexpr usize data_blocks = 512;
    sblock.log_start = 2;
    sblock.num_log_blocks = 1 + log_size;
    sblock.inode_start = sblock.log_start + sblock.num_log_blocks;
    sblock.num_inodes = 64;
    const usize inode_blocks =
        (sblock.num_inodes + INODE_PER_BLOCK - 1) / INODE_PER_BLOCK;
    sblock.bitmap_start = sblock.inode_start + inode_blocks;
    sblock.num_data_blocks = data_blocks;
    sblock.num_blocks = sblock.bitmap_start + 1 + data_blocks;
    mock.initialize(sblock);
    device.read = stub_read;
    device.write = stub_write;

    for (usize i = 0; i < inode_blocks; i++)
        std::memset(mock.inspect(sblock.inode_start + i), 0, BLOCK_SIZE);
    auto *root = reinterpret_cast<InodeEntry *>(
        mock.inspect(sblock.inode_start +
                     ROOT_INODE_NO / INODE_PER_BLOCK));
    root += ROOT_INODE_NO % INODE_PER_BLOCK;
    root->type = INODE_DIRECTORY;
    root->num_links = 1;

    counted_cache = bcache;
    counted_cache.acquire = counted_acquire;
    counted_cache.release = counted_release;
    counted_cache.sync = counted_sync;
    counted_cache.free = counted_free;
    counted_cache.free_many = counted_free_many;
    init_bcache(&sblock, &device);
    init_inodes(&sblock, &counted_cache);
}

void write_chunk(Inode *inode, const std::vector<u8> &data, usize offset)
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    require(inodes.write(&ctx, inode, const_cast<u8 *>(data.data()), offset,
                         data.size()) == data.size(),
            "write returned a short count");
    bcache.end_op(&ctx);
}

void write_file(Inode *inode, const std::vector<u8> &data)
{
    constexpr usize chunk_size = BLOCK_SIZE * 4;
    for (usize offset = 0; offset < data.size(); offset += chunk_size) {
        usize count = MIN(chunk_size, data.size() - offset);
        write_chunk(inode,
                    std::vector<u8>(data.begin() + offset,
                                    data.begin() + offset + count),
                    offset);
    }
}

void clear(Inode *inode)
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.clear(&ctx, inode);
    bcache.end_op(&ctx);
}

struct Result {
    double milliseconds;
    usize operations;
    usize acquires;
    usize releases;
    usize syncs;
    usize free_calls;
    usize free_many_calls;
    usize bitmap_syncs;
    usize inode_syncs;
    usize reads;
    usize writes;
};

Result measure_clear(Inode *inode, const std::vector<u8> &data, usize rounds)
{
    write_file(inode, data);
    double milliseconds = 0;
    usize acquires = 0, releases = 0, syncs = 0, free_calls = 0;
    usize free_many_calls = 0, bitmap_syncs = 0;
    usize inode_syncs = 0, reads = 0, writes = 0;
    for (usize round = 0; round < rounds; round++) {
        reset_counts();
        const auto start = Clock::now();
        clear(inode);
        const auto stop = Clock::now();
        milliseconds +=
            std::chrono::duration<double, std::milli>(stop - start).count();
        acquires += acquire_count;
        releases += release_count;
        syncs += sync_count;
        free_calls += free_count;
        free_many_calls += free_many_count;
        bitmap_syncs += bitmap_sync_count;
        inode_syncs += inode_sync_count;
        reads += mock.read_count.load();
        writes += mock.write_count.load();
        require(inode->entry.num_bytes == 0, "clear left a nonzero file size");
        write_file(inode, data);
    }
    return {milliseconds, rounds, acquires, releases, syncs, free_calls,
            free_many_calls, bitmap_syncs, inode_syncs, reads, writes};
}

void print_result(const char *name, const Result &result)
{
    std::printf("%s: %.3f ms, %.3f us/op, acquires=%zu releases=%zu "
                "syncs=%zu free_calls=%zu free_many_calls=%zu bitmap_syncs=%zu "
                "inode_syncs=%zu reads=%zu writes=%zu\n",
                name, result.milliseconds,
                result.milliseconds * 1000.0 /
                    static_cast<double>(result.operations),
                result.acquires, result.releases, result.syncs,
                result.free_calls, result.free_many_calls, result.bitmap_syncs,
                result.inode_syncs, result.reads, result.writes);
}

} // namespace

int main()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);

    std::vector<u8> single(BLOCK_SIZE, 0x2b);
    std::vector<u8> direct(BLOCK_SIZE * INODE_NUM_DIRECT);
    std::vector<u8> maximum(INODE_MAX_BLOCKS * BLOCK_SIZE);
    for (usize i = 0; i < single.size(); i++)
        single[i] = static_cast<u8>(i * 23 + 1);
    for (usize i = 0; i < direct.size(); i++)
        direct[i] = static_cast<u8>(i * 19 + 3);
    for (usize i = 0; i < maximum.size(); i++)
        maximum[i] = static_cast<u8>(i * 41 + 7);

    print_result("clear_single_1", measure_clear(inode, single, 500));
    print_result("clear_direct_12", measure_clear(inode, direct, 500));
    print_result("clear_max_140", measure_clear(inode, maximum, 500));
    inodes.unlock(inode);
    return 0;
}
