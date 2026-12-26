//
// File-system system calls implementation.
// Mostly argument checking, since we don't trust
// user code, and calls into file.c and fs.c.
//

#include <fcntl.h>
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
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

static void fdalloc_abort(int fd, File *f)
{
    Proc *p = thisproc();
    ASSERT(p->oftable.fd[fd] == f);
    p->oftable.fd[fd] = NULL;
    p->oftable.fdflags[fd] = 0;
    file_close(f);
}

define_syscall(ioctl, int fd, u64 request, void *arg)
{
    File *f = fd2file(fd);
    if (!f)
        return -EBADF;
    if (request != TIOCGWINSZ || f->type != FD_INODE ||
        f->ip->entry.type != INODE_DEVICE || f->ip->entry.major != 1)
        return -ENOTTY;
    struct winsize ws = { .ws_row = 24, .ws_col = 80 };
    return copyout(&thisproc()->pgdir, arg, &ws, sizeof(ws)) ? -EFAULT : 0;
}

/* Use the conflicting section's start as the next lower search ceiling.
 * MAP_FIXED and munmap may only replace user-created mappings. */
static struct section *mapping_conflict(Proc *p, u64 begin, u64 end, bool replace)
{
    _for_in_list(node, &p->pgdir.section_head) {
        struct section *s = container_of(node, struct section, stnode);
        if (s->begin < end && s->end > begin && !(replace && (s->flags & ST_MMAP)))
            return s;
    }
    return NULL;
}

define_syscall(mmap, void *addr, size_t length, int prot, int flags, int fd,
               off_t offset)
{
    const int allowed_flags = MAP_PRIVATE | MAP_SHARED | MAP_FIXED |
                              MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
    const int allowed_prot = PROT_READ | PROT_WRITE | PROT_EXEC;
    if (!length || offset < 0 || (offset & (PAGE_SIZE - 1)) != 0 ||
        ((flags & MAP_ANONYMOUS) && offset) ||
        (flags & ~allowed_flags) != 0 ||
        ((flags & MAP_PRIVATE) != 0) == ((flags & MAP_SHARED) != 0) ||
        (prot & ~allowed_prot) != 0 || prot == 0)
        return -EINVAL;
    if (length > USER_TOP || (u64)offset > LLONG_MAX - round_up(length, PAGE_SIZE))
        return -EOVERFLOW;
    u64 size = round_up(length, PAGE_SIZE);
    Proc *p = thisproc();
    struct file *f = NULL;
    if (!(flags & MAP_ANONYMOUS)) {
        f = fd2file(fd);
        if (f == NULL || f->type != FD_INODE)
            return -EBADF;
        if (!f->readable || ((flags & MAP_SHARED) && (prot & PROT_WRITE) && !f->writable))
            return -EACCES;
        if (f->ip->entry.type != INODE_REGULAR)
            return -ENODEV;
    }

    u64 va = PAGE_BASE(addr);
    bool replace = (flags & MAP_FIXED) && !(flags & MAP_FIXED_NOREPLACE);
    if (flags & (MAP_FIXED | MAP_FIXED_NOREPLACE)) {
        if ((u64)addr == 0 || ((u64)addr & (PAGE_SIZE - 1)) != 0)
            return -EINVAL;
        if (va >= USER_TOP || size > USER_TOP - va)
            return -ENOMEM;
        if (mapping_conflict(p, va, va + size, replace))
            return replace ? -EINVAL : -EEXIST;
    } else if (!va || va >= USER_TOP || size > USER_TOP - va ||
               mapping_conflict(p, va, va + size, false)) {
        u64 top = USER_TOP;
        for (;;) {
            if (top <= size)
                return -ENOMEM;
            va = top - size;
            struct section *s = mapping_conflict(p, va, top, false);
            if (!s)
                break;
            top = s->begin;
        }
    }

    struct section *sec = kalloc(sizeof(*sec));
    if (sec == NULL)
        return -ENOMEM;
    memset(sec, 0, sizeof(*sec));
    sec->begin = va;
    sec->end = va + size;
    sec->length = (u64)length;
    sec->flags = ST_MMAP | (f ? ST_FILE : ST_ANON);
    if (!(prot & PROT_WRITE))
        sec->flags |= ST_RO;
    if (prot & PROT_EXEC)
        sec->flags |= ST_EXEC;
    if (flags & MAP_SHARED)
        sec->flags |= ST_SHARED;
    if (f != NULL) {
        sec->fp = file_dup(f);
        sec->offset = (u64)offset;
    } else if (flags & MAP_SHARED) {
        sec->anon = kalloc(sizeof(*sec->anon));
        if (!sec->anon) {
            kfree(sec);
            return -ENOMEM;
        }
        init_rc(&sec->anon->refs);
        increment_rc(&sec->anon->refs);
        init_pgdir(&sec->anon->frames);
    }

    if (replace && unmap_range(&p->pgdir, va, va + size) != 0) {
        free_section(sec);
        return -ENOMEM;
    }
    _insert_into_list(&p->pgdir.section_head, &sec->stnode);
    return va;
}

