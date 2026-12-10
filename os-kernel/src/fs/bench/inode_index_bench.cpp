// Focused benchmark for in-memory inode lookup. All inodes remain resident so
// the measurement isolates index lookup from disk I/O and cache eviction.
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
constexpr usize inode_count = 1024;

struct Result {
    double milliseconds;
    usize operations;
    usize reads;
    usize writes;
};

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "inode_index_bench: %s\n", message);
        std::exit(1);
    }
}

std::vector<Inode *> initialize_fs()
{
    constexpr usize log_size = OP_MAX_NUM_BLOCKS + 8;
    constexpr usize data_blocks = 64;
    sblock.log_start = 2;
    sblock.num_log_blocks = 1 + log_size;
    sblock.inode_start = sblock.log_start + sblock.num_log_blocks;
    sblock.num_inodes = inode_count;
    const usize inode_blocks = (inode_count + INODE_PER_BLOCK - 1) / INODE_PER_BLOCK;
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
        std::memset(entries, 0, BLOCK_SIZE);
        for (usize slot = 0; slot < INODE_PER_BLOCK; slot++) {
            const usize ino = block * INODE_PER_BLOCK + slot;
            if (ino == 0 || ino >= inode_count)
                continue;
            entries[slot].type = ino == ROOT_INODE_NO ? INODE_DIRECTORY
                                                      : INODE_REGULAR;
            entries[slot].num_links = 1;
        }
    }
    init_inodes(&sblock, &bcache);

    std::vector<Inode *> refs;
    refs.reserve(inode_count - 1);
    for (usize ino = 1; ino < inode_count; ino++) {
        Inode *inode = inodes.get(ino);
        inodes.lock(inode);
        inodes.unlock(inode);
        refs.push_back(inode);
    }
    return refs;
}

Result measure(const std::vector<Inode *> &refs, usize target, usize rounds,
               bool mixed)
{
    auto lookup = [&](usize iteration) {
        const usize ino = mixed ? ((iteration * 37U) % (inode_count - 1)) + 1 : target;
        Inode *inode = inodes.get(ino);
        require(inode == refs[ino - 1], "lookup returned a different inode object");
        inodes.put(nullptr, inode);
    };

    for (usize i = 0; i < 10000; i++)
        lookup(i);

    mock.read_count = 0;
    mock.write_count = 0;
    const auto start = Clock::now();
    for (usize i = 0; i < rounds; i++)
        lookup(i);
    const auto stop = Clock::now();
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
    std::vector<Inode *> refs = initialize_fs();
    print_result("inode_index_mru", measure(refs, inode_count - 1, 500000, false));
    print_result("inode_index_lru", measure(refs, ROOT_INODE_NO, 500000, false));
    print_result("inode_index_mixed", measure(refs, 0, 300000, true));

    OpContext ctx;
    bcache.begin_op(&ctx);
    for (Inode *inode : refs)
        inodes.put(&ctx, inode);
    bcache.end_op(&ctx);
    return 0;
}
