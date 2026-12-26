#include <kernel/mem.h>
#include <kernel/sched.h>
#include <kernel/pt.h>
#include <kernel/proc.h>
#include <kernel/printk.h>
#include <fs/pipe.h>
#include <common/string.h>
#include <errno.h>
#include <fcntl.h>

void init_pipe(Pipe *pi)
{
    init_spinlock(&pi->lock);
    init_sem(&pi->wlock, 0);
    init_sem(&pi->rlock, 0);
    pi->nread = 0;
    pi->nwrite = 0;
    pi->readopen = 1;
    pi->writeopen = 1;
}

void init_read_pipe(File *readp, Pipe *pipe)
{
    readp->type = FD_PIPE;
    readp->readable = true;
    readp->writable = false;
    readp->flags = O_RDONLY;
    readp->pipe = pipe;
}

void init_write_pipe(File *writep, Pipe *pipe)
{
    writep->type = FD_PIPE;
    writep->readable = false;
    writep->writable = true;
    writep->flags = O_WRONLY;
    writep->pipe = pipe;
}

int pipe_alloc(File **f0, File **f1)
{
    Pipe *pi = kalloc(sizeof(Pipe));
    if (pi == NULL)
        return -1;
    init_pipe(pi);

    *f0 = file_alloc();
    *f1 = file_alloc();
    if (*f0 == NULL || *f1 == NULL) {
        if (*f0)
            file_close(*f0);
        if (*f1)
            file_close(*f1);
        kfree(pi);
        return -1;
    }

    init_read_pipe(*f0, pi);
    init_write_pipe(*f1, pi);
    return 0;
}

void pipe_close(Pipe *pi, int writable)
{
    acquire_spinlock(&pi->lock);
    if (writable)
        pi->writeopen = 0;
    else
        pi->readopen = 0;

    if (pi->readopen == 0 && pi->writeopen == 0) {
        release_spinlock(&pi->lock);
        kfree(pi);
        return;
    }
    // Every waiter must recheck readopen/writeopen after waking.
    post_all_sem(&pi->rlock);
    post_all_sem(&pi->wlock);
    release_spinlock(&pi->lock);
}

int pipe_write(Pipe *pi, u64 addr, int n, bool nonblock)
{
    if (n < 0)
        return -EINVAL;
    if (n == 0)
        return 0;

    /* Small writes wait for the entire record. Larger ones can make partial
     * progress. The syscall has already faulted in the source buffer. */
    usize need = n <= PIPE_SIZE ? (usize)n : 1;
    int written = 0;
    while (written < n) {
        acquire_spinlock(&pi->lock);
        while (pi->readopen && PIPE_SIZE - (pi->nwrite - pi->nread) < need) {
            if (nonblock) {
                release_spinlock(&pi->lock);
                return written > 0 ? written : -EAGAIN;
            }
            if (!wait_sem_unlock(&pi->wlock, &pi->lock))
                return written > 0 ? written : -EINTR;
            acquire_spinlock(&pi->lock);
        }
        if (!pi->readopen) {
            release_spinlock(&pi->lock);
            return written > 0 ? written : -EPIPE;
        }

        usize room = PIPE_SIZE - (pi->nwrite - pi->nread);
        usize chunk = MIN(room, (usize)(n - written));
        usize pos = pi->nwrite % PIPE_SIZE;
        usize first = MIN(chunk, PIPE_SIZE - pos);
        struct pgdir *pd = &thisproc()->pgdir;
        if (copyin(pd, pi->data + pos, (void *)(addr + written), first) ||
            copyin(pd, pi->data, (void *)(addr + written + first), chunk - first)) {
            release_spinlock(&pi->lock);
            return written > 0 ? written : -EFAULT;
        }
        pi->nwrite += chunk;
        written += chunk;
        post_all_sem(&pi->rlock);
        release_spinlock(&pi->lock);
    }
    return written;
}

int pipe_read(Pipe *pi, u64 addr, int n, bool nonblock)
{
    if (n < 0)
        return -EINVAL;
    if (n == 0)
        return 0;
    acquire_spinlock(&pi->lock);
    while (pi->nwrite == pi->nread && pi->writeopen) {
        if (nonblock) {
            release_spinlock(&pi->lock);
            return -EAGAIN;
        }
        if (!wait_sem_unlock(&pi->rlock, &pi->lock))
            return -EINTR;
        acquire_spinlock(&pi->lock);
    }
    /* Never wait for additional bytes after the first successful transfer. */
    usize count = MIN((usize)n, (usize)(pi->nwrite - pi->nread));
    usize pos = pi->nread % PIPE_SIZE;
    usize first = MIN(count, PIPE_SIZE - pos);
    struct pgdir *pd = &thisproc()->pgdir;
    if (copyout(pd, (void *)addr, pi->data + pos, first) ||
        copyout(pd, (void *)(addr + first), pi->data, count - first)) {
        release_spinlock(&pi->lock);
        return -EFAULT;
    }
    pi->nread += count;
    if (count)
        post_all_sem(&pi->wlock);
    release_spinlock(&pi->lock);
    return count;
}
