//
// File-system system calls implementation.
// Mostly argument checking, since we don't trust
// user code, and calls into file.c and fs.c.
//

#include <fcntl.h>
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <time.h>
#include <stddef.h>

#include "syscall.h"
#include <aarch64/mmu.h>
#include <common/defines.h>
#include <common/spinlock.h>
#include <common/string.h>
#include <driver/clock.h>
#include <fs/file.h>
#include <fs/fs.h>
#include <fs/inode.h>
#include <fs/pipe.h>
#include <kernel/console.h>
#include <kernel/mem.h>
#include <kernel/paging.h>
#include <kernel/printk.h>
#include <kernel/proc.h>
#include <kernel/sched.h>

struct iovec {
    void *iov_base; /* Starting address. */
    usize iov_len; /* Number of bytes to transfer. */
};

/** 
 * Get the file object by fd. Return null if the fd is invalid.
 */
static struct file *fd2file(int fd)
{
    if (fd < 0 || fd >= NOFILE)
        return NULL;
    Proc *p = thisproc();
    struct file *f = p->oftable.fd[fd];
    return (f != NULL && f->ref > 0) ? f : NULL;
}

/*
 * Allocate a file descriptor for the given file.
 * Takes over file reference from caller on success.
 */
int fdalloc(struct file *f)
{
    Proc *p = thisproc();
    for (int fd = 0; fd < NOFILE; fd++) {
        if (p->oftable.fd[fd] == NULL) {
            p->oftable.fd[fd] = f;
            p->oftable.fdflags[fd] = 0;
            return fd;
        }
    }
    return -1;
}

define_syscall(ioctl, int fd, u64 request)
{
    // 0x5413 is TIOCGWINSZ (I/O Control to Get the WINdow SIZe, a magic request
    // to get the stdin terminal size) in our implementation. Just ignore it.
    ASSERT(request == 0x5413);
    (void)fd;
    return 0;
}

static bool range_overlaps_sections(Proc *p, u64 begin, u64 end)
{
    _for_in_list(node, &p->pgdir.section_head) {
        struct section *s = container_of(node, struct section, stnode);
        if (s->begin < end && s->end > begin)
            return true;
    }
    return false;
}

static bool mmap_range_free(Proc *p, u64 begin, u64 end)
{
    return !range_overlaps_sections(p, begin, end);
}

static bool mmap_range_replaceable(Proc *p, u64 begin, u64 end)
{
    _for_in_list(node, &p->pgdir.section_head) {
        struct section *s = container_of(node, struct section, stnode);
        if (s->begin < end && s->end > begin && !(s->flags & ST_MMAP))
            return false;
    }
    return true;
}

static bool find_mmap_gap(Proc *p, u64 top, u64 size, u64 *result)
{
    const u64 low = 0x100000;
    if (top > USER_TOP)
        top = USER_TOP;
    while (top >= low && size <= top - low) {
        u64 candidate = top - size;
        struct section *collision = NULL;
        _for_in_list(node, &p->pgdir.section_head) {
            struct section *s = container_of(node, struct section, stnode);
            if (s->begin < top && s->end > candidate &&
                (collision == NULL || s->begin < collision->begin))
                collision = s;
        }
        if (collision == NULL) {
            *result = candidate;
            return true;
        }
        if (collision->begin <= low)
            return false;
        top = collision->begin;
    }
    return false;
}

