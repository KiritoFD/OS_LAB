#pragma once
#include <sys/stat.h>
#include <common/list.h>
#include <common/rc.h>
#include <common/spinlock.h>
#include <fs/cache.h>
#include <fs/defines.h>

/**
    @brief the number of the root inode (i.e. the inode_no of `/`).
 */
#define ROOT_INODE_NO 1

/* Unlike the Lab 6 alloc hook, a failed create syscall can return ENOSPC. */
usize inode_try_alloc(OpContext* ctx, InodeType type);

/**
    @brief an inode in memory.

    You can compare it to a `Block` because they have similar operating ways.

    @see Block
 */
typedef struct {
    /**
        @brief the lock protecting the inode metadata and its content.

        @note it does NOT protect `rc`, `node`, `valid`, etc, because they are
        "runtime" variables, not "filesystem" metadata or data of the inode.
     */
    SleepLock lock;

    /* Serialize fd transfers, seeks and shared-page writeback across
     * transactions. Never taken by log completion. */
    SleepLock io_lock;
    int writeback_error; /* Delayed unmap error, protected by io_lock. */

    /**
        @brief the reference count of this inode.

        Different from `Block`, an inode can be shared by multiple threads or
        processes, so we need a reference count to track the number of
        references to this inode.
     */
    RefCount rc;

    /**
        @brief link this inode into a linked list.
     */
    ListNode node;

    /**
        @brief link this inode into its hash bucket.

        @note protected by the global inode-table lock together with `node`.
     */
    ListNode hash_node;

    /**
        @brief the corresponding inode number on disk.

        @note distinguish it from `block_no` in `Block`, which is the "block number".

        `inode_no` should be the offset in block from the beginning of the inode area.
     */
    usize inode_no;

    /**
        @brief has the `entry` been loaded from disk?
     */
    bool valid;

    /**
        @brief the real in-memory copy of the inode on disk.
     */
    InodeEntry entry; 
} Inode;

/**
    @brief interface of inode layer.
 */
