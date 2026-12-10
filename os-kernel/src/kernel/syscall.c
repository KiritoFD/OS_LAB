#include <kernel/syscall.h>
#include <kernel/sched.h>
#include <kernel/printk.h>
#include <common/sem.h>
#include <test/test.h>
#include <aarch64/intrinsic.h>
#include <kernel/paging.h>
#include <kernel/pt.h>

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
        context->x0 = -1;
        return;
    }
    u64 (*fn)(u64, u64, u64, u64, u64, u64) = syscall_table[id];
    context->x0 = fn(context->x0, context->x1, context->x2,
                     context->x3, context->x4, context->x5);
}

/** Check whether [start,start+size) lies in the user half and is mapped. */
bool user_readable(const void *start, usize size)
{
    u64 addr = (u64)start;
    if (addr == 0 || addr >= 0x0000800000000000ull ||
        size > 0x0000800000000000ull - addr)
        return false;
    Proc *p = thisproc();
    if (p == NULL || p->pgdir.pt == NULL)
        return false;
    for (u64 a = addr; a < addr + size; a += PAGE_SIZE) {
        PTEntriesPtr pte = get_pte(&p->pgdir, a, false);
        if (pte == NULL || !(*pte & PTE_VALID) || !(*pte & PTE_USER))
            return false;
    }
    return true;
}

bool user_writeable(const void *start, usize size)
{
    if (!user_readable(start, size))
        return false;
    Proc *p = thisproc();
    for (u64 a = (u64)start; a < (u64)start + size; a += PAGE_SIZE) {
        PTEntriesPtr pte = get_pte(&p->pgdir, a, false);
        if (pte == NULL || !(*pte & PTE_VALID))
            return false;
        /* Private writable pages are intentionally read-only in the PTE until
         * their first user write. Consult mapping metadata, not the COW bit. */
        if (!user_mapping_writable(&p->pgdir, a))
            return false;
    }
    return true;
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
