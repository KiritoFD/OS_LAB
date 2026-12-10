// Focused benchmark for inode write metadata coalescing. Cache wrappers expose
// deterministic acquire/sync counts in addition to elapsed time and device I/O.
extern "C" {
#include <fs/inode.h>
}

#include "../test/mock/block_device.hpp"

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

void counted_sync(OpContext *ctx, Block *block)
{
    sync_count++;
    if (block->block_no >= sblock.inode_start &&
        block->block_no < sblock.inode_start +
                               (sblock.num_inodes + INODE_PER_BLOCK - 1) /
                                   INODE_PER_BLOCK)
        inode_sync_count++;
    bcache.sync(ctx, block);
}

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "inode_write_bench: %s\n", message);
        std::exit(1);
    }
}

void reset_counts()
{
    acquire_count = release_count = sync_count = inode_sync_count = 0;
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

    auto *table = reinterpret_cast<InodeEntry *>(
        mock.inspect(sblock.inode_start));
    std::memset(table, 0, INODE_PER_BLOCK * sizeof(InodeEntry));
    table[ROOT_INODE_NO].type = INODE_DIRECTORY;
    table[ROOT_INODE_NO].num_links = 1;

    counted_cache = bcache;
    counted_cache.acquire = counted_acquire;
    counted_cache.release = counted_release;
    counted_cache.sync = counted_sync;
    init_bcache(&sblock, &device);
    init_inodes(&sblock, &counted_cache);
}

void clear(Inode *inode)
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.clear(&ctx, inode);
    bcache.end_op(&ctx);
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

struct Result {
    double milliseconds;
    usize operations;
    usize acquires;
    usize releases;
    usize syncs;
    usize inode_syncs;
    usize reads;
    usize writes;
};

Result measure_new(Inode *inode, const std::vector<u8> &data, usize rounds)
{
    double milliseconds = 0;
    usize acquires = 0, releases = 0, syncs = 0, inode_syncs = 0;
    usize reads = 0, writes = 0;
    for (usize round = 0; round < rounds; round++) {
        clear(inode);
        reset_counts();
        const auto start = Clock::now();
        write_chunk(inode, data, 0);
        const auto stop = Clock::now();
        milliseconds +=
            std::chrono::duration<double, std::milli>(stop - start).count();
        acquires += acquire_count;
        releases += release_count;
        syncs += sync_count;
        inode_syncs += inode_sync_count;
        reads += mock.read_count.load();
        writes += mock.write_count.load();
    }
    require(inode->entry.num_bytes == data.size(), "final new-file size wrong");
    return {milliseconds, rounds, acquires, releases, syncs, inode_syncs, reads,
            writes};
}

Result measure_append(Inode *inode, const std::vector<u8> &direct,
                      const std::vector<u8> &append, usize rounds)
{
    double milliseconds = 0;
    usize acquires = 0, releases = 0, syncs = 0, inode_syncs = 0;
    usize reads = 0, writes = 0;
    for (usize round = 0; round < rounds; round++) {
        clear(inode);
        write_chunk(inode,
                    std::vector<u8>(direct.begin(), direct.begin() + 4096), 0);
        write_chunk(inode,
                    std::vector<u8>(direct.begin() + 4096, direct.end()),
                    4096);
        require(inode->entry.indirect == 0, "append setup allocated indirect");
        reset_counts();
        const auto start = Clock::now();
        write_chunk(inode, append, direct.size());
        const auto stop = Clock::now();
        milliseconds +=
            std::chrono::duration<double, std::milli>(stop - start).count();
        acquires += acquire_count;
        releases += release_count;
        syncs += sync_count;
        inode_syncs += inode_sync_count;
        reads += mock.read_count.load();
        writes += mock.write_count.load();
    }
    require(inode->entry.indirect != 0, "append did not allocate indirect");
    require(inode->entry.num_bytes == direct.size() + append.size(),
            "final append size wrong");
    return {milliseconds, rounds, acquires, releases, syncs, inode_syncs, reads,
            writes};
}

Result measure_overwrite(Inode *inode, const std::vector<u8> &data,
                         const std::vector<u8> &overwrite, usize rounds)
{
    double milliseconds = 0;
    usize acquires = 0, releases = 0, syncs = 0, inode_syncs = 0;
    usize reads = 0, writes = 0;
    for (usize round = 0; round < rounds; round++) {
        clear(inode);
        write_chunk(inode, data, 0);
        reset_counts();
        const auto start = Clock::now();
        write_chunk(inode, overwrite, 0);
        const auto stop = Clock::now();
        milliseconds +=
            std::chrono::duration<double, std::milli>(stop - start).count();
        acquires += acquire_count;
        releases += release_count;
        syncs += sync_count;
        inode_syncs += inode_sync_count;
        reads += mock.read_count.load();
        writes += mock.write_count.load();
    }
    require(inode->entry.num_bytes == overwrite.size(),
            "final overwrite size wrong");
    return {milliseconds, rounds, acquires, releases, syncs, inode_syncs, reads,
            writes};
}

void print_result(const char *name, const Result &result)
{
    std::printf("%s: %.3f ms, %.3f us/op, acquires=%zu releases=%zu "
                "syncs=%zu inode_syncs=%zu reads=%zu writes=%zu\n",
                name, result.milliseconds,
                result.milliseconds * 1000.0 /
                    static_cast<double>(result.operations),
                result.acquires, result.releases, result.syncs,
                result.inode_syncs, result.reads, result.writes);
}

} // namespace

int main()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);

    std::vector<u8> data(4096);
    for (usize i = 0; i < data.size(); i++)
        data[i] = static_cast<u8>(i * 29 + 3);
    std::vector<u8> overwrite(4096, 0x6d);

    std::vector<u8> direct(BLOCK_SIZE * INODE_NUM_DIRECT);
    for (usize i = 0; i < direct.size(); i++)
        direct[i] = static_cast<u8>(i * 17 + 5);
    std::vector<u8> append(BLOCK_SIZE * 7);
    for (usize i = 0; i < append.size(); i++)
        append[i] = static_cast<u8>(i * 31 + 9);

    print_result("write_new_4k", measure_new(inode, data, 1000));
    print_result("write_append_3k5",
                 measure_append(inode, direct, append, 1000));
    print_result("write_overwrite_4k",
                 measure_overwrite(inode, data, overwrite, 1000));

    inodes.unlock(inode);
    return 0;
}
