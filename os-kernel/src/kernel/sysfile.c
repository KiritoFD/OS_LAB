//
// File-system system calls implementation.
// Mostly argument checking, since we don't trust
// user code, and calls into file.c and fs.c.
//

#include <fcntl.h>
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <sys/time.h>
#include <time.h>
#include <stddef.h>

#include "syscall.h"
#include "sysfile.h"
#include <aarch64/mmu.h>
#include <common/defines.h>
#include <common/string.h>
#include <driver/clock.h>
#include <fs/file.h>
#include <fs/inode.h>
#include <fs/pipe.h>
#include <kernel/console.h>
#include <kernel/ipc.h>
#include <kernel/mem.h>
#include <kernel/paging.h>
#include <kernel/proc.h>
#include <kernel/sched.h>

struct iovec {
    void *iov_base; /* Starting address. */
    usize iov_len; /* Number of bytes to transfer. */
};

SleepLock fs_namespace_lock;

define_early_init(sysfile_namespace)
{
    init_sleeplock(&fs_namespace_lock);
}


/** 
 * Get the file object by fd. Return null if the fd is invalid.
 */
struct file *fd2file(int fd)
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
    if (f == NULL)
        return -1;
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

define_syscall(ioctl, int fd, u64 request, void *argp)
{
    struct file *f = fd2file(fd);
    if (f == NULL)
        return -EBADF;
    if (request != TIOCGWINSZ)
        return -ENOTTY;
    if (f->type != FD_INODE || f->ip == NULL ||
        f->ip->entry.type != INODE_DEVICE || f->ip->entry.major != 1)
        return -ENOTTY;
    if (!user_writeable(argp, sizeof(struct winsize)))
        return -EFAULT;
    struct winsize ws = { .ws_row = 24, .ws_col = 80 };
    if (copyout(&thisproc()->pgdir, argp, &ws, sizeof(ws)) != 0)
        return -EFAULT;
    return 0;
}

define_syscall(dup, int fd)
{
    struct file *f = fd2file(fd);
    if (!f)
        return -EBADF;
    acquire_sleeplock(&f->lock);
    struct file *dup = file_dup(f);
    release_sleeplock(&f->lock);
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
    acquire_sleeplock(&f->lock);
    struct file *dup = file_dup(f);
    release_sleeplock(&f->lock);
    Proc *p = thisproc();
    File *victim = p->oftable.fd[newfd];
    p->oftable.fd[newfd] = dup;
    p->oftable.fdflags[newfd] = (flags & O_CLOEXEC) ? FD_CLOEXEC : 0;
    if (victim != NULL)
        file_close(victim);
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
    case F_GETFL: {
        acquire_sleeplock(&f->lock);
        int flags = f->flags;
        release_sleeplock(&f->lock);
        return flags;
    }
    case F_SETFL:
        acquire_sleeplock(&f->lock);
        /* The lab permits enabling sync on an existing OFD. A later
         * append/nonblock change must not weaken its durability mode. */
        f->flags = (f->flags & ~(O_APPEND | O_NONBLOCK)) |
                   (arg & (O_APPEND | O_NONBLOCK | O_SYNC | O_DSYNC));
        release_sleeplock(&f->lock);
        return 0;
    case F_DUPFD:
    case F_DUPFD_CLOEXEC: {
        if (arg < 0 || arg >= NOFILE)
            return -EINVAL;
        acquire_sleeplock(&f->lock);
        struct file *dup = file_dup(f);
        release_sleeplock(&f->lock);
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
    acquire_sleeplock(&f->lock);
    inodes.lock(f->ip);
    if (f->ip->entry.type == INODE_DEVICE) {
        inodes.unlock(f->ip);
        release_sleeplock(&f->lock);
        return -ESPIPE;
    }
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
        release_sleeplock(&f->lock);
        return -EINVAL;
    }
    if (base > LONG_MAX)
    {
        release_sleeplock(&f->lock);
        return -EOVERFLOW;
    }
    if (offset >= 0) {
        if ((u64)offset > (u64)LONG_MAX - base)
        {
            release_sleeplock(&f->lock);
            return -EOVERFLOW;
        }
    } else {
        u64 magnitude = (u64)(-(offset + 1)) + 1;
        if (magnitude > base)
        {
            release_sleeplock(&f->lock);
            return -EINVAL;
        }
    }
    long new_off = (long)(offset >= 0 ? base + (u64)offset
                                     : base - ((u64)(-(offset + 1)) + 1));
    f->off = (u64)new_off;
    release_sleeplock(&f->lock);
    return new_off;
}

