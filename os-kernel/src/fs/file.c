#include "file.h"
#include <fcntl.h>
#include <common/defines.h>
#include <common/spinlock.h>
#include <common/sem.h>
#include <fs/inode.h>
#include <fs/pipe.h>
#include <common/list.h>
#include <kernel/mem.h>
#include <kernel/console.h>
#include <kernel/pt.h>
#include <kernel/paging.h>
#include <kernel/sched.h>
#include <common/string.h>
#include <errno.h>

// the global file table.
static struct ftable ftable;

/* kalloc() serves at most PAGE_SIZE / 2 bytes.  Regular-file I/O uses one
 * reusable buffer of that size; each write transaction then contains at most
 * four data blocks plus metadata, well below OP_MAX_NUM_BLOCKS. */
#define FILE_IO_CHUNK (PAGE_SIZE / 2)

/*
 * Device dispatch: major 1 is the console. Device inodes are read/written
 * through these hooks instead of the block-backed inode layer.
 */
isize console_read(Inode *ip, char *dst, isize n);
isize console_write(Inode *ip, char *buf, isize n);

static isize dev_read(short major, Inode *ip, char *dst, isize n) {
    switch (major) {
    case 1:
        return console_read(ip, dst, n);
    default:
        return -1;
    }
}

static isize dev_write(short major, Inode *ip, char *buf, isize n) {
    switch (major) {
    case 1:
        return console_write(ip, buf, n);
    default:
        return -1;
    }
}

void init_ftable() {
    init_spinlock(&ftable.lock);
    memset(ftable.files, 0, sizeof(ftable.files));
    /* Every slot starts free. Forward links make the first allocation return
     * slot zero, while later close/alloc pairs use constant-time LIFO reuse. */
    ftable.free = &ftable.files[0];
    for (int i = 0; i < NFILE - 1; i++)
        ftable.files[i].next_free = &ftable.files[i + 1];
    ftable.files[NFILE - 1].next_free = NULL;
}

void init_oftable(struct oftable *oftable) {
    memset(oftable->fd, 0, sizeof(oftable->fd));
    memset(oftable->fdflags, 0, sizeof(oftable->fdflags));
}

/* Allocate a file structure in constant time. The free list contains each
 * retired slot exactly once and is protected by the same lock as references. */
struct file* file_alloc() {
    struct file *f = NULL;
    acquire_spinlock(&ftable.lock);
    f = ftable.free;
    if (f != NULL) {
        ftable.free = f->next_free;
        f->ref = 1;
        f->type = FD_NONE;
        f->readable = false;
        f->writable = false;
        f->flags = 0;
        f->next_free = NULL;
        f->off = 0;
    }
    release_spinlock(&ftable.lock);
    return f;
}

/* Increment ref count for file f. */
struct file* file_dup(struct file* f) {
    if (f == NULL)
        return NULL;
    acquire_spinlock(&ftable.lock);
    f->ref++;
    release_spinlock(&ftable.lock);
    return f;
}

/* Close file f. (Decrement ref count, close when reaches 0.) */
void file_close(struct file* f) {
    if (f == NULL)
        return;

    acquire_spinlock(&ftable.lock);
    f->ref--;
    if (f->ref > 0) {
        release_spinlock(&ftable.lock);
        return;
    }

    int type = f->type;
    Inode *ip = NULL;
    Pipe *pi = NULL;
    bool writable = f->writable;
    if (type == FD_INODE) {
        ip = f->ip;
    } else if (type == FD_PIPE) {
        pi = f->pipe;
    }
    f->type = FD_NONE;
    f->ip = NULL;
    /* Publish the retired slot before dropping the table lock. Cleanup below
     * uses only the saved type/object pointers, so immediate reuse is safe. */
    f->next_free = ftable.free;
    ftable.free = f;
    release_spinlock(&ftable.lock);

    if (type == FD_INODE) {
        OpContext ctx;
        bcache.begin_op(&ctx);
        /* put() takes the inode sleeplock itself on the rc->0 path; locking
         * it here as well would self-deadlock the closer (and the old code
         * never unlocked, wedging every later user of the inode). */
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
    } else if (type == FD_PIPE) {
        pipe_close(pi, writable);
    }
}

