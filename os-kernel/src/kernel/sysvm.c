#include <errno.h>
#include <limits.h>
#include <sys/mman.h>

#include <aarch64/mmu.h>
#include <common/defines.h>
#include <common/list.h>
#include <common/string.h>
#include <fs/file.h>
#include <fs/cache.h>
#include <fs/inode.h>
#include <kernel/mem.h>
#include <kernel/paging.h>
#include <kernel/proc.h>
#include <kernel/sched.h>
#include <kernel/syscall.h>

static struct file *vm_fd2file(int fd)
{
    if (fd < 0 || fd >= NOFILE)
        return NULL;
    struct file *f = thisproc()->oftable.fd[fd];
    return f != NULL && f->ref > 0 ? f : NULL;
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

static bool range_free(Proc *p, u64 begin, u64 end)
{
    return !range_overlaps_sections(p, begin, end);
}

static bool range_replaceable(Proc *p, u64 begin, u64 end)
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
        if ((u64)offset > (u64)LLONG_MAX - size)
            return -EOVERFLOW;
        f = vm_fd2file(fd);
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
            if (!range_free(p, va, va + size))
                return -EEXIST;
        } else if (!range_replaceable(p, va, va + size)) {
            return -EINVAL;
        }
    } else {
        bool found = false;
        if ((u64)addr != 0) {
            u64 hint = PAGE_BASE((u64)addr);
            if (hint != 0 && hint < USER_TOP && size <= USER_TOP - hint &&
                range_free(p, hint, hint + size)) {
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
    if (!range_replaceable(p, va, va + length))
        return -EINVAL;
    int ret = unmap_range(&p->pgdir, va, va + length);
    return ret == -1 ? -EINVAL : ret;
}

define_syscall(mprotect, void *addr, size_t length, int prot)
{
    if (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC))
        return -EINVAL;
    unsigned vm_prot = ((prot & PROT_READ) ? VM_PROT_READ : 0) |
                       ((prot & PROT_WRITE) ? VM_PROT_WRITE : 0) |
                       ((prot & PROT_EXEC) ? VM_PROT_EXEC : 0);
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

#ifdef OS_LAB_FAULT_INJECTION
define_syscall(os_fault_inject, int kind, int successful_allocations)
{
    if ((kind != OS_FAULT_ALLOC_OBJECT && kind != OS_FAULT_ALLOC_PAGE &&
         kind != OS_FAULT_CACHE_CRASH_CUT) ||
        successful_allocations < -1)
        return -EINVAL;
    if (kind == OS_FAULT_CACHE_CRASH_CUT) {
        if (successful_allocations < 1)
            return -EINVAL;
        cache_crash_cut_arm(successful_allocations);
        return 0;
    }
    kalloc_fail_after(kind, successful_allocations);
    return 0;
}
#endif
