// Independent correctness and ownership-count tests for retained inode
// indirect-block mapping. The official inode_test.cpp remains unchanged.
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

usize acquire_count;
usize release_count;
usize indirect_acquire_count;
usize sync_count;
usize monitored_indirect;
BlockCache counted_cache;

Block *counted_acquire(usize block_no)
{
    acquire_count++;
    if (block_no == monitored_indirect)
        indirect_acquire_count++;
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
    bcache.sync(ctx, block);
}

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "inode_map_test: %s\n", message);
        std::exit(1);
    }
}

void reset_counts()
{
    acquire_count = release_count = indirect_acquire_count = sync_count = 0;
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
    monitored_indirect = 0;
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

void require_balanced()
{
    require(acquire_count == release_count, "cache acquire/release imbalance");
}

void require_read(Inode *inode, const std::vector<u8> &expected,
                  usize offset, usize count)
{
    std::vector<u8> actual(count);
    require(inodes.read(inode, actual.data(), offset, count) == count,
            "read returned a short count");
    require(std::equal(actual.begin(), actual.end(), expected.begin() + offset),
            "read returned incorrect data");
}

std::vector<u8> maximum_data()
{
    std::vector<u8> data(INODE_MAX_BLOCKS * BLOCK_SIZE);
    for (usize i = 0; i < data.size(); i++)
        data[i] = static_cast<u8>(i * 41 + 7);
    return data;
}

void test_read_ownership_and_contents()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);
    std::vector<u8> data = maximum_data();
    write_file(inode, data);
    monitored_indirect = inode->entry.indirect;
    require(monitored_indirect != 0, "maximum file lacks indirect block");

    reset_counts();
    require_read(inode, data, 0, BLOCK_SIZE * INODE_NUM_DIRECT);
    require_balanced();
    require(acquire_count == INODE_NUM_DIRECT && indirect_acquire_count == 0 &&
                sync_count == 0,
            "direct read changed mapping or sync behavior");

    reset_counts();
    require_read(inode, data, BLOCK_SIZE * INODE_NUM_DIRECT, BLOCK_SIZE);
    require_balanced();
    require(acquire_count == 2 && indirect_acquire_count == 1 && sync_count == 0,
            "single indirect read must acquire mapping once");

    reset_counts();
    require_read(inode, data, BLOCK_SIZE * INODE_NUM_DIRECT,
                 BLOCK_SIZE * INODE_NUM_INDIRECT);
    require_balanced();
    require(acquire_count == INODE_NUM_INDIRECT + 1 &&
                indirect_acquire_count == 1 && sync_count == 0,
            "indirect read did not retain exactly one mapping lock");
    std::printf("read_indirect_128: acquires=%zu releases=%zu "
                "indirect_acquires=%zu syncs=%zu\n",
                acquire_count, release_count, indirect_acquire_count, sync_count);

    reset_counts();
    require_read(inode, data, 0, data.size());
    require_balanced();
    require(acquire_count == INODE_MAX_BLOCKS + 1 &&
                indirect_acquire_count == 1 && sync_count == 0,
            "full read did not retain exactly one mapping lock");

    constexpr usize offset = BLOCK_SIZE * (INODE_NUM_DIRECT - 1) + 123;
    constexpr usize count = BLOCK_SIZE * 2 + 200;
    reset_counts();
    require_read(inode, data, offset, count);
    require_balanced();
    require(acquire_count == 4 && indirect_acquire_count == 1,
            "unaligned direct/indirect boundary read used wrong mappings");
    inodes.unlock(inode);
}

void test_write_ownership_and_append()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);
    std::vector<u8> data = maximum_data();
    write_file(inode, data);
    monitored_indirect = inode->entry.indirect;

    std::vector<u8> replacement(BLOCK_SIZE * 8, 0x5a);
    reset_counts();
    write_chunk(inode, replacement, BLOCK_SIZE * INODE_NUM_DIRECT);
    require_balanced();
    require(acquire_count == 9 && indirect_acquire_count == 1 && sync_count == 8,
            "eight-block overwrite must sync data but not inode metadata");
    require(inode->entry.num_bytes == data.size(),
            "overwrite changed file size");
    std::printf("write_indirect_8: acquires=%zu releases=%zu "
                "indirect_acquires=%zu syncs=%zu\n",
                acquire_count, release_count, indirect_acquire_count, sync_count);
    std::vector<u8> expected = data;
    std::copy(replacement.begin(), replacement.end(),
              expected.begin() + BLOCK_SIZE * INODE_NUM_DIRECT);
    require_read(inode, expected, BLOCK_SIZE * INODE_NUM_DIRECT,
                 replacement.size());

    clear(inode);
    monitored_indirect = 0;
    std::vector<u8> direct(BLOCK_SIZE * INODE_NUM_DIRECT, 0x33);
    write_file(inode, direct);
    std::vector<u8> extra(BLOCK_SIZE, 0x66);
    reset_counts();
    write_chunk(inode, extra, direct.size());
    require_balanced();
    require(inode->entry.indirect != 0, "append did not allocate mapping");
    monitored_indirect = inode->entry.indirect;
    std::printf("write_append_1: acquires=%zu releases=%zu syncs=%zu\n",
                acquire_count, release_count, sync_count);
    require(acquire_count == 3 && sync_count == 3,
            "indirect append must sync data, mapping, and inode once");
    std::vector<u8> appended = direct;
    appended.insert(appended.end(), extra.begin(), extra.end());
    require_read(inode, appended, direct.size(), extra.size());
    inodes.unlock(inode);
}