define_syscall(mmap, void *addr, size_t length, int prot, int flags, int fd,
               off_t offset)
{
    const int allowed_flags = MAP_PRIVATE | MAP_SHARED | MAP_FIXED |
                              MAP_FIXED_NOREPLACE | MAP_ANONYMOUS;
    const int allowed_prot = PROT_READ | PROT_WRITE | PROT_EXEC;
    bool anonymous = (flags & MAP_ANONYMOUS) != 0;
    bool shared = (flags & MAP_SHARED) != 0;
    bool fixed = (flags & (MAP_FIXED | MAP_FIXED_NOREPLACE)) != 0;
    if (length == 0 || (flags & ~allowed_flags) != 0 ||
        ((flags & MAP_PRIVATE) != 0) == shared ||
        (prot & ~allowed_prot) != 0 ||
        ((flags & MAP_FIXED_NOREPLACE) && (flags & MAP_FIXED)) ||
        (anonymous && offset != 0) ||
        (!anonymous && (offset < 0 || ((u64)offset & (PAGE_SIZE - 1)) != 0)))
        return -EINVAL;
    if (length > USER_TOP || length > (u64)-1 - (PAGE_SIZE - 1))
        return -EOVERFLOW;

    u64 size = ((u64)length + PAGE_SIZE - 1) & ~(u64)(PAGE_SIZE - 1);
    Proc *p = thisproc();
    struct file *f = NULL;
    if (!anonymous) {
        if ((u64)offset > (u64)-1 - (u64)length)
            return -EOVERFLOW;
        f = fd2file(fd);
        if (f == NULL || f->type != FD_INODE)
            return -EBADF;
        if (!f->readable)
            return -EACCES;
        inodes.lock(f->ip);
        bool regular = f->ip->entry.type == INODE_REGULAR;
        inodes.unlock(f->ip);
        if (!regular)
            return -ENODEV;
        if (shared && (prot & PROT_WRITE) && !f->writable)
            return -EACCES;
    }

    u64 va;
    if (fixed) {
        va = (u64)addr;
        if (va == 0 || (va & (PAGE_SIZE - 1)) != 0 || va >= USER_TOP ||
            size > USER_TOP - va)
            return -EINVAL;
        if (flags & MAP_FIXED_NOREPLACE) {
            if (!mmap_range_free(p, va, va + size))
                return -EEXIST;
        } else if (!mmap_range_replaceable(p, va, va + size)) {
            return -EINVAL;
        }
    } else {
        bool found = false;
        if ((u64)addr != 0) {
            u64 hint = PAGE_BASE((u64)addr);
            if (hint != 0 && hint < USER_TOP && size <= USER_TOP - hint &&
                mmap_range_free(p, hint, hint + size)) {
                va = hint;
                found = true;
            }
        }
        if (!found)
            found = find_mmap_gap(p, p->pgdir.mmap_hint, size, &va);
        if (!found)
            found = find_mmap_gap(p, USER_TOP, size, &va);
        if (!found)
            return -ENOMEM;
        p->pgdir.mmap_hint = va;
    }

    struct section *sec = kalloc(sizeof(*sec));
    if (sec == NULL)
        return -ENOMEM;
    memset(sec, 0, sizeof(*sec));
    sec->begin = va;
    sec->end = va + size;
    sec->length = length;
    sec->flags = ST_MMAP | (anonymous ? ST_ANON : ST_FILE);
    if (!(prot & PROT_WRITE))
        sec->flags |= ST_RO;
    if (prot == 0)
        sec->flags |= ST_NONE;
    if (prot & PROT_EXEC)
        sec->flags |= ST_EXEC;
    if (shared)
        sec->flags |= ST_SHARED;
    sec->prot = (u8)(((prot & (PROT_READ | PROT_WRITE | PROT_EXEC))
                          ? VM_PROT_READ
                          : 0) |
                     ((prot & PROT_WRITE) ? VM_PROT_WRITE : 0) |
                     ((prot & PROT_EXEC) ? VM_PROT_EXEC : 0));
    sec->max_prot = VM_PROT_READ | VM_PROT_EXEC;
    if (anonymous || !shared || f->writable)
        sec->max_prot |= VM_PROT_WRITE;
    if (f != NULL) {
        sec->fp = file_dup(f);
        sec->offset = (u64)offset;
    } else if (shared && vm_init_shared_anon(sec) != 0) {
        kfree(sec);
        return -ENOMEM;
    }

    if (flags & MAP_FIXED) {
        int ret = unmap_range(&p->pgdir, va, va + size);
        if (ret != 0) {
            vm_discard_section(sec);
            return ret == -1 ? -EINVAL : ret;
        }
    }
    vm_register_section(&p->pgdir, sec);
    return va;
}

