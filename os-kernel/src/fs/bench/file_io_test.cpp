// Regression tests for regular-file I/O larger than the slab allocator limit.
// The kernel-facing file layer is exercised with strict allocation and copy
// stubs; official inode_test.cpp/cache_test.cpp remain unchanged.
extern "C" {
#include <fs/file.h>
#include <fs/fs.h>
#include <fs/pipe.h>
#include <kernel/console.h>
#include <kernel/mem.h>
#include <kernel/pt.h>
#include <common/buf.h>

void shared_page_read(Inode *, u64, void *, usize);
void shared_page_write(Inode *, u64, const void *, usize);
}

#include "../test/mock/block_device.hpp"

#include <cerrno>
#include <algorithm>
#include <fcntl.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>

namespace {

usize alloc_calls;
usize alloc_2048_calls;
usize buffer_free_calls;
void *last_2048_buffer;
usize free_calls;
usize max_alloc_size;
bool fail_next_alloc;
const char *copyin_fail_at;
const char *copyout_fail_at;

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "file_io_test: %s\n", message);
        std::exit(1);
    }
}

void reset_io_counters()
{
    alloc_calls = alloc_2048_calls = buffer_free_calls = free_calls = 0;
    max_alloc_size = 0;
    last_2048_buffer = nullptr;
    fail_next_alloc = false;
    copyin_fail_at = copyout_fail_at = nullptr;
}

void initialize_fs()
{
    constexpr usize log_size = OP_MAX_NUM_BLOCKS + 8;
    constexpr usize data_blocks = 1024;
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
    auto *table = reinterpret_cast<InodeEntry *>(
        mock.inspect(sblock.inode_start));
    table[ROOT_INODE_NO].type = INODE_DIRECTORY;
    table[ROOT_INODE_NO].num_links = 1;

    init_bcache(&sblock, &device);
    init_inodes(&sblock, &bcache);
    init_ftable();
}

File make_file()
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    usize inode_no = inodes.alloc(&ctx, INODE_REGULAR);
    bcache.end_op(&ctx);
    File file{};
    file.type = File::FD_INODE;
    file.ref = 1;
    file.readable = true;
    file.writable = true;
    init_sleeplock(&file.lock);
    file.ip = inodes.get(inode_no);
    return file;
}

void test_boundary_sizes()
{
    initialize_fs();
    require(kalloc(PAGE_SIZE) == nullptr,
            "strict test allocator accepted more than PAGE_SIZE / 2");

    const usize sizes[] = {0, 1, 2047, 2048, 2049, 4095, 4096, 4097, 10000};
    for (usize size : sizes) {
        File file = make_file();
        std::vector<u8> data(size);
        for (usize i = 0; i < size; i++)
            data[i] = static_cast<u8>(i * 43 + size);

        reset_io_counters();
        require(file_write(&file, reinterpret_cast<char *>(data.data()), size) ==
                    static_cast<isize>(size),
                "large write returned a short count");
        require(file.off == size, "write offset is incorrect");
        require(alloc_2048_calls == (size == 0 ? 0U : 1U),
                "write must reuse one PAGE_SIZE / 2 kernel buffer");
        require(buffer_free_calls == (size == 0 ? 0U : 1U),
                "write leaked its reusable kernel buffer");

        file.off = 0;
        std::vector<u8> read_back(size);
        reset_io_counters();
        require(file_read(&file, reinterpret_cast<char *>(read_back.data()),
                          size) == static_cast<isize>(size),
                "large read returned a short count");
        require(read_back == data, "large read corrupted file data");
        require(file.off == size, "read offset is incorrect");
        require(alloc_2048_calls == (size == 0 ? 0U : 1U),
                "read must reuse one PAGE_SIZE / 2 kernel buffer");
        require(buffer_free_calls == (size == 0 ? 0U : 1U),
                "read leaked its reusable kernel buffer");

        if (size > 0 && size < 10000) {
            file.off = 0;
            std::vector<u8> short_read(10000);
            reset_io_counters();
            require(file_read(&file, reinterpret_cast<char *>(short_read.data()),
                              short_read.size()) == static_cast<isize>(size),
                    "short read at EOF returned the requested count");
            require(std::equal(data.begin(), data.end(), short_read.begin()),
                    "short read corrupted file data");
            require(file.off == size, "short read advanced beyond EOF");
            require(alloc_2048_calls == 1 && buffer_free_calls == 1,
                    "short read did not reuse and release its kernel buffer");
        }

        char extra;
        require(file_read(&file, &extra, 1) == 0,
                "read past EOF did not return zero");
        require(file.off == size, "EOF read changed the file offset");
        require(file_write(&file, nullptr, 0) == 0,
                "zero-length write did not return zero");
        require(file.off == size, "zero-length write changed the offset");
    }
}

