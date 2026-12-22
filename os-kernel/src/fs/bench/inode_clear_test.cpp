// Correctness and operation-count tests for batched inode block release.
// The official inode_test.cpp remains unchanged.
extern "C" {
#include <common/bitmap.h>
#include <fs/inode.h>
}

#include "../test/mock/block_device.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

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
        std::fprintf(stderr, "inode_clear_test: %s\n", message);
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

void initialize_fs(usize data_blocks = 512)
{
    constexpr usize log_size = OP_MAX_NUM_BLOCKS + 8;
    sblock.log_start = 2;
    sblock.num_log_blocks = 1 + log_size;
    sblock.inode_start = sblock.log_start + sblock.num_log_blocks;
    sblock.num_inodes = 64;
    const usize inode_blocks =
        (sblock.num_inodes + INODE_PER_BLOCK - 1) / INODE_PER_BLOCK;
    sblock.bitmap_start = sblock.inode_start + inode_blocks;
    sblock.num_data_blocks = data_blocks;
    usize bitmap_blocks = 1;
    usize num_blocks;
    do {
        num_blocks = sblock.bitmap_start + bitmap_blocks + data_blocks;
        usize needed = (num_blocks + BIT_PER_BLOCK - 1) / BIT_PER_BLOCK;
        if (needed == bitmap_blocks)
            break;
        bitmap_blocks = needed;
    } while (true);
    sblock.num_blocks = num_blocks;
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

InodeEntry *disk_entry(Inode *inode)
{
    return reinterpret_cast<InodeEntry *>(
               mock.inspect(sblock.inode_start +
                            inode->inode_no / INODE_PER_BLOCK)) +
           inode->inode_no % INODE_PER_BLOCK;
}

bool bit_is_set(usize block_no)
{
    auto *bitmap = reinterpret_cast<BitmapCell *>(
        mock.inspect(sblock.bitmap_start + block_no / BIT_PER_BLOCK));
    return bitmap_get(bitmap, block_no % BIT_PER_BLOCK);
}

void set_bit(usize block_no)
{
    Block *block = bcache.acquire(sblock.bitmap_start +
                                  block_no / BIT_PER_BLOCK);
    auto *bitmap = reinterpret_cast<BitmapCell *>(block->data);
    bitmap_set(bitmap, block_no % BIT_PER_BLOCK);
    bcache.sync(NULL, block);
    bcache.release(block);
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

void require_cleared(Inode *inode)
{
    require(inode->entry.num_bytes == 0, "in-memory size was not cleared");
    require(inode->entry.indirect == 0, "in-memory indirect pointer remained");
    for (usize i = 0; i < INODE_NUM_DIRECT; i++)
        require(inode->entry.addrs[i] == 0, "in-memory direct pointer remained");
    InodeEntry *disk = disk_entry(inode);
    require(disk->num_bytes == 0, "on-disk size was not cleared");
    require(disk->indirect == 0, "on-disk indirect pointer remained");
    for (usize i = 0; i < INODE_NUM_DIRECT; i++)
        require(disk->addrs[i] == 0, "on-disk direct pointer remained");
}

void test_direct_indirect_boundary()
{
    initialize_fs();
    OpContext ctx;
    bcache.begin_op(&ctx);
    usize ino = inodes.alloc(&ctx, INODE_REGULAR);
    bcache.end_op(&ctx);
    Inode *file = inodes.get(ino);
    inodes.lock(file);
    write_file(file, std::vector<u8>(6144, 'x'));
    require(disk_entry(file)->indirect == 0, "premature indirect allocation");
    write_chunk(file, {'A', 'B', 'C', 'D'}, 6142);
    const InodeEntry written = *disk_entry(file);
    require(written.num_bytes == 6146 && written.indirect != 0,
            "missing committed size or indirect mapping");
    const auto *mapping = reinterpret_cast<IndirectBlock *>(mock.inspect(written.indirect));
    const usize last = mapping->addrs[0];
    require(last && bit_is_set(last) && bit_is_set(written.indirect), "unallocated mapping");
    u8 data[10] = {};
    require(inodes.read(file, data, 6140, sizeof(data)) == 6 &&
            std::memcmp(data, "xxABCD", 6) == 0 && data[6] == 0, "wrong EOF split");
    require(inodes.read(file, data, 6140, (usize)-1) == 6, "length wrapped past EOF");
    clear(file);
    require_cleared(file);
    for (u32 block : written.addrs)
        require(block && !bit_is_set(block), "direct block leaked");
    require(!bit_is_set(last) && !bit_is_set(written.indirect), "indirect blocks leaked");
    inodes.unlock(file);
    bcache.begin_op(&ctx);
    inodes.put(&ctx, file);
    bcache.end_op(&ctx);
    std::printf("boundary: write(6142,4) size=%u read(6140,10)=%.6s freed=13+1\n",
                written.num_bytes, data);
}

void test_max_file_clear()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);

    std::vector<u8> data(INODE_MAX_BLOCKS * BLOCK_SIZE);
    for (usize i = 0; i < data.size(); i++)
        data[i] = static_cast<u8>(i * 37 + 11);
    write_file(inode, data);
    require(inode->entry.indirect != 0, "max file did not allocate indirect block");

    std::vector<usize> blocks;
    for (usize i = 0; i < INODE_NUM_DIRECT; i++)
        blocks.push_back(inode->entry.addrs[i]);
    auto *indirect = reinterpret_cast<u32 *>(
        mock.inspect(inode->entry.indirect));
    for (usize i = 0; i < INODE_NUM_INDIRECT; i++)
        blocks.push_back(indirect[i]);
    blocks.push_back(inode->entry.indirect);
    require(blocks.size() == INODE_MAX_BLOCKS + 1, "wrong max-file block count");
    for (usize block_no : blocks)
        require(bit_is_set(block_no), "file block was not allocated before clear");

    reset_counts();
    clear(inode);
    require(acquire_count == release_count, "cache acquire/release imbalance");
    require_cleared(inode);
    for (usize block_no : blocks)
        require(!bit_is_set(block_no), "file block remained allocated after clear");

    std::printf("max_file_clear: blocks=%zu acquires=%zu releases=%zu syncs=%zu "
                "free_calls=%zu free_many_calls=%zu bitmap_syncs=%zu inode_syncs=%zu\n",
                blocks.size(), acquire_count, release_count, sync_count,
                free_count, free_many_count, bitmap_sync_count, inode_sync_count);
    require(acquire_count == 2, "unexpected max-file clear acquire count");
    require(sync_count == 1, "unexpected max-file clear sync count");
    require(free_count == 0, "batched clear used single-block free");
    require(free_many_count == 1, "batched clear must submit one block array");
    require(bitmap_sync_count == 0, "cache-internal bitmap sync was counted");
    require(inode_sync_count == 1, "max-file clear must sync inode once");

    OpContext ctx;
    bcache.begin_op(&ctx);
    usize reused = bcache.alloc(&ctx);
    bcache.end_op(&ctx);
    require(reused == *std::min_element(blocks.begin(), blocks.end()),
            "allocation hint did not lower to the first freed block");
    inodes.unlock(inode);
}