define_syscall(munmap, void *addr, size_t length)
{
    u64 va = (u64)addr;
    if (length == 0 || va == 0 || (va & (PAGE_SIZE - 1)) != 0 ||
        va >= USER_TOP || length > USER_TOP - va)
        return -EINVAL;
    Proc *p = thisproc();
    if (!mmap_range_replaceable(p, va, va + length))
        return -EINVAL;
    int ret = unmap_range(&p->pgdir, va, va + length);
    return ret == -1 ? -EINVAL : ret;
}

define_syscall(mprotect, void *addr, size_t length, int prot)
{
    unsigned vm_prot = ((prot & PROT_READ) ? VM_PROT_READ : 0) |
                       ((prot & PROT_WRITE) ? VM_PROT_WRITE : 0) |
                       ((prot & PROT_EXEC) ? VM_PROT_EXEC : 0);
    if (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC))
        return -EINVAL;
    return vm_mprotect(&thisproc()->pgdir, (u64)addr, length, vm_prot);
}

define_syscall(msync, void *addr, size_t length, int flags)
{
    return vm_msync(&thisproc()->pgdir, (u64)addr, length, flags);
}

define_syscall(madvise, void *addr, size_t length, int advice)
{
    return vm_madvise(&thisproc()->pgdir, (u64)addr, length, advice);
}

define_syscall(dup, int fd)
{
    struct file *f = fd2file(fd);
    if (!f)
        return -EBADF;
    struct file *dup = file_dup(f);
    int newfd = fdalloc(dup);
    if (newfd < 0) {
        file_close(dup);
        return -EMFILE;
    }
    return newfd;
}

define_syscall(dup3, int oldfd, int newfd, int flags)
{
    if (flags & ~O_CLOEXEC)
        return -EINVAL;
    if (oldfd < 0 || oldfd >= NOFILE || newfd < 0 || newfd >= NOFILE)
        return -EBADF;
    if (oldfd == newfd)
        return -EINVAL;
    struct file *f = fd2file(oldfd);
    if (!f)
        return -EBADF;
    struct file *dup = file_dup(f);
    Proc *p = thisproc();
    if (p->oftable.fd[newfd] != NULL)
        file_close(p->oftable.fd[newfd]);
    p->oftable.fd[newfd] = dup;
    p->oftable.fdflags[newfd] = (flags & O_CLOEXEC) ? FD_CLOEXEC : 0;
    return newfd;
}

define_syscall(read, int fd, char *buffer, int size)
{
    struct file *f = fd2file(fd);
    if (!f)
        return -EBADF;
    if (size < 0)
        return -EINVAL;
    if (size == 0)
        return 0;
    if (!user_writeable(buffer, size))
        return -EFAULT;
    return file_read(f, buffer, size);
}

define_syscall(readv, int fd, struct iovec *iov, int iovcnt)
{
    struct file *f = fd2file(fd);
    if (!f)
        return -EBADF;
    if (iovcnt < 0)
        return -EINVAL;
    if (iovcnt == 0)
        return 0;
    if (!user_readable(iov, sizeof(struct iovec) * iovcnt))
        return -EFAULT;
    /* Stop at the first successful transfer: this syscall backs musl's
     * stdio, where a read must not over-consume beyond one line/buffer. */
    isize tot = 0;
    for (struct iovec *p = iov; p < iov + iovcnt; p++) {
        if (p->iov_len == 0)
            continue;
        if (!user_writeable(p->iov_base, p->iov_len))
            return tot > 0 ? tot : -EFAULT;
        isize r = file_read(f, p->iov_base, p->iov_len);
        if (r < 0)
            return tot > 0 ? tot : r;
        tot += r;
        if ((usize)r < p->iov_len)
            break; /* short read (e.g. one console line): stop here */
    }
    return tot;
}

define_syscall(write, int fd, char *buffer, int size)
{
    struct file *f = fd2file(fd);
    if (!f)
        return -EBADF;
    if (size < 0)
        return -EINVAL;
    if (size == 0)
        return 0;
    if (!user_readable(buffer, size))
        return -EFAULT;
    return file_write(f, buffer, size);
}

