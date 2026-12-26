#include <errno.h>
#include <common/string.h>
#include <fs/inode.h>
#include <kernel/mem.h>
#include <kernel/printk.h>
#include <kernel/proc.h>
#include <kernel/sched.h>
#include <common/os_stats.h>

/**
    @brief the private reference to the super block.
 */
static const SuperBlock* sblock;

/**
    @brief the reference to the underlying block cache.
 */
static const BlockCache* cache;

/**
    @brief global lock for inode layer.
 */
static SpinLock lock;

/**
    @brief the list of all allocated in-memory inodes.
 */
static ListNode head;

/* The global list preserves lifecycle traversal and debugging, while hash
 * buckets make the common get-by-number path independent of table size. Both
 * links are protected by `lock`. */
#define INODE_BUCKETS 64
static ListNode inode_buckets[INODE_BUCKETS];

static usize inode_bucket(usize inode_no) {
    return (inode_no * (usize)2654435761U) % INODE_BUCKETS;
}

/* Advisory scan position; num_inodes is the wrap sentinel. The on-disk inode
 * table remains authoritative, so a stale hint can only cost extra scanning.
 * cache->acquire() holds the table block's sleep lock across the check and
 * claim, so concurrent allocators cannot select the same entry. */
static usize alloc_hint;
static u64 cached_inode_count;
static u64 free_inode_count;

