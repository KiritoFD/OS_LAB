// Correctness tests for coalesced inode metadata synchronization during writes.
// The official inode_test.cpp remains unchanged.
extern "C" {
#include <fs/inode.h>
}

#include "../test/mock/block_device.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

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
        std::fprintf(stderr, "inode_write_test: %s\n", message);
        std::exit(1);
    }
}

void reset_counts()
{
    acquire_count = release_count = sync_count = inode_sync_count = 0;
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

InodeEntry *disk_entry(Inode *inode)
{
    return reinterpret_cast<InodeEntry *>(
               mock.inspect(sblock.inode_start +
                            inode->inode_no / INODE_PER_BLOCK)) +
           inode->inode_no % INODE_PER_BLOCK;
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

void clear(Inode *inode)
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.clear(&ctx, inode);
    bcache.end_op(&ctx);
}

void test_new_multiblock_write()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);

    std::vector<u8> data(BLOCK_SIZE * 8);
    for (usize i = 0; i < data.size(); i++)
        data[i] = static_cast<u8>(i * 37 + 11);

    reset_counts();
    OpContext ctx;
    bcache.begin_op(&ctx);
    require(inodes.write(&ctx, inode, data.data(), 0, data.size()) == data.size(),
            "multiblock write returned a short count");
    require(disk_entry(inode)->num_bytes == 0,
            "inode size became visible before transaction commit");
    require(inode_sync_count == 1,
            "new multiblock write must sync inode metadata exactly once");
    bcache.end_op(&ctx);

    require(acquire_count == release_count, "cache acquire/release imbalance");
    require(disk_entry(inode)->num_bytes == data.size(),
            "committed inode size is incorrect");
    require(sync_count == data.size() / BLOCK_SIZE + 1,
            "unexpected number of distinct block snapshots");

    std::vector<u8> read_back(data.size());
    require(inodes.read(inode, read_back.data(), 0, read_back.size()) ==
                read_back.size(),
            "readback returned a short count");
    require(read_back == data, "multiblock write corrupted file data");
    inodes.unlock(inode);
}

void test_indirect_boundary_append()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);

    std::vector<u8> direct(BLOCK_SIZE * (INODE_NUM_DIRECT + 4));
    for (usize i = 0; i < direct.size(); i++)
        direct[i] = static_cast<u8>(i * 13 + 7);
    write_chunk(inode, std::vector<u8>(direct.begin(), direct.begin() + 4096), 0);
    write_chunk(inode,
                std::vector<u8>(direct.begin() + 4096,
                                direct.begin() + BLOCK_SIZE * INODE_NUM_DIRECT),
                4096);
    require(inode->entry.indirect == 0, "indirect block allocated too early");

    std::vector<u8> append(direct.begin() + BLOCK_SIZE * INODE_NUM_DIRECT,
                           direct.end());
    reset_counts();
    write_chunk(inode, append, BLOCK_SIZE * INODE_NUM_DIRECT);
    require(inode_sync_count == 1,
            "indirect-boundary append must sync inode metadata exactly once");
    require(inode->entry.indirect != 0, "indirect block was not allocated");
    require(disk_entry(inode)->indirect == inode->entry.indirect,
            "indirect pointer was not committed");
    require(disk_entry(inode)->num_bytes == direct.size(),
            "append size was not committed");

    std::vector<u8> read_back(direct.size());
    require(inodes.read(inode, read_back.data(), 0, read_back.size()) ==
                read_back.size(),
            "indirect readback returned a short count");
    require(read_back == direct, "indirect-boundary append corrupted data");

    reset_counts();
    std::vector<u8> overwrite(4096, 0x5a);
    write_chunk(inode, overwrite, 0);
    require(inode_sync_count == 0,
            "same-size overwrite must not sync unchanged inode metadata");
    inodes.unlock(inode);
}

} // namespace

int main()
{
    test_new_multiblock_write();
    test_indirect_boundary_append();
    std::printf("inode_write_test: OK\n");
    return 0;
}