define_syscall(writev, int fd, struct iovec *iov, int iovcnt)
{
    struct file *f = fd2file(fd);
    if (!f)
        return -EBADF;
    if (iovcnt < 0)
        return -EINVAL;
    if (iovcnt == 0)
        return 0;
    if (!user_readable(iov, sizeof(struct iovec) * iovcnt))
        return -EFAULT;
    isize tot = 0;
    for (struct iovec *p = iov; p < iov + iovcnt; p++) {
        if (p->iov_len == 0)
            continue;
        if (!user_readable(p->iov_base, p->iov_len))
            return tot > 0 ? tot : -EFAULT;
        isize r = file_write(f, p->iov_base, p->iov_len);
        if (r < 0)
            return tot > 0 ? tot : r;
        tot += r;
        if ((usize)r < p->iov_len)
            break;
    }
    return tot;
}

define_syscall(close, int fd)
{
    /* (Final) TODO BEGIN */
    Proc *p = thisproc();
    if (fd < 0 || fd >= NOFILE || p->oftable.fd[fd] == NULL)
        return -EBADF;
    struct file *f = p->oftable.fd[fd];
    p->oftable.fd[fd] = NULL;
    p->oftable.fdflags[fd] = 0;
    file_close(f);
    /* (Final) TODO END */
    return 0;
}

define_syscall(fcntl, int fd, int cmd, int arg)
{
    Proc *p = thisproc();
    if (fd < 0 || fd >= NOFILE)
        return -EBADF;
    struct file *f = fd2file(fd);
    if (!f && (cmd == F_DUPFD || cmd == F_DUPFD_CLOEXEC))
        return -EBADF;
    if (cmd != F_DUPFD && cmd != F_DUPFD_CLOEXEC && !f)
        return -EBADF;

    switch (cmd) {
    case F_GETFD:
        return p->oftable.fdflags[fd];
    case F_SETFD:
        p->oftable.fdflags[fd] = arg & FD_CLOEXEC;
        return 0;
    case F_GETFL:
        return f->flags;
    case F_SETFL:
        f->flags = (f->flags & ~(O_APPEND | O_NONBLOCK)) |
                   (arg & (O_APPEND | O_NONBLOCK));
        return 0;
    case F_DUPFD:
    case F_DUPFD_CLOEXEC: {
        if (arg < 0 || arg >= NOFILE)
            return -EINVAL;
        struct file *dup = file_dup(f);
        for (int newfd = arg; newfd < NOFILE; newfd++) {
            if (p->oftable.fd[newfd] == NULL) {
                p->oftable.fd[newfd] = dup;
                p->oftable.fdflags[newfd] =
                        (cmd == F_DUPFD_CLOEXEC) ? FD_CLOEXEC : 0;
                return newfd;
            }
        }
        file_close(dup);
        return -EMFILE;
    }
    default:
        return -EINVAL;
    }
}

define_syscall(lseek, int fd, long offset, int whence)
{
    struct file *f = fd2file(fd);
    if (!f || f->type != FD_INODE)
        return f == NULL ? -EBADF : -ESPIPE;
    inodes.lock(f->ip);
    u64 size = f->ip->entry.num_bytes;
    inodes.unlock(f->ip);
    u64 base;
    switch (whence) {
    case SEEK_SET:
        base = 0;
        break;
    case SEEK_CUR:
        base = f->off;
        break;
    case SEEK_END:
        base = size;
        break;
    default:
        return -EINVAL;
    }
    if (base > LONG_MAX)
        return -EOVERFLOW;
    if (offset >= 0) {
        if ((u64)offset > (u64)LONG_MAX - base)
            return -EOVERFLOW;
    } else {
        u64 magnitude = (u64)(-(offset + 1)) + 1;
        if (magnitude > base)
            return -EINVAL;
    }
    long new_off = (long)(offset >= 0 ? base + (u64)offset
                                     : base - ((u64)(-(offset + 1)) + 1));
    f->off = (u64)new_off;
    return new_off;
}

/* ppoll is only used by musl for blocking stdin reads with no interesting
 * timeout/sigmask; emulate by sleeping until input is available. */
struct pollfd {
    int fd;
    short events;
    short revents;
};

