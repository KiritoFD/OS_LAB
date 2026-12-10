// Focused benchmark for directory lookup. Cache acquire/release wrappers make
// the algorithmic improvement observable even when device I/O is unchanged.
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

namespace {

using Clock = std::chrono::steady_clock;

constexpr usize entry_count = 1024;
constexpr usize entries_per_block = BLOCK_SIZE / sizeof(DirEntry);

usize acquire_count;
usize release_count;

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

struct Result {
    double milliseconds;
    usize operations;
    usize acquires;
    usize releases;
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

void make_name(usize index, char *name)
{
    std::snprintf(name, FILE_NAME_MAX_LENGTH, "f%llu",
                  static_cast<unsigned long long>(index));
}

Inode *make_directory(BlockCache &counted_cache)
{
    initialize(OP_MAX_NUM_BLOCKS + 8, 1024);
    sblock.num_inodes = 2;
    auto *table = reinterpret_cast<InodeEntry *>(mock.inspect(sblock.inode_start));
    std::memset(table, 0, BLOCK_SIZE);
    table[ROOT_INODE_NO].type = INODE_DIRECTORY;
    table[ROOT_INODE_NO].num_links = 1;
    counted_cache = bcache;
    counted_cache.acquire = counted_acquire;
    counted_cache.release = counted_release;
    init_inodes(&sblock, &counted_cache);

    Inode *dir = inodes.get(ROOT_INODE_NO);
    inodes.lock(dir);
    DirEntry entries[entries_per_block];
    const usize blocks = entry_count / entries_per_block;
    for (usize block = 0; block < blocks; block++) {
        std::memset(entries, 0, sizeof(entries));
        for (usize slot = 0; slot < entries_per_block; slot++) {
            const usize index = block * entries_per_block + slot;
            entries[slot].inode_no = ROOT_INODE_NO;
            make_name(index, entries[slot].name);
        }
        OpContext ctx;
        bcache.begin_op(&ctx);
        require(inodes.write(&ctx, dir, reinterpret_cast<u8 *>(entries),
                             block * BLOCK_SIZE, BLOCK_SIZE) == BLOCK_SIZE,
                "failed to populate benchmark directory");
        bcache.end_op(&ctx);
    }
    require(dir->entry.num_bytes == entry_count * sizeof(DirEntry),
            "benchmark directory size is incorrect");
    return dir;
}

Result measure_lookup(Inode *dir, const char *name, usize expected,
                      usize rounds)
{
    // Warm the first directory block. Larger scans necessarily exceed the
    // cache's eviction threshold, so their device reads are reported as well.
    require(inodes.lookup(dir, name, NULL) == expected, "warmup lookup failed");

    acquire_count = 0;
    release_count = 0;
    mock.read_count = 0;
    mock.write_count = 0;
    const auto start = Clock::now();
    for (usize i = 0; i < rounds; i++)
        require(inodes.lookup(dir, name, NULL) == expected,
                "measured lookup returned wrong inode");
    const auto stop = Clock::now();

    require(acquire_count == release_count, "cache acquire/release imbalance");
    return {std::chrono::duration<double, std::milli>(stop - start).count(),
            rounds, acquire_count, release_count, mock.read_count.load(),
            mock.write_count.load()};
}

void print_result(const char *name, const Result &result)
{
    std::printf("%s: %.3f ms, %.3f us/op, acquires=%zu releases=%zu "
                "reads=%zu writes=%zu\n",
                name, result.milliseconds,
                result.milliseconds * 1000.0 / static_cast<double>(result.operations),
                result.acquires, result.releases, result.reads, result.writes);
}

} // namespace

int main()
{
    BlockCache counted_cache;
    Inode *dir = make_directory(counted_cache);

    char first[FILE_NAME_MAX_LENGTH];
    char tail[FILE_NAME_MAX_LENGTH];
    char missing[FILE_NAME_MAX_LENGTH] = "missing";
    make_name(0, first);
    make_name(entry_count - 1, tail);

    const auto first_result = measure_lookup(dir, first, ROOT_INODE_NO, 200000);
    const auto tail_result = measure_lookup(dir, tail, ROOT_INODE_NO, 5000);
    const auto miss_result = measure_lookup(dir, missing, 0, 5000);
    print_result("lookup_first", first_result);
    print_result("lookup_tail", tail_result);
    print_result("lookup_miss", miss_result);

    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.unlock(dir);
    inodes.put(&ctx, dir);
    bcache.end_op(&ctx);
    return 0;
}