void test_append()
{
    initialize_fs();
    File file = make_file();
    std::vector<u8> first(3000, 0x31);
    std::vector<u8> second(5000, 0x72);
    require(file_write(&file, reinterpret_cast<char *>(first.data()),
                       first.size()) == static_cast<isize>(first.size()),
            "append setup write failed");

    file.off = 0;
    file.flags = O_APPEND;
    reset_io_counters();
    require(file_write(&file, reinterpret_cast<char *>(second.data()),
                       second.size()) == static_cast<isize>(second.size()),
            "O_APPEND write failed");
    require(file.off == first.size() + second.size(),
            "O_APPEND offset is incorrect");
    require(file.ip->entry.num_bytes == file.off,
            "O_APPEND size is incorrect");
    require(alloc_2048_calls == 1, "O_APPEND write did not reuse one buffer");

    file.flags = 0;
    file.off = 0;
    const usize total = first.size() + second.size();
    std::vector<u8> read_back(total);
    require(file_read(&file, reinterpret_cast<char *>(read_back.data()),
                      read_back.size()) == static_cast<isize>(read_back.size()),
            "append readback failed");
    require(std::memcmp(read_back.data(), first.data(), first.size()) == 0,
            "append overwrote the original prefix");
    require(std::memcmp(read_back.data() + first.size(), second.data(),
                        second.size()) == 0,
            "append data is incorrect");
}

void test_initial_errors()
{
    initialize_fs();
    File file = make_file();
    std::vector<u8> data(3000, 0x3f);

    reset_io_counters();
    fail_next_alloc = true;
    require(file_write(&file, reinterpret_cast<char *>(data.data()),
                       data.size()) == -ENOMEM,
            "write buffer allocation failure did not return -ENOMEM");
    require(file.off == 0 && file.ip->entry.num_bytes == 0,
            "failed write changed file state");
    require(file_read(&file, reinterpret_cast<char *>(data.data()),
                      data.size()) == 0,
            "failed write changed file contents");

    reset_io_counters();
    fail_next_alloc = true;
    require(file_read(&file, reinterpret_cast<char *>(data.data()),
                      data.size()) == -ENOMEM,
            "read buffer allocation failure did not return -ENOMEM");
    require(file.off == 0, "failed read changed the file offset");

    reset_io_counters();
    copyin_fail_at = reinterpret_cast<const char *>(data.data());
    require(file_write(&file, reinterpret_cast<char *>(data.data()),
                       data.size()) == -EFAULT,
            "initial copyin failure did not return -EFAULT");
    require(file.off == 0 && file.ip->entry.num_bytes == 0,
            "initial copyin failure changed file state");
    require(buffer_free_calls == 1,
            "initial copyin failure leaked its kernel buffer");

    reset_io_counters();
    require(file_write(&file, reinterpret_cast<char *>(data.data()),
                       data.size()) == static_cast<isize>(data.size()),
            "write after copyin failure failed");
    file.off = 0;
    std::vector<u8> read_back(data.size());
    reset_io_counters();
    copyout_fail_at = reinterpret_cast<const char *>(read_back.data());
    require(file_read(&file, reinterpret_cast<char *>(read_back.data()),
                      read_back.size()) == -EFAULT,
            "initial copyout failure did not return -EFAULT");
    require(file.off == 0, "initial copyout failure changed the file offset");
    require(buffer_free_calls == 1,
            "initial copyout failure leaked its kernel buffer");
}

void test_partial_copy_errors()
{
    initialize_fs();
    File file = make_file();
    std::vector<u8> data(5000, 0x5c);

    reset_io_counters();
    copyin_fail_at = reinterpret_cast<const char *>(data.data()) + 2048;
    require(file_write(&file, reinterpret_cast<char *>(data.data()), data.size()) ==
                2048,
            "copyin failure must return the successfully written prefix");
    require(file.off == 2048 && file.ip->entry.num_bytes == 2048,
            "copyin failure committed an incorrect size or offset");
    require(buffer_free_calls == 1,
            "copyin failure leaked or reallocated the kernel buffer");

    file.off = 0;
    std::vector<u8> read_back(data.size());
    reset_io_counters();
    copyout_fail_at =
        reinterpret_cast<const char *>(read_back.data()) + 2048;
    require(file_read(&file, reinterpret_cast<char *>(read_back.data()),
                      read_back.size()) == 2048,
            "copyout failure must return the successfully copied prefix");
    require(file.off == 2048,
            "copyout failure advanced past the copied prefix");
    require(buffer_free_calls == 1,
            "copyout failure leaked or reallocated the kernel buffer");
}