define_syscall(ppoll, struct pollfd *fds, unsigned long nfds,
               const struct timespec *tmo, const void *sigmask)
{
    (void)tmo;
    (void)sigmask;
    if (nfds > USER_TOP / sizeof(struct pollfd) ||
        !user_writeable(fds, sizeof(struct pollfd) * nfds))
        return -1;
    int nready = 0;
    for (unsigned long i = 0; i < nfds; i++) {
        struct file *f = fd2file(fds[i].fd);
        fds[i].revents = 0;
        if (f == NULL)
            continue;
        /* Console input is interrupt-driven: poll POLLIN readiness by
         * checking the console ring buffer; everything else is always
         * ready for reading/writing. */
        if (f->type == FD_INODE && f->ip != NULL &&
            f->ip->entry.type == INODE_DEVICE &&
            f->ip->entry.major == 1) {
            if (f->readable) {
                fds[i].revents |= 0x0001; /* POLLIN */
                if (console_buffered() > 0)
                    nready++;
            }
            if (f->writable) {
                fds[i].revents |= 0x0004; /* POLLOUT */
                nready++;
            }
        } else {
            if (f->readable) {
                fds[i].revents |= 0x0001;
                nready++;
            }
            if (f->writable) {
                fds[i].revents |= 0x0004;
                nready++;
            }
        }
    }
    return nready;
}

define_syscall(clock_gettime, int clk, struct timespec *ts)
{
    (void)clk;
    if (!user_writeable(ts, sizeof(*ts)))
        return -1;
    u64 ms = get_timestamp_ms();
    ts->tv_sec = ms / 1000;
    ts->tv_nsec = (ms % 1000) * 1000000;
    return 0;
}

define_syscall(gettimeofday, struct timeval *tv, void *tz)
{
    (void)tz;
    if (!user_writeable(tv, sizeof(*tv)))
        return -1;
    u64 ms = get_timestamp_ms();
    tv->tv_sec = ms / 1000;
    tv->tv_usec = (ms % 1000) * 1000;
    return 0;
}

define_syscall(fstat, int fd, struct stat *st)
{
    struct file *f = fd2file(fd);
    if (!f || !user_writeable(st, sizeof(*st)))
        return -1;
    return file_stat(f, st);
}

static int copy_path(const char *path, char *buf, usize size);
static Inode *at_base(int dirfd, const char *path);

define_syscall(newfstatat, int dirfd, const char *path, struct stat *st,
               int flags)
{
    char kpath[256];
    if (copy_path(path, kpath, sizeof(kpath)) != 0 || !user_writeable(st, sizeof(*st)))
        return -EFAULT;
    if (flags & ~AT_SYMLINK_NOFOLLOW)
        return -EINVAL;
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *base = at_base(dirfd, kpath);
    if (base == NULL && kpath[0] != '/' && dirfd != AT_FDCWD) {
        bcache.end_op(&ctx);
        return -EBADF;
    }
    Inode *ip = namei_at(base, kpath, &ctx);
    if (ip == NULL) {
        bcache.end_op(&ctx);
        return -ENOENT;
    }
    stati(ip, st);
    inodes.unlock(ip);
    inodes.put(&ctx, ip);
    bcache.end_op(&ctx);
    return 0;
}

static int copy_path(const char *path, char *buf, usize size)
{
    usize len = user_strlen(path, size);
    /* user_strlen() includes NUL; leave room for it in the destination. */
    if (len == 0 || len >= size)
        return -EFAULT;
    for (usize i = 0; i < len; i++) {
        PTEntriesPtr pte = get_pte(&thisproc()->pgdir, (u64)path + i, false);
        if (pte == NULL || !(*pte & PTE_VALID))
            return -EFAULT;
        buf[i] = *(char *)(P2K(PTE_ADDRESS(*pte)) + (((u64)path + i) & 0xfff));
    }
    return 0;
}

/* Resolve a dirfd for the *at calls. Absolute paths ignore it. The returned
 * inode is borrowed from the descriptor, which stays open for this syscall. */
static Inode *at_base(int dirfd, const char *path)
{
    if (*path == '/' || dirfd == AT_FDCWD)
        return NULL;
    File *f = fd2file(dirfd);
    if (f == NULL || f->type != FD_INODE)
        return NULL;
    inodes.lock(f->ip);
    if (f->ip->entry.type != INODE_DIRECTORY) {
        inodes.unlock(f->ip);
        return NULL;
    }
    inodes.unlock(f->ip);
    return f->ip;
}

