#include <kernel/mem.h>
#include <kernel/sched.h>
#include <kernel/proc.h>
#include <kernel/syscall.h>
#include <kernel/ipc.h>
#include <kernel/console.h>
#include <fs/pipe.h>
#include <common/os_stats.h>
#include <errno.h>
#include <fcntl.h>

static u64 pipes_live;
static u64 pipe_bytes_read;
static u64 pipe_bytes_written;
static u64 pipe_waits;

static int pipe_copyin(u64 va, void *dst, usize len)
{
    return copyin_prepared(&thisproc()->pgdir, dst, (void *)va, len);
}

void init_pipe(Pipe *pi)
{
    init_spinlock(&pi->lock);
    init_sleeplock(&pi->read_lock);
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
    Pipe *pi = kalloc(sizeof(*pi));
    if (pi == NULL)
        return -ENOMEM;
    pi->data = kalloc_page();
    if (pi->data == NULL) {
        kfree(pi);
        return -ENOMEM;
    }
    init_pipe(pi);

    *f0 = file_alloc();
    *f1 = file_alloc();
    if (*f0 == NULL || *f1 == NULL) {
        if (*f0 != NULL)
            file_close(*f0);
        if (*f1 != NULL)
            file_close(*f1);
        kfree_page(pi->data);
        kfree(pi);
        return -ENFILE;
    }

    init_read_pipe(*f0, pi);
    init_write_pipe(*f1, pi);
    __atomic_add_fetch(&pipes_live, 1, __ATOMIC_RELAXED);
    return 0;
}

void pipe_close(Pipe *pi, int writable)
{
    acquire_spinlock(&pi->lock);
    if (writable) {
        pi->writeopen = 0;
        post_sem_all_once(&pi->rlock);
    } else {
        pi->readopen = 0;
        post_sem_all_once(&pi->wlock);
    }
    bool release_pipe = pi->readopen == 0 && pi->writeopen == 0;
    if (release_pipe) {
        post_sem_all_once(&pi->rlock);
        post_sem_all_once(&pi->wlock);
    }
    ipc_poll_wake();
    release_spinlock(&pi->lock);

    if (release_pipe) {
        kfree_page(pi->data);
        kfree(pi);
        __atomic_sub_fetch(&pipes_live, 1, __ATOMIC_RELAXED);
    }
}

static int pipe_wait_for_space(Pipe *pi, usize need, bool nonblock,
                               int written)
{
    while (pi->readopen && PIPE_SIZE - (pi->nwrite - pi->nread) < need) {
        if (nonblock) {
            release_spinlock(&pi->lock);
            return written > 0 ? written : -EAGAIN;
        }
        __atomic_add_fetch(&pipe_waits, 1, __ATOMIC_RELAXED);
        if (!wait_sem_unlock(&pi->wlock, &pi->lock))
            return written > 0 ? written : -EINTR;
        acquire_spinlock(&pi->lock);
    }
    if (!pi->readopen) {
        release_spinlock(&pi->lock);
        return written > 0 ? written : -EPIPE;
    }
    return -1;
}