void test_positional_io_and_truncate()
{
    initialize_fs();
    reset_io_counters();
    struct os_stats_v1 stats{};
    fs_stats_fill(&stats);
    require(stats.blocks_total == sblock.num_blocks,
            "filesystem stats block total is not from superblock");
    require(stats.inodes_total == sblock.num_inodes - 1,
            "filesystem stats inode total is not from superblock");
    File file = make_file();
    std::vector<u8> data(700, 0x6d);
    constexpr usize data_offset = 2500;

    require(file_pwrite(&file, reinterpret_cast<char *>(data.data()),
                        data.size(), data_offset) == static_cast<isize>(data.size()),
            "pwrite at a hole failed");
    require(file.off == 0, "pwrite changed the open-file offset");
    require(file.ip->entry.num_bytes == data_offset + data.size(),
            "pwrite at a hole did not extend the file");
    std::vector<u8> all(data_offset + data.size(), 0xff);
    require(file_pread(&file, reinterpret_cast<char *>(all.data()), all.size(), 0) ==
                static_cast<isize>(all.size()),
            "pread did not read through the sparse gap");
    require(std::all_of(all.begin(), all.begin() + data_offset,
                        [](u8 byte) { return byte == 0; }),
            "sparse gap was not zero-filled");
    require(std::equal(data.begin(), data.end(), all.begin() + data_offset),
            "pwrite data mismatch");
    require(file.off == 0, "pread changed the open-file offset");

    file.flags = O_APPEND;
    require(file_pwrite(&file, reinterpret_cast<char *>(data.data()), 1, 0) == 1,
            "O_APPEND pwrite failed");
    require(file.off == 0, "O_APPEND pwrite changed the open-file offset");
    std::vector<u8> first(1);
    require(file_pread(&file, reinterpret_cast<char *>(first.data()), 1, 0) == 1 &&
                first[0] == data[0],
            "O_APPEND pwrite did not honor POSIX positional offset");

    struct os_stats_v1 before{};
    struct os_stats_v1 after{};
    cache_stats_fill(&before);
    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.lock(file.ip);
    require(inodes.truncate(&ctx, file.ip, 901) == 0,
            "ftruncate shrink failed");
    inodes.unlock(file.ip);
    bcache.end_op(&ctx);
    cache_stats_fill(&after);
    require(file.ip->entry.num_bytes == 901, "ftruncate size mismatch");

    std::vector<u8> tail(100);
    require(file_pread(&file, reinterpret_cast<char *>(tail.data()), tail.size(),
                       850) == 51,
            "read past truncated EOF returned the wrong length");
    require(std::all_of(tail.begin(), tail.begin() + 50,
                        [](u8 byte) { return byte == 0; }),
            "ftruncate did not zero the surviving partial-block tail");
    require(after.blocks_free > before.blocks_free,
            "ftruncate did not release discarded data blocks");

    bcache.begin_op(&ctx);
    inodes.lock(file.ip);
    require(inodes.truncate(&ctx, file.ip, 4096) == 0,
            "ftruncate growth failed");
    inodes.unlock(file.ip);
    bcache.end_op(&ctx);
    require(file.ip->entry.num_bytes == 4096, "ftruncate growth size mismatch");
    std::vector<u8> extended(4096 - 901, 0xff);
    require(file_pread(&file, reinterpret_cast<char *>(extended.data()),
                       extended.size(), 901) ==
                static_cast<isize>(extended.size()),
            "read from extended range failed");
    require(std::all_of(extended.begin(), extended.end(),
                        [](u8 byte) { return byte == 0; }),
            "ftruncate growth was not zero-filled");
}

void test_no_space_recovery()
{
    initialize_fs();
    File file = make_file();
    std::memset(mock.inspect(sblock.bitmap_start), 0xff, BLOCK_SIZE);
    init_bcache(&sblock, &device);

    char byte = 'R';
    require(file_write(&file, &byte, 1) == -ENOSPC,
            "full filesystem write did not return ENOSPC");
    require(file.off == 0 && file.ip->entry.num_bytes == 0,
            "failed allocation changed file offset or length");

    const usize reclaimed = sblock.num_blocks - 1;
    OpContext ctx;
    bcache.begin_op(&ctx);
    bcache.free(&ctx, reclaimed);
    bcache.end_op(&ctx);
    require(file_write(&file, &byte, 1) == 1,
            "write did not recover after one block was reclaimed");
    require(file.off == 1 && file.ip->entry.num_bytes == 1,
            "recovered write has incorrect file state");
}

