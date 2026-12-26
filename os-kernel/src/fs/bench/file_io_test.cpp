// Regression tests for regular-file I/O larger than the slab allocator limit.
// The kernel-facing file layer is exercised with strict allocation and copy
// stubs; official inode_test.cpp/cache_test.cpp remain unchanged.
extern "C" {
#include <fs/file.h>
#include <fs/pipe.h>
#include <kernel/mem.h>
#include <kernel/pt.h>

void shared_page_read(Inode *, u64, void *, usize);
void shared_page_write(Inode *, u64, const void *, usize);
}

#include "../test/mock/block_device.hpp"

#include <cerrno>
#include <fcntl.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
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

void initialize_fs(usize data_blocks = 1024)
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

void require_space(usize blocks, usize slots)
{
    usize free_blocks, free_inodes;
    require(cache_free_space(&free_blocks, &free_inodes) &&
                free_blocks == blocks && free_inodes == slots,
            "wrong checkpointed block/inode counts");
}

void test_space_replay()
{
    // A partial inode table, two bitmap blocks and a published redo header.
    constexpr usize data_blocks = BIT_PER_BLOCK + 5;
    initialize_mock(OP_MAX_NUM_BLOCKS, data_blocks);
    sblock.num_inodes = INODE_PER_BLOCK - 1; // still one table block
    auto *header = mock.inspect_log_header();
    header->num_blocks = 2;
    header->block_no[0] = sblock.inode_start;
    header->block_no[1] = sblock.bitmap_start + 1;
    std::memset(mock.inspect_log(0), 0, BLOCK_SIZE);
    auto *entries = reinterpret_cast<InodeEntry *>(mock.inspect_log(0));
    entries[ROOT_INODE_NO].type = INODE_DIRECTORY;
    entries[ROOT_INODE_NO].num_links = 1;
    std::memset(mock.inspect_log(1), 0, BLOCK_SIZE);
    mock.inspect_log(1)[0] = 1; // first block covered by the second bitmap
    init_bcache(&sblock, &device);
    init_space_accounting();
    init_inodes(&sblock, &bcache);
    const usize slots = sblock.num_inodes - 2;
    require_space(data_blocks - 1, slots);

    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.alloc(&ctx, INODE_REGULAR);
    bcache.alloc(&ctx);
    bcache.free(&ctx, BIT_PER_BLOCK);
    bcache.alloc(&ctx);
    require_space(data_blocks - 1, slots);
    // A query at every redo/header/home write must still see the old pair.
    mock.on_write = [&](usize, u8 *) { require_space(data_blocks - 1, slots); };
    bcache.end_op(&ctx);
    mock.on_write = nullptr;
    require_space(data_blocks - 2, slots - 1);
    std::puts("file_io_test: statfs replay, two bitmaps and atomic checkpoint OK");
}

void test_positioned_space_recovery()
{
    // One free block can hold the indirect index or data, but not both.
    initialize_fs(1);
    init_space_accounting();
    const usize slots = sblock.num_inodes - 2;
    require_space(1, slots);
    File file = make_file();
    file.off = 17;
    char data[BLOCK_SIZE + 1];
    std::memset(data, 'X', sizeof(data));
    reset_io_counters();
    require(file_pwrite(&file, data, 1, INODE_NUM_DIRECT * BLOCK_SIZE) == -ENOSPC,
            "first indirect write must report ENOSPC");
    require(!file.ip->entry.indirect && !file.ip->entry.num_bytes && file.off == 17,
            "failed indirect write kept an index, grew the file or moved the cursor");
    require_space(1, slots - 1);
    require(file_pwrite(&file, data, sizeof(data), 1) == BLOCK_SIZE - 1,
            "direct write did not reuse the freed index or report its prefix");
    require(file.ip->entry.num_bytes == BLOCK_SIZE && file.off == 17,
            "short positional write published the wrong size or cursor");
    require(file_pwrite(&file, data, 1, BLOCK_SIZE) == -ENOSPC,
            "full disk did not reject growth");
    require(file_pwrite(&file, data, 1, 2 * BLOCK_SIZE + 7) == -ENOSPC,
            "failed sparse extension returned success");
    require(file_pread(&file, data, sizeof(data), 0) == BLOCK_SIZE &&
                data[0] == 0 && data[1] == 'X' && data[BLOCK_SIZE - 1] == 'X',
            "failed growth corrupted data or exposed stale bytes");
    require(alloc_2048_calls == 5 && buffer_free_calls == 5 && file.off == 17,
            "positioned I/O leaked a buffer or changed the cursor");
    require_space(0, slots - 1);

    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.put(&ctx, file.ip); // unlinked; last reference returns its sole block
    bcache.end_op(&ctx);
    require_space(1, slots);
    File next = make_file();
    require(file_pwrite(&next, data, 1, 0) == 1, "last close leaked a data block");
    std::puts("file_io_test: positional ENOSPC, rollback, short count and reuse OK");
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

void shared_page_read(Inode *, u64, void *, usize) {}
void shared_page_write(Inode *, u64, const void *, usize) {}
bool block_device_failed(void) { return mock.offline; }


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
    test_space_replay();
    test_positioned_space_recovery();
    std::printf("file_io_test: OK\n");
    return 0;
}