/* ppoll is only used by musl for blocking stdin reads with no interesting
 * timeout/sigmask; emulate by sleeping until input is available. */

define_syscall(ppoll, struct pollfd *fds, unsigned long nfds,
                const struct timespec *tmo, const void *sigmask)
{
    if (sigmask != NULL)
        return -EINVAL;
    if (nfds > USER_TOP / sizeof(struct pollfd))
        return -EINVAL;
    if (nfds != 0 &&
        !user_writeable(fds, sizeof(struct pollfd) * (usize)nfds))
        return -EFAULT;

    bool timed = tmo != NULL;
    u64 deadline = 0;
    if (timed) {
        struct timespec ts;
        if (!user_readable(tmo, sizeof(ts)) ||
            copyin(&thisproc()->pgdir, &ts, (void *)tmo, sizeof(ts)) != 0)
            return -EFAULT;
        if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000L)
            return -EINVAL;
        u64 fraction = ((u64)ts.tv_nsec + 999999) / 1000000;
        if ((u64)ts.tv_sec > ((u64)-1 - fraction) / 1000)
            return -EINVAL;
        u64 delay = (u64)ts.tv_sec * 1000 + fraction;
        u64 now = get_timestamp_ms();
        if (delay > (u64)-1 - now)
            return -EINVAL;
        deadline = now + delay;
    }

    for (;;) {
        int nready = 0;
        for (unsigned long i = 0; i < nfds; i++) {
            struct pollfd item;
            if (copyin(&thisproc()->pgdir, &item, &fds[i], sizeof(item)) != 0)
                return -EFAULT;
            item.revents = 0;
            if (item.fd < 0) {
                if (copyout(&thisproc()->pgdir, &fds[i], &item, sizeof(item)) != 0)
                    return -EFAULT;
                continue;
            }
            struct file *f = fd2file(item.fd);
            if (f == NULL) {
                item.revents = POLLNVAL;
            } else if (f->type == FD_PIPE) {
                Pipe *pi = f->pipe;
                acquire_spinlock(&pi->lock);
                usize available = pi->nwrite - pi->nread;
                if (f->readable &&
                    ((item.events & (POLLIN | POLLRDNORM)) != 0) &&
                    (available != 0 || !pi->writeopen)) {
                    item.revents |= item.events & (POLLIN | POLLRDNORM);
                }
                if (f->writable && pi->readopen &&
                    PIPE_SIZE - available != 0 &&
                    (item.events & (POLLOUT | POLLWRNORM)) != 0) {
                    item.revents |= item.events & (POLLOUT | POLLWRNORM);
                }
                if (f->readable && !pi->writeopen)
                    item.revents |= POLLHUP;
                if (f->writable && !pi->readopen)
                    item.revents |= POLLERR;
                release_spinlock(&pi->lock);
            } else if (f->type == FD_INODE && f->ip != NULL &&
                       f->ip->entry.type == INODE_DEVICE &&
                       f->ip->entry.major == 1) {
                if (f->readable && console_buffered() > 0)
                    item.revents |= item.events & (POLLIN | POLLRDNORM);
                if (f->writable)
                    item.revents |= item.events & (POLLOUT | POLLWRNORM);
            } else if (f->type == FD_INODE && f->ip != NULL &&
                       f->ip->entry.type == INODE_DEVICE) {
                item.revents = POLLERR;
            } else if (f->type == FD_INODE) {
                if (f->readable)
                    item.revents |= item.events & (POLLIN | POLLRDNORM);
                if (f->writable)
                    item.revents |= item.events & (POLLOUT | POLLWRNORM);
            } else {
                item.revents = POLLNVAL;
            }
            if (item.revents != 0)
                nready++;
            if (copyout(&thisproc()->pgdir, &fds[i], &item, sizeof(item)) != 0)
                return -EFAULT;
        }
        if (nready != 0)
            return nready;
        if (timed && get_timestamp_ms() >= deadline)
            return 0;
        if (!ipc_poll_wait(timed))
            return -EINTR;
    }
}