void test_sparse_hole_releases_mapping()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);
    std::vector<u8> data = maximum_data();
    write_file(inode, data);
    monitored_indirect = inode->entry.indirect;

    Block *ib = bcache.acquire(inode->entry.indirect);
    auto *addrs = reinterpret_cast<u32 *>(ib->data);
    constexpr usize hole_index = 5;
    addrs[hole_index] = 0;
    bcache.sync(NULL, ib);
    bcache.release(ib);

    reset_counts();
    std::vector<u8> actual(BLOCK_SIZE * 3);
    require(inodes.read(inode, actual.data(),
                        BLOCK_SIZE * (INODE_NUM_DIRECT + hole_index),
                        BLOCK_SIZE) == BLOCK_SIZE,
            "read at sparse hole did not return zero-filled data");
    require(std::all_of(actual.begin(), actual.begin() + BLOCK_SIZE,
                        [](u8 byte) { return byte == 0; }),
            "read at sparse hole was not zero-filled");
    require_balanced();
    require(acquire_count == 1 && indirect_acquire_count == 1 && sync_count == 0,
            "sparse-hole read leaked or reacquired mapping ownership");

    reset_counts();
    require(inodes.read(inode, actual.data(),
                        BLOCK_SIZE * (INODE_NUM_DIRECT + hole_index - 1),
                        BLOCK_SIZE * 3) == BLOCK_SIZE * 3,
            "read crossing into sparse hole returned wrong byte count");
    std::vector<u8> expected(
        data.begin() + BLOCK_SIZE * (INODE_NUM_DIRECT + hole_index - 1),
        data.begin() + BLOCK_SIZE * (INODE_NUM_DIRECT + hole_index + 2));
    std::fill(expected.begin() + BLOCK_SIZE, expected.begin() + BLOCK_SIZE * 2,
              0);
    require(std::equal(actual.begin(), actual.end(), expected.begin()),
            "read crossing sparse hole returned incorrect data");
    require_balanced();
    require(acquire_count == 3 && indirect_acquire_count == 1,
            "read crossing into sparse hole used wrong ownership count");
    inodes.unlock(inode);
}

void test_parallel_inodes()
{
    initialize_fs();
    /* Operation counters are deliberately single-threaded. This test uses the
     * unwrapped cache to exercise real concurrent ownership and log commits. */
    counted_cache.acquire = bcache.acquire;
    counted_cache.release = bcache.release;
    counted_cache.sync = bcache.sync;

    Inode *files[2];
    for (usize i = 0; i < 2; i++) {
        OpContext ctx;
        bcache.begin_op(&ctx);
        usize inode_no = inodes.alloc(&ctx, INODE_REGULAR);
        bcache.end_op(&ctx);
        files[i] = inodes.get(inode_no);
        inodes.lock(files[i]);
    }

    std::vector<u8> data = maximum_data();
    for (usize i = 0; i < 2; i++)
        write_file(files[i], data);
    std::vector<u8> replacement(BLOCK_SIZE * 8, 0x5a);
    auto worker = [&](Inode *inode) {
        for (usize round = 0; round < 10; round++) {
            write_chunk(inode, replacement, BLOCK_SIZE * INODE_NUM_DIRECT);
            std::vector<u8> actual(data.size());
            require(inodes.read(inode, actual.data(), 0, actual.size()) ==
                        actual.size(),
                    "parallel read returned a short count");
            require(std::equal(actual.begin(),
                               actual.begin() + BLOCK_SIZE * INODE_NUM_DIRECT,
                               data.begin()),
                    "parallel read corrupted direct blocks");
            require(std::equal(actual.begin() + BLOCK_SIZE * INODE_NUM_DIRECT,
                               actual.begin() + BLOCK_SIZE * INODE_NUM_DIRECT +
                                   replacement.size(),
                               replacement.begin()),
                    "parallel read corrupted overwritten blocks");
        }
        inodes.unlock(inode);
    };
    std::thread first(worker, files[0]);
    std::thread second(worker, files[1]);
    first.join();
    second.join();
    std::printf("parallel_inodes: 2 workers x 10 max-file round trips\n");
}

void test_eof_and_zero_length()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);
    std::vector<u8> data = maximum_data();
    write_file(inode, data);
    monitored_indirect = inode->entry.indirect;
    std::vector<u8> actual(BLOCK_SIZE);

    reset_counts();
    require(inodes.read(inode, actual.data(), data.size(), actual.size()) == 0,
            "EOF read returned data");
    require(inodes.read(inode, actual.data(), 0, 0) == 0,
            "zero-length read returned data");
    require_balanced();
    require(acquire_count == 0 && indirect_acquire_count == 0,
            "EOF or zero-length read acquired a block");
    inodes.unlock(inode);
}

} // namespace

int main()
{
    test_read_ownership_and_contents();
    test_write_ownership_and_append();
    test_sparse_hole_releases_mapping();
    test_parallel_inodes();
    test_eof_and_zero_length();
    std::printf("inode_map_test: OK\n");
    return 0;
}
