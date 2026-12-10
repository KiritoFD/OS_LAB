#include <common/string.h>
#include <fs/inode.h>
#include <kernel/mem.h>
#include <kernel/printk.h>
#include <kernel/proc.h>
#include <kernel/sched.h>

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
    sblock = _sblock;
    cache = _cache;

    if (ROOT_INODE_NO < sblock->num_inodes) {
        inodes.root = inodes.get(ROOT_INODE_NO);
        /* Load the root inode's on-disk entry so directory lookups via
         * inodes.read() see a valid num_bytes instead of zero. */
        inode_sync(NULL, inodes.root, false);
    } else
        printk("(warn) init_inodes: no root inode.\n");
}

// see `inode.h`.
static void init_inode(Inode* inode) {
    init_sleeplock(&inode->lock);
    init_rc(&inode->rc);
    init_list_node(&inode->node);
    init_list_node(&inode->hash_node);
    inode->inode_no = 0;
    inode->valid = false;
    inode->deleting = false;
}

// see `inode.h`.
static usize inode_alloc(OpContext* ctx, InodeType type) {
    ASSERT(type != INODE_INVALID);
    if (ctx == NULL)
        PANIC();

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

    printk("inode_alloc: no free inode\n");
    PANIC();
    return 0;
}

// see `inode.h`.
static void inode_lock(Inode* inode) {
    ASSERT(inode->rc.count > 0);
    unalertable_acquire_sleeplock(&inode->lock);
    if (!inode->valid)
        inode_sync(NULL, inode, false);
}

// see `inode.h`.
static void inode_unlock(Inode* inode) {
    ASSERT(inode->rc.count > 0);
    release_sleeplock(&inode->lock);
}

// see `inode.h`.
static void inode_sync(OpContext* ctx, Inode* inode, bool do_write) {
    ASSERT(inode->inode_no > 0);
    ASSERT(inode->inode_no < sblock->num_inodes);
    if (do_write)
        ASSERT(inode->valid);

    Block* b = cache->acquire(to_block_no(inode->inode_no));
    InodeEntry* entry = get_entry(b, inode->inode_no);
    if (do_write) {
        *entry = inode->entry;
        cache->sync(ctx, b);
    } else if (!inode->valid) {
        inode->entry = *entry;
        inode->valid = true;
    }
    cache->release(b);
}

// see `inode.h`.
static Inode* inode_get(usize inode_no) {
    ASSERT(inode_no > 0);
    ASSERT(inode_no < sblock->num_inodes);

    acquire_spinlock(&lock);
    Inode* inode = NULL;
    _for_in_list(node, &inode_buckets[inode_bucket(inode_no)]) {
        if (node == &inode_buckets[inode_bucket(inode_no)])
            continue;
        Inode* cur = container_of(node, Inode, hash_node);
        if (cur->inode_no == inode_no && !cur->deleting) {
            inode = cur;
            break;
        }
    }

    if (inode == NULL) {
        inode = kalloc(sizeof(Inode));
        if (inode == NULL) {
            release_spinlock(&lock);
            PANIC();
        }
        init_inode(inode);
        inode->inode_no = inode_no;
        _insert_into_list(&head, &inode->node);
        _insert_into_list(&inode_buckets[inode_bucket(inode_no)],
                          &inode->hash_node);
    }
    increment_rc(&inode->rc);
    release_spinlock(&lock);
    return inode;
}

// see `inode.h`.
static void inode_clear(OpContext* ctx, Inode* inode) {
    InodeEntry* entry = &inode->entry;
    usize blocks[INODE_MAX_BLOCKS + 1];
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
    if (!decrement_rc(&inode->rc))
        return;

    /* Close the get/put resurrection race: a lookup may have incremented the
     * count between the atomic decrement above and this lock. In that case it
     * owns the final put; otherwise mark the inode before dropping the table
     * lock so no later lookup can acquire it. */
    acquire_spinlock(&lock);
    if (inode->rc.count != 0 || inode->deleting) {
        release_spinlock(&lock);
        return;
    }
    inode->deleting = true;
    release_spinlock(&lock);

    // No in-memory references remain. Check on-disk link count.
    unalertable_acquire_sleeplock(&inode->lock);
    if (!inode->valid)
        inode_sync(NULL, inode, false);

    if (inode->entry.num_links == 0) {
        inodes.clear(ctx, inode);
        inode->entry.type = INODE_INVALID;
        inode_sync(ctx, inode, true);
        /* Publish only after the free is in the cache transaction. A racing
         * allocator either observes the old live entry or this lower hint. */
        inode_allocation_hint_lower(inode->inode_no);
    }
    release_sleeplock(&inode->lock);

    acquire_spinlock(&lock);
    _detach_from_list(&inode->node);
    _detach_from_list(&inode->hash_node);
    release_spinlock(&lock);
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
            entry->addrs[block_index] = (u32)cache->alloc(ctx);
            if (modified)
                *modified = true;
            /* inode_write() coalesces all mapping and size changes into one
             * metadata sync before the transaction ends. */
        }
        return entry->addrs[block_index];
    }

    if (block_index < INODE_MAX_BLOCKS) {
        usize indirect_index = block_index - INODE_NUM_DIRECT;
        if (entry->indirect == 0) {
            if (ctx == NULL)
                return 0;
            entry->indirect = (u32)cache->alloc(ctx);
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
            addrs[indirect_index] = (u32)cache->alloc(ctx);
            if (modified)
                *modified = true;
            cache->sync(ctx, ib);
        }
        u32 result = addrs[indirect_index];
        if (retained_indirect == NULL)
            cache->release(ib);
        return result;
    }

    PANIC();
    return 0;
}