define_syscall(munmap, void *addr, size_t length)
{
    u64 va = (u64)addr;
    if (length == 0 || va == 0 || (va & (PAGE_SIZE - 1)) != 0 ||
        va >= USER_TOP || length > USER_TOP - va)
        return -EINVAL;
    if (mapping_conflict(thisproc(), va, va + length, true))
        return -EINVAL;
    return unmap_range(&thisproc()->pgdir, va, va + length) ? -ENOMEM : 0;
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

define_syscall(pread64, int fd, char *buffer, usize count, i64 offset)
{
    File *f = fd2file(fd);
    if (!f || !f->readable)
        return -EBADF;
    if (offset < 0 || count > LONG_MAX)
        return -EINVAL;
    if (count && !user_writeable(buffer, count))
        return -EFAULT;
    return file_pread(f, buffer, count, offset);
}

define_syscall(pwrite64, int fd, char *buffer, usize count, i64 offset)
{
    File *f = fd2file(fd);
    if (!f || !f->writable)
        return -EBADF;
    if (offset < 0 || count > LONG_MAX)
        return -EINVAL;
    if (count && !user_readable(buffer, count))
        return -EFAULT;
    return file_pwrite(f, buffer, count, offset);
}

define_syscall(getdents64, int fd, char *buffer, unsigned int count)
{
    File *f = fd2file(fd);
    if (f == NULL)
        return -EBADF;
    if (f->type != FD_INODE)
        return -ENOTDIR;
    if (count && !user_writeable(buffer, count))
        return -EFAULT;
    return file_getdents64(f, buffer, count);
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
    Proc *p = thisproc();
    if (fd < 0 || fd >= NOFILE || p->oftable.fd[fd] == NULL)
        return -EBADF;
    struct file *f = p->oftable.fd[fd];
    p->oftable.fd[fd] = NULL;
    p->oftable.fdflags[fd] = 0;
    file_close(f);
    return 0;
}

define_syscall(fcntl, int fd, int cmd, int arg)
{
    Proc *p = thisproc();
    if (fd < 0 || fd >= NOFILE)
        return -EBADF;
    struct file *f = fd2file(fd);
    if (!f)
        return -EBADF;

    switch (cmd) {
    case F_GETFD:
        return p->oftable.fdflags[fd];
    case F_SETFD:
        p->oftable.fdflags[fd] = arg & FD_CLOEXEC;
        return 0;
    case F_GETFL:
        return __atomic_load_n(&f->flags, __ATOMIC_RELAXED);
    case F_SETFL:
        __atomic_store_n(&f->flags,
            (__atomic_load_n(&f->flags, __ATOMIC_RELAXED) & ~(O_APPEND | O_NONBLOCK)) |
            (arg & (O_APPEND | O_NONBLOCK)), __ATOMIC_RELAXED);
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
    if (f->ip->entry.type == INODE_DEVICE)
        return -ESPIPE;
    if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END)
        return -EINVAL;

    /* Serialize SEEK_CUR with the full transfer, including multi-chunk writes. */
    unalertable_acquire_sleeplock(&f->ip->io_lock);
    inodes.lock(f->ip);
    u64 base = whence == SEEK_CUR ? f->off :
               whence == SEEK_END ? f->ip->entry.num_bytes : 0;
    long pos;
    if (base > LONG_MAX || __builtin_add_overflow((long)base, offset, &pos))
        pos = -EOVERFLOW;
    else if (pos < 0)
        pos = -EINVAL;
    else
        f->off = pos;
    inodes.unlock(f->ip);
    release_sleeplock(&f->ip->io_lock);
    return pos;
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
            fds[i].revents = 0x0020; /* POLLNVAL */
            nready++;
            continue;
        }
        /* Console input is interrupt-driven: poll POLLIN readiness by
         * checking the console ring buffer; everything else is always
         * ready for reading/writing. */
        if (f->type == FD_INODE && f->ip != NULL &&
            f->ip->entry.type == INODE_DEVICE &&
            f->ip->entry.major == 1) {
            if (f->readable && (fds[i].events & 0x001) &&
                console_buffered() > 0)
                fds[i].revents |= 0x0001; /* POLLIN */
            if (f->writable && (fds[i].events & 0x004))
                fds[i].revents |= 0x0004; /* POLLOUT */
        } else if (f->type == FD_PIPE) {
            Pipe *pi = f->pipe;
            acquire_spinlock(&pi->lock);
            if (f->readable && (fds[i].events & 0x001) &&
                pi->nwrite != pi->nread)
                fds[i].revents |= 0x0001; /* POLLIN */
            if (f->readable && !pi->writeopen)
                fds[i].revents |= 0x0010; /* POLLHUP */
            if (f->writable && (fds[i].events & 0x004) && pi->readopen &&
                pi->nwrite - pi->nread < PIPE_SIZE)
                fds[i].revents |= 0x0004; /* POLLOUT */
            if (f->writable && !pi->readopen)
                fds[i].revents |= 0x0008; /* POLLERR */
            release_spinlock(&pi->lock);
        } else {
            if (f->readable && (fds[i].events & 0x001))
                fds[i].revents |= 0x0001;
            if (f->writable && (fds[i].events & 0x004))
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

static int copy_path(const char *path, char *buf, usize size);

static int resize_locked_inode(OpContext *ctx, Inode *ip, usize size)
{
    usize old_size = ip->entry.num_bytes;
    int result = inodes.resize(ctx, ip, size);
    if (result == 0 && old_size != size) {
        /* Existing shared aliases must not retain bytes which a subsequent
         * growth would expose again. Sparse holes remain zero on fault-in. */
        if (size > old_size)
            shared_page_write(ip, old_size, NULL, size - old_size);
        else
            shared_page_write(ip, size, NULL, INODE_MAX_BYTES - size);
    }
    return result;
}

static int resize_inode(Inode *ip, usize size)
{
    if (block_device_failed())
        return -EIO;
    unalertable_acquire_sleeplock(&ip->io_lock);
    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.lock(ip);
    int result = resize_locked_inode(&ctx, ip, size);
    inodes.unlock(ip);
    bcache.end_op(&ctx);
    release_sleeplock(&ip->io_lock);
    if (result == 0 && block_device_failed())
        return -EIO;
    return result;
}

define_syscall(ftruncate, int fd, long length)
{
    File *f = fd2file(fd);
    if (!f)
        return -EBADF;
    if (length < 0)
        return -EINVAL;
    if (f->type != FD_INODE)
        return -EINVAL;
    inodes.lock(f->ip);
    bool regular = f->ip->entry.type == INODE_REGULAR;
    inodes.unlock(f->ip);
    if (!regular)
        return -EINVAL;
    if (!f->writable)
        return -EBADF;
    return resize_inode(f->ip, (usize)length);
}

define_syscall(truncate, const char *path, long length)
{
    if (length < 0)
        return -EINVAL;
    char kpath[256];
    int error = copy_path(path, kpath, sizeof(kpath));
    if (error)
        return error;
    if (block_device_failed())
        return -EIO;

    OpContext lookup_ctx;
    bcache.begin_op(&lookup_ctx);
    Inode *ip = namei(kpath, &lookup_ctx);
    if (ip == NULL) {
        bcache.end_op(&lookup_ctx);
        return -ENOENT;
    }
    inodes.unlock(ip);
    bcache.end_op(&lookup_ctx);

    unalertable_acquire_sleeplock(&ip->io_lock);
    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.lock(ip);
    int result = ip->entry.type == INODE_REGULAR
                     ? resize_locked_inode(&ctx, ip, (usize)length)
                     : -EISDIR;
    inodes.unlock(ip);
    release_sleeplock(&ip->io_lock);
    inodes.put(&ctx, ip);
    bcache.end_op(&ctx);
    if (result == 0 && block_device_failed())
        return -EIO;
    return result;
}

static int sync_fd(int fd)
{
    File *f = fd2file(fd);
    if (!f)
        return -EBADF;
    if (f->type != FD_INODE)
        return -EINVAL;

    Inode *ip = f->ip;
    /* All completed write/pwrite calls have already checkpointed. Wait out
     * any current transfer, then flush shared mappings of this same inode. */
    unalertable_acquire_sleeplock(&ip->io_lock);
    inodes.lock(ip);
    bool regular = ip->entry.type == INODE_REGULAR;
    inodes.unlock(ip);
    int result = regular ? shared_pages_sync(ip) : -EINVAL;
    release_sleeplock(&ip->io_lock);
    return result;
}

define_syscall(fsync, int fd)
{
    return sync_fd(fd);
}

define_syscall(fdatasync, int fd)
{
    /* Data blocks and their inode/bitmap metadata share a log transaction. */
    return sync_fd(fd);
}

static int cwd_step(Inode *child, Inode **parent_out,
                    char name[FILE_NAME_MAX_LENGTH])
{
    DirEntry dotdot;
    inodes.lock(child);
    if (child->entry.type != INODE_DIRECTORY || !child->entry.num_links ||
        inodes.read(child, (u8 *)&dotdot, sizeof(DirEntry), sizeof(dotdot)) !=
            sizeof(dotdot)) {
        inodes.unlock(child);
        return -ENOENT;
    }
    inodes.unlock(child);
    if (!dotdot.inode_no || dotdot.inode_no == child->inode_no)
        return -ENOENT;

    Inode *parent = inodes.get(dotdot.inode_no);
    inodes.lock(parent);
    if (parent->entry.type != INODE_DIRECTORY || !parent->entry.num_links) {
        inodes.unlock(parent);
        inodes.put(NULL, parent);
        return -ENOENT;
    }

    DirEntry entry;
    bool found = false;
    for (usize offset = 2 * sizeof(entry); offset < parent->entry.num_bytes;
         offset += sizeof(entry)) {
        if (inodes.read(parent, (u8 *)&entry, offset, sizeof(entry)) !=
            sizeof(entry)) {
            inodes.unlock(parent);
            inodes.put(NULL, parent);
            return -EIO;
        }
        if (entry.inode_no == child->inode_no) {
            memcpy(name, entry.name, sizeof(entry.name));
            found = true;
            break;
        }
    }
    inodes.unlock(parent);
    if (!found) {
        inodes.put(NULL, parent);
        return -ENOENT;
    }
    *parent_out = parent;
    return 0;
}

define_syscall(getcwd, char *buffer, usize size)
{
    if (!buffer)
        return -EFAULT;
    if (!size)
        return -EINVAL;

    usize needed = 1;
    Inode *current = inodes.share(thisproc()->cwd);
    for (usize depth = 0; current->inode_no != ROOT_INODE_NO; depth++) {
        if (depth >= 256) {
            inodes.put(NULL, current);
            return -ENOENT;
        }
        char name[FILE_NAME_MAX_LENGTH] = {0};
        Inode *parent;
        int result = cwd_step(current, &parent, name);
        inodes.put(NULL, current);
        if (result)
            return result;
        usize len = 0;
        while (len < sizeof(name) && name[len])
            len++;
        if (!len || len == sizeof(name)) {
            inodes.put(NULL, parent);
            return -EIO;
        }
        needed += len + 1;
        current = parent;
    }
    inodes.put(NULL, current);

    if (needed == 1)
        needed = 2;
    if (size < needed)
        return -ERANGE;
    if (!user_writeable(buffer, needed))
        return -EFAULT;

    usize pos = needed - 1;
    buffer[pos] = 0;
    current = inodes.share(thisproc()->cwd);
    if (current->inode_no == ROOT_INODE_NO) {
        buffer[0] = '/';
        inodes.put(NULL, current);
        return needed;
    }
    for (usize depth = 0; current->inode_no != ROOT_INODE_NO; depth++) {
        if (depth >= 256) {
            inodes.put(NULL, current);
            return -ENOENT;
        }
        char name[FILE_NAME_MAX_LENGTH] = {0};
        Inode *parent;
        int result = cwd_step(current, &parent, name);
        inodes.put(NULL, current);
        if (result)
            return result;
        usize len = 0;
        while (len < sizeof(name) && name[len])
            len++;
        if (!len || len == sizeof(name) || pos < len + 1) {
            inodes.put(NULL, parent);
            return -EIO;
        }
        pos -= len;
        memcpy(buffer + pos, name, len);
        buffer[--pos] = '/';
        current = parent;
    }
    inodes.put(NULL, current);
    return needed;
}

static Inode *at_base(int dirfd, const char *path);
static int validate_at_dirfd(int dirfd, const char *path)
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

define_syscall(newfstatat, int dirfd, const char *path, struct stat *st,
               int flags)
{
    char kpath[256];
    if (copy_path(path, kpath, sizeof(kpath)) != 0 || !user_writeable(st, sizeof(*st)))
        return -EFAULT;
    if (flags & ~AT_SYMLINK_NOFOLLOW)
        return -EINVAL;
    int dirfd_result = validate_at_dirfd(dirfd, kpath);
    if (dirfd_result != 0)
        return dirfd_result;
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
    /* Copy once, including the NUL, so a shared user mapping cannot change
     * the terminator between a length check and the actual copy. */
    for (usize i = 0; i < size; i++) {
        if (!user_readable(path + i, 1))
            return -EFAULT;
        buf[i] = path[i];
        if (!buf[i])
            return 0;
    }
    return -ENAMETOOLONG;
}

static int copy_statfs(struct statfs *out)
{
    const SuperBlock *sb = get_super_block();
    usize blocks, slots;
    if (!cache_free_space(&blocks, &slots))
        return -ENOMEM;
    if (block_device_failed())
        return -EIO;
    struct statfs st = {
        .f_type = 0x4f534c42, /* OSLB, the course filesystem */
        .f_bsize = BLOCK_SIZE,
        .f_blocks = sb->num_data_blocks,
        .f_bfree = blocks,
        .f_bavail = blocks,
        .f_files = sb->num_inodes - 1, /* slot zero cannot be allocated */
        .f_ffree = slots,
        .f_fsid = {{1, 0}}, /* same single mount as stati().st_dev */
        .f_namelen = FILE_NAME_MAX_LENGTH - 1,
        .f_frsize = BLOCK_SIZE,
    };
    memcpy(out, &st, sizeof(st));
    return 0;
}

define_syscall(statfs, const char *path, struct statfs *out)
{
    char kpath[256];
    int error = copy_path(path, kpath, sizeof(kpath));
    if (error)
        return error;
    if (!user_writeable(out, sizeof(*out)))
        return -EFAULT;
    if (block_device_failed())
        return -EIO;
    OpContext ctx;
    bcache.begin_op(&ctx);
    error = inode_path_check(kpath, &ctx);
    bcache.end_op(&ctx);
    if (block_device_failed())
        return -EIO;
    return error ? error : copy_statfs(out);
}

define_syscall(fstatfs, int fd, struct statfs *out)
{
    File *f = fd2file(fd);
    if (!f)
        return -EBADF;
    if (f->type != FD_INODE)
        return -EINVAL;
    if (!user_writeable(out, sizeof(*out)))
        return -EFAULT;
    return copy_statfs(out);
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
    if (block_device_failed())
        return -EIO;
    if (flag & ~AT_REMOVEDIR)
        return -EINVAL;
    char kpath[256];
    if (copy_path(path, kpath, sizeof(kpath)) != 0)
        return -EFAULT;
    int dirfd_result = validate_at_dirfd(fd, kpath);
    if (dirfd_result != 0)
        return dirfd_result;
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
        /* An empty directory loses both its parent entry and its own '.'.
         * An open directory stream keeps the inode alive until last close. */
        ip->entry.num_links = 0;
    } else {
        ip->entry.num_links--;
    }
    inodes.unlock(dp);
    inodes.put(&ctx, dp);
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

define_syscall(linkat, int olddirfd, const char *oldpath, int newdirfd,
               const char *newpath, int flags)
{
    if (block_device_failed())
        return -EIO;
    /* There are no symbolic links in this filesystem, so no linkat flag is
     * currently meaningful. Do not silently accept a future flag. */
    if (flags != 0)
        return -EINVAL;

    char oldkpath[256];
    char newkpath[256];
    if (copy_path(oldpath, oldkpath, sizeof(oldkpath)) != 0 ||
        copy_path(newpath, newkpath, sizeof(newkpath)) != 0)
        return -EFAULT;

    int result = validate_at_dirfd(olddirfd, oldkpath);
    if (result != 0)
        return result;
    result = validate_at_dirfd(newdirfd, newkpath);
    if (result != 0)
        return result;

    OpContext ctx;
    bcache.begin_op(&ctx);

    Inode *oldbase = at_base(olddirfd, oldkpath);
    if (oldbase == NULL && oldkpath[0] != '/' && olddirfd != AT_FDCWD) {
        bcache.end_op(&ctx);
        return -EBADF;
    }
    Inode *src = namei_at(oldbase, oldkpath, &ctx);
    if (src == NULL) {
        bcache.end_op(&ctx);
        return -ENOENT;
    }
    /* namei_at returns a locked inode. Keep its reference while finding the
     * target parent, then lock both in the parent -> source order. */
    inodes.unlock(src);

    /* Reject directory sources before resolving the target parent. In
     * particular, link(".", "name") has the root inode as both source and
     * parent; delaying this check would try to acquire the same sleep lock
     * twice. */
    inodes.lock(src);
    if (src->entry.type == INODE_DIRECTORY) {
        inodes.unlock(src);
        inodes.put(&ctx, src);
        bcache.end_op(&ctx);
        return -EISDIR;
    }
    inodes.unlock(src);

    Inode *newbase = at_base(newdirfd, newkpath);
    if (newbase == NULL && newkpath[0] != '/' && newdirfd != AT_FDCWD) {
        inodes.put(&ctx, src);
        bcache.end_op(&ctx);
        return -EBADF;
    }
    char name[FILE_NAME_MAX_LENGTH];
    Inode *dp = nameiparent_at(newbase, newkpath, name, &ctx);
    if (dp == NULL) {
        inodes.put(&ctx, src);
        bcache.end_op(&ctx);
        return -ENOENT;
    }
    if (strncmp(name, ".", FILE_NAME_MAX_LENGTH) == 0 ||
        strncmp(name, "..", FILE_NAME_MAX_LENGTH) == 0) {
        result = -EINVAL;
        goto link_fail_parent;
    }
    if (name[0] == 0) {
        result = -ENAMETOOLONG;
        goto link_fail_parent;
    }

    inodes.lock(src);
    if (src->entry.type == INODE_DIRECTORY) {
        result = -EISDIR;
        goto link_fail_source;
    }
    if (src->entry.num_links == 0) {
        result = -ENOENT;
        goto link_fail_source;
    }
    if (src->entry.num_links == USHRT_MAX) {
        result = -EMLINK;
        goto link_fail_source;
    }
    if (inodes.lookup(dp, name, NULL) != 0) {
        result = -EEXIST;
        goto link_fail_source;
    }
    if (inodes.insert(&ctx, dp, name, src->inode_no) == (usize)-1) {
        result = -ENOSPC;
        goto link_fail_source;
    }
    src->entry.num_links++;
    inodes.sync(&ctx, src, true);
    inodes.unlock(src);
    inodes.put(&ctx, src);
    inodes.unlock(dp);
    inodes.put(&ctx, dp);
    bcache.end_op(&ctx);
    return 0;

link_fail_source:
    inodes.unlock(src);
link_fail_parent:
    inodes.put(&ctx, src);
    inodes.unlock(dp);
    inodes.put(&ctx, dp);
    bcache.end_op(&ctx);
    return result;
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
/* Return a locked inode for a new or existing name. Only nonexclusive open
 * accepts the latter. All failures leave the directory and inode count intact. */
static Inode *create_at(Inode *base, const char *path, short type, short major,
                        short minor, OpContext *ctx, int *status)
{
    *status = -ENOENT;
    char name[FILE_NAME_MAX_LENGTH + 1];
    Inode *dp = nameiparent_at(base, path, name, ctx);
    if (dp == NULL || !dp->entry.num_links || name[0] == 0) {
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
        inodes.unlock(dp);
        inodes.put(ctx, dp);
        inodes.lock(ip);
        *status = -EEXIST;
        return ip;
    }

    *status = -ENOSPC;
    usize ino = inode_try_alloc(ctx, type);
    if (!ino) {
        inodes.unlock(dp);
        inodes.put(ctx, dp);
        return NULL;
    }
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
    *status = 0;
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
    int status;
    return create_at(NULL, path, type, major, minor, ctx, &status);
}

define_syscall(openat, int dirfd, const char *path, int omode)
{
    if ((omode & (O_CREAT | O_TRUNC)) && block_device_failed())
        return -EIO;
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
                    O_NOCTTY | O_LARGEFILE | O_SYNC | O_DSYNC;
    if (omode & ~supported)
        return -EINVAL;
    if ((omode & O_EXCL) && !(omode & O_CREAT))
        return -EINVAL;
    if ((omode & O_CREAT) && (omode & O_DIRECTORY))
        return -EINVAL;
    int dirfd_result = validate_at_dirfd(dirfd, kpath);
    if (dirfd_result != 0)
        return dirfd_result;

    File *f = file_alloc();
    if (f == NULL)
        return -ENFILE;
    int fd = fdalloc(f);
    if (fd < 0) {
        file_close(f);
        return -EMFILE;
    }

    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *base = at_base(dirfd, kpath);
    if (base == NULL && kpath[0] != '/' && dirfd != AT_FDCWD) {
        bcache.end_op(&ctx);
        fdalloc_abort(fd, f);
        return -EBADF;
    }

    Inode *ip;
    int status;
    if (omode & O_CREAT) {
        ip = create_at(base, kpath, INODE_REGULAR, 0, 0, &ctx, &status);
        if (ip == NULL) {
            bcache.end_op(&ctx);
            fdalloc_abort(fd, f);
            return status;
        }
        if ((omode & O_EXCL) && status == -EEXIST) {
            inodes.unlock(ip);
            inodes.put(&ctx, ip);
            bcache.end_op(&ctx);
            fdalloc_abort(fd, f);
            return -EEXIST;
        }
    } else {
        ip = namei_at(base, kpath, &ctx);
        if (ip == NULL) {
            bcache.end_op(&ctx);
            fdalloc_abort(fd, f);
            return -ENOENT;
        }
    }

    /* Both namei_at() and create_at() return a locked inode. */
    if ((omode & O_DIRECTORY) && ip->entry.type != INODE_DIRECTORY) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
        fdalloc_abort(fd, f);
        return -ENOTDIR;
    }
    if (ip->entry.type == INODE_DIRECTORY && acc != O_RDONLY) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
        fdalloc_abort(fd, f);
        return -EISDIR;
    }
    bool truncate = (omode & O_TRUNC) && acc != O_RDONLY && ip->entry.type == INODE_REGULAR;
    inodes.unlock(ip);
    bcache.end_op(&ctx);

    f->type = FD_INODE;
    f->ip = ip;
    if (truncate) {
        status = resize_inode(ip, 0);
        if (status) {
            fdalloc_abort(fd, f);
            return status;
        }
    }
    f->off = 0;
    f->readable = acc != O_WRONLY;
    f->writable = acc == O_WRONLY || acc == O_RDWR;
    f->flags = omode & (O_ACCMODE | O_APPEND | O_NONBLOCK | O_SYNC | O_DSYNC);
    if (omode & O_CLOEXEC)
        thisproc()->oftable.fdflags[fd] = FD_CLOEXEC;
    return fd;
}

define_syscall(mkdirat, int dirfd, const char *path, int mode)
{
    if (block_device_failed())
        return -EIO;
    (void)mode; /* The teaching filesystem does not persist permissions. */
    char kpath[256];
    if (copy_path(path, kpath, sizeof(kpath)) != 0)
        return -EFAULT;
    int dirfd_result = validate_at_dirfd(dirfd, kpath);
    if (dirfd_result != 0)
        return dirfd_result;
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *base = at_base(dirfd, kpath);
    if (base == NULL && kpath[0] != '/' && dirfd != AT_FDCWD) {
        bcache.end_op(&ctx);
        return -EBADF;
    }
    int status;
    Inode *ip = create_at(base, kpath, INODE_DIRECTORY, 0, 0, &ctx, &status);
    if (ip) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
    }
    bcache.end_op(&ctx);
    return status;
}

define_syscall(mknodat, int dirfd, const char *path, mode_t mode, dev_t dev)
{
    if (block_device_failed())
        return -EIO;
    (void)mode; /* Device major/minor fully describe this inode type. */
    char kpath[256];
    if (copy_path(path, kpath, sizeof(kpath)) != 0)
        return -EFAULT;
    int dirfd_result = validate_at_dirfd(dirfd, kpath);
    if (dirfd_result != 0)
        return dirfd_result;
    unsigned int ma = major(dev);
    unsigned int mi = minor(dev);
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *base = at_base(dirfd, kpath);
    if (base == NULL && kpath[0] != '/' && dirfd != AT_FDCWD) {
        bcache.end_op(&ctx);
        return -EBADF;
    }
    int status;
    Inode *ip = create_at(base, kpath, INODE_DEVICE, (short)ma, (short)mi,
                          &ctx, &status);
    if (ip) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
    }
    bcache.end_op(&ctx);
    return status;
}

define_syscall(chdir, const char *path)
{
    char kpath[256];
    int error = copy_path(path, kpath, sizeof(kpath));
    if (error)
        return error;
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *ip = namei(kpath, &ctx);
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
