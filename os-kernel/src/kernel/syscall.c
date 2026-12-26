#include <errno.h>
#include <kernel/syscall.h>
#include <kernel/sched.h>
#include <kernel/printk.h>
#include <common/sem.h>
#include <test/test.h>
#include <kernel/paging.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"

void init_syscall()
{
    for (u64 *p = (u64 *)&early_init; p < (u64 *)&rest_init; p++)
        ((void (*)()) * p)();
}

void *syscall_table[NR_SYSCALL] = {
    [0 ... NR_SYSCALL - 1] = NULL,
    [SYS_myreport] = (void *)syscall_myreport,
};

void syscall_entry(UserContext *context)
{
    u64 id = context->x8;
    if (id >= NR_SYSCALL || syscall_table[id] == NULL) {
        printk("Unknown syscall %llu\n", id);
        context->x0 = -ENOSYS;
        return;
    }
    u64 (*fn)(u64, u64, u64, u64, u64, u64) = syscall_table[id];
    context->x0 = fn(context->x0, context->x1, context->x2,
                     context->x3, context->x4, context->x5);
}

/** Validate and fault in a user range before subsystem locks are acquired. */
bool user_readable(const void *start, usize size)
{
    Proc *p = thisproc();
    return p != NULL &&
           vm_prepare_user_range(&p->pgdir, (u64)start, size,
                                 VM_ACCESS_READ) == 0;
}

bool user_writeable(const void *start, usize size)
{
    Proc *p = thisproc();
    return p != NULL &&
           vm_prepare_user_range(&p->pgdir, (u64)start, size,
                                 VM_ACCESS_WRITE) == 0;
}

usize user_strlen(const char *str, usize maxlen)
{
    for (usize i = 0; i < maxlen; i++) {
        if (user_readable(&str[i], 1)) {
            if (str[i] == 0)
                return i + 1;
        } else
            return 0;
    }
    return 0;
}
