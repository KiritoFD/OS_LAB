// Targeted correctness tests for block-at-a-time directory scanning. The
// official inode tests remain unchanged; this harness covers block boundaries,
// holes, duplicate names after holes, and the direct/indirect transition.
extern "C" {
#include <fs/cache.h>
#include <fs/inode.h>
}

#include "../test/mock/block_device.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr usize entry_count = 300;
constexpr usize entries_per_block = BLOCK_SIZE / sizeof(DirEntry);

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "inode_lookup_test: %s\n", message);
        std::exit(1);
    }
}

void make_name(usize index, char *name)
{
    std::snprintf(name, FILE_NAME_MAX_LENGTH, "f%llu",
                  static_cast<unsigned long long>(index));
}

void initialize_directory_fs(usize data_blocks)
{
    initialize(OP_MAX_NUM_BLOCKS + 8, data_blocks);
    // The generic mock reserves one inode block but does not create a root
    // inode. Add the minimal root directory before the inode layer loads it.
    sblock.num_inodes = 2;
    auto *table = reinterpret_cast<InodeEntry *>(mock.inspect(sblock.inode_start));
    std::memset(table, 0, BLOCK_SIZE);
    table[ROOT_INODE_NO].type = INODE_DIRECTORY;
    table[ROOT_INODE_NO].num_links = 1;
}

void populate_directory(Inode *dir)
{
    DirEntry entries[entries_per_block];
    const usize blocks = (entry_count + entries_per_block - 1) / entries_per_block;
    for (usize block = 0; block < blocks; block++) {
        std::memset(entries, 0, sizeof(entries));
        for (usize slot = 0; slot < entries_per_block; slot++) {
            const usize index = block * entries_per_block + slot;
            if (index >= entry_count)
                break;
            entries[slot].inode_no = ROOT_INODE_NO;
            make_name(index, entries[slot].name);
        }

        OpContext ctx;
        bcache.begin_op(&ctx);
        const usize remaining = entry_count * sizeof(DirEntry) - block * BLOCK_SIZE;
        const usize bytes = remaining < BLOCK_SIZE ? remaining : BLOCK_SIZE;
        require(inodes.write(&ctx, dir, reinterpret_cast<u8 *>(entries),
                             block * BLOCK_SIZE, bytes) == bytes,
                "failed to populate directory block");
        bcache.end_op(&ctx);
    }
    require(dir->entry.num_bytes == entry_count * sizeof(DirEntry),
            "directory size is incorrect");
}

void remove_entry(Inode *dir, usize index)
{
    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.remove(&ctx, dir, index);
    bcache.end_op(&ctx);
}

void test_boundaries_and_holes()
{
    initialize_directory_fs(512);
    init_inodes(&sblock, &bcache);

    Inode *dir = inodes.get(ROOT_INODE_NO);
    inodes.lock(dir);
    OpContext init;
    bcache.begin_op(&init);
    require(inodes.insert(&init, dir, "abcdefghijklm", 1) == 0 &&
            inodes.insert(&init, dir, "abcdefghijklmn", 1) == (usize)-1 &&
            dir->entry.num_bytes == sizeof(DirEntry), "overlong name was truncated");
    inodes.remove(&init, dir, 0);
    bcache.end_op(&init);
    populate_directory(dir);

    for (usize i = 0; i < entry_count; i++) {
        char name[FILE_NAME_MAX_LENGTH];
        make_name(i, name);
        usize index = (usize)-1;
        require(inodes.lookup(dir, name, &index) == ROOT_INODE_NO,
                "lookup missed a populated entry");
        require(index == i, "lookup returned wrong slot index");
    }

    char missing[FILE_NAME_MAX_LENGTH] = "missing";
    usize index = 12345;
    require(inodes.lookup(dir, missing, &index) == 0,
            "lookup found a missing name");
    require(index == 12345, "miss changed the output index");

    const usize holes[] = {1, 2, 31, 32, 255, 256, entry_count - 1};
    for (usize hole : holes)
        remove_entry(dir, hole);

    for (usize hole : holes) {
        char name[FILE_NAME_MAX_LENGTH];
        make_name(hole, name);
        require(inodes.lookup(dir, name, NULL) == 0,
                "removed entry is still visible");
    }

    // A duplicate after an earlier hole must still be rejected. The insertion
    // scan must not stop at the first hole before finishing duplicate checks.
    char duplicate[FILE_NAME_MAX_LENGTH];
    make_name(290, duplicate);
    OpContext ctx;
    bcache.begin_op(&ctx);
    require(inodes.insert(&ctx, dir, duplicate, ROOT_INODE_NO) == (usize)-1,
            "duplicate after a hole was accepted");
    bcache.end_op(&ctx);

    char fresh[FILE_NAME_MAX_LENGTH] = "fresh";
    bcache.begin_op(&ctx);
    require(inodes.insert(&ctx, dir, fresh, ROOT_INODE_NO) == 1,
            "insert did not reuse the earliest hole");
    bcache.end_op(&ctx);
    require(inodes.lookup(dir, fresh, &index) == ROOT_INODE_NO,
            "inserted name is not visible");
    require(index == 1, "inserted name has wrong index");
    std::puts("directory slots: 300 checked, miss unchanged, duplicate rejected, slot 1 reused");

    bcache.begin_op(&ctx);
    inodes.unlock(dir);
    inodes.put(&ctx, dir);
    bcache.end_op(&ctx);
}