static int isdirempty(Inode *dp)
{
    usize off;
    DirEntry de;

    for (off = 2 * sizeof(de); off < dp->entry.num_bytes; off += sizeof(de)) {
        if (inodes.read(dp, (u8 *)&de, off, sizeof(de)) != sizeof(de))
            PANIC();
        if (de.inode_no != 0)
            return 0;
    }
    return 1;
}

#ifndef AT_REMOVEDIR
#define AT_REMOVEDIR 0x200
#endif

define_syscall(unlinkat, int fd, const char *path, int flag)
{
    if (flag & ~AT_REMOVEDIR)
        return -EINVAL;
    char kpath[256];
    if (copy_path(path, kpath, sizeof(kpath)) != 0)
        return -EFAULT;
    Inode *base = at_base(fd, kpath);
    if (base == NULL && kpath[0] != '/' && fd != AT_FDCWD)
        return -EBADF;
    Inode *ip, *dp;
    char name[FILE_NAME_MAX_LENGTH];
    usize index;
    OpContext ctx;
    bcache.begin_op(&ctx);
    if ((dp = nameiparent_at(base, kpath, name, &ctx)) == 0) {
        bcache.end_op(&ctx);
        return -ENOENT;
    }

    /* nameiparent() returns dp with its sleeplock already held. */

    // Cannot unlink "." or "..".
    if (strncmp(name, ".", FILE_NAME_MAX_LENGTH) == 0 ||
        strncmp(name, "..", FILE_NAME_MAX_LENGTH) == 0)
        goto bad;

    usize inumber = inodes.lookup(dp, name, &index);
    if (inumber == 0)
        goto bad;
    ip = inodes.get(inumber);
    inodes.lock(ip);

    if (ip->entry.num_links < 1)
        PANIC();
    if (ip->entry.type == INODE_DIRECTORY) {
        if (!(flag & AT_REMOVEDIR)) {
            inodes.unlock(ip);
            inodes.put(&ctx, ip);
            goto bad;
        }
        if (!isdirempty(ip)) {
            inodes.unlock(ip);
            inodes.put(&ctx, ip);
            goto bad;
        }
    } else if (flag & AT_REMOVEDIR) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        goto bad;
    }

    inodes.remove(&ctx, dp, index);
    if (ip->entry.type == INODE_DIRECTORY) {
        dp->entry.num_links--;
        inodes.sync(&ctx, dp, true);
    }
    inodes.unlock(dp);
    inodes.put(&ctx, dp);
    ip->entry.num_links--;
    inodes.sync(&ctx, ip, true);
    inodes.unlock(ip);
    inodes.put(&ctx, ip);
    bcache.end_op(&ctx);
    return 0;

bad:
    inodes.unlock(dp);
    inodes.put(&ctx, dp);
    bcache.end_op(&ctx);
    return -1;
}

/**
    @brief create an inode at `path` with `type`.

    If the inode exists, just return it.

    If `type` is directory, you should also create "." and ".." entries and link
   them with the new inode.

    @note BE careful of handling error! You should clean up ALL the resources
   you allocated and free ALL acquired locks when error occurs. e.g. if you
   allocate a new inode "/my/dir", but failed to create ".", you should free the
   inode "/my/dir" before return.

    @see `nameiparent` will find the parent directory of `path`.

    @return Inode* the created inode, or NULL if failed.
 */
