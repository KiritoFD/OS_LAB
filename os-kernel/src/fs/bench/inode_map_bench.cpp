// Focused benchmark for inode direct/indirect mapping. Cache wrappers count
// indirect-block ownership changes separately from data-block I/O.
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
        std::fprintf(stderr, "inode_map_bench: %s\n", message);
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

struct Result {
    double milliseconds;
    usize operations;
    usize acquires;
    usize releases;
    usize indirect_acquires;
    usize syncs;
    usize reads;
    usize writes;
};

Result measure_read(Inode *inode, const std::vector<u8> &expected,
                    usize offset, usize count, usize rounds)
{
    std::vector<u8> actual(count);
    double milliseconds = 0;
    usize acquires = 0, releases = 0, indirect_acquires = 0, syncs = 0;
    usize reads = 0, writes = 0;
    for (usize round = 0; round < rounds; round++) {
        reset_counts();
        const auto start = Clock::now();
        usize done = inodes.read(inode, actual.data(), offset, actual.size());
        const auto stop = Clock::now();
        require(done == actual.size(), "read returned a short count");
        require(std::equal(actual.begin(), actual.end(), expected.begin() + offset),
                "read returned incorrect data");
        milliseconds +=
            std::chrono::duration<double, std::milli>(stop - start).count();
        acquires += acquire_count;
        releases += release_count;
        indirect_acquires += indirect_acquire_count;
        syncs += sync_count;
        reads += mock.read_count.load();
        writes += mock.write_count.load();
    }
    return {milliseconds, rounds, acquires, releases, indirect_acquires, syncs,
            reads, writes};
}

Result measure_write(Inode *inode, const std::vector<u8> &data, usize offset,
                     usize rounds)
{
    double milliseconds = 0;
    usize acquires = 0, releases = 0, indirect_acquires = 0, syncs = 0;
    usize reads = 0, writes = 0;
    for (usize round = 0; round < rounds; round++) {
        reset_counts();
        const auto start = Clock::now();
        write_chunk(inode, data, offset);
        const auto stop = Clock::now();
        milliseconds +=
            std::chrono::duration<double, std::milli>(stop - start).count();
        acquires += acquire_count;
        releases += release_count;
        indirect_acquires += indirect_acquire_count;
        syncs += sync_count;
        reads += mock.read_count.load();
        writes += mock.write_count.load();
    }
    require(acquires == releases, "cache acquire/release imbalance");
    return {milliseconds, rounds, acquires, releases, indirect_acquires, syncs,
            reads, writes};
}

void print_result(const char *name, usize bytes, const Result &result)
{
    std::printf("%s: bytes=%zu %.3f us/op acquires=%zu releases=%zu "
                "indirect_acquires=%zu syncs=%zu reads=%zu writes=%zu\n",
                name, bytes,
                result.milliseconds * 1000.0 /
                    static_cast<double>(result.operations),
                result.acquires, result.releases, result.indirect_acquires,
                result.syncs, result.reads, result.writes);
}

} // namespace

int main()
{
    initialize_fs();
    Inode *inode = inodes.root;
    inodes.lock(inode);
    clear(inode);

    std::vector<u8> direct(BLOCK_SIZE * INODE_NUM_DIRECT);
    std::vector<u8> maximum(INODE_MAX_BLOCKS * BLOCK_SIZE);
    for (usize i = 0; i < direct.size(); i++)
        direct[i] = static_cast<u8>(i * 19 + 3);
    for (usize i = 0; i < maximum.size(); i++)
        maximum[i] = static_cast<u8>(i * 41 + 7);
    write_file(inode, maximum);
    monitored_indirect = inode->entry.indirect;
    require(monitored_indirect != 0, "maximum file lacks an indirect block");

    print_result("read_direct_12", direct.size(),
                 measure_read(inode, maximum, 0, direct.size(), 1000));
    print_result("read_indirect_1", BLOCK_SIZE,
                 measure_read(inode, maximum, direct.size(), BLOCK_SIZE, 1000));
    print_result("read_indirect_128", maximum.size() - direct.size(),
                 measure_read(inode, maximum, direct.size(),
                              maximum.size() - direct.size(), 500));
    print_result("read_max_140", maximum.size(),
                 measure_read(inode, maximum, 0, maximum.size(), 500));

    std::vector<u8> chunk(BLOCK_SIZE * 8, 0x5a);
    print_result("write_indirect_8", chunk.size(),
                 measure_write(inode, chunk, direct.size(), 1000));
    std::vector<u8> verified(maximum.size() - direct.size());
    require(inodes.read(inode, verified.data(), direct.size(), verified.size()) ==
                verified.size(),
            "verification read returned a short count");
    require(std::equal(verified.begin(), verified.begin() + chunk.size(),
                       chunk.begin()),
            "verification read returned incorrect overwritten data");
    inodes.unlock(inode);
    return 0;
}