void test_sparse_directory()
{
    initialize_directory_fs(512);
    init_inodes(&sblock, &bcache);

    Inode *dir = inodes.get(ROOT_INODE_NO);
    inodes.lock(dir);
    populate_directory(dir);

    // Remove the second direct block while leaving later blocks populated.
    // Lookup must skip the hole without hiding later names, and insertion must
    // reuse the first entry in the sparse block rather than appending at EOF.
    OpContext ctx;
    bcache.begin_op(&ctx);
    dir->entry.addrs[1] = 0;
    inodes.sync(&ctx, dir, true);
    bcache.end_op(&ctx);

    char later[FILE_NAME_MAX_LENGTH];
    char absent[FILE_NAME_MAX_LENGTH];
    make_name(70, later);
    make_name(40, absent);
    require(inodes.lookup(dir, later, NULL) == ROOT_INODE_NO,
            "sparse block hid a later entry");
    require(inodes.lookup(dir, absent, NULL) == 0,
            "entry in sparse block is still visible");

    char duplicate[FILE_NAME_MAX_LENGTH];
    make_name(290, duplicate);
    bcache.begin_op(&ctx);
    require(inodes.insert(&ctx, dir, duplicate, ROOT_INODE_NO) == (usize)-1,
            "duplicate after sparse block was accepted");
    bcache.end_op(&ctx);

    char fresh[FILE_NAME_MAX_LENGTH] = "fresh-sparse";
    bcache.begin_op(&ctx);
    require(inodes.insert(&ctx, dir, fresh, ROOT_INODE_NO) == entries_per_block,
            "insert did not reuse sparse block");
    bcache.end_op(&ctx);

    usize index = (usize)-1;
    require(inodes.lookup(dir, fresh, &index) == ROOT_INODE_NO,
            "inserted sparse-block name is not visible");
    require(index == entries_per_block, "sparse-block insert has wrong index");

    bcache.begin_op(&ctx);
    inodes.unlock(dir);
    inodes.put(&ctx, dir);
    bcache.end_op(&ctx);
}