static Inode *create_at(Inode *base, const char *path, short type, short major,
                        short minor, OpContext *ctx, bool *created)
{
    if (created != NULL)
        *created = false;
    char name[FILE_NAME_MAX_LENGTH + 1];
    Inode *dp = nameiparent_at(base, path, name, ctx);
    if (dp == NULL || name[0] == 0) {
        if (dp != NULL) {
            inodes.unlock(dp);
            inodes.put(ctx, dp);
        }
        return NULL;
    }

    /* nameiparent_at() returns dp with its sleeplock already held. */
    usize found = inodes.lookup(dp, name, NULL);
    if (found != 0) {
        Inode *ip = inodes.get(found);
        inodes.lock(ip);
        inodes.unlock(dp);
        inodes.put(ctx, dp);
        return ip;
    }

    usize ino = inodes.alloc(ctx, type);
    Inode *ip = inodes.get(ino);
    inodes.lock(ip);
    ip->entry.type = type;
    ip->entry.major = major;
    ip->entry.minor = minor;
    ip->entry.num_links = type == INODE_DIRECTORY ? 2 : 1;
    inodes.sync(ctx, ip, true);

    usize parent_index = inodes.insert(ctx, dp, name, ino);
    if (parent_index == (usize)-1)
        goto fail;
    if (type == INODE_DIRECTORY) {
        if (inodes.insert(ctx, ip, ".", ino) == (usize)-1 ||
            inodes.insert(ctx, ip, "..", dp->inode_no) == (usize)-1)
            goto fail_parent;
        dp->entry.num_links++;
        inodes.sync(ctx, dp, true);
    }
    inodes.sync(ctx, ip, true);
    /* Return with the inode locked, matching namei_at(). Callers uniformly
     * validate metadata and release the lock exactly once. */
    inodes.unlock(dp);
    inodes.put(ctx, dp);
    if (created != NULL)
        *created = true;
    return ip;

fail_parent:
    inodes.remove(ctx, dp, parent_index);
fail:
    ip->entry.num_links = 0;
    inodes.sync(ctx, ip, true);
    inodes.unlock(ip);
    inodes.put(ctx, ip); /* nlink == 0: releases any blocks and the inode */
    inodes.unlock(dp);
    inodes.put(ctx, dp);
    return NULL;
}

Inode *create(const char *path, short type, short major, short minor,
              OpContext *ctx)
{
    return create_at(NULL, path, type, major, minor, ctx, NULL);
}

define_syscall(openat, int dirfd, const char *path, int omode)
{
    char kpath[256];
    if (copy_path(path, kpath, sizeof(kpath)) != 0)
        return -EFAULT;
    int acc = omode & O_ACCMODE;
    if (acc > O_RDWR)
        return -EINVAL;
    /* O_LARGEFILE/O_NOCTTY are harmless; O_NOFOLLOW is naturally satisfied
     * because this filesystem has no symbolic links. Reject unsupported flags. */
    int supported = O_ACCMODE | O_CREAT | O_EXCL | O_TRUNC | O_APPEND |
                    O_NONBLOCK | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW |
                    O_NOCTTY | O_LARGEFILE;
    if (omode & ~supported)
        return -EINVAL;
    if ((omode & O_EXCL) && !(omode & O_CREAT))
        return -EINVAL;

    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *base = at_base(dirfd, kpath);
    if (base == NULL && kpath[0] != '/' && dirfd != AT_FDCWD) {
        bcache.end_op(&ctx);
        return -EBADF;
    }

    Inode *ip;
    bool created = false;
    if (omode & O_CREAT) {
        ip = create_at(base, kpath, INODE_REGULAR, 0, 0, &ctx, &created);
        if (ip == NULL) {
            bcache.end_op(&ctx);
            return -ENOENT;
        }
        if ((omode & O_EXCL) && !created) {
            inodes.unlock(ip);
            inodes.put(&ctx, ip);
            bcache.end_op(&ctx);
            return -EEXIST;
        }
    } else {
        ip = namei_at(base, kpath, &ctx);
        if (ip == NULL) {
            bcache.end_op(&ctx);
            return -ENOENT;
        }
    }

    /* Both namei_at() and create_at() return a locked inode. */
    if ((omode & O_DIRECTORY) && ip->entry.type != INODE_DIRECTORY) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
        return -ENOTDIR;
    }
    if ((omode & O_TRUNC) && acc != O_RDONLY && ip->entry.type == INODE_REGULAR)
        inodes.clear(&ctx, ip);

    File *f = file_alloc();
    int fd = f != NULL ? fdalloc(f) : -1;
    if (fd < 0) {
        if (f != NULL)
            file_close(f);
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
        return -EMFILE;
    }
    inodes.unlock(ip);
    bcache.end_op(&ctx);

    f->type = FD_INODE;
    f->ip = ip;
    f->off = 0;
    f->readable = acc != O_WRONLY;
    f->writable = acc == O_WRONLY || acc == O_RDWR;
    f->flags = omode & (O_APPEND | O_NONBLOCK);
    if (omode & O_CLOEXEC)
        thisproc()->oftable.fdflags[fd] = FD_CLOEXEC;
    return fd;
}

