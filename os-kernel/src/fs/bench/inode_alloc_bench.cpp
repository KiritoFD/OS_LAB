// Focused benchmark for inode-table allocation scans. The official inode
// tests remain unchanged; this harness measures real cache/device operations.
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

struct Result {
    double milliseconds;
    usize operations;
    usize reads;
    usize writes;
};

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "inode_alloc_bench: %s\n", message);
        std::exit(1);
    }
}

InodeEntry *entry_at(usize ino)
{
    return reinterpret_cast<InodeEntry *>(
               mock.inspect(sblock.inode_start + ino / INODE_PER_BLOCK)) +
           ino % INODE_PER_BLOCK;
}

void initialize_fs(usize count, bool only_tail_free)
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

    for (usize block = 0; block < inode_blocks; block++) {
        auto *entries = reinterpret_cast<InodeEntry *>(
            mock.inspect(sblock.inode_start + block));
        for (usize slot = 0; slot < INODE_PER_BLOCK; slot++) {
            const usize ino = block * INODE_PER_BLOCK + slot;
            if (ino >= count)
                break;
            std::memset(&entries[slot], 0, sizeof(InodeEntry));
            const bool free = only_tail_free ? ino == count - 1 : ino > 1;
            entries[slot].type = free ? INODE_INVALID : INODE_REGULAR;
            entries[slot].num_links = free ? 0 : 1;
        }
    }
    init_inodes(&sblock, &bcache);
}

usize allocate_one()
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    const usize ino = inodes.alloc(&ctx, INODE_REGULAR);
    bcache.end_op(&ctx);
    return ino;
}

void link_one(usize ino)
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *inode = inodes.get(ino);
    inodes.lock(inode);
    inode->entry.num_links = 1;
    inodes.sync(&ctx, inode, true);
    inodes.unlock(inode);
    inodes.put(&ctx, inode);
    bcache.end_op(&ctx);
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

Result measure_sequential(usize count)
{
    initialize_fs(count, false);
    std::vector<usize> allocated;
    allocated.reserve(count - 1);
    mock.read_count = 0;
    mock.write_count = 0;
    const auto start = Clock::now();
    for (usize ino = 2; ino < count; ino++) {
        const usize got = allocate_one();
        require(got == ino, "sequential allocation returned wrong inode");
        allocated.push_back(got);
    }
    const auto stop = Clock::now();
    require(std::adjacent_find(allocated.begin(), allocated.end()) == allocated.end(),
            "sequential allocation returned a duplicate inode");
    return {std::chrono::duration<double, std::milli>(stop - start).count(),
            allocated.size(), mock.read_count.load(), mock.write_count.load()};
}

Result measure_tail_reuse(usize count, usize rounds)
{
    initialize_fs(count, true);
    const usize tail = count - 1;
    require(allocate_one() == tail, "tail allocation failed");
    link_one(tail);

    mock.read_count = 0;
    mock.write_count = 0;
    const auto start = Clock::now();
    for (usize round = 0; round < rounds; round++) {
        release_one(tail);
        require(allocate_one() == tail, "tail reuse returned wrong inode");
        link_one(tail);
    }
    const auto stop = Clock::now();
    require(entry_at(tail)->num_links == 1, "tail inode was not relinked");
    return {std::chrono::duration<double, std::milli>(stop - start).count(),
            rounds, mock.read_count.load(), mock.write_count.load()};
}

Result measure_full_scan(usize count, usize rounds)
{
    initialize_fs(count, true);
    const usize tail = count - 1;
    require(allocate_one() == tail, "tail allocation failed");
    link_one(tail);
    const std::vector<usize> freed = {2, count / 2, tail};
    for (usize ino : freed)
        release_one(ino);

    mock.read_count = 0;
    mock.write_count = 0;
    const auto start = Clock::now();
    std::vector<usize> reused;
    for (usize ino : freed) {
        const usize got = allocate_one();
        require(got == ino, "full-scan reuse returned wrong inode");
        reused.push_back(got);
    }
    const auto stop = Clock::now();
    require(reused == freed, "full-scan reuse order is incorrect");
    return {std::chrono::duration<double, std::milli>(stop - start).count(),
            rounds, mock.read_count.load(), mock.write_count.load()};
}

void print_result(const char *name, const Result &result)
{
    std::printf("%s: %.3f ms, %.3f us/op, reads=%zu writes=%zu\n", name,
                result.milliseconds,
                result.milliseconds * 1000.0 / static_cast<double>(result.operations),
                result.reads, result.writes);
}

} // namespace

int main()
{
    print_result("inode_alloc_sequential", measure_sequential(1024));
    print_result("inode_alloc_tail_reuse", measure_tail_reuse(1024, 512));
    print_result("inode_alloc_full_scan", measure_full_scan(1024, 3));
    return 0;
}
