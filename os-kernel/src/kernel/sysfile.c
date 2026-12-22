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

define_syscall(ioctl, int fd, u64 request)
{
    // 0x5413 is TIOCGWINSZ (I/O Control to Get the WINdow SIZe, a magic request
    // to get the stdin terminal size) in our implementation. Just ignore it.
    ASSERT(request == 0x5413);
    (void)fd;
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
        f->flags = (f->flags & ~(O_APPEND | O_NONBLOCK | O_SYNC | O_DSYNC)) |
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
    if (nfds == 0)
        return 0;
    if (nfds > USER_TOP / sizeof(struct pollfd) ||
        !user_writeable(fds, sizeof(struct pollfd) * nfds))
        return -1;
    int nready = 0;
    for (unsigned long i = 0; i < nfds; i++) {
        struct file *f = fd2file(fds[i].fd);
        fds[i].revents = 0;
        if (f == NULL) {
            fds[i].revents = 0x0020;
            nready++;
            continue;
        }
        /* Console input is interrupt-driven: poll POLLIN readiness by
         * checking the console ring buffer; everything else is always
         * ready for reading/writing. */
    if (f->type == FD_INODE && f->ip != NULL &&
            f->ip->entry.type == INODE_DEVICE &&
            f->ip->entry.major == 1) {
            if (f->readable && (fds[i].events & 0x0001) &&
                console_buffered() > 0) {
                fds[i].revents |= 0x0001; /* POLLIN */
            }
            if (f->writable && (fds[i].events & 0x0004)) {
                fds[i].revents |= 0x0004; /* POLLOUT */
            }
        } else if (f->type == FD_PIPE) {
            Pipe *pi = f->pipe;
            acquire_spinlock(&pi->lock);
            if (f->readable && (fds[i].events & 0x0001) &&
                pi->nwrite != pi->nread)
                fds[i].revents |= 0x0001;
            if (f->readable && !pi->writeopen)
                fds[i].revents |= 0x0010;
            if (f->writable && (fds[i].events & 0x0004) && pi->readopen &&
                pi->nwrite - pi->nread < PIPE_SIZE)
                fds[i].revents |= 0x0004;
            if (f->writable && !pi->readopen)
                fds[i].revents |= 0x0008;
            release_spinlock(&pi->lock);
        } else {
            if (f->readable && (fds[i].events & 0x0001))
                fds[i].revents |= 0x0001;
            if (f->writable && (fds[i].events & 0x0004))
                fds[i].revents |= 0x0004;
        }
        if (fds[i].revents != 0)
            nready++;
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
    File *rf, *wf;
    int alloc_result = pipe_alloc(&rf, &wf);
    if (alloc_result != 0)
        return alloc_result;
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