/* Get metadata about file f. */
int file_stat(struct file* f, struct stat* st) {
    if (f == NULL || st == NULL)
        return -1;
    if (f->type != FD_INODE)
        return -1;

    inodes.lock(f->ip);
    stati(f->ip, st);
    inodes.unlock(f->ip);
    return 0;
}

/* Read from file f. */
isize file_read(struct file* f, char* addr, isize n) {
    if (f == NULL || n < 0)
        return -1;
    if (!f->readable)
        return -1;

    if (f->type == FD_PIPE) {
        bool nonblock = (f->flags & O_NONBLOCK) != 0;
        int ret = pipe_read(f->pipe, (u64)addr, (int)n, nonblock);
        if (ret >= 0)
            f->off += (usize)ret;
        return ret;
    }
    if (f->type != FD_INODE)
        return -1;

    inodes.lock(f->ip);
    isize ret;
    if (f->ip->entry.type == INODE_DEVICE) {
        /* Device files bypass the block-backed inode layer. */
        ret = dev_read(f->ip->entry.major, f->ip, addr, n);
    } else {
        struct pgdir *pd = &thisproc()->pgdir;
        isize total = 0;
        ret = 0;
        void *kbuf = NULL;
        if (n > 0) {
            kbuf = kalloc(FILE_IO_CHUNK);
            if (kbuf == NULL)
                ret = -ENOMEM;
        }
        while (kbuf != NULL && total < n) {
            usize chunk = MIN((usize)(n - total), (usize)FILE_IO_CHUNK);
            usize got = inodes.read(f->ip, (u8 *)kbuf, f->off, chunk);
            if (got > 0)
                shared_page_read(f->ip, f->off, kbuf, got);
            if (got > 0 &&
                copyout_prepared(pd, addr + total, kbuf, got) != 0) {
                ret = total > 0 ? total : -EFAULT;
                break;
            }
            if (got == 0)
                break;
            total += (isize)got;
            f->off += got;
            if (got < chunk)
                break;
        }
        kfree(kbuf);
        if (total > 0 || (n > 0 && ret == 0))
            ret = total;
    }
    inodes.unlock(f->ip);
    return ret;
}

/* Write to file f. */
isize file_write(struct file* f, char* addr, isize n) {
    if (f == NULL || n < 0)
        return -1;
    if (!f->writable)
        return -1;

    if (f->type == FD_PIPE) {
        bool nonblock = (f->flags & O_NONBLOCK) != 0;
        int ret = pipe_write(f->pipe, (u64)addr, (int)n, nonblock);
        if (ret >= 0)
            f->off += (usize)ret;
        return ret;
    }
    if (f->type != FD_INODE)
        return -1;

    inodes.lock(f->ip);
    isize ret;
    if (f->ip->entry.type == INODE_DEVICE) {
        /* Device files bypass the block-backed inode layer. */
        ret = dev_write(f->ip->entry.major, f->ip, addr, n);
    } else {
        struct pgdir *pd = &thisproc()->pgdir;
        isize total = 0;
        ret = 0;
        if (f->flags & O_APPEND)
            f->off = f->ip->entry.num_bytes;
        void *kbuf = NULL;
        if (n > 0) {
            kbuf = kalloc(FILE_IO_CHUNK);
            if (kbuf == NULL)
                ret = -ENOMEM;
        }
        while (kbuf != NULL && total < n) {
            usize chunk = MIN((usize)(n - total), (usize)FILE_IO_CHUNK);
            if (copyin_prepared(pd, kbuf, addr + total, chunk) != 0) {
                ret = total > 0 ? total : -EFAULT;
                break;
            }
            OpContext ctx;
            bcache.begin_op(&ctx);
            usize put = inodes.write(&ctx, f->ip, (u8 *)kbuf, f->off, chunk);
            bcache.end_op(&ctx);
            if (put > 0)
                shared_page_write(f->ip, f->off, kbuf, put);
            if (put == 0)
                break;
            total += (isize)put;
            f->off += put;
            if (put < chunk)
                break;
        }
        kfree(kbuf);
        if (total > 0 || (n > 0 && ret == 0))
            ret = total;
    }
    inodes.unlock(f->ip);
    return ret;
}