void test_duplicate_and_invalid_blocks()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);

    std::vector<u8> data(BLOCK_SIZE, 0x9b);
    write_file(inode, data);
    usize block_no = inode->entry.addrs[0];
    require(block_no != 0, "one-block write did not allocate a data block");
    inode->entry.addrs[1] = block_no;
    inode->entry.addrs[2] = sblock.num_blocks + 17;

    reset_counts();
    clear(inode);
    require_cleared(inode);
    require(!bit_is_set(block_no), "duplicate block was not freed");
    std::printf("duplicate_clear: acquires=%zu releases=%zu syncs=%zu "
                "free_calls=%zu free_many_calls=%zu bitmap_syncs=%zu inode_syncs=%zu\n",
                acquire_count, release_count, sync_count, free_count,
                free_many_count, bitmap_sync_count, inode_sync_count);
    require(acquire_count == release_count, "duplicate clear imbalance");
    require(acquire_count == 1, "unexpected duplicate clear acquire count");
    require(sync_count == 1, "duplicate clear must sync inode once");
    require(free_count == 0, "duplicate clear used single-block free");
    require(free_many_count == 1, "duplicate clear must submit one block array");
    require(bitmap_sync_count == 0, "cache-internal bitmap sync was counted");

    reset_counts();
    clear(inode);
    require_cleared(inode);
    require(acquire_count == 1 && sync_count == 1 && inode_sync_count == 1 &&
                free_count == 0 && free_many_count == 0,
            "idempotent clear should only sync inode metadata");
    inodes.unlock(inode);
}

