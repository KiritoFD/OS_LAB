#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>

#include <aarch64/mmu.h>
#include <common/defines.h>
#include <common/spinlock.h>
#include <common/string.h>
#include <fs/file.h>
#include <kernel/mem.h>
#include <kernel/paging.h>
#include <kernel/proc.h>
#include <kernel/sched.h>
#include <kernel/syscall.h>
#include <kernel/sysfile.h>

static u64 mmap_hint = 0x1000000 - 0x100000;
static SpinLock mmap_lock;

static bool range_overlaps_sections(Proc *p, u64 begin, u64 end)
{
    _for_in_list(node, &p->pgdir.section_head) {
        struct section *s = container_of(node, struct section, stnode);
        if (s->begin < end && s->end > begin)
            return true;
    }
    return false;
}

define_syscall(mmap, void *addr, int length, int prot, int flags, int fd,
               int offset)
{
    const int allowed_flags = MAP_PRIVATE | MAP_SHARED | MAP_FIXED |
                              MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
    const int allowed_prot = PROT_READ | PROT_WRITE | PROT_EXEC;
    if (length <= 0 || offset < 0 || (offset & (PAGE_SIZE - 1)) != 0 ||
        (flags & ~allowed_flags) != 0 ||
        ((flags & MAP_FIXED_NOREPLACE) && !(flags & MAP_FIXED)) ||
        ((flags & MAP_PRIVATE) != 0) == ((flags & MAP_SHARED) != 0) ||
        (prot & ~allowed_prot) != 0 || prot == 0)
        return -EINVAL;

    u64 size = ((u64)length + PAGE_SIZE - 1) & ~(u64)(PAGE_SIZE - 1);
    Proc *p = thisproc();
    File *f = NULL;
    if (!(flags & MAP_ANONYMOUS)) {
        f = fd2file(fd);
        if (f == NULL || f->type != FD_INODE)
            return -EBADF;
        if ((flags & MAP_SHARED) && (prot & PROT_WRITE) && !f->writable)
            return -EACCES;
        if ((u64)offset > USER_TOP || size > USER_TOP - (u64)offset)
            return -EOVERFLOW;
    }

    u64 va;
    if (flags & (MAP_FIXED | MAP_FIXED_NOREPLACE)) {
        if ((u64)addr == 0 || ((u64)addr & (PAGE_SIZE - 1)) != 0)
            return -EINVAL;
        va = (u64)addr;
        if (va >= USER_TOP || size > USER_TOP - va)
            return -ENOMEM;
        if ((flags & MAP_FIXED_NOREPLACE) &&
            range_overlaps_sections(p, va, va + size))
            return -EEXIST;
    } else {
        acquire_spinlock(&mmap_lock);
        va = mmap_hint;
        while (va >= 0x100000 && size <= va - 0x100000) {
            u64 candidate = va - size;
            if (!range_overlaps_sections(p, candidate, candidate + size)) {
                va = candidate;
                mmap_hint = va;
                break;
            }
            va = candidate;
        }
        release_spinlock(&mmap_lock);
        if (va < 0x100000 || size > va - 0x100000)
            return -ENOMEM;
    }

    struct section *sec = kalloc(sizeof(*sec));
    if (sec == NULL)
        return -ENOMEM;
    memset(sec, 0, sizeof(*sec));
    sec->begin = va;
    sec->end = va + size;
    sec->length = (u64)length;
    sec->flags = ST_ANON;
    if (!(prot & PROT_WRITE))
        sec->flags |= ST_RO;
    if (prot & PROT_EXEC)
        sec->flags |= ST_EXEC;
    if (flags & MAP_SHARED)
        sec->flags |= ST_SHARED;
    if (f != NULL) {
        acquire_sleeplock(&f->lock);
        sec->fp = file_dup(f);
        release_sleeplock(&f->lock);
        sec->offset = (u64)offset;
        sec->flags &= ~ST_ANON;
        sec->flags |= ST_FILE;
    }

    if ((flags & MAP_FIXED) && !(flags & MAP_FIXED_NOREPLACE) &&
        unmap_range(&p->pgdir, va, va + size) != 0) {
        if (sec->fp != NULL)
            file_close(sec->fp);
        kfree(sec);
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
    return unmap_range(&thisproc()->pgdir, va, va + length) == 0
               ? 0
               : -EINVAL;
}
