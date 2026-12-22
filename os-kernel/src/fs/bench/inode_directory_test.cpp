// Independent correctness and ownership-count tests for directory scanning
// across direct and indirect blocks. The official inode tests remain unchanged.
extern "C" {
#include <fs/cache.h>
#include <fs/inode.h>
}

#include "../test/mock/block_device.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

constexpr usize entries_per_block = BLOCK_SIZE / sizeof(DirEntry);
constexpr usize direct_entries = INODE_NUM_DIRECT * entries_per_block;
constexpr usize maximum_entries = INODE_MAX_BLOCKS * entries_per_block;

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

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "inode_directory_test: %s\n", message);
        std::exit(1);
    }
}

void reset_counts()
{
    acquire_count = release_count = indirect_acquire_count = 0;
    mock.read_count = 0;
    mock.write_count = 0;
}

void require_balanced()
{
    require(acquire_count == release_count,
            "directory scan leaked cache ownership");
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

void make_name(usize index, char *name)
{
    std::snprintf(name, FILE_NAME_MAX_LENGTH, "f%llu",
                  static_cast<unsigned long long>(index));
}

void clear_directory(Inode *dir)
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.clear(&ctx, dir);
    bcache.end_op(&ctx);
}

void populate_directory(Inode *dir, usize entry_count)
{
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

        OpContext ctx;
        bcache.begin_op(&ctx);
        const usize bytes = write_blocks * BLOCK_SIZE;
        require(inodes.write(&ctx, dir,
                             reinterpret_cast<u8 *>(entries.data()),
                             first_block * BLOCK_SIZE, bytes) == bytes,
                "failed to populate directory");
        bcache.end_op(&ctx);
    }
    require(dir->entry.num_bytes == entry_count * sizeof(DirEntry),
            "directory size is incorrect");
}

void require_lookup(Inode *dir, const char *name, usize expected,
                    usize expected_acquires, usize expected_indirect)
{
    reset_counts();
    usize index = (usize)-1;
    require(inodes.lookup(dir, name, &index) == expected,
            "directory lookup returned wrong inode");
    require_balanced();
    if (acquire_count != expected_acquires ||
        indirect_acquire_count != expected_indirect)
        std::fprintf(stderr,
                     "inode_directory_test: lookup '%s' acquired=%zu indirect=%zu "
                     "expected=%zu/%zu\n",
                     name, acquire_count, indirect_acquire_count,
                     expected_acquires, expected_indirect);
    require(acquire_count == expected_acquires,
            "directory lookup used wrong acquire count");
    require(indirect_acquire_count == expected_indirect,
            "directory lookup used wrong indirect acquire count");
    if (expected != 0)
        require(index < dir->entry.num_bytes / sizeof(DirEntry), "invalid slot index");
    else
        require(index == (usize)-1, "lookup miss changed output index");
}

void test_direct_directory()
{
    initialize_fs();
    Inode *dir = inodes.root;
    inodes.lock(dir);
    clear_directory(dir);
    populate_directory(dir, direct_entries);
    require(dir->entry.indirect == 0, "direct directory allocated mapping");

    char tail[FILE_NAME_MAX_LENGTH];
    make_name(direct_entries - 1, tail);
    require_lookup(dir, tail, ROOT_INODE_NO, INODE_NUM_DIRECT, 0);
    require_lookup(dir, "missing", 0, INODE_NUM_DIRECT, 0);
    std::printf("directory_direct_12: tail_acquires=%zu indirect=0 "
                "miss_acquires=%zu\n",
                acquire_count, INODE_NUM_DIRECT);
    inodes.unlock(dir);
}