void test_write_truncate_lock_order()
{
    initialize_fs();
    File first = make_file();
    File second{};
    second.type = File::FD_INODE;
    second.ref = 1;
    second.readable = true;
    second.writable = true;
    second.ip = inodes.share(first.ip);
    init_sleeplock(&second.lock);
    std::vector<char> a(64, 'A');
    std::vector<char> b(64, 'B');

    std::thread trimmer([&] {
        for (int i = 0; i < 40; i++) {
            unalertable_acquire_sleeplock(&second.ip->write_lock);
            OpContext ctx;
            bcache.begin_op(&ctx);
            inodes.lock(second.ip);
            require(inodes.truncate(&ctx, second.ip, 0) == 0,
                    "concurrent truncate-to-zero failed");
            inodes.unlock(second.ip);
            bcache.end_op(&ctx);
            release_sleeplock(&second.ip->write_lock);

            unalertable_acquire_sleeplock(&second.ip->write_lock);
            bcache.begin_op(&ctx);
            inodes.lock(second.ip);
            require(inodes.truncate(&ctx, second.ip, 64) == 0,
                    "concurrent truncate growth failed");
            inodes.unlock(second.ip);
            bcache.end_op(&ctx);
            release_sleeplock(&second.ip->write_lock);
        }
    });
    std::thread writer_a([&] {
        for (int i = 0; i < 40; i++)
            (void)file_pwrite(&first, a.data(), a.size(), 0);
    });
    std::thread writer_b([&] {
        for (int i = 0; i < 40; i++)
            (void)file_pwrite(&second, b.data(), b.size(), 0);
    });
    writer_a.join();
    writer_b.join();
    trimmer.join();

    require(first.ip->entry.num_bytes <= 64,
            "concurrent writes escaped serialized truncate");
    require(first.off == 0 && second.off == 0,
            "positional writes changed open-file offsets");
}

} // namespace

extern "C" {

void *kalloc(unsigned long long size)
{
    alloc_calls++;
    if (size > static_cast<unsigned long long>(PAGE_SIZE / 2))
        return nullptr;
    if (size > max_alloc_size)
        max_alloc_size = static_cast<usize>(size);
    if (fail_next_alloc) {
        fail_next_alloc = false;
        return nullptr;
    }
    if (size == PAGE_SIZE / 2) {
        alloc_2048_calls++;
        last_2048_buffer = std::malloc(static_cast<size_t>(size));
        return last_2048_buffer;
    }
    return std::malloc(static_cast<size_t>(size));
}

void kfree(void *object)
{
    if (object != nullptr) {
        free_calls++;
        if (object == last_2048_buffer)
            buffer_free_calls++;
    }
    std::free(object);
}

int copyin(struct pgdir *, void *dst, void *va, usize len)
{
    if (copyin_fail_at != nullptr &&
        reinterpret_cast<uintptr_t>(va) >=
            reinterpret_cast<uintptr_t>(copyin_fail_at))
        return -1;
    std::memcpy(dst, va, len);
    return 0;
}

int copyout(struct pgdir *, void *va, void *src, usize len)
{
    if (copyout_fail_at != nullptr &&
        reinterpret_cast<uintptr_t>(va) >=
            reinterpret_cast<uintptr_t>(copyout_fail_at))
        return -1;
    std::memcpy(va, src, len);
    return 0;
}

int copyin_prepared(struct pgdir *pd, void *dst, void *va, usize len)
{
    return copyin(pd, dst, va, len);
}

int copyout_prepared(struct pgdir *pd, void *va, const void *src, usize len)
{
    return copyout(pd, va, const_cast<void *>(src), len);
}

int virtio_blk_rw(Buf *) { return 0; }

void shared_page_read(Inode *, u64, void *, usize) {}
void shared_page_write(Inode *, u64, const void *, usize) {}

isize console_read(Inode *, char *, isize) { return -1; }
isize console_write(Inode *, char *, isize) { return -1; }

void pipe_close(Pipe *, int) {}
int pipe_write(Pipe *, u64, int, bool) { return -1; }
int pipe_read(Pipe *, u64, int, bool) { return -1; }

} // extern "C"

int main()
{
    test_boundary_sizes();
    test_append();
    test_initial_errors();
    test_partial_copy_errors();
    test_positional_io_and_truncate();
    test_no_space_recovery();
    test_write_truncate_lock_order();
    std::printf("file_io_test: OK\n");
    return 0;
}