void test_immediate_clear()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);

    std::vector<u8> data(BLOCK_SIZE * 2, 0x4c);
    write_file(inode, data);
    std::vector<usize> blocks = {inode->entry.addrs[0], inode->entry.addrs[1]};

    reset_counts();
    inodes.clear(NULL, inode);
    require_cleared(inode);
    for (usize block_no : blocks)
        require(!bit_is_set(block_no), "immediate clear left a block allocated");
    std::printf("immediate_clear: acquires=%zu releases=%zu syncs=%zu "
                "free_calls=%zu free_many_calls=%zu bitmap_syncs=%zu inode_syncs=%zu writes=%zu\n",
                acquire_count, release_count, sync_count, free_count,
                free_many_count, bitmap_sync_count, inode_sync_count,
                mock.write_count.load());
    require(acquire_count == release_count, "immediate clear imbalance");
    require(acquire_count == 1, "unexpected immediate clear acquire count");
    require(sync_count == 1, "unexpected immediate clear sync count");
    require(free_count == 0, "immediate clear used single-block free");
    require(free_many_count == 1, "immediate clear must submit one block array");
    require(bitmap_sync_count == 0, "cache-internal bitmap sync was counted");
    require(mock.write_count.load() == 2,
            "immediate clear must write one bitmap update and one inode");
    inodes.unlock(inode);
}

void test_immediate_max_clear()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);

    std::vector<u8> data(INODE_MAX_BLOCKS * BLOCK_SIZE, 0x3d);
    write_file(inode, data);
    reset_counts();
    inodes.clear(NULL, inode);
    require_cleared(inode);
    require(mock.write_count.load() == 2,
            "immediate max clear must write one bitmap and one inode block");
    require(free_many_count == 1 && free_count == 0,
            "immediate max clear did not use one batch operation");
    std::printf("immediate_max_clear: writes=%zu free_many_calls=%zu\n",
                mock.write_count.load(), free_many_count);
    inodes.unlock(inode);
}

void test_cross_bitmap_clear()
{
    initialize_fs(BIT_PER_BLOCK + 256);
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);

    usize bitmap_blocks =
        (sblock.num_blocks + BIT_PER_BLOCK - 1) / BIT_PER_BLOCK;
    usize data_start = sblock.bitmap_start + bitmap_blocks;
    usize blocks[] = {data_start, data_start + BIT_PER_BLOCK - 1,
                      data_start + BIT_PER_BLOCK,
                      data_start + BIT_PER_BLOCK + 1};
    for (usize i = 0; i < 4; i++) {
        set_bit(blocks[i]);
        inode->entry.addrs[i] = blocks[i];
    }
    inode->entry.num_bytes = 4 * BLOCK_SIZE;
    inodes.sync(NULL, inode, true);

    reset_counts();
    inodes.clear(NULL, inode);
    require_cleared(inode);
    for (usize block_no : blocks)
        require(!bit_is_set(block_no), "cross-bitmap clear left a block set");
    require(mock.write_count.load() == 3,
            "cross-bitmap clear must write two bitmaps and one inode");
    require(free_many_count == 1 && free_count == 0,
            "cross-bitmap clear did not use one batch operation");
    std::printf("cross_bitmap_clear: writes=%zu free_many_calls=%zu\n",
                mock.write_count.load(), free_many_count);
    inodes.unlock(inode);
}

} // namespace

int main()
{
    test_direct_indirect_boundary();
    test_max_file_clear();
    test_duplicate_and_invalid_blocks();
    test_immediate_clear();
    test_immediate_max_clear();
    test_cross_bitmap_clear();
    std::printf("inode_clear_test: OK\n");
    return 0;
}
