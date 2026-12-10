// Focused A/B benchmark for directory scans over direct and indirect blocks.
// It reports cache ownership counts as well as latency and device I/O.
extern "C" {
#include <fs/cache.h>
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

constexpr usize entries_per_block = BLOCK_SIZE / sizeof(DirEntry);

usize acquire_count;
usize release_count;
usize indirect_acquire_count;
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

struct Result {
    double milliseconds;
    usize operations;
    usize acquires;
    usize releases;
    usize indirect_acquires;
    usize reads;
    usize writes;
};

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "inode_directory_bench: %s\n", message);
        std::exit(1);
    }
}

void make_name(usize index, char *name)
{
    std::snprintf(name, FILE_NAME_MAX_LENGTH, "f%llu",
                  static_cast<unsigned long long>(index));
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
    monitored_indirect = 0;
    init_bcache(&sblock, &device);
    init_inodes(&sblock, &counted_cache);
}

Inode *make_directory(usize entry_count)
{
    initialize_fs();
    Inode *dir = inodes.root;
    inodes.lock(dir);

    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.clear(&ctx, dir);
    bcache.end_op(&ctx);

    constexpr usize blocks_per_write = 4;
    std::vector<DirEntry> entries(blocks_per_write * entries_per_block);
    const usize blocks = (entry_count + entries_per_block - 1) / entries_per_block;
    for (usize first_block = 0; first_block < blocks;
         first_block += blocks_per_write) {
        const usize write_blocks =
            MIN(blocks_per_write, blocks - first_block);
        std::memset(entries.data(), 0, entries.size() * sizeof(DirEntry));
        for (usize slot = 0; slot < write_blocks * entries_per_block; slot++) {
            const usize index = first_block * entries_per_block + slot;
            entries[slot].inode_no = ROOT_INODE_NO;
            make_name(index, entries[slot].name);
        }
        bcache.begin_op(&ctx);
        const usize bytes = write_blocks * BLOCK_SIZE;
        require(inodes.write(&ctx, dir, reinterpret_cast<u8 *>(entries.data()),
                             first_block * BLOCK_SIZE, bytes) == bytes,
                "failed to populate benchmark directory");
        bcache.end_op(&ctx);
    }
    require(dir->entry.num_bytes == entry_count * sizeof(DirEntry),
            "benchmark directory size is incorrect");
    monitored_indirect = dir->entry.indirect;
    return dir;
}

Result measure_lookup(Inode *dir, const char *name, usize expected,
                      usize rounds)
{
    require(inodes.lookup(dir, name, NULL) == expected, "warmup lookup failed");
    acquire_count = release_count = indirect_acquire_count = 0;
    mock.read_count = 0;
    mock.write_count = 0;
    const auto start = Clock::now();
    for (usize i = 0; i < rounds; i++)
        require(inodes.lookup(dir, name, NULL) == expected,
                "measured lookup returned wrong inode");
    const auto stop = Clock::now();
    require(acquire_count == release_count, "cache acquire/release imbalance");
    return {std::chrono::duration<double, std::milli>(stop - start).count(),
            rounds, acquire_count, release_count, indirect_acquire_count,
            mock.read_count.load(), mock.write_count.load()};
}

void print_result(const char *name, const Result &result)
{
    std::printf("%s: %.3f ms, %.3f us/op, acquires=%zu releases=%zu "
                "indirect=%zu reads=%zu writes=%zu\n",
                name, result.milliseconds,
                result.milliseconds * 1000.0 / static_cast<double>(result.operations),
                result.acquires, result.releases, result.indirect_acquires,
                result.reads, result.writes);
}

void run_directory(const char *label, usize entry_count, usize tail_rounds)
{
    Inode *dir = make_directory(entry_count);
    char first[FILE_NAME_MAX_LENGTH];
    char tail[FILE_NAME_MAX_LENGTH];
    make_name(0, first);
    make_name(entry_count - 1, tail);

    const std::string prefix = label;
    print_result((prefix + "_first").c_str(),
                 measure_lookup(dir, first, ROOT_INODE_NO, 200000));
    print_result((prefix + "_tail").c_str(),
                 measure_lookup(dir, tail, ROOT_INODE_NO, tail_rounds));
    print_result((prefix + "_miss").c_str(),
                 measure_lookup(dir, "missing", 0, tail_rounds));

    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.unlock(dir);
    inodes.put(&ctx, dir);
    bcache.end_op(&ctx);
}

} // namespace

int main()
{
    run_directory("lookup_direct12", INODE_NUM_DIRECT * entries_per_block,
                  100000);
    run_directory("lookup_indirect32", 32 * entries_per_block, 10000);
    run_directory("lookup_indirect140", INODE_MAX_BLOCKS * entries_per_block,
                  3000);
    return 0;
}