// see `inode.h`.
static usize inode_read(Inode* inode, u8* dest, usize offset, usize count) {
    InodeEntry* entry = &inode->entry;
    /* Reading past EOF returns zero bytes (no underflow). */
    if (offset >= entry->num_bytes)
        return 0;
    if (count + offset > entry->num_bytes)
        count = entry->num_bytes - offset;

    usize done = 0;
    Block* indirect = NULL;
    while (done < count) {
        usize pos = offset + done;
        usize block_no = inode_map(NULL, inode, pos, NULL, &indirect);
        if (block_no == 0)
            break;
        usize in_block = pos % BLOCK_SIZE;
        usize n = MIN(BLOCK_SIZE - in_block, count - done);

        Block* b = cache->acquire(block_no);
        memcpy(dest + done, b->data + in_block, n);
        cache->release(b);
        done += n;
    }
    if (indirect != NULL)
        cache->release(indirect);
    return done;
}

// see `inode.h`.
static usize inode_write(OpContext* ctx,
                         Inode* inode,
                         u8* src,
                         usize offset,
                         usize count) {
    InodeEntry* entry = &inode->entry;
    usize end = offset + count;
    ASSERT(offset <= entry->num_bytes);
    ASSERT(end <= INODE_MAX_BYTES);
    ASSERT(offset <= end);

    usize done = 0;
    bool metadata_modified = false;
    Block* indirect = NULL;
    while (done < count) {
        usize pos = offset + done;
        bool modified = false;
        usize block_no = inode_map(ctx, inode, pos, &modified, &indirect);
        if (block_no == 0) {
            if (indirect != NULL)
                cache->release(indirect);
            PANIC();
        }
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
    if (end > entry->num_bytes) {
        entry->num_bytes = end;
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
                first_free = base;
            continue;
        }

        Block* block = cache->acquire(block_no);
        DirEntry* entries = (DirEntry*)block->data;
        for (usize i = 0; i < count; i++) {
            DirEntry* de = &entries[i];
            usize off = base + i * sizeof(DirEntry);
            if (de->inode_no == 0) {
                if (first_free == (usize)-1)
                    first_free = off;
                continue;
            }
            if (directory_name_equal(de->name, name)) {
                usize inode_no = de->inode_no;
                if (index)
                    *index = off;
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
                          : (entry->num_bytes / sizeof(DirEntry)) * sizeof(DirEntry);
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

    // Duplicate detection and free-slot selection share one block scan.
    usize off;
    if (directory_lookup(inode, name, NULL, &off) != 0)
        return (usize)-1;

    DirEntry de;
    memset(&de, 0, sizeof(de));
    de.inode_no = (u16)inode_no;
    strncpy(de.name, name, FILE_NAME_MAX_LENGTH - 1);
    de.name[FILE_NAME_MAX_LENGTH - 1] = 0;

    if (inode_write(ctx, inode, (u8*)&de, off, sizeof(de)) != sizeof(de))
        PANIC();
    return off;
}

// see `inode.h`.
static void inode_remove(OpContext* ctx, Inode* inode, usize index) {
    ASSERT(inode->entry.type == INODE_DIRECTORY);

    DirEntry de;
    if (inode_read(inode, (u8*)&de, index, sizeof(de)) != sizeof(de))
        return;
    if (de.inode_no == 0)
        return;

    memset(&de, 0, sizeof(de));
    inode_write(ctx, inode, (u8*)&de, index, sizeof(de));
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
    .lookup = inode_lookup,
    .insert = inode_insert,
    .remove = inode_remove,
};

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
static Inode* namex(Inode* base,
                    const char* path,
                    bool nameiparent,
                    char* name,
                    OpContext* ctx) {
    Inode* ip;
    char namebuf[FILE_NAME_MAX_LENGTH];

    if (*path == '/')
        ip = inodes.get(ROOT_INODE_NO);
    else if (base != NULL)
        ip = inodes.share(base);
    else
        ip = inodes.share(thisproc()->cwd);
    inodes.lock(ip);

    while ((path = skipelem(path, namebuf)) != 0) {
        if (ip->entry.type != INODE_DIRECTORY) {
            inodes.unlock(ip);
            inodes.put(ctx, ip);
            return NULL;
        }
        if (nameiparent && *path == 0) {
            // Stop one level early.
            if (name)
                memcpy(name, namebuf, FILE_NAME_MAX_LENGTH);
            return ip;
        }
        usize ino = inodes.lookup(ip, namebuf, NULL);
        if (ino == 0) {
            inodes.unlock(ip);
            inodes.put(ctx, ip);
            return NULL;
        }
        inodes.unlock(ip);
        ip = inodes.get(ino);
        inodes.lock(ip);
    }

    if (nameiparent) {
        inodes.unlock(ip);
        inodes.put(ctx, ip);
        return NULL;
    }

    return ip;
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

Inode* nameiparent_at(Inode* base, const char* path, char* name, OpContext* ctx) {
    return namex(base, path, true, name, ctx);
}

/**
    @brief get the stat information of `ip` into `st`.
 */
void stati(Inode* ip, struct stat* st) {
    st->st_dev = 1;
    st->st_ino = ip->inode_no;
    st->st_nlink = ip->entry.num_links;
    st->st_size = ip->entry.num_bytes;
    switch (ip->entry.type) {
        case INODE_REGULAR:
            st->st_mode = S_IFREG;
            break;
        case INODE_DIRECTORY:
            st->st_mode = S_IFDIR;
            break;
        case INODE_DEVICE:
            st->st_mode = 0;
            break;
        default:
            PANIC();
    }
}