void test_maximum_indirect_directory()
{
    initialize_fs();
    Inode *dir = inodes.root;
    inodes.lock(dir);
    clear_directory(dir);
    populate_directory(dir, maximum_entries);
    monitored_indirect = dir->entry.indirect;
    require(monitored_indirect != 0, "maximum directory lacks mapping");

    char first[FILE_NAME_MAX_LENGTH];
    char boundary[FILE_NAME_MAX_LENGTH];
    char tail[FILE_NAME_MAX_LENGTH];
    make_name(0, first);
    make_name(direct_entries, boundary);
    make_name(maximum_entries - 1, tail);
    require_lookup(dir, first, ROOT_INODE_NO, 1, 0);
    require_lookup(dir, boundary, ROOT_INODE_NO,
                   INODE_NUM_DIRECT + 2, 1);
    require_lookup(dir, tail, ROOT_INODE_NO, INODE_MAX_BLOCKS + 1, 1);
    std::printf("directory_indirect_140: boundary_acquires=%zu "
                "tail_acquires=%zu indirect=1\n",
                INODE_NUM_DIRECT + 2, INODE_MAX_BLOCKS + 1);
    require_lookup(dir, "missing", 0, INODE_MAX_BLOCKS + 1, 1);
    std::printf("directory_indirect_140_miss: acquires=%zu indirect=1\n",
                INODE_MAX_BLOCKS + 1);
    inodes.unlock(dir);
}

void test_sparse_indirect_directory()
{
    initialize_fs();
    Inode *dir = inodes.root;
    inodes.lock(dir);
    clear_directory(dir);
    populate_directory(dir, maximum_entries);
    monitored_indirect = dir->entry.indirect;
    require(monitored_indirect != 0, "sparse directory lacks mapping");

    OpContext ctx;
    bcache.begin_op(&ctx);
    dir->entry.addrs[1] = 0;
    inodes.sync(&ctx, dir, true);
    Block *indirect = bcache.acquire(dir->entry.indirect);
    auto *addrs = reinterpret_cast<u32 *>(indirect->data);
    addrs[5] = 0;
    bcache.sync(&ctx, indirect);
    bcache.release(indirect);
    bcache.end_op(&ctx);

    // Block 70 is after both a direct and an indirect sparse hole. The scan
    // must continue through both holes and still find the later entry.
    char later[FILE_NAME_MAX_LENGTH];
    make_name(70 * entries_per_block + 3, later);
    require_lookup(dir, later, ROOT_INODE_NO, 70, 1);

    char duplicate[FILE_NAME_MAX_LENGTH];
    make_name(100 * entries_per_block + 1, duplicate);
    reset_counts();
    bcache.begin_op(&ctx);
    require(inodes.insert(&ctx, dir, duplicate, ROOT_INODE_NO) == (usize)-1,
            "duplicate after sparse holes was accepted");
    bcache.end_op(&ctx);
    require_balanced();
    require(acquire_count == 100 && indirect_acquire_count == 1,
            "duplicate scan did not retain one mapping lock");

    reset_counts();
    bcache.begin_op(&ctx);
    require(inodes.insert(&ctx, dir, "fresh-hole", ROOT_INODE_NO) == entries_per_block,
            "insert did not reuse earliest sparse block");
    bcache.end_op(&ctx);
    require_balanced();
    require(indirect_acquire_count == 1,
            "insert scan leaked or reacquired indirect mapping");

    usize index = (usize)-1;
    require(inodes.lookup(dir, "fresh-hole", &index) == ROOT_INODE_NO &&
                index == entries_per_block,
            "inserted sparse-block name is not visible");
    reset_counts();
    bcache.begin_op(&ctx);
    inodes.remove(&ctx, dir, entries_per_block);
    bcache.end_op(&ctx);
    require_balanced();
    require(inodes.lookup(dir, "fresh-hole", NULL) == 0, "remove missed slot");
    std::printf("directory_sparse_140: later_acquires=%zu indirect=1 "
                "duplicate=rejected insert=reused\n",
                70);
    inodes.unlock(dir);
}

} // namespace

int main()
{
    test_direct_directory();
    test_maximum_indirect_directory();
    test_sparse_indirect_directory();
    std::printf("inode_directory_test: OK\n");
    return 0;
}