define_syscall(mkdirat, int dirfd, const char *path, int mode)
{
    (void)mode; /* The teaching filesystem does not persist permissions. */
    char kpath[256];
    if (copy_path(path, kpath, sizeof(kpath)) != 0)
        return -EFAULT;
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *base = at_base(dirfd, kpath);
    if (base == NULL && kpath[0] != '/' && dirfd != AT_FDCWD) {
        bcache.end_op(&ctx);
        return -EBADF;
    }
    bool created;
    Inode *ip = create_at(base, kpath, INODE_DIRECTORY, 0, 0, &ctx, &created);
    if (ip == NULL) {
        bcache.end_op(&ctx);
        return -EEXIST;
    }
    if (!created) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
        return -EEXIST;
    }
    inodes.unlock(ip);
    inodes.put(&ctx, ip);
    bcache.end_op(&ctx);
    return 0;
}

define_syscall(mknodat, int dirfd, const char *path, mode_t mode, dev_t dev)
{
    (void)mode; /* Device major/minor fully describe this inode type. */
    char kpath[256];
    if (copy_path(path, kpath, sizeof(kpath)) != 0)
        return -EFAULT;
    unsigned int ma = major(dev);
    unsigned int mi = minor(dev);
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *base = at_base(dirfd, kpath);
    if (base == NULL && kpath[0] != '/' && dirfd != AT_FDCWD) {
        bcache.end_op(&ctx);
        return -EBADF;
    }
    bool created;
    Inode *ip = create_at(base, kpath, INODE_DEVICE, (short)ma, (short)mi,
                          &ctx, &created);
    if (ip == NULL) {
        bcache.end_op(&ctx);
        return -1;
    }
    if (!created) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
        return -EEXIST;
    }
    inodes.unlock(ip);
    inodes.put(&ctx, ip);
    bcache.end_op(&ctx);
    return 0;
}

define_syscall(chdir, const char *path)
{
    if (!user_strlen(path, 256))
        return -1;
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *ip = namei(path, &ctx);
    if (ip == NULL) {
        bcache.end_op(&ctx);
        return -ENOENT;
    }
    if (ip->entry.type != INODE_DIRECTORY) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
        return -ENOTDIR;
    }
    /* Drop the sleeplock namei() left held before installing cwd. Keep the
     * transaction alive while putting an old, possibly unlinked cwd inode. */
    inodes.unlock(ip);
    Proc *p = thisproc();
    if (p->cwd != NULL)
        inodes.put(&ctx, p->cwd);
    p->cwd = ip;
    bcache.end_op(&ctx);
    return 0;
}

define_syscall(pipe2, int pipefd[2], int flags)
{
    if (flags & ~(O_CLOEXEC | O_NONBLOCK))
        return -EINVAL;
    if (!user_writeable(pipefd, 2 * sizeof(int)))
        return -EFAULT;
    File *rf, *wf;
    if (pipe_alloc(&rf, &wf) != 0)
        return -ENFILE;
    if (flags & O_NONBLOCK) {
        rf->flags |= O_NONBLOCK;
        wf->flags |= O_NONBLOCK;
    }
    int rfd = fdalloc(rf);
    if (rfd < 0) {
        file_close(rf);
        file_close(wf);
        return -EMFILE;
    }
    int wfd = fdalloc(wf);
    if (wfd < 0) {
        thisproc()->oftable.fd[rfd] = NULL;
        file_close(rf);
        file_close(wf);
        return -EMFILE;
    }
    if (flags & O_CLOEXEC) {
        thisproc()->oftable.fdflags[rfd] = FD_CLOEXEC;
        thisproc()->oftable.fdflags[wfd] = FD_CLOEXEC;
    }
    pipefd[0] = rfd;
    pipefd[1] = wfd;
    return 0;
}
