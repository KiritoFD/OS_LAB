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
static u64 live_file_objects;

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
    live_file_objects = 0;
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

void free_oftable(struct oftable *oftable)
{
    for (int fd = 0; fd < NOFILE; fd++) {
        File *f = oftable->fd[fd];
        oftable->fd[fd] = NULL;
        oftable->fdflags[fd] = 0;
        if (f != NULL)
            file_close(f);
    }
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
        init_sleeplock(&f->lock);
        f->next_free = NULL;
        f->off = 0;
        live_file_objects++;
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
    live_file_objects--;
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
        return -EINVAL;
    memset(st, 0, sizeof(*st));
    if (f->type == FD_PIPE) {
        st->st_mode = S_IFIFO;
        st->st_blksize = PIPE_SIZE;
        return 0;
    }
    if (f->type != FD_INODE)
        return -EBADF;

    struct stat snapshot;
    inodes.lock(f->ip);
    stati(f->ip, &snapshot);
    inodes.unlock(f->ip);
    if (block_device_failed())
        return -EIO;
    return copyout(&thisproc()->pgdir, st, &snapshot, sizeof(snapshot))
               ? -EFAULT : 0;
}

static isize file_read_inode(File *f, char *addr, isize n,
                             u64 offset, bool update_offset) {
    Inode *ip = f->ip;
    inodes.lock(ip);
    InodeType type = ip->entry.type;
    short major = ip->entry.major;
    if (type == INODE_DEVICE) {
        inodes.unlock(ip);
        isize ret = dev_read(major, ip, addr, n);
        if (update_offset && ret > 0)
            f->off += ret;
        return ret;
    }
    if (type != INODE_REGULAR && type != INODE_DIRECTORY) {
        inodes.unlock(ip);
        return -EBADF;
    }
    inodes.unlock(ip);

    isize total = 0;
    isize ret = 0;
    void *kbuf = NULL;
    if (n > 0) {
        kbuf = kalloc(FILE_IO_CHUNK);
        if (kbuf == NULL)
            ret = -ENOMEM;
    }
    while (kbuf != NULL && total < n) {
        usize chunk = MIN((usize)(n - total), (usize)FILE_IO_CHUNK);
        inodes.lock(ip);
        usize got = inodes.read(ip, (u8 *)kbuf, offset + total, chunk);
        inodes.unlock(ip);
        if (block_device_failed()) {
            ret = total > 0 ? total : -EIO;
            break;
        }
        if (got > 0)
            shared_page_read(ip, offset + total, kbuf, got);
        if (got > 0 &&
            copyout_prepared(&thisproc()->pgdir, addr + total, kbuf, got) != 0) {
            ret = total > 0 ? total : -EFAULT;
            break;
        }
        if (got == 0)
            break;
        total += (isize)got;
        if (got < chunk)
            break;
    }
    kfree(kbuf);
    if (total > 0 || (n > 0 && ret == 0))
        ret = total;
    if (update_offset && total > 0)
        f->off = offset + total;
    return ret;
}

/* Read from the current shared open-file offset. */
isize file_read(struct file* f, char* addr, isize n) {
    if (f == NULL || n < 0)
        return -EINVAL;
    if (!f->readable)
        return -EBADF;

    if (f->type == FD_PIPE) {
        acquire_sleeplock(&f->lock);
        bool nonblock = (f->flags & O_NONBLOCK) != 0;
        release_sleeplock(&f->lock);
        int ret = pipe_read(f->pipe, (u64)addr, (int)n, nonblock);
        return ret;
    }
    if (f->type != FD_INODE)
        return -EBADF;
    inodes.lock(f->ip);
    bool device = f->ip->entry.type == INODE_DEVICE;
    short major = f->ip->entry.major;
    inodes.unlock(f->ip);
    if (device)
        return dev_read(major, f->ip, addr, n);
    acquire_sleeplock(&f->lock);
    isize ret = file_read_inode(f, addr, n, f->off, true);
    release_sleeplock(&f->lock);
    return ret;
}

isize file_pread(struct file *f, char *addr, isize n, u64 offset) {
    if (f == NULL || n < 0)
        return -EINVAL;
    if (!f->readable)
        return -EBADF;
    if (f->type != FD_INODE)
        return f->type == FD_PIPE ? -ESPIPE : -EBADF;
    inodes.lock(f->ip);
    bool seekable = f->ip->entry.type == INODE_REGULAR ||
                    f->ip->entry.type == INODE_DIRECTORY;
    inodes.unlock(f->ip);
    if (!seekable)
        return -ESPIPE;
    acquire_sleeplock(&f->lock);
    isize ret = file_read_inode(f, addr, n, offset, false);
    release_sleeplock(&f->lock);
    return ret;
}

