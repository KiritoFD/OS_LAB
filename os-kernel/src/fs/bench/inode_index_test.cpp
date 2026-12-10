// Correctness and concurrency stress for the in-memory inode index. The
// official inode_test.cpp remains unchanged.
extern "C" {
#include <fs/inode.h>
}

#include "../test/mock/block_device.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {

constexpr usize inode_count = 512;
constexpr usize workers = 8;

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "inode_index_test: %s\n", message);
        std::exit(1);
    }
}

void initialize_fs()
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
}

void release_all(std::vector<Inode *> &refs)
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    for (Inode *inode : refs)
        inodes.put(&ctx, inode);
    bcache.end_op(&ctx);
}

} // namespace

int main()
{
    initialize_fs();

    // Force several threads to publish and find the same previously uncached
    // inode. Every pointer must remain alive until all lookups have completed.
    constexpr usize target = 257;
    std::atomic<usize> ready{0};
    std::atomic<bool> release{false};
    std::vector<Inode *> concurrent(workers);
    std::vector<std::thread> threads;
    for (usize worker = 0; worker < workers; worker++) {
        threads.emplace_back([&, worker] {
            (void)worker;
            concurrent[worker] = inodes.get(target);
            ready.fetch_add(1, std::memory_order_release);
            while (!release.load(std::memory_order_acquire))
                std::this_thread::yield();
            inodes.put(nullptr, concurrent[worker]);
        });
    }
    while (ready.load(std::memory_order_acquire) != workers)
        std::this_thread::yield();
    for (Inode *inode : concurrent)
        require(inode == concurrent[0], "same inode number produced duplicate objects");
    require(concurrent[0]->rc.count == workers,
            "concurrent lookups did not share one reference count");
    release.store(true, std::memory_order_release);
    for (auto &thread : threads)
        thread.join();

    // Keep the whole table resident so every lookup exercises a populated
    // index. Load each entry once and retain one reference per inode.
    std::vector<Inode *> refs;
    refs.reserve(inode_count);
    for (usize ino = 1; ino < inode_count; ino++) {
        Inode *inode = inodes.get(ino);
        inodes.lock(inode);
        require(inode->inode_no == ino, "lookup returned the wrong inode number");
        require(inode->entry.type == (ino == ROOT_INODE_NO ? INODE_DIRECTORY
                                                          : INODE_REGULAR),
                "lookup loaded the wrong inode type");
        inodes.unlock(inode);
        refs.push_back(inode);
    }

    std::atomic<usize> failures{0};
    threads.clear();
    for (usize worker = 0; worker < workers; worker++) {
        threads.emplace_back([&, worker] {
            constexpr usize rounds = 20000;
            for (usize round = 0; round < rounds; round++) {
                const usize ino = ((round * workers + worker) % (inode_count - 1)) + 1;
                Inode *inode = inodes.get(ino);
                if (inode != refs[ino - 1] || inode->inode_no != ino)
                    failures.fetch_add(1, std::memory_order_relaxed);
                inodes.put(nullptr, inode);
            }
        });
    }
    for (auto &thread : threads)
        thread.join();
    require(failures.load() == 0, "concurrent indexed lookup returned a wrong object");
    for (usize ino = 1; ino < inode_count; ino++) {
        const long long expected = ino == ROOT_INODE_NO ? 2 : 1;
        require(refs[ino - 1]->rc.count == expected,
                "reference count changed after concurrent lookups");
    }

    release_all(refs);
    std::printf("inode_index_test: OK\n");
    return 0;
}