void test_name_comparison_semantics()
{
    initialize_directory_fs(64);
    init_inodes(&sblock, &bcache);

    Inode *dir = inodes.get(ROOT_INODE_NO);
    inodes.lock(dir);

    // Write raw slots so the test covers bytes that normal insertion would
    // normalize: a full 14-byte name without NUL and nonzero bytes after NUL.
    DirEntry entries[entries_per_block];
    std::memset(entries, 0, sizeof(entries));
    for (auto &entry : entries)
        entry.inode_no = ROOT_INODE_NO;
    std::memcpy(entries[0].name, "abcdefghijklmn", FILE_NAME_MAX_LENGTH);
    std::memcpy(entries[1].name, "abcdefghijklmo", FILE_NAME_MAX_LENGTH);
    entries[2].name[0] = '\0';
    const char trailing_after_nul[FILE_NAME_MAX_LENGTH] = {
        'p', 'r', 'e', 'f', 'i', 'x', '\0', 'X', 'Y', 'Z', '1', '2', '3', '4'};
    std::memcpy(entries[3].name, trailing_after_nul, FILE_NAME_MAX_LENGTH);
    std::memcpy(entries[4].name, "same-prefix-A", FILE_NAME_MAX_LENGTH);
    std::memcpy(entries[5].name, "same-prefix-B", FILE_NAME_MAX_LENGTH);
    std::memcpy(entries[6].name, "pre", 3); // Remaining bytes stay zero.

    OpContext ctx;
    bcache.begin_op(&ctx);
    require(inodes.write(&ctx, dir, reinterpret_cast<u8 *>(entries),
                         0, sizeof(entries)) == sizeof(entries),
            "failed to populate raw name slots");
    bcache.end_op(&ctx);

    usize index = (usize)-1;
    require(inodes.lookup(dir, entries[0].name, &index) == ROOT_INODE_NO &&
                index == 0,
            "full-length name without NUL was not matched exactly");
    require(inodes.lookup(dir, entries[1].name, &index) == ROOT_INODE_NO &&
                index == 1,
            "last-byte difference selected the wrong full-length name");

    char truncated[FILE_NAME_MAX_LENGTH];
    std::memcpy(truncated, entries[0].name, FILE_NAME_MAX_LENGTH);
    truncated[FILE_NAME_MAX_LENGTH - 1] = '\0';
    require(inodes.lookup(dir, truncated, NULL) == 0,
            "NUL-terminated prefix matched a full 14-byte name");

    char empty[FILE_NAME_MAX_LENGTH] = {};
    require(inodes.lookup(dir, empty, &index) == ROOT_INODE_NO &&
                index == 2,
            "empty name did not use early-NUL semantics");
    bcache.begin_op(&ctx);
    require(inodes.insert(&ctx, dir, empty, ROOT_INODE_NO) == (usize)-1,
            "empty duplicate was not rejected");
    bcache.end_op(&ctx);

    char prefixed[FILE_NAME_MAX_LENGTH] = {};
    std::memcpy(prefixed, "prefix", 6);
    require(inodes.lookup(dir, prefixed, &index) == ROOT_INODE_NO &&
                index == 3,
            "zero padding after NUL did not match");
    std::memset(prefixed + 7, 'Q', FILE_NAME_MAX_LENGTH - 7);
    require(inodes.lookup(dir, prefixed, NULL) == ROOT_INODE_NO,
            "bytes after NUL incorrectly affected equality");
    prefixed[5] = 'X';
    require(inodes.lookup(dir, prefixed, NULL) == 0,
            "mismatch before NUL was ignored");

    require(inodes.lookup(dir, entries[4].name, &index) == ROOT_INODE_NO &&
                index == 4,
            "common-prefix name A was not matched");
    require(inodes.lookup(dir, entries[5].name, &index) == ROOT_INODE_NO &&
                index == 5,
            "common-prefix name B was not matched");
    char absent[FILE_NAME_MAX_LENGTH];
    std::memcpy(absent, "same-prefix-C", FILE_NAME_MAX_LENGTH);
    require(inodes.lookup(dir, absent, NULL) == 0,
            "common-prefix miss matched an entry");
    require(inodes.lookup(dir, "xbcdefghijklmn", NULL) == 0,
            "early mismatch was ignored");
    require(inodes.lookup(dir, "pref", NULL) == 0,
            "entry NUL before the query terminator was ignored");

    bcache.begin_op(&ctx);
    inodes.unlock(dir);
    inodes.put(&ctx, dir);
    bcache.end_op(&ctx);
    std::printf("inode_lookup_names: full14 empty NUL-tail common-prefix OK\n");
}

} // namespace

int main()
{
    test_boundaries_and_holes();
    test_sparse_directory();
    test_name_comparison_semantics();
    std::printf("inode_lookup_test: OK\n");
    return 0;
}