static isize file_write_inode(File *f, char *addr, isize n,
                              u64 offset, bool append,
                              bool update_offset) {
    Inode *ip = f->ip;
    struct pgdir *pd = &thisproc()->pgdir;
    isize total = 0;
    isize ret = 0;
    void *kbuf = NULL;
    if (n > 0) {
        kbuf = kalloc(FILE_IO_CHUNK);
        if (kbuf == NULL)
            return -ENOMEM;
    }

    /* OFD lock -> inode write serializer -> begin_op -> inode data lock.
     * end_op runs after the inode data lock is released. The write serializer
     * is not acquired by cache/log completion or shared-map writeback. */
    unalertable_acquire_sleeplock(&ip->write_lock);
    while (kbuf != NULL && total < n) {
        usize chunk = MIN((usize)(n - total), (usize)FILE_IO_CHUNK);
        if (copyin_prepared(pd, kbuf, addr + total, chunk) != 0) {
            ret = total > 0 ? total : -EFAULT;
            break;
        }

        OpContext ctx;
        bcache.begin_op(&ctx);
        inodes.lock(ip);
        u64 at = append ? ip->entry.num_bytes : offset + total;
        usize old_size = ip->entry.num_bytes;
        if (at > INODE_MAX_BYTES) {
            inodes.unlock(ip);
            bcache.end_op(&ctx);
            ret = total > 0 ? total : -EFBIG;
            break;
        }
        if (chunk > INODE_MAX_BYTES - at)
            chunk = INODE_MAX_BYTES - at;
        if (chunk == 0) {
            inodes.unlock(ip);
            bcache.end_op(&ctx);
            ret = total > 0 ? total : -EFBIG;
            break;
        }
        usize put = inodes.write(&ctx, ip, (u8 *)kbuf, at, chunk);
        inodes.unlock(ip);
        bcache.end_op(&ctx);
        if (block_device_failed()) {
            ret = total > 0 ? total : -EIO;
            break;
        }
        if (put > 0) {
            shared_page_write(ip, at, kbuf, put, old_size);
            total += (isize)put;
            if (update_offset)
                f->off = at + put;
        } else {
            ret = total > 0 ? total
                            : (at >= INODE_MAX_BYTES ? -EFBIG : -ENOSPC);
        }
        if (put < chunk)
            break;
    }
    release_sleeplock(&ip->write_lock);
    kfree(kbuf);
    if (total > 0 || (n > 0 && ret == 0))
        ret = total;
    return ret;
}

static isize file_write_at(File *f, char *addr, isize n, u64 offset,
                           bool append, bool update_offset) {
    if (f == NULL || n < 0)
        return -EINVAL;
    if (!f->writable)
        return -EBADF;

    if (f->type == FD_PIPE) {
        acquire_sleeplock(&f->lock);
        bool nonblock = (f->flags & O_NONBLOCK) != 0;
        release_sleeplock(&f->lock);
        int ret = pipe_write(f->pipe, (u64)addr, (int)n, nonblock);
        return ret;
    }
    if (f->type != FD_INODE)
        return -EBADF;
    Inode *ip = f->ip;
    inodes.lock(ip);
    InodeType type = ip->entry.type;
    short major = ip->entry.major;
    inodes.unlock(ip);
    isize ret;
    if (type == INODE_DEVICE) {
        ret = dev_write(major, ip, addr, n);
    } else if (type != INODE_REGULAR) {
        ret = type == INODE_DIRECTORY ? -EISDIR : -EBADF;
    } else {
        bool use_append = append && update_offset && (f->flags & O_APPEND);
        ret = file_write_inode(f, addr, n, offset, use_append,
                               update_offset);
    }
    return ret;
}

/* Write at the shared OFD offset. For O_APPEND, each chunk selects EOF under
 * the inode data lock while the inode write serializer spans the full call. */
isize file_write(struct file* f, char* addr, isize n) {
    if (f == NULL)
        return -EINVAL;
    if (f->type == FD_PIPE)
        return file_write_at(f, addr, n, 0, false, false);
    if (f->type == FD_INODE) {
        inodes.lock(f->ip);
        bool device = f->ip->entry.type == INODE_DEVICE;
        short major = f->ip->entry.major;
        inodes.unlock(f->ip);
        if (device)
            return f->writable ? dev_write(major, f->ip, addr, n) : -EBADF;
    }
    acquire_sleeplock(&f->lock);
    isize ret = file_write_at(f, addr, n, f->off, true, true);
    release_sleeplock(&f->lock);
    return ret;
}

/* Positional writes use POSIX semantics: O_APPEND does not replace offset. */
isize file_pwrite(struct file *f, char *addr, isize n, u64 offset) {
    if (f == NULL)
        return -EINVAL;
    if (f->type != FD_INODE)
        return f->type == FD_PIPE ? -ESPIPE : -EBADF;
    inodes.lock(f->ip);
    bool regular = f->ip->entry.type == INODE_REGULAR;
    bool directory = f->ip->entry.type == INODE_DIRECTORY;
    inodes.unlock(f->ip);
    if (!regular)
        return directory ? -EISDIR : -ESPIPE;
    acquire_sleeplock(&f->lock);
    isize ret = file_write_at(f, addr, n, offset, false, false);
    release_sleeplock(&f->lock);
    return ret;
}

void file_stats_fill(struct os_stats_v1 *stats) {
    acquire_spinlock(&ftable.lock);
    stats->fds_open_live = live_file_objects;
    release_spinlock(&ftable.lock);
}