define_syscall(clock_gettime, int clk, struct timespec *ts)
{
    (void)clk;
    if (!user_writeable(ts, sizeof(*ts)))
        return -EFAULT;
    u64 ms = get_timestamp_ms();
    struct timespec value = {
        .tv_sec = ms / 1000,
        .tv_nsec = (ms % 1000) * 1000000,
    };
    return copyout(&thisproc()->pgdir, ts, &value, sizeof(value))
               ? -EFAULT : 0;
}

define_syscall(gettimeofday, struct timeval *tv, void *tz)
{
    (void)tz;
    if (!user_writeable(tv, sizeof(*tv)))
        return -EFAULT;
    u64 ms = get_timestamp_ms();
    struct timeval value = { .tv_sec = ms / 1000, .tv_usec = (ms % 1000) * 1000 };
    return copyout(&thisproc()->pgdir, tv, &value, sizeof(value))
               ? -EFAULT : 0;
}

define_syscall(fstat, int fd, struct stat *st)
{
    struct file *f = fd2file(fd);
    if (!f)
        return -EBADF;
    if (!user_writeable(st, sizeof(*st)))
        return -EFAULT;
    return file_stat(f, st);
}

int validate_at_dirfd(int dirfd, const char *path)
{
    if (*path == '/' || dirfd == AT_FDCWD)
        return 0;
    File *f = fd2file(dirfd);
    if (f == NULL)
        return -EBADF;
    if (f->type != FD_INODE)
        return -ENOTDIR;
    inodes.lock(f->ip);
    bool directory = f->ip->entry.type == INODE_DIRECTORY;
    inodes.unlock(f->ip);
    return directory ? 0 : -ENOTDIR;
}

define_syscall(pipe2, int pipefd[2], int flags)
{
    if (flags & ~(O_CLOEXEC | O_NONBLOCK))
        return -EINVAL;
    if (!user_writeable(pipefd, 2 * sizeof(int)))
        return -EFAULT;
    Proc *p = thisproc();
    int rfd = -1;
    int wfd = -1;
    for (int fd = 0; fd < NOFILE; fd++) {
        if (p->oftable.fd[fd] != NULL)
            continue;
        if (rfd < 0)
            rfd = fd;
        else {
            wfd = fd;
            break;
        }
    }
    /* Reserve the descriptor capacity before allocating pipe/file objects.
     * This makes EMFILE atomic and avoids constructing a pipe only to roll
     * back a partially installed endpoint. Same-process syscall concurrency
     * is not supported by this kernel, as with openat's reservation path. */
    if (rfd < 0 || wfd < 0)
        return -EMFILE;
    File *rf, *wf;
    int alloc_result = pipe_alloc(&rf, &wf);
    if (alloc_result != 0)
        return alloc_result;
    if (flags & O_NONBLOCK) {
        rf->flags |= O_NONBLOCK;
        wf->flags |= O_NONBLOCK;
    }
    p->oftable.fd[rfd] = rf;
    p->oftable.fdflags[rfd] = 0;
    p->oftable.fd[wfd] = wf;
    p->oftable.fdflags[wfd] = 0;
    if (flags & O_CLOEXEC) {
        thisproc()->oftable.fdflags[rfd] = FD_CLOEXEC;
        thisproc()->oftable.fdflags[wfd] = FD_CLOEXEC;
    }
    pipefd[0] = rfd;
    pipefd[1] = wfd;
    return 0;
}
