#include <common/sem.h>
#include <kernel/sched.h>
#include <common/list.h>

void init_sem(Semaphore *sem, int val)
{
    sem->val = val;
    init_spinlock(&sem->lock);
    init_list_node(&sem->sleeplist);
}

void _lock_sem(Semaphore *sem)
{
    acquire_spinlock(&sem->lock);
}

void _unlock_sem(Semaphore *sem)
{
    release_spinlock(&sem->lock);
}

bool _get_sem(Semaphore *sem)
{
    bool ret = false;
    if (sem->val > 0) {
        sem->val--;
        ret = true;
    }
    return ret;
}

int _query_sem(Semaphore *sem)
{
    return sem->val;
}

int get_all_sem(Semaphore *sem)
{
    int ret = 0;
    _lock_sem(sem);
    if (sem->val > 0) {
        ret = sem->val;
        sem->val = 0;
    }
    _unlock_sem(sem);
    return ret;
}

bool _wait_sem(Semaphore *sem, bool alertable)
{
    if (--sem->val >= 0) {
        release_spinlock(&sem->lock);
        return true;
    }
    /* A sleeping process can be on only one semaphore queue. Its own slot
     * survives the context switch, including waits during allocation failure. */
    Proc *proc = thisproc();
    WaitData *wait = &proc->sem_wait;
    wait->proc = proc;
    wait->up = false;
    _insert_into_list(&sem->sleeplist, &wait->slnode);
    acquire_sched_lock();
    release_spinlock(&sem->lock);
    sched(alertable ? SLEEPING : DEEPSLEEPING);
    acquire_spinlock(&sem->lock); // also the lock for waitdata
    if (!wait->up) // wakeup by other sources
    {
        ASSERT(++sem->val <= 0);
        _detach_from_list(&wait->slnode);
    }
    bool ret = wait->up;
    release_spinlock(&sem->lock);
    return ret;
}

void _post_sem(Semaphore *sem)
{
    if (++sem->val <= 0) {
        ASSERT(!_empty_list(&sem->sleeplist));
        auto wait = container_of(sem->sleeplist.prev, WaitData, slnode);
        wait->up = true;
        _detach_from_list(&wait->slnode);
        activate_proc(wait->proc);
    }
}

/* Broadcast a condition change to all current waiters, retaining at most one
 * token when the event races ahead of the next waiter. */
void post_sem_all_once(Semaphore *sem)
{
    _lock_sem(sem);
    if (sem->val < 0) {
        do {
            _post_sem(sem);
        } while (sem->val < 0);
    } else {
        sem->val = 1;
    }
    _unlock_sem(sem);
}
