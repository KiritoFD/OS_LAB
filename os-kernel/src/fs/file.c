#include <stddef.h>
#include "file.h"
#include <fcntl.h>
#include <common/defines.h>
#include <common/spinlock.h>
#include <common/sem.h>
#include <fs/inode.h>
#include <fs/pipe.h>
#include <common/list.h>
#include <kernel/mem.h>
#include <kernel/pt.h>
#include <kernel/paging.h>
#include <kernel/sched.h>
#include <common/string.h>
#include <errno.h>

// the global file table.
static struct ftable ftable;

/* kalloc() serves at most PAGE_SIZE / 2 bytes.  Regular-file I/O uses one
 * reusable buffer of that size; each write transaction then contains at most
 * five data blocks (unaligned) plus bitmap, indirect block and inode. */
#define FILE_IO_CHUNK (PAGE_SIZE / 2)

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

void free_oftable(struct oftable *oftable) {
    for (int fd = 0; fd < NOFILE; fd++) {
        File *f = oftable->fd[fd];
        oftable->fd[fd] = NULL;
        oftable->fdflags[fd] = 0;
        if (f)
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

static isize read_chunk(Inode *ip, usize pos, char *dst, u8 *buf, usize n) {
    inodes.lock(ip);
    usize got = inodes.read(ip, buf, pos, n);
    if (got)
        shared_page_read(ip, pos, buf, got);
    inodes.unlock(ip);
    if (block_device_failed())
        return -EIO;
    if (got && copyout(&thisproc()->pgdir, dst, buf, got) != 0)
        return -EFAULT;
    return got;
}

static isize write_chunk(Inode *ip, usize pos, char *src, u8 *buf, usize n) {
    if (block_device_failed())
        return -EIO;
    if (copyin(&thisproc()->pgdir, buf, src, n) != 0)
        return -EFAULT;
    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.lock(ip);
    usize old_size = ip->entry.num_bytes;
    usize put = inodes.write(&ctx, ip, buf, pos, n);
    /* A store into mapped EOF padding must not become file data when a
     * later sparse write grows the file and fsync scans that page. */
    if (put && pos > old_size)
        shared_page_write(ip, old_size, NULL, pos - old_size);
    if (put)
        shared_page_write(ip, pos, buf, put);
    inodes.unlock(ip);
    bcache.end_op(&ctx);
    if (block_device_failed())
        return -EIO;
    return put ? (isize)put : -ENOSPC;
}

static isize block_io(Inode *ip, char *addr, usize n, usize pos, bool writing) {
    if (!n)
        return 0;
    if (writing) {
        if (pos >= INODE_MAX_BYTES)
            return -EFBIG;
        n = MIN(n, INODE_MAX_BYTES - pos);
    }
    u8 *buf = kalloc(FILE_IO_CHUNK);
    if (!buf)
        return -ENOMEM;

    isize total = 0;
    while ((usize)total < n) {
        usize chunk = MIN(n - total, (usize)FILE_IO_CHUNK);
        isize done = writing ? write_chunk(ip, pos, addr + total, buf, chunk)
                             : read_chunk(ip, pos, addr + total, buf, chunk);
        if (done < 0) {
            if (!total)
                total = done;
            break;
        }
        total += done;
        if ((usize)done < chunk)
            break;
        pos += done;
    }
    kfree(buf);
    return total;
}

/* A NULL offset selects sequential I/O. Never borrow f->off as scratch:
 * another process may be using the same open file through dup or fork. */
static isize file_io(File *f, char *addr, isize n, bool writing, const usize *offset) {
    if (!f || !(writing ? f->writable : f->readable))
        return -EBADF;
    if (n < 0)
        return -EINVAL;

    if (f->type == FD_PIPE) {
        if (offset)
            return -ESPIPE;
        bool nonblock = (__atomic_load_n(&f->flags, __ATOMIC_RELAXED) & O_NONBLOCK) != 0;
        int ret = writing ? pipe_write(f->pipe, (u64)addr, (int)n, nonblock)
                          : pipe_read(f->pipe, (u64)addr, (int)n, nonblock);
        if (ret > 0)
            __atomic_add_fetch(&f->off, (usize)ret, __ATOMIC_RELAXED);
        return ret;
    }
    if (f->type != FD_INODE)
        return -EBADF;

    Inode *ip = f->ip;
    unalertable_acquire_sleeplock(&ip->io_lock);
    inodes.lock(ip);
    InodeType type = ip->entry.type;
    usize pos = offset ? *offset : f->off;
    /* POSIX pwrite honors its explicit offset even on O_APPEND. */
    if (writing && !offset && (__atomic_load_n(&f->flags, __ATOMIC_RELAXED) & O_APPEND))
        pos = ip->entry.num_bytes;
    inodes.unlock(ip);

    if (type == INODE_DEVICE) {
        release_sleeplock(&ip->io_lock);
        if (offset)
            return -ESPIPE;
        /* The open file pins the device. Never hold the inode or transaction
         * across a blocking terminal read: a writer must still make progress. */
        return writing ? (isize)inodes.write(NULL, ip, (u8 *)addr, 0, n)
                       : (isize)inodes.read(ip, (u8 *)addr, 0, n);
    }

    isize ret = -EISDIR;
    if (type == INODE_REGULAR || (!writing && !offset))
        ret = block_io(ip, addr, n, pos, writing);
    if (!offset && ret > 0)
        f->off = pos + ret;
    release_sleeplock(&ip->io_lock);
    return ret;
}

isize file_read(File *f, char *addr, isize n) {
    return file_io(f, addr, n, false, NULL);
}

isize file_write(File *f, char *addr, isize n) {
    return file_io(f, addr, n, true, NULL);
}

isize file_pread(File *f, char *addr, isize n, usize offset) {
    return file_io(f, addr, n, false, &offset);
}

isize file_pwrite(File *f, char *addr, isize n, usize offset) {
    return file_io(f, addr, n, true, &offset);
}

/* AArch64 Linux ABI. Only the aligned prefix through the NUL is returned. */
struct linux_dirent64 {
    u64 d_ino;
    i64 d_off;
    u16 d_reclen;
    u8 d_type;
    char d_name[FILE_NAME_MAX_LENGTH];
};
_Static_assert(offsetof(struct linux_dirent64, d_name) == 19, "dirent64 ABI");

/* Linux IFTODT(mode) uses the high four bits of the file mode. */
static const u8 dirent_types[] = {
    [INODE_DIRECTORY] = S_IFDIR >> 12,
    [INODE_REGULAR] = S_IFREG >> 12,
    [INODE_DEVICE] = S_IFCHR >> 12,
};

static int emit_dirent64(const DirEntry *entry, usize next, char *dst, usize space)
{
    usize len = 0;
    while (len < sizeof(entry->name) && entry->name[len])
        len++;
    if (!len || len == sizeof(entry->name))
        return -EIO;
    usize size = round_up(offsetof(struct linux_dirent64, d_name) + len + 1, 8);
    if (size > space)
        return -EINVAL;

    InodeType type = inode_type(entry->inode_no);
    if (type >= sizeof(dirent_types) || !dirent_types[type])
        return -EIO;
    struct linux_dirent64 record;
    memset(&record, 0, sizeof(record)); /* Includes the NUL and alignment padding. */
    record.d_ino = entry->inode_no;
    record.d_off = next;
    record.d_reclen = size;
    record.d_type = dirent_types[type];
    memcpy(record.d_name, entry->name, len);
    if (copyout(&thisproc()->pgdir, dst, &record, size) != 0)
        return -EFAULT;
    return size;
}

isize file_getdents64(File *f, char *buffer, usize count)
{
    Inode *ip = f->ip;
    usize written = 0;
    int error = 0;
    unalertable_acquire_sleeplock(&ip->io_lock);
    inodes.lock(ip);
    /* Keep the OFD cursor in on-disk bytes, even when skipping deleted slots.
     * An entry that did not fit must still be available on the next call. */
    usize pos = f->off;
    if (ip->entry.type != INODE_DIRECTORY)
        error = -ENOTDIR;
    else if (!ip->entry.num_links)
        error = -ENOENT;
    else if (pos % sizeof(DirEntry) != 0)
        error = -EINVAL;
    while (!error && pos < ip->entry.num_bytes) {
        DirEntry entry;
        if (inodes.read(ip, (u8 *)&entry, pos, sizeof(entry)) != sizeof(entry)) {
            error = -EIO;
            break;
        }
        pos += sizeof(entry);
        if (!entry.inode_no)
            continue;

        int size = emit_dirent64(&entry, pos, buffer + written, count - written);
        if (size < 0) {
            error = size;
            break;
        }
        written += size;
        f->off = pos;
    }
    if (!error)
        f->off = pos; /* Consume trailing holes at EOF. */
    inodes.unlock(ip);
    release_sleeplock(&ip->io_lock);
    return written ? (isize)written : error;
}