int pipe_write(Pipe *pi, u64 addr, int n, bool nonblock)
{
    if (n < 0)
        return -EINVAL;
    if (n == 0)
        return 0;

    char *buffer = kalloc_page();
    if (buffer == NULL)
        return -ENOMEM;
    int written = 0;
    bool atomic = (usize)n <= PIPE_ATOMIC_SIZE;
    usize atomic_len = atomic ? (usize)n : 0;
    if (atomic && pipe_copyin(addr, buffer, atomic_len) != 0) {
        kfree_page(buffer);
        return -EFAULT;
    }

    while (written < n) {
        usize remaining = (usize)(n - written);
        usize copied = atomic ? atomic_len :
                       MIN(remaining, (usize)PIPE_ATOMIC_SIZE);
        if (!atomic && pipe_copyin(addr + written, buffer, copied) != 0) {
            kfree_page(buffer);
            return written > 0 ? written : -EFAULT;
        }

        acquire_spinlock(&pi->lock);
        usize needed = atomic ? atomic_len : 1;
        int wait_result = pipe_wait_for_space(pi, needed, nonblock, written);
        if (wait_result != -1) {
            kfree_page(buffer);
            return wait_result;
        }

        usize room = PIPE_SIZE - (pi->nwrite - pi->nread);
        usize chunk = atomic ? atomic_len : MIN(copied, room);
        for (usize i = 0; i < chunk; i++)
            pi->data[pi->nwrite++ % PIPE_SIZE] = buffer[i];
        written += (int)chunk;
        __atomic_add_fetch(&pipe_bytes_written, chunk, __ATOMIC_RELAXED);
        post_sem_all_once(&pi->rlock);
        ipc_poll_wake();
        release_spinlock(&pi->lock);
        if (atomic)
            break;
    }

    kfree_page(buffer);
    return written;
}

int pipe_read(Pipe *pi, u64 addr, int n, bool nonblock)
{
    if (n < 0)
        return -EINVAL;
    if (n == 0)
        return 0;

    if (!acquire_sleeplock(&pi->read_lock))
        return -EINTR;

    char *buffer = kalloc_page();
    if (buffer == NULL) {
        release_sleeplock(&pi->read_lock);
        return -ENOMEM;
    }

    usize want = MIN((usize)n, (usize)PIPE_SIZE);
    if (!user_writeable((void *)addr, want)) {
        kfree_page(buffer);
        release_sleeplock(&pi->read_lock);
        return -EFAULT;
    }

    acquire_spinlock(&pi->lock);
    while (pi->nwrite == pi->nread && pi->writeopen) {
        if (nonblock) {
            release_spinlock(&pi->lock);
            kfree_page(buffer);
            release_sleeplock(&pi->read_lock);
            return -EAGAIN;
        }
        __atomic_add_fetch(&pipe_waits, 1, __ATOMIC_RELAXED);
        if (!wait_sem_unlock(&pi->rlock, &pi->lock)) {
            kfree_page(buffer);
            release_sleeplock(&pi->read_lock);
            return -EINTR;
        }
        acquire_spinlock(&pi->lock);
    }
    if (pi->nwrite == pi->nread) {
        release_spinlock(&pi->lock);
        kfree_page(buffer);
        release_sleeplock(&pi->read_lock);
        return 0;
    }

    usize available = pi->nwrite - pi->nread;
    usize count = MIN(want, available);
    for (usize i = 0; i < count; i++)
        buffer[i] = pi->data[(pi->nread + i) % PIPE_SIZE];
    release_spinlock(&pi->lock);
    /* The read serializer reserves this ring prefix while copyout may fault. */
    if (copyout_prepared(&thisproc()->pgdir, (void *)addr, buffer, count) != 0) {
        kfree_page(buffer);
        release_sleeplock(&pi->read_lock);
        return -EFAULT;
    }
    acquire_spinlock(&pi->lock);
    pi->nread += count;
    if (count) {
        post_sem_all_once(&pi->wlock);
        ipc_poll_wake();
    }
    release_spinlock(&pi->lock);
    release_sleeplock(&pi->read_lock);
    __atomic_add_fetch(&pipe_bytes_read, count, __ATOMIC_RELAXED);
    kfree_page(buffer);
    return (int)count;
}

void pipe_stats_fill(struct os_stats_v1 *stats)
{
    stats->pipes_live = __atomic_load_n(&pipes_live, __ATOMIC_RELAXED);
    stats->pipe_bytes_read =
            __atomic_load_n(&pipe_bytes_read, __ATOMIC_RELAXED);
    stats->pipe_bytes_written =
            __atomic_load_n(&pipe_bytes_written, __ATOMIC_RELAXED);
    stats->pipe_waits = __atomic_load_n(&pipe_waits, __ATOMIC_RELAXED);
}