static void inode_allocation_hint_lower(usize inode_no) {
    usize hint = __atomic_load_n(&alloc_hint, __ATOMIC_RELAXED);
    while (inode_no < hint) {
        if (__atomic_compare_exchange_n(&alloc_hint, &hint, inode_no, false,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            break;
    }
}

static void inode_allocation_hint_advance(usize expected, usize next) {
    /* Preserve a concurrent free that lowered the hint during this scan. */
    usize hint = expected;
    (void)__atomic_compare_exchange_n(&alloc_hint, &hint, next, false,
                                     __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}

// return which block `inode_no` lives on.
static INLINE usize to_block_no(usize inode_no) {
    return sblock->inode_start + (inode_no / (INODE_PER_BLOCK));
}

// return the pointer to on-disk inode.
static INLINE InodeEntry* get_entry(Block* block, usize inode_no) {
    return ((InodeEntry*)block->data) + (inode_no % INODE_PER_BLOCK);
}

// return address array in indirect block.
static INLINE u32* get_addrs(Block* block) {
    return ((IndirectBlock*)block->data)->addrs;
}

static void inode_sync(OpContext* ctx, Inode* inode, bool do_write);

// initialize inode tree.
void init_inodes(const SuperBlock* _sblock, const BlockCache* _cache) {
    init_spinlock(&lock);
    init_list_node(&head);
    for (usize i = 0; i < INODE_BUCKETS; i++)
        init_list_node(&inode_buckets[i]);
    alloc_hint = _sblock->num_inodes;
    cached_inode_count = 0;
    free_inode_count = 0;
    sblock = _sblock;
    cache = _cache;

    for (usize ino = 1; ino < sblock->num_inodes;) {
        usize block_no = to_block_no(ino);
        Block *block = cache->acquire(block_no);
        usize block_end = MIN(sblock->num_inodes,
                              (ino / INODE_PER_BLOCK + 1) * INODE_PER_BLOCK);
        while (ino < block_end) {
            if (get_entry(block, ino)->type == INODE_INVALID)
                free_inode_count++;
            ino++;
        }
        cache->release(block);
    }

    if (ROOT_INODE_NO < sblock->num_inodes) {
        inodes.root = inodes.get(ROOT_INODE_NO);
        ASSERT(inodes.root != NULL);
        inodes.lock(inodes.root);
        inodes.unlock(inodes.root);
    } else
        printk("(warn) init_inodes: no root inode.\n");
}

// see `inode.h`.
static void init_inode(Inode* inode) {
    init_sleeplock(&inode->lock);
    init_sleeplock(&inode->write_lock);
    init_rc(&inode->rc);
    init_list_node(&inode->node);
    init_list_node(&inode->hash_node);
    inode->inode_no = 0;
    inode->valid = false;
}

// see `inode.h`.
static usize inode_alloc(OpContext* ctx, InodeType type) {
    if (type == INODE_INVALID || ctx == NULL)
        return 0;

    usize hint = __atomic_load_n(&alloc_hint, __ATOMIC_RELAXED);
    usize start = hint;
    if (start >= sblock->num_inodes)
        start = 1;
    usize scanned = 0;
    while (scanned + 1 < sblock->num_inodes) {
        usize block_no = to_block_no(start);
        Block* b = cache->acquire(block_no);

        /* Consecutive candidates share an inode-table block. Keep its cache
         * ownership across the whole group instead of reacquiring the same
         * block for every occupied slot. Only one table block is held at a
         * time, so the existing lock order and wraparound are unchanged. */
        do {
            InodeEntry* entry = get_entry(b, start);
            if (entry->type == INODE_INVALID) {
                // Zero-initialize the on-disk inode and claim it before unlocking.
                memset(entry, 0, sizeof(InodeEntry));
                entry->type = type;
                cache->sync(ctx, b);
                cache->release(b);
                __atomic_sub_fetch(&free_inode_count, 1, __ATOMIC_RELAXED);
                inode_allocation_hint_advance(hint, start + 1);
                return start;
            }
            scanned++;
            start++;
            if (start >= sblock->num_inodes)
                start = 1;
        } while (scanned + 1 < sblock->num_inodes &&
                 to_block_no(start) == block_no);

        cache->release(b);
    }

    return 0;
}

// see `inode.h`.
static void inode_lock(Inode* inode) {
    ASSERT(__atomic_load_n(&inode->rc.count, __ATOMIC_RELAXED) > 0);
    unalertable_acquire_sleeplock(&inode->lock);
    if (!inode->valid)
        inode_sync(NULL, inode, false);
}

// see `inode.h`.
static void inode_unlock(Inode* inode) {
    ASSERT(__atomic_load_n(&inode->rc.count, __ATOMIC_RELAXED) > 0);
    release_sleeplock(&inode->lock);
}

// see `inode.h`.
static void inode_sync(OpContext* ctx, Inode* inode, bool do_write) {
    ASSERT(inode->inode_no > 0);
    ASSERT(inode->inode_no < sblock->num_inodes);
    if (!do_write && inode->valid)
        return;
    if (do_write)
        ASSERT(inode->valid);

    Block* b = cache->acquire(to_block_no(inode->inode_no));
    InodeEntry* entry = get_entry(b, inode->inode_no);
    if (do_write) {
        *entry = inode->entry;
        cache->sync(ctx, b);
    } else {
        inode->entry = *entry;
        inode->valid = true;
    }
    cache->release(b);
}

// see `inode.h`.
static Inode* inode_get(usize inode_no) {
    if (inode_no == 0 || inode_no >= sblock->num_inodes)
        return NULL;

    acquire_spinlock(&lock);
    Inode* inode = NULL;
    _for_in_list(node, &inode_buckets[inode_bucket(inode_no)]) {
        if (node == &inode_buckets[inode_bucket(inode_no)])
            continue;
        Inode* cur = container_of(node, Inode, hash_node);
        if (cur->inode_no == inode_no) {
            inode = cur;
            break;
        }
    }

    if (inode == NULL) {
        inode = kalloc(sizeof(Inode));
        if (inode == NULL) {
            release_spinlock(&lock);
            return NULL;
        }
        init_inode(inode);
        inode->inode_no = inode_no;
        _insert_into_list(&head, &inode->node);
        _insert_into_list(&inode_buckets[inode_bucket(inode_no)],
                          &inode->hash_node);
        __atomic_add_fetch(&cached_inode_count, 1, __ATOMIC_RELAXED);
    }
    increment_rc(&inode->rc);
    release_spinlock(&lock);
    return inode;
}

// see `inode.h`.
static void inode_clear(OpContext* ctx, Inode* inode) {
    InodeEntry* entry = &inode->entry;
    u32 blocks[INODE_MAX_BLOCKS + 1];
    usize num_blocks = 0;

    // Collect direct blocks and the indirect block itself.
    for (usize i = 0; i < INODE_NUM_DIRECT; i++) {
        if (entry->addrs[i] != 0)
            blocks[num_blocks++] = entry->addrs[i];
    }

    // Collect indirect data blocks while holding only the indirect block lock.
    if (entry->indirect != 0) {
        Block* b = cache->acquire(entry->indirect);
        u32* addrs = get_addrs(b);
        for (usize i = 0; i < INODE_NUM_INDIRECT; i++) {
            if (addrs[i] != 0)
                blocks[num_blocks++] = addrs[i];
        }
        cache->release(b);
        blocks[num_blocks++] = entry->indirect;
    }

    // One bitmap acquire/sync per bitmap block, still in the same transaction.
    if (num_blocks != 0)
        cache->free_many(ctx, blocks, num_blocks);
    memset(entry->addrs, 0, sizeof(entry->addrs));
    entry->indirect = 0;
    entry->num_bytes = 0;
    inode_sync(ctx, inode, true);
}

// see `inode.h`.
static Inode* inode_share(Inode* inode) {
    increment_rc(&inode->rc);
    return inode;
}

// see `inode.h`.
static void inode_put(OpContext* ctx, Inode* inode) {
    acquire_spinlock(&lock);
    if (!decrement_rc(&inode->rc)) {
        release_spinlock(&lock);
        return;
    }
    _detach_from_list(&inode->node);
    _detach_from_list(&inode->hash_node);
    __atomic_sub_fetch(&cached_inode_count, 1, __ATOMIC_RELAXED);
    release_spinlock(&lock);

    // No in-memory references remain. Check on-disk link count.
    unalertable_acquire_sleeplock(&inode->lock);
    if (!inode->valid)
        inode_sync(NULL, inode, false);

    if (inode->entry.num_links == 0) {
        inodes.clear(ctx, inode);
        inode->entry.type = INODE_INVALID;
        inode_sync(ctx, inode, true);
        __atomic_add_fetch(&free_inode_count, 1, __ATOMIC_RELAXED);
        /* Publish only after the free is in the cache transaction. A racing
         * allocator either observes the old live entry or this lower hint. */
        inode_allocation_hint_lower(inode->inode_no);
    }
    release_sleeplock(&inode->lock);

    kfree(inode);
}

/**
    @brief map a file offset to a block, optionally retaining indirect ownership.

    If `retained_indirect` is non-NULL, the caller owns the indirect block until
    it releases `*retained_indirect`. This lets one multi-block read or write
    reuse one mapping lock instead of acquiring the same block for every data
    block. Passing NULL preserves the one-shot mapping behavior used by
    directory scans.
 */
static usize inode_map(OpContext* ctx,
                       Inode* inode,
                       usize offset,
                       bool* modified,
                       Block** retained_indirect) {
    if (modified)
        *modified = false;

    usize block_index = offset / BLOCK_SIZE;
    InodeEntry* entry = &inode->entry;

    if (block_index < INODE_NUM_DIRECT) {
        if (entry->addrs[block_index] == 0) {
            if (ctx == NULL)
                return 0;
            usize allocated = cache->try_alloc(ctx);
            if (allocated == 0)
                return 0;
            entry->addrs[block_index] = (u32)allocated;
            if (modified)
                *modified = true;
            /* inode_write() coalesces all mapping and size changes into one
             * metadata sync before the transaction ends. */
        }
        return entry->addrs[block_index];
    }

    if (block_index < INODE_MAX_BLOCKS) {
        usize indirect_index = block_index - INODE_NUM_DIRECT;
        bool new_indirect = false;
        if (entry->indirect == 0) {
            if (ctx == NULL)
                return 0;
            usize allocated = cache->try_alloc(ctx);
            if (allocated == 0)
                return 0;
            entry->indirect = (u32)allocated;
            new_indirect = true;
            if (modified)
                *modified = true;
            /* The indirect pointer and all data mappings are published by the
             * single inode_write() metadata sync in the same transaction. */
        }

        Block* ib;
        if (retained_indirect != NULL) {
            if (*retained_indirect == NULL)
                *retained_indirect = cache->acquire(entry->indirect);
            ib = *retained_indirect;
        } else {
            ib = cache->acquire(entry->indirect);
        }
        u32* addrs = get_addrs(ib);
        if (addrs[indirect_index] == 0) {
            if (ctx == NULL) {
                if (retained_indirect == NULL)
                    cache->release(ib);
                return 0;
            }
            usize allocated = cache->try_alloc(ctx);
            if (allocated == 0) {
                if (new_indirect) {
                    usize indirect_no = entry->indirect;
                    entry->indirect = 0;
                    cache->release(ib);
                    if (retained_indirect != NULL)
                        *retained_indirect = NULL;
                    cache->free(ctx, indirect_no);
                } else if (retained_indirect == NULL) {
                    cache->release(ib);
                }
                return 0;
            }
            addrs[indirect_index] = (u32)allocated;
            if (modified)
                *modified = true;
            cache->sync(ctx, ib);
        }
        u32 result = addrs[indirect_index];
        if (retained_indirect == NULL)
            cache->release(ib);
        return result;
    }

    return 0;
}

// see `inode.h`.
static usize inode_read(Inode* inode, u8* dest, usize offset, usize count) {
    InodeEntry* entry = &inode->entry;
    /* Reading past EOF returns zero bytes (no underflow). */
    if (offset >= entry->num_bytes)
        return 0;
    if (count > entry->num_bytes - offset)
        count = entry->num_bytes - offset;

    usize done = 0;
    Block* indirect = NULL;
    while (done < count) {
        usize pos = offset + done;
        usize block_no = 0;
        if (pos < INODE_MAX_BYTES)
            block_no = inode_map(NULL, inode, pos, NULL, &indirect);
        usize in_block = pos % BLOCK_SIZE;
        usize n = MIN(BLOCK_SIZE - in_block, count - done);

        if (block_no == 0) {
            memset(dest + done, 0, n);
            done += n;
            continue;
        }

        Block* b = cache->acquire(block_no);
        memcpy(dest + done, b->data + in_block, n);
        cache->release(b);
        done += n;
    }
    if (indirect != NULL)
        cache->release(indirect);
    return done;
}

/* Change file length without allocating blocks for the zero-filled extension.
 * Shrink is one bounded transaction: clear the surviving tail, detach blocks,
 * update the indirect block/bitmap and publish size together. */
static int inode_truncate(OpContext *ctx, Inode *inode, usize size) {
    if (ctx == NULL || inode->entry.type != INODE_REGULAR ||
        size > INODE_MAX_BYTES)
        return -1;

    usize old_size = inode->entry.num_bytes;
    if (size == old_size)
        return 0;
    if (size > old_size) {
        inode->entry.num_bytes = size;
        inode_sync(ctx, inode, true);
        return 0;
    }
    if (size == 0) {
        inode_clear(ctx, inode);
        return 0;
    }

    if (size % BLOCK_SIZE != 0) {
        usize block_no = inode_map(NULL, inode, size, NULL, NULL);
        if (block_no != 0) {
            Block *block = cache->acquire(block_no);
            memset(block->data + size % BLOCK_SIZE, 0,
                   BLOCK_SIZE - size % BLOCK_SIZE);
            cache->sync(ctx, block);
            cache->release(block);
        }
    }

    usize keep_blocks = (size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    u32 blocks[INODE_MAX_BLOCKS + 1];
    usize count = 0;
    for (usize i = keep_blocks; i < INODE_NUM_DIRECT; i++) {
        if (inode->entry.addrs[i] != 0) {
            blocks[count++] = inode->entry.addrs[i];
            inode->entry.addrs[i] = 0;
        }
    }

    if (inode->entry.indirect != 0) {
        Block *indirect = cache->acquire(inode->entry.indirect);
        u32 *addrs = get_addrs(indirect);
        usize first = keep_blocks > INODE_NUM_DIRECT
                          ? keep_blocks - INODE_NUM_DIRECT
                          : 0;
        bool changed = false;
        bool empty = true;
        for (usize i = 0; i < INODE_NUM_INDIRECT; i++) {
            if (i >= first && addrs[i] != 0) {
                blocks[count++] = addrs[i];
                addrs[i] = 0;
                changed = true;
            }
            if (addrs[i] != 0)
                empty = false;
        }
        if (empty) {
            blocks[count++] = inode->entry.indirect;
            inode->entry.indirect = 0;
        } else if (changed) {
            cache->sync(ctx, indirect);
        }
        cache->release(indirect);
    }

    if (count != 0)
        cache->free_many(ctx, blocks, count);
    inode->entry.num_bytes = size;
    inode_sync(ctx, inode, true);
    return 0;
}

// see `inode.h`.
static usize inode_write(OpContext* ctx,
                         Inode* inode,
                         u8* src,
                         usize offset,
                         usize count) {
    InodeEntry* entry = &inode->entry;
    if (offset > INODE_MAX_BYTES || count > INODE_MAX_BYTES - offset)
        return 0;
    usize done = 0;
    bool metadata_modified = false;
    Block* indirect = NULL;
    while (done < count) {
        usize pos = offset + done;
        bool modified = false;
        usize block_no = inode_map(ctx, inode, pos, &modified, &indirect);
        if (block_no == 0)
            break;
        usize in_block = pos % BLOCK_SIZE;
        usize n = MIN(BLOCK_SIZE - in_block, count - done);

        Block* b = cache->acquire(block_no);
        memcpy(b->data + in_block, src + done, n);
        cache->sync(ctx, b);
        cache->release(b);
        done += n;
        metadata_modified |= modified;
    }

    /* Release mapping ownership before publishing inode metadata, preserving
     * the original indirect-block -> inode-table-block lock order. */
    if (indirect != NULL)
        cache->release(indirect);
    if (offset + done > entry->num_bytes) {
        entry->num_bytes = offset + done;
        metadata_modified = true;
    }
    /* Data and indirect blocks already belong to this transaction. Publish
     * the final mapping and size together, once, before the caller commits. */
    if (metadata_modified)
        inode_sync(ctx, inode, true);
    return done;
}

/* Directory names occupy a fixed 14-byte slot. Keep the comparison local to
 * this translation unit so each live entry avoids an external strncmp call.
 * The early-NUL rule is intentional: bytes after the terminator are ignored,
 * exactly as in strncmp(..., FILE_NAME_MAX_LENGTH). */
static INLINE bool directory_name_equal(const char* a, const char* b) {
    for (usize i = 0; i < FILE_NAME_MAX_LENGTH; i++) {
        if (a[i] != b[i])
            return false;
        if (a[i] == '\0')
            return true;
    }
    return true;
}

// Scan one directory block at a time. Besides finding a name, insertion needs
// the first free slot; recording it must not stop the scan early because a
// duplicate may occur after that hole.
static usize directory_lookup(Inode* inode,
                              const char* name,
                              usize* index,
                              usize* free_index) {
    InodeEntry* entry = &inode->entry;
    ASSERT(entry->type == INODE_DIRECTORY);

    usize first_free = (usize)-1;
    Block* indirect = NULL;
    for (usize base = 0; base < entry->num_bytes; base += BLOCK_SIZE) {
        usize remaining = entry->num_bytes - base;
        usize bytes = remaining < BLOCK_SIZE ? remaining : BLOCK_SIZE;
        usize count = bytes / sizeof(DirEntry);
        /* All indirect directory blocks share one mapping block. Retain it for
         * this scan instead of acquiring and releasing it for every entry. The
         * ownership stays local to the lookup and is released on every exit. */
        usize block_no = inode_map(NULL, inode, base, NULL, &indirect);
        if (block_no == 0) {
            /* A sparse hole is free, but later blocks may still contain a
             * duplicate name and must remain visible to the scan. */
            if (first_free == (usize)-1 && count != 0)
                first_free = base / sizeof(DirEntry);
            continue;
        }

        Block* block = cache->acquire(block_no);
        DirEntry* entries = (DirEntry*)block->data;
        for (usize i = 0; i < count; i++) {
            DirEntry* de = &entries[i];
            usize slot = base / sizeof(DirEntry) + i;
            if (de->inode_no == 0) {
                if (first_free == (usize)-1)
                    first_free = slot;
                continue;
            }
            if (directory_name_equal(de->name, name)) {
                usize inode_no = de->inode_no;
                if (index)
                    *index = slot;
                cache->release(block);
                if (indirect != NULL)
                    cache->release(indirect);
                return inode_no;
            }
        }
        cache->release(block);
    }

    if (indirect != NULL)
        cache->release(indirect);
    if (free_index) {
        *free_index = first_free != (usize)-1
                          ? first_free
                          : entry->num_bytes / sizeof(DirEntry);
    }
    return 0;
}

// see `inode.h`.
static usize inode_lookup(Inode* inode, const char* name, usize* index) {
    return directory_lookup(inode, name, index, NULL);
}

// see `inode.h`.
static usize inode_insert(OpContext* ctx,
                          Inode* inode,
                          const char* name,
                          usize inode_no) {
    ASSERT(inode->entry.type == INODE_DIRECTORY);

    DirEntry de = {0};
    strncpy(de.name, name, sizeof(de.name));
    if (!de.name[0] || de.name[sizeof(de.name) - 1])
        return (usize)-1;

    usize index;
    if (directory_lookup(inode, name, NULL, &index) != 0 ||
        index >= INODE_MAX_BYTES / sizeof(DirEntry))
        return (usize)-1;
    de.inode_no = (u16)inode_no;

    if (inode_write(ctx, inode, (u8*)&de, index * sizeof(de), sizeof(de)) != sizeof(de))
        return (usize)-1;
    return index;
}

static void inode_discard_alloc(OpContext *ctx, usize inode_no) {
    if (ctx == NULL || inode_no == 0 || inode_no >= sblock->num_inodes)
        return;
    Block *block = cache->acquire(to_block_no(inode_no));
    InodeEntry *entry = get_entry(block, inode_no);
    memset(entry, 0, sizeof(*entry));
    cache->sync(ctx, block);
    cache->release(block);
    __atomic_add_fetch(&free_inode_count, 1, __ATOMIC_RELAXED);
    inode_allocation_hint_lower(inode_no);
}

// see `inode.h`.
static void inode_remove(OpContext* ctx, Inode* inode, usize index) {
    ASSERT(inode->entry.type == INODE_DIRECTORY);

    DirEntry de;
    if (index >= inode->entry.num_bytes / sizeof(de))
        return;
    usize offset = index * sizeof(de);
    if (inode_read(inode, (u8*)&de, offset, sizeof(de)) != sizeof(de))
        return;
    if (de.inode_no == 0)
        return;

    memset(&de, 0, sizeof(de));
    inode_write(ctx, inode, (u8*)&de, offset, sizeof(de));
}

InodeTree inodes = {
    .alloc = inode_alloc,
    .lock = inode_lock,
    .unlock = inode_unlock,
    .sync = inode_sync,
    .get = inode_get,
    .clear = inode_clear,
    .share = inode_share,
    .put = inode_put,
    .read = inode_read,
    .write = inode_write,
    .truncate = inode_truncate,
    .lookup = inode_lookup,
    .insert = inode_insert,
    .remove = inode_remove,
    .discard_alloc = inode_discard_alloc,
};

void inode_stats_fill(struct os_stats_v1 *stats) {
    stats->inodes_total = sblock->num_inodes - 1;
    stats->inodes_free = __atomic_load_n(&free_inode_count, __ATOMIC_RELAXED);
    stats->inodes_cached_live =
        __atomic_load_n(&cached_inode_count, __ATOMIC_RELAXED);
}

/**
    @brief read the next path element from `path` into `name`.
 */
static const char* skipelem(const char* path, char* name) {
    const char* s;
    int len;

    while (*path == '/')
        path++;
    if (*path == 0)
        return 0;
    s = path;
    while (*path != '/' && *path != 0)
        path++;
    len = path - s;
    if (len >= FILE_NAME_MAX_LENGTH) {
        /* Reject overlong components instead of silently truncating them. */
        name[0] = 0;
    } else {
        memmove(name, s, len);
        name[len] = 0;
    }
    while (*path == '/')
        path++;
    return path;
}

/**
    @brief look up and return the inode for `path`.
 */
static Inode* namex_status(Inode* base, const char* path, bool nameiparent,
                           char* name, OpContext* ctx, int *error) {
    Inode* ip;
    char namebuf[FILE_NAME_MAX_LENGTH];
    *error = -ENOENT;
    if (*path == 0)
        return NULL;
    bool trailing_slash = path[strlen(path) - 1] == '/';

    if (*path == '/')
        ip = inodes.get(ROOT_INODE_NO);
    else if (base != NULL)
        ip = inodes.share(base);
    else
        ip = inodes.share(thisproc()->cwd);
    if (ip == NULL) {
        *error = -ENOMEM;
        return NULL;
    }
    inodes.lock(ip);
    if (ip->entry.num_links == 0) {
        inodes.unlock(ip);
        inodes.put(ctx, ip);
        *error = -ENOENT;
        return NULL;
    }

    while ((path = skipelem(path, namebuf)) != 0) {
        if (ip->entry.type != INODE_DIRECTORY || ip->entry.num_links == 0) {
            inodes.unlock(ip);
            inodes.put(ctx, ip);
            *error = -ENOTDIR;
            return NULL;
        }
        if (namebuf[0] == 0) {
            inodes.unlock(ip);
            inodes.put(ctx, ip);
            *error = -ENAMETOOLONG;
            return NULL;
        }
        if (nameiparent && *path == 0) {
            // Stop one level early.
            if (name)
                memcpy(name, namebuf, FILE_NAME_MAX_LENGTH);
            *error = 0;
            return ip;
        }
        usize ino = inodes.lookup(ip, namebuf, NULL);
        if (ino == 0) {
            inodes.unlock(ip);
            inodes.put(ctx, ip);
            *error = -ENOENT;
            return NULL;
        }
        Inode* next = inodes.get(ino);
        inodes.unlock(ip);
        inodes.put(ctx, ip);
        if (next == NULL) {
            *error = -ENOMEM;
            return NULL;
        }
        ip = next;
        inodes.lock(ip);
    }

    if (nameiparent) {
        inodes.unlock(ip);
        inodes.put(ctx, ip);
        *error = -ENOENT;
        return NULL;
    }

    if (trailing_slash && ip->entry.type != INODE_DIRECTORY) {
        inodes.unlock(ip);
        inodes.put(ctx, ip);
        *error = -ENOTDIR;
        return NULL;
    }

    *error = 0;
    return ip;
}

static Inode *namex(Inode *base, const char *path, bool parent, char *name,
                    OpContext *ctx)
{
    int error;
    return namex_status(base, path, parent, name, ctx, &error);
}

Inode* namei(const char* path, OpContext* ctx) {
    char name[FILE_NAME_MAX_LENGTH];
    return namex(NULL, path, false, name, ctx);
}

Inode* nameiparent(const char* path, char* name, OpContext* ctx) {
    return namex(NULL, path, true, name, ctx);
}

Inode* namei_at(Inode* base, const char* path, OpContext* ctx) {
    char name[FILE_NAME_MAX_LENGTH];
    return namex(base, path, false, name, ctx);
}

Inode* namei_at_status(Inode* base, const char* path, OpContext* ctx,
                       int *error) {
    char name[FILE_NAME_MAX_LENGTH];
    return namex_status(base, path, false, name, ctx, error);
}

Inode* nameiparent_at(Inode* base, const char* path, char* name, OpContext* ctx) {
    return namex(base, path, true, name, ctx);
}

Inode* nameiparent_at_status(Inode* base, const char* path, char* name,
                             OpContext* ctx, int *error) {
    return namex_status(base, path, true, name, ctx, error);
}

/**
    @brief get the stat information of `ip` into `st`.
 */
void stati(Inode* ip, struct stat* st) {
    memset(st, 0, sizeof(*st));
    st->st_dev = 1;
    st->st_ino = ip->inode_no;
    st->st_nlink = ip->entry.num_links;
    st->st_size = ip->entry.num_bytes;
    st->st_blksize = BLOCK_SIZE;
    st->st_blocks = (ip->entry.num_bytes + BLOCK_SIZE - 1) / BLOCK_SIZE;
    switch (ip->entry.type) {
        case INODE_REGULAR:
            st->st_mode = S_IFREG;
            break;
        case INODE_DIRECTORY:
            st->st_mode = S_IFDIR;
            break;
        case INODE_DEVICE:
            st->st_mode = S_IFCHR;
            st->st_rdev = ((dev_t)ip->entry.major << 8) | ip->entry.minor;
            break;
        default:
            PANIC();
    }
}