typedef struct {
    /**
        @brief the root inode of the file system.

        @see `init_inodes` should initialize it to a valid inode.
     */
    Inode* root;

    /**
        @brief allocate a new zero-initialized inode on disk.
        
        @param type the type of the inode to allocate.

        @return the number of newly allocated inode.

        @throw panic if allocation fails (e.g. no more free inode).
     */
    usize (*alloc)(OpContext* ctx, InodeType type);

    /**
        @brief acquire the sleep lock of `inode`.
        
        This method should be called before any write operation to `inode` and its
        file content.

        If the inode has not been loaded, this method should load it from disk.

        @see `unlock` - the counterpart of this method.
     */
    void (*lock)(Inode* inode);

    /**
        @brief release the sleep lock of `inode`.
        
        @see `lock` - the counterpart of this method.
     */
    void (*unlock)(Inode* inode);

    /**
        @brief synchronize the content of `inode` between memory and disk.
        
        Different from block cache, this method can either read or write the inode.

        If `do_write` is true and the inode is valid, write the content of `inode` to disk.

        If `do_write` is false and the inode is invalid, read the content of `inode` from disk.

        If `do_write` is false and the inode is valid, do nothing.

        @note here "write to disk" means "sync with block cache", not "directly
        write to underneath SD card".

        @note caller must hold the lock of `inode`.

        @throw panic if `do_write` is true and `inode` is invalid.
     */
    void (*sync)(OpContext* ctx, Inode* inode, bool do_write);

    /**
        @brief get an inode by its inode number.
        
        This method should increment the reference count of the inode by one.

        @note it does NOT have to load the inode from disk!

        @see `sync` will be responsible to load the content of inode.
        
        @return the `inode` of `inode_no`. `inode->valid` can be false.

        @see `put` - the counterpart of this method.
     */
    Inode* (*get)(usize inode_no);

    /**
        @brief truncate all contents of `inode`.
        
        This method removes (i.e. "frees") all file blocks of `inode`.

        @note do not forget to reset related metadata of `inode`, e.g. `inode->entry.num_bytes`.

        @note caller must hold the lock of `inode`.
     */
    void (*clear)(OpContext* ctx, Inode* inode);

    /**
        @brief resize a regular or directory inode while its inode lock is held.

        Shrinking releases data blocks at or beyond the new EOF and clears the
        retained tail. Growing publishes a zero-filled sparse range. The
        caller owns the running transaction and must synchronize shared file
        mappings separately.
      */
    int (*resize)(OpContext* ctx, Inode* inode, usize size);

    /**
        @brief duplicate an inode.
        
        Call this if you want to share an inode with others.

        It should increment the reference count of `inode` by one.

        @return the duplicated inode (i.e. may just return `inode`).
     */
    Inode* (*share)(Inode* inode);

    /**
        @brief notify that you no longer need `inode`.
        
        This method is also responsible to free the inode if no one needs it:

        "No one needs it" means it is useless BOTH in-memory (`inode->rc == 0`) and on-disk
        (`inode->entry.num_links == 0`).

        "Free the inode" means freeing all related file blocks and the inode itself.

        @note do not forget `kfree(inode)` after you have done them all!

        @note caller must NOT hold the lock of `inode`. i.e. caller should have `unlock`ed it.

        @see `get` - the counterpart of this method.

        @see `clear` can be used to free all file blocks of `inode`.
     */
    void (*put)(OpContext* ctx, Inode* inode);

    /**
        @brief read `count` bytes from `inode`, beginning at `offset`, to `dest`.
        
        @return how many bytes you actually read.

        @note Hold the inode lock for disk I/O. Device I/O instead receives
        a validated user buffer and an open reference, without a lock.
     */
    usize (*read)(Inode* inode, u8* dest, usize offset, usize count);

    /**
        @brief write `count` bytes from `src` to `inode`, beginning at `offset`.
        
        @return how many bytes you actually write.

        @note Same locking and buffer rules as read; devices need no ctx.
     */
    usize (*write)(OpContext* ctx,
                   Inode* inode,
                   u8* src,
                   usize offset,
                   usize count);

    /**
        @brief look up an entry named `name` in directory `inode`.

        @param[out] index zero-based DirEntry slot, unchanged on a miss.

        @return the inode number of the corresponding inode, or 0 if not found.
        
        @note caller must hold the lock of `inode`.

        @throw panic if `inode` is not a directory.
     */
    usize (*lookup)(Inode* inode, const char* name, usize* index);

    /**
        @brief insert a new directory entry in directory `inode`.
        
        Add a new directory entry in `inode` called `name`, which points to inode 
        with `inode_no`.

        @return the index of new directory entry, or -1 if `name` already exists.

        @note if the directory inode is full, you should grow the size of directory inode.

        @note you do NOT need to change `inode->entry.num_links`. Another function
        to be finished in our final lab will do this.

        @note caller must hold the lock of `inode`.

        @throw panic if `inode` is not a directory.
     */
    usize (*insert)(OpContext* ctx,
                    Inode* inode,
                    const char* name,
                    usize inode_no);

    /**
        @brief remove the directory entry at `index`.
        
        If the corresponding entry is not used before, `remove` does nothing.

        @note if the last entry is removed, you can shrink the size of directory inode.
        If you like, you can also move entries to fill the hole.

        @note caller must hold the lock of `inode`.

        @throw panic if `inode` is not a directory.
     */
    void (*remove)(OpContext* ctx, Inode* inode, usize index);
} InodeTree;

/**
    @brief the global inode layer instance.
 */
extern InodeTree inodes;

/**
    @brief initialize the inode layer.

    @note do not forget to read the root inode from disk!

    @param sblock the loaded super block.
    @param cache the initialized block cache.
 */
void init_inodes(const SuperBlock* sblock, const BlockCache* cache);

/* Look up the immutable type of a live slot while holding its directory lock. */
InodeType inode_type(usize inode_no);

Inode* namei(const char* path, OpContext* ctx);
/* Resolve a path without retaining a reference; preserve the lookup errno. */
int inode_path_check(const char* path, OpContext* ctx);
Inode* nameiparent(const char* path, char* name, OpContext* ctx);
/* Relative paths in the *at syscalls start at base instead of the process cwd.
 * The caller retains its own reference; these helpers add and drop theirs. */
Inode* namei_at(Inode* base, const char* path, OpContext* ctx);
Inode* nameiparent_at(Inode* base, const char* path, char* name, OpContext* ctx);
void stati(Inode* ip, struct stat* st);
