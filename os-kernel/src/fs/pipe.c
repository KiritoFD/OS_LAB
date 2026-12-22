#include <kernel/mem.h>
#include <kernel/sched.h>
#include <kernel/pt.h>
#include <kernel/proc.h>
#include <kernel/printk.h>
#include <fs/pipe.h>
#include <common/string.h>
#include <errno.h>
#include <fcntl.h>

// copy `len` bytes from user address `va` into kernel buffer `p`.
static int pipe_copyin(u64 va, void *p, usize len) {
    u8 *dst = p;
    while (len > 0) {
        PTEntriesPtr pte = get_pte(&thisproc()->pgdir, va, false);
        if (pte == NULL || !(*pte & PTE_VALID))
            return -1;
        u8 *src = (u8 *)P2K(PTE_ADDRESS(*pte)) + (va & 0xfff);
        usize n = PAGE_SIZE - (va & 0xfff);
        if (n > len)
            n = len;
        memcpy(dst, src, n);
        dst += n;
        va += n;
        len -= n;
    }
    return 0;
}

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
        return -ENOMEM;
    init_pipe(pi);

    *f0 = file_alloc();
    *f1 = file_alloc();
    if (*f0 == NULL || *f1 == NULL) {
        if (*f0)
            file_close(*f0);
        if (*f1)
            file_close(*f1);
        kfree(pi);
        return -ENFILE;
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
    int written = 0;
    while (written < n) {
        char buf[PIPE_SIZE];
        acquire_spinlock(&pi->lock);
        while (pi->nwrite - pi->nread >= PIPE_SIZE && pi->readopen) {
            if (nonblock) {
                release_spinlock(&pi->lock);
                return written > 0 ? written : -EAGAIN;
            }
            release_spinlock(&pi->lock);
            if (!wait_sem(&pi->wlock)) {
                acquire_spinlock(&pi->lock);
                release_spinlock(&pi->lock);
                return written > 0 ? written : -EINTR;
            }
            acquire_spinlock(&pi->lock);
        }
        if (!pi->readopen) {
            release_spinlock(&pi->lock);
            return written > 0 ? written : -EPIPE;
        }

        usize room = PIPE_SIZE - (pi->nwrite - pi->nread);
        usize chunk = MIN(room, (usize)(n - written));
        release_spinlock(&pi->lock);
        if (pipe_copyin(addr + written, buf, chunk) != 0)
            return written > 0 ? written : -EFAULT;

        acquire_spinlock(&pi->lock);
        if (!pi->readopen) {
            release_spinlock(&pi->lock);
            return written > 0 ? written : -EPIPE;
        }
        /* Space may have shrunk while copying from userspace. */
        chunk = MIN(chunk, PIPE_SIZE - (pi->nwrite - pi->nread));
        for (usize i = 0; i < chunk; i++) {
            pi->data[pi->nwrite++ % PIPE_SIZE] = buf[i];
            post_sem(&pi->rlock);
        }
        written += chunk;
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
    int read = 0;
    while (read < n) {
        acquire_spinlock(&pi->lock);
        while (pi->nwrite == pi->nread && pi->writeopen) {
            if (nonblock) {
                release_spinlock(&pi->lock);
                return read > 0 ? read : -EAGAIN;
            }
            release_spinlock(&pi->lock);
            if (!wait_sem(&pi->rlock)) {
                acquire_spinlock(&pi->lock);
                release_spinlock(&pi->lock);
                return read > 0 ? read : -EINTR;
            }
            acquire_spinlock(&pi->lock);
        }
        if (pi->nwrite == pi->nread) {
            release_spinlock(&pi->lock);
            return read;
        }

        usize i = pi->nread % PIPE_SIZE;
        char ch = pi->data[i];
        /* Do not consume input when the destination is invalid. */
        if (copyout(&thisproc()->pgdir, (void *)(addr + read), &ch, 1) != 0) {
            release_spinlock(&pi->lock);
            return read > 0 ? read : -EFAULT;
        }
        pi->nread++;
        read++;
        post_sem(&pi->wlock);
        release_spinlock(&pi->lock);
    }
    return read;
}
