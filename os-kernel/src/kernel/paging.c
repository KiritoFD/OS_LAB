#include <aarch64/intrinsic.h>
#include <aarch64/mmu.h>
#include <common/defines.h>
#include <common/list.h>
#include <common/spinlock.h>
#include <common/string.h>
#include <common/os_stats.h>
#include <errno.h>
#include <fs/block_device.h>
#include <fs/cache.h>
#include <fs/file.h>
#include <fs/inode.h>
#include <kernel/mem.h>
#include <kernel/paging.h>
#include <kernel/printk.h>
#include <kernel/proc.h>
#include <kernel/pt.h>
#include <kernel/sched.h>

#define DATA_ABORT_WNR (1ull << 6)
struct shared_alias {
    struct pgdir *pd;
    u64 va;
    void *page;
    struct shared_alias *next;
};

struct shared_page {
    /* The mapping's File reference keeps this cached Inode alive. Numeric
     * inode numbers are reusable after unlink/reclaim and are not a stable
     * identity for a live shared-page backing. */
    Inode *inode;
    u64 offset;
    void *page;
    u32 refs;
    bool dirty;
    struct shared_alias *aliases;
    struct shared_page *next;
};

struct anon_page {
    u64 index;
    void *page;
    struct anon_page *next;
};

struct anon_backing {
    SpinLock lock;
    u32 refs;
    struct anon_page *pages;
};

/* The VMA owns one record reference per alias. Page-table references are
 * accounted separately by user_page_refs in mem.c. */
static struct shared_page *shared_pages;
static SpinLock shared_page_lock;
static bool shared_pages_ready;
static volatile u64 vm_translation_faults;
static volatile u64 vm_permission_faults;
static volatile u64 vm_cow_faults;
static volatile u64 vm_zero_page_faults;
static volatile u64 vm_file_faults;
static volatile u64 vm_mappings_live;
static volatile u64 vm_shared_pages_live;

static int shared_page_get_locked(Inode *ip, u64 offset, struct pgdir *pd,
                                  u64 va, void **result);
static int shared_page_pin(Inode *ip, u64 offset, void **page, bool *dirty);
static int shared_page_sync_one_locked(Inode *ip, u64 offset, usize limit);
static bool section_allows(const struct section *s, unsigned access);
int shared_page_sync_inode_locked(Inode *ip, usize limit);
static void prune_empty_tables(struct pgdir *pd, u64 va);
static int shared_page_writeback_error;
static bool shared_page_writeback_error_ready;

static INLINE void stat_inc(volatile u64 *counter)
{
    __atomic_add_fetch(counter, 1, __ATOMIC_RELAXED);
}

void init_sections(ListNode *section_head)
{
    init_list_node(section_head);
    if (!shared_pages_ready) {
        init_spinlock(&shared_page_lock);
        shared_pages = NULL;
        shared_page_writeback_error = 0;
        shared_page_writeback_error_ready = true;
        shared_pages_ready = true;
    }
}

struct section *section_at(struct pgdir *pd, u64 va)
{
    va = PAGE_BASE(va);
    _for_in_list(node, &pd->section_head) {
        struct section *s = container_of(node, struct section, stnode);
        if (va >= s->begin && va < s->end)
            return s;
    }
    return NULL;
}

bool user_mapping_writable(struct pgdir *pd, u64 va)
{
    struct section *s = section_at(pd, va);
    return s != NULL && !(s->flags & ST_NONE) &&
           (s->prot & VM_PROT_WRITE) != 0;
}

int resolve_user_cow(struct pgdir *pd, u64 va)
{
    PTEntriesPtr pte = get_pte(pd, va, false);
    if (pte == NULL || !(*pte & PTE_VALID) || !(*pte & PTE_USER) ||
        !user_mapping_writable(pd, va))
        return -1;
    if (!(*pte & PTE_RO))
        return 0;

    void *old = (void *)P2K(PTE_ADDRESS(*pte));
    bool was_zero = old == get_zero_page();
    void *page = user_page_alloc(was_zero);
    if (page == NULL)
        return -1;
    if (!was_zero)
        memcpy(page, old, PAGE_SIZE);
    *pte = K2P(page) | (PTE_FLAGS(*pte) & ~PTE_RO) | PTE_VALID;
    stat_inc(&vm_cow_faults);
    arch_tlbi_vmalle1is();
    user_page_put(old);
    return 0;
}

static struct shared_page *shared_page_find_locked(Inode *ip, u64 offset)
{
    for (struct shared_page *sp = shared_pages; sp != NULL; sp = sp->next) {
        if (sp->inode == ip && sp->offset == offset)
            return sp;
    }
    return NULL;
}

int shared_page_hold_locked(Inode *ip, u64 offset, void *page,
                            struct pgdir *pd, u64 va)
{
    struct shared_alias *alias = kalloc(sizeof(*alias));
    if (alias == NULL)
        return -ENOMEM;
    alias->pd = pd;
    alias->va = va;
    alias->page = page;
    acquire_spinlock(&shared_page_lock);
    struct shared_page *sp = shared_page_find_locked(ip, offset);
    if (sp == NULL || sp->page != page) {
        release_spinlock(&shared_page_lock);
        kfree(alias);
        return -1;
    }
    sp->refs++;
    alias->next = sp->aliases;
    sp->aliases = alias;
    release_spinlock(&shared_page_lock);
    if (user_page_dup(page) == NULL) {
        acquire_spinlock(&shared_page_lock);
        ASSERT(sp->refs > 0);
        sp->refs--;
        struct shared_alias **link = &sp->aliases;
        while (*link != alias)
            link = &(*link)->next;
        *link = alias->next;
        release_spinlock(&shared_page_lock);
        kfree(alias);
        return -1;
    }
    return 0;
}

/* Overlay bytes from any live MAP_SHARED pages belonging to ip. */
void shared_page_read(Inode *ip, u64 offset, void *buf, usize len)
{
    if (len == 0)
        return;
    u64 end = offset + len;
    acquire_spinlock(&shared_page_lock);
    for (struct shared_page *sp = shared_pages; sp != NULL; sp = sp->next) {
        if (sp->inode != ip)
            continue;
        u64 page_end = sp->offset + PAGE_SIZE;
        if (sp->offset >= end || page_end <= offset)
            continue;
        u64 lo = MAX(offset, sp->offset);
        u64 hi = MIN(end, page_end);
        memcpy((u8 *)buf + (lo - offset),
               (u8 *)sp->page + (lo - sp->offset), hi - lo);
    }
    release_spinlock(&shared_page_lock);
}

/* Keep live MAP_SHARED views coherent with writes through file descriptors. */
void shared_page_write(Inode *ip, u64 offset, const void *buf, usize len,
                       usize old_size)
{
    if (len == 0)
        return;
    u64 gap_begin = old_size;
    u64 gap_end = MAX((u64)old_size, offset);
    u64 end = offset + len;
    u64 protect_begin = MIN((u64)old_size, offset);
    bool flush = false;
    /* Descriptor writes serialize with page faults through write_lock. Revoke
     * every writable alias before changing its frame, then wait for the
     * broadcast TLBI so no CPU can store through a stale writable TLB entry. */
    acquire_spinlock(&shared_page_lock);
    for (struct shared_page *sp = shared_pages; sp != NULL; sp = sp->next) {
        if (sp->inode != ip)
            continue;
        u64 page_end = sp->offset + PAGE_SIZE;
        if (sp->offset >= end || page_end <= protect_begin)
            continue;
        for (struct shared_alias *alias = sp->aliases; alias != NULL;
             alias = alias->next) {
            PTEntriesPtr pte = get_pte(alias->pd, alias->va, false);
            if (pte != NULL && (*pte & PTE_VALID) && !(*pte & PTE_RO)) {
                *pte |= PTE_RO;
                flush = true;
            }
        }
    }
    release_spinlock(&shared_page_lock);
    if (flush)
        arch_tlbi_vmalle1is();

    acquire_spinlock(&shared_page_lock);
    for (struct shared_page *sp = shared_pages; sp != NULL; sp = sp->next) {
        if (sp->inode != ip)
            continue;
        u64 page_end = sp->offset + PAGE_SIZE;
        if (gap_begin < gap_end && sp->offset < gap_end && page_end > gap_begin) {
            u64 lo = MAX(gap_begin, sp->offset);
            u64 hi = MIN(gap_end, page_end);
            memset((u8 *)sp->page + (lo - sp->offset), 0, hi - lo);
        }
        if (sp->offset < end && page_end > offset) {
            u64 lo = MAX(offset, sp->offset);
            u64 hi = MIN(end, page_end);
            memcpy((u8 *)sp->page + (lo - sp->offset),
                   (const u8 *)buf + (lo - offset), hi - lo);
            sp->dirty = true;
        }
    }
    release_spinlock(&shared_page_lock);
}

static void shared_page_drop(Inode *ip, u64 offset)
{
    struct shared_page *dead = NULL;
    struct shared_alias *dead_aliases = NULL;
    acquire_spinlock(&shared_page_lock);
    struct shared_page *sp = shared_page_find_locked(ip, offset);
    if (sp != NULL) {
        ASSERT(sp->refs > 0);
        if (--sp->refs == 0) {
            struct shared_page **link = &shared_pages;
            while (*link != sp)
                link = &(*link)->next;
            *link = sp->next;
            dead = sp;
            dead_aliases = sp->aliases;
            sp->aliases = NULL;
            __atomic_sub_fetch(&vm_shared_pages_live, 1, __ATOMIC_RELAXED);
        }
    }
    release_spinlock(&shared_page_lock);
    if (dead != NULL)
        user_page_put(dead->page);
    while (dead_aliases != NULL) {
        struct shared_alias *next = dead_aliases->next;
        kfree(dead_aliases);
        dead_aliases = next;
    }
    kfree(dead);
}

static void shared_page_alias_drop_locked(Inode *ip, u64 offset,
                                          struct pgdir *pd, u64 va)
{
    struct shared_page *dead = NULL;
    struct shared_alias *alias = NULL;
    acquire_spinlock(&shared_page_lock);
    struct shared_page *sp = shared_page_find_locked(ip, offset);
    if (sp != NULL) {
        struct shared_alias **link = &sp->aliases;
        while (*link != NULL && ((*link)->pd != pd || (*link)->va != va))
            link = &(*link)->next;
        if (*link != NULL) {
            alias = *link;
            *link = alias->next;
            ASSERT(sp->refs > 0);
            if (--sp->refs == 0) {
                struct shared_page **page_link = &shared_pages;
                while (*page_link != sp)
                    page_link = &(*page_link)->next;
                *page_link = sp->next;
                dead = sp;
                __atomic_sub_fetch(&vm_shared_pages_live, 1, __ATOMIC_RELAXED);
            }
        }
    }
    release_spinlock(&shared_page_lock);
    kfree(alias);
    if (dead != NULL) {
        user_page_put(dead->page);
        kfree(dead);
    }
}

/* Serialize write protection, durable writeback and alias retirement with
 * descriptor I/O and truncate. The caller holds ip->write_lock. */
static int shared_page_retire_alias(struct section *s, struct pgdir *pd, u64 va)
{
    Inode *ip = s->fp->ip;
    u64 offset = s->offset + (va - s->begin);
    usize delta = va - s->begin;
    usize length = delta >= s->length ? 0 :
                   MIN((u64)PAGE_SIZE, s->length - delta);
    int ret = shared_page_sync_one_locked(ip, offset, offset + length);
    if (ret == 0)
        shared_page_alias_drop_locked(ip, offset, pd, va);
    return ret;
}

static void shared_page_alias_drop(Inode *ip, u64 offset,
                                   struct pgdir *pd, u64 va)
{
    unalertable_acquire_sleeplock(&ip->write_lock);
    shared_page_alias_drop_locked(ip, offset, pd, va);
    release_sleeplock(&ip->write_lock);
}

/* Return a shared file page and register its PTE alias. The caller holds
 * ip->write_lock until the PTE is installed so truncate cannot revoke the
 * alias before it becomes resident. */
static int shared_page_get_locked(Inode *ip, u64 offset, struct pgdir *pd,
                                  u64 va, void **result)
{
    /* Serialize the cache-miss read through publication against pwrite and
     * truncate. Otherwise an old disk read can be published after an update
     * has already scanned the shared-page registry. */
    struct shared_alias *alias = kalloc(sizeof(*alias));
    if (alias == NULL)
        return -1;
    alias->pd = pd;
    alias->va = va;
    alias->page = NULL;
    alias->next = NULL;
    acquire_spinlock(&shared_page_lock);
    struct shared_page *sp = shared_page_find_locked(ip, offset);
    if (sp != NULL) {
        void *page = sp->page;
        sp->refs++;
        alias->page = page;
        alias->next = sp->aliases;
        sp->aliases = alias;
        release_spinlock(&shared_page_lock);
        if (user_page_dup(page) == NULL) {
            acquire_spinlock(&shared_page_lock);
            ASSERT(sp->refs > 0);
            sp->refs--;
            struct shared_alias **link = &sp->aliases;
            while (*link != alias)
                link = &(*link)->next;
            *link = alias->next;
            release_spinlock(&shared_page_lock);
            kfree(alias);
            return -1;
        }
        *result = page;
        return 0;
    }
    release_spinlock(&shared_page_lock);

    void *page = user_page_alloc(true);
    if (page == NULL) {
        kfree(alias);
        return -1;
    }
    unalertable_acquire_sleeplock(&ip->lock);
    if (offset >= ip->entry.num_bytes) {
        release_sleeplock(&ip->lock);
        user_page_put(page);
        kfree(alias);
        return -1;
    }
    usize n = PAGE_SIZE;
    if (n > ip->entry.num_bytes - offset)
        n = ip->entry.num_bytes - offset;
    usize got = inodes.read(ip, (u8 *)page, offset, n);
    release_sleeplock(&ip->lock);
    if (got != n || block_device_failed()) {
        user_page_put(page);
        kfree(alias);
        return -1;
    }

    struct shared_page *candidate = kalloc(sizeof(*candidate));
    if (candidate == NULL) {
        user_page_put(page);
        kfree(alias);
        return -1;
    }
    if (user_page_dup(page) == NULL) {
        user_page_put(page);
        kfree(candidate);
        kfree(alias);
        return -1;
    }
    acquire_spinlock(&shared_page_lock);
    sp = shared_page_find_locked(ip, offset);
    if (sp != NULL) {
        /* Another CPU populated the same file page while we were reading. */
        void *winner = sp->page;
        sp->refs++;
        alias->page = winner;
        alias->next = sp->aliases;
        sp->aliases = alias;
        release_spinlock(&shared_page_lock);
        kfree(candidate);
        user_page_put(page);
        user_page_put(page);
        if (user_page_dup(winner) == NULL) {
            acquire_spinlock(&shared_page_lock);
            ASSERT(sp->refs > 0);
            sp->refs--;
            struct shared_alias **link = &sp->aliases;
            while (*link != alias)
                link = &(*link)->next;
            *link = alias->next;
            release_spinlock(&shared_page_lock);
            kfree(alias);
            return -1;
        }
        *result = winner;
        return 0;
    }
    sp = candidate;
    sp->inode = ip;
    sp->offset = offset;
    sp->page = page;
    sp->refs = 1;
    sp->dirty = false;
    sp->aliases = alias;
    alias->page = page;
    sp->next = shared_pages;
    shared_pages = sp;
    __atomic_add_fetch(&vm_shared_pages_live, 1, __ATOMIC_RELAXED);
    release_spinlock(&shared_page_lock);
    *result = page;
    return 0;
}

static struct anon_backing *anon_backing_create(void)
{
    struct anon_backing *backing = kalloc(sizeof(*backing));
    if (backing == NULL)
        return NULL;
    init_spinlock(&backing->lock);
    backing->refs = 1;
    backing->pages = NULL;
    return backing;
}

static void anon_backing_hold(struct anon_backing *backing)
{
    acquire_spinlock(&backing->lock);
    ASSERT(backing->refs > 0);
    backing->refs++;
    release_spinlock(&backing->lock);
}

static void anon_backing_drop(struct anon_backing *backing)
{
    if (backing == NULL)
        return;
    acquire_spinlock(&backing->lock);
    ASSERT(backing->refs > 0);
    bool last = --backing->refs == 0;
    struct anon_page *pages = last ? backing->pages : NULL;
    if (last)
        backing->pages = NULL;
    release_spinlock(&backing->lock);
    if (!last)
        return;

    while (pages != NULL) {
        struct anon_page *next = pages->next;
        user_page_put(pages->page);
        kfree(pages);
        pages = next;
        __atomic_sub_fetch(&vm_shared_pages_live, 1, __ATOMIC_RELAXED);
    }
    kfree(backing);
}

/* Return a page-table-owned reference to one sparse shared-anonymous page. */
static int anon_page_get(struct anon_backing *backing, u64 index,
                         void **result)
{
    acquire_spinlock(&backing->lock);
    for (struct anon_page *entry = backing->pages; entry != NULL;
         entry = entry->next) {
        if (entry->index == index) {
            void *page = entry->page;
            release_spinlock(&backing->lock);
            if (user_page_dup(page) == NULL)
                return -1;
            *result = page;
            return 0;
        }
    }
    release_spinlock(&backing->lock);

    void *page = user_page_alloc(true);
    struct anon_page *candidate = kalloc(sizeof(*candidate));
    if (page == NULL || candidate == NULL) {
        user_page_put(page);
        kfree(candidate);
        return -1;
    }
    if (user_page_dup(page) == NULL) {
        user_page_put(page);
        kfree(candidate);
        return -1;
    }
    candidate->index = index;
    candidate->page = page;

    acquire_spinlock(&backing->lock);
    for (struct anon_page *entry = backing->pages; entry != NULL;
         entry = entry->next) {
        if (entry->index == index) {
            void *winner = entry->page;
            release_spinlock(&backing->lock);
            user_page_put(page); /* backing's candidate reference */
            user_page_put(page); /* unused PTE candidate reference */
            kfree(candidate);
            if (user_page_dup(winner) == NULL)
                return -1;
            *result = winner;
            return 0;
        }
    }
    candidate->next = backing->pages;
    backing->pages = candidate;
    __atomic_add_fetch(&vm_shared_pages_live, 1, __ATOMIC_RELAXED);
    release_spinlock(&backing->lock);
    *result = page;
    return 0;
}

/* The caller holds ip->write_lock while setting the PTE writable. */
static int shared_page_mark_dirty_locked(Inode *ip, u64 offset)
{
    acquire_spinlock(&shared_page_lock);
    struct shared_page *sp = shared_page_find_locked(ip, offset);
    if (sp != NULL)
        sp->dirty = true;
    release_spinlock(&shared_page_lock);
    return sp != NULL ? 0 : -1;
}

/* Copy kernel output into one prepared page. Shared-file output is serialized
 * against msync/truncate and revalidates its PTE after taking write_lock. */
int vm_copyout_page(struct pgdir *pd, u64 va, const void *src, usize len)
{
    if (!len || len > PAGE_SIZE - VA_OFFSET(va))
        return len == 0 ? 0 : -1;
    struct section *s = section_at(pd, va);
    if (s == NULL || !section_allows(s, VM_ACCESS_WRITE))
        return -1;
    PTEntriesPtr pte = get_pte(pd, va, false);
    if (pte == NULL || !(*pte & PTE_VALID) || !(*pte & PTE_USER))
        return -1;

    Inode *ip = NULL;
    bool shared_file = (s->flags & (ST_FILE | ST_SHARED)) ==
                       (ST_FILE | ST_SHARED);
    if (shared_file) {
        if (s->fp == NULL)
            return -1;
        ip = s->fp->ip;
        unalertable_acquire_sleeplock(&ip->write_lock);
        pte = get_pte(pd, va, false);
        if (pte == NULL || !(*pte & PTE_VALID) || !(*pte & PTE_USER)) {
            release_sleeplock(&ip->write_lock);
            return -1;
        }
        if (*pte & PTE_RO) {
            u64 offset = s->offset + PAGE_BASE(va) - s->begin;
            if (shared_page_mark_dirty_locked(ip, offset) != 0) {
                release_sleeplock(&ip->write_lock);
                return -1;
            }
            *pte &= ~PTE_RO;
            arch_tlbi_vmalle1is();
        }
    } else if (*pte & PTE_RO) {
        return -1;
    }

    memcpy((u8 *)P2K(PTE_ADDRESS(*pte)) + VA_OFFSET(va), src, len);
    if (ip != NULL)
        release_sleeplock(&ip->write_lock);
    return 0;
}

/* Called with ip->write_lock held. The broadcast TLBI must complete before
 * writeback samples a frame, otherwise a remote CPU could keep storing through
 * a stale writable alias after the disk snapshot. */
static void shared_page_protect_aliases_locked(Inode *ip, u64 offset)
{
    bool flush = false;
    acquire_spinlock(&shared_page_lock);
    struct shared_page *sp = shared_page_find_locked(ip, offset);
    if (sp != NULL) {
        for (struct shared_alias *alias = sp->aliases; alias != NULL;
             alias = alias->next) {
            PTEntriesPtr pte = get_pte(alias->pd, alias->va, false);
            if (pte != NULL && (*pte & PTE_VALID) && !(*pte & PTE_RO)) {
                *pte |= PTE_RO;
                flush = true;
            }
        }
    }
    release_spinlock(&shared_page_lock);
    if (flush)
        arch_tlbi_vmalle1is();
}

static void shared_page_clear_dirty(Inode *ip, u64 offset)
{
    acquire_spinlock(&shared_page_lock);
    struct shared_page *sp = shared_page_find_locked(ip, offset);
    if (sp != NULL)
        /* shared_page_sync_one_locked has already revoked every writable
         * alias and completed TLB shootdown before writing the frame. */
        sp->dirty = false;
    release_spinlock(&shared_page_lock);
}

/* The caller holds ip->write_lock. Pinning keeps both the page and registry
 * record alive without holding shared_page_lock across filesystem I/O. */
static int shared_page_sync_one_locked(Inode *ip, u64 offset, usize limit)
{
    void *page = NULL;
    bool dirty = false;
    int found = shared_page_pin(ip, offset, &page, &dirty);
    if (found <= 0)
        return found;

    if (dirty)
        shared_page_protect_aliases_locked(ip, offset);

    usize count = limit <= offset ? 0 : MIN((u64)PAGE_SIZE, limit - offset);
    usize done = 0;
    int result = 0;
    while (dirty && done < count) {
        usize chunk = MIN(count - done, (usize)(4 * BLOCK_SIZE));
        OpContext ctx;
        bcache.begin_op(&ctx);
        unalertable_acquire_sleeplock(&ip->lock);
        usize file_size = ip->entry.num_bytes;
        usize file_offset = offset + done;
        if (file_offset < file_size)
            chunk = MIN(chunk, file_size - file_offset);
        else
            chunk = 0;
        usize written = chunk == 0 ? 0 :
            inodes.write(&ctx, ip, (u8 *)page + done, file_offset, chunk);
        release_sleeplock(&ip->lock);
        bcache.end_op(&ctx);
        if (block_device_failed()) {
            result = -EIO;
            break;
        }
        if (written != chunk) {
            result = ip->entry.type == INODE_REGULAR ? -ENOSPC : -EIO;
            break;
        }
        if (chunk == 0)
            break;
        done += written;
    }
    if (result == 0 && dirty)
        shared_page_clear_dirty(ip, offset);
    user_page_put(page);
    shared_page_drop(ip, offset);
    return result;
}

int shared_page_sync_inode_locked(Inode *ip, usize limit)
{
    bool first = true;
    u64 cursor = 0;
    for (;;) {
        u64 next = 0;
        bool found = false;
        acquire_spinlock(&shared_page_lock);
        for (struct shared_page *sp = shared_pages; sp != NULL; sp = sp->next) {
            if (sp->inode != ip || (!first && sp->offset < cursor))
                continue;
            if (!found || sp->offset < next) {
                next = sp->offset;
                found = true;
            }
        }
        release_spinlock(&shared_page_lock);
        if (!found)
            return 0;
        int ret = shared_page_sync_one_locked(ip, next, limit);
        if (ret != 0)
            return ret;
        first = false;
        cursor = next + PAGE_SIZE;
    }
}

int shared_page_sync_inode(Inode *ip)
{
    if (ip == NULL)
        return -EINVAL;
    unalertable_acquire_sleeplock(&ip->write_lock);
    usize size;
    unalertable_acquire_sleeplock(&ip->lock);
    size = ip->entry.num_bytes;
    release_sleeplock(&ip->lock);
    int ret = shared_page_sync_inode_locked(ip, size);
    release_sleeplock(&ip->write_lock);
    return ret;
}

int shared_page_last_writeback_error(void)
{
    if (!shared_page_writeback_error_ready)
        return 0;
    acquire_spinlock(&shared_page_lock);
    int error = shared_page_writeback_error;
    release_spinlock(&shared_page_lock);
    return error;
}

/* Keep all live aliases coherent with the bytes exposed by the resulting
 * file size. Bytes that were beyond EOF before growth are invalid mapping
 * contents and must not become visible when the file grows. */
void shared_page_truncate(Inode *ip, usize old_size, usize new_size)
{
    if (ip == NULL || old_size == new_size)
        return;
    usize boundary = MIN(old_size, new_size);
    usize revoke_from = (new_size + PAGE_SIZE - 1) & ~(usize)(PAGE_SIZE - 1);
    struct shared_page *dead_pages = NULL;
    struct shared_alias *dead_aliases = NULL;
    bool revoked = false;

    /* The writer serializer excludes descriptor writes and page faults, but
     * already-writable user PTEs can store without entering the kernel. Revoke
     * every affected writable alias and complete shootdown before clearing
     * EOF/gap bytes or detaching page-table references below. */
    bool protect = false;
    acquire_spinlock(&shared_page_lock);
    for (struct shared_page *sp = shared_pages; sp != NULL; sp = sp->next) {
        if (sp->inode != ip || sp->offset + PAGE_SIZE <= boundary ||
            sp->offset >= (u64)MAX(old_size, new_size))
            continue;
        for (struct shared_alias *alias = sp->aliases; alias != NULL;
             alias = alias->next) {
            PTEntriesPtr pte = get_pte(alias->pd, alias->va, false);
            if (pte != NULL && (*pte & PTE_VALID) && !(*pte & PTE_RO)) {
                *pte |= PTE_RO;
                protect = true;
            }
        }
    }
    release_spinlock(&shared_page_lock);
    if (protect)
        arch_tlbi_vmalle1is();

    acquire_spinlock(&shared_page_lock);
    for (struct shared_page *sp = shared_pages; sp != NULL; ) {
        struct shared_page *next_sp = sp->next;
        if (sp->inode != ip) {
            sp = next_sp;
            continue;
        }
        if (sp->offset + PAGE_SIZE <= boundary) {
            sp = next_sp;
            continue;
        }
        usize from = sp->offset < boundary ? boundary - sp->offset : 0;
        memset((u8 *)sp->page + from, 0, PAGE_SIZE - from);
        if (new_size >= old_size || sp->offset < revoke_from) {
            sp = next_sp;
            continue;
        }
        struct shared_alias **link = &sp->aliases;
        while (*link != NULL) {
            struct shared_alias *alias = *link;
            PTEntriesPtr pte = get_pte(alias->pd, alias->va, false);
            if (pte != NULL && (*pte & PTE_VALID)) {
                *pte = 0;
                revoked = true;
            }
            *link = alias->next;
            alias->next = dead_aliases;
            dead_aliases = alias;
            ASSERT(sp->refs > 0);
            sp->refs--;
        }
        if (sp->refs == 0) {
            struct shared_page **page_link = &shared_pages;
            while (*page_link != sp)
                page_link = &(*page_link)->next;
            *page_link = sp->next;
            sp->next = dead_pages;
            dead_pages = sp;
            __atomic_sub_fetch(&vm_shared_pages_live, 1, __ATOMIC_RELAXED);
        }
        sp = next_sp;
    }
    release_spinlock(&shared_page_lock);
    if (revoked)
        arch_tlbi_vmalle1is();
    while (dead_aliases != NULL) {
        struct shared_alias *next = dead_aliases->next;
        user_page_put(dead_aliases->page);
        kfree(dead_aliases);
        dead_aliases = next;
    }
    while (dead_pages != NULL) {
        struct shared_page *next = dead_pages->next;
        user_page_put(dead_pages->page);
        kfree(dead_pages);
        dead_pages = next;
    }
}

static bool section_allows(const struct section *s, unsigned access)
{
    return s != NULL && !(s->flags & ST_NONE) &&
           (s->prot & access) == access;
}

int vm_ensure_page(struct pgdir *pd, u64 va, unsigned access)
{
    if (pd == NULL || va >= USER_TOP ||
        (access & ~(VM_ACCESS_READ | VM_ACCESS_WRITE | VM_ACCESS_EXEC)) != 0)
        return -1;

    u64 page_va = PAGE_BASE(va);
    struct section *s = section_at(pd, page_va);
    PTEntriesPtr pte = get_pte(pd, page_va, false);
    if (s == NULL) {
        /* The first icode page has no VMA by design and only needs to supply
         * its resident path string to the initial execve syscall. */
        if (page_va != 0 || (access & VM_ACCESS_WRITE) || pte == NULL ||
            !(*pte & PTE_VALID) || !(*pte & PTE_USER) ||
            ((access & VM_ACCESS_EXEC) && (*pte & PTE_HIGH_NX)))
            return -1;
        return 0;
    }
    if (!section_allows(s, access))
        return -1;

    if (pte != NULL && (*pte & PTE_VALID)) {
        if (!(*pte & PTE_USER) ||
            ((access & VM_ACCESS_EXEC) && (*pte & PTE_HIGH_NX)))
            return -1;
        if (access & VM_ACCESS_WRITE) {
            if (!(*pte & PTE_RO))
                return 0;
            if ((s->flags & (ST_FILE | ST_SHARED)) ==
                    (ST_FILE | ST_SHARED) && s->fp != NULL) {
                u64 offset = s->offset + (page_va - s->begin);
                Inode *ip = s->fp->ip;
                unalertable_acquire_sleeplock(&ip->write_lock);
                if (shared_page_mark_dirty_locked(ip, offset) != 0) {
                    release_sleeplock(&ip->write_lock);
                    return -1;
                }
                *pte &= ~PTE_RO;
                arch_tlbi_vmalle1is();
                release_sleeplock(&ip->write_lock);
                return 0;
            }
            return resolve_user_cow(pd, page_va);
        }
        return 0;
    }

    pte = get_pte(pd, page_va, true);
    if (pte == NULL) {
        prune_empty_tables(pd, page_va);
        return -1;
    }

    void *page = NULL;
    bool zero_page = false;
    bool shared_file_locked = false;
    bool shared_file = (s->flags & (ST_FILE | ST_SHARED)) ==
                       (ST_FILE | ST_SHARED);
    if (s->flags & ST_FILE) {
        u64 offset = s->offset + (page_va - s->begin);
        if (shared_file) {
            if (s->fp == NULL) {
                prune_empty_tables(pd, page_va);
                return -1;
            }
            Inode *ip = s->fp->ip;
            unalertable_acquire_sleeplock(&ip->write_lock);
            shared_file_locked = true;
            if (shared_page_get_locked(ip, offset, pd, page_va, &page) != 0) {
                release_sleeplock(&ip->write_lock);
                prune_empty_tables(pd, page_va);
                return -1;
            }
        } else {
            if (s->fp == NULL)
                return -1;
            page = user_page_alloc(true);
            if (page == NULL) {
                prune_empty_tables(pd, page_va);
                return -1;
            }
            unalertable_acquire_sleeplock(&s->fp->ip->lock);
            usize size = s->fp->ip->entry.num_bytes;
            if (offset >= size) {
                release_sleeplock(&s->fp->ip->lock);
                user_page_put(page);
                prune_empty_tables(pd, page_va);
                return -1;
            }
            usize n = MIN((usize)PAGE_SIZE, size - offset);
            usize got = inodes.read(s->fp->ip, (u8 *)page, offset, n);
            release_sleeplock(&s->fp->ip->lock);
            if (got != n || block_device_failed()) {
                user_page_put(page);
                prune_empty_tables(pd, page_va);
                return -1;
            }
        }
        stat_inc(&vm_file_faults);
    } else if (s->flags & ST_SHARED) {
        if (s->anon == NULL ||
            anon_page_get(s->anon, s->offset + (page_va - s->begin), &page) != 0) {
            prune_empty_tables(pd, page_va);
            return -1;
        }
    } else {
        page = get_zero_page();
        if (page == NULL) {
            prune_empty_tables(pd, page_va);
            return -1;
        }
        zero_page = true;
        stat_inc(&vm_zero_page_faults);
    }

    u64 flags = PTE_USER_DATA | PTE_VALID;
    if (!(s->prot & VM_PROT_EXEC))
        flags |= PTE_HIGH_NX;
    if (!(s->prot & VM_PROT_WRITE) ||
        zero_page ||
        (!(s->flags & ST_SHARED) && (s->prot & VM_PROT_WRITE)) ||
        (shared_file && (s->prot & VM_PROT_WRITE)))
        flags |= PTE_RO;
    *pte = K2P(page) | flags;
    stat_inc(&vm_translation_faults);
    arch_tlbi_vmalle1is();

    if (access & VM_ACCESS_WRITE) {
        if (shared_file) {
            if (shared_page_mark_dirty_locked(s->fp->ip,
                         s->offset + (page_va - s->begin)) != 0) {
                release_sleeplock(&s->fp->ip->write_lock);
                return -1;
            }
            *pte &= ~PTE_RO;
            arch_tlbi_vmalle1is();
            release_sleeplock(&s->fp->ip->write_lock);
            return 0;
        }
        if (*pte & PTE_RO)
            return resolve_user_cow(pd, page_va);
    }
    if (shared_file_locked)
        release_sleeplock(&s->fp->ip->write_lock);
    return 0;
}

int vm_check_range(struct pgdir *pd, u64 va, usize len, unsigned access)
{
    if (pd == NULL || (len != 0 && (va == 0 || va >= USER_TOP ||
                                    len > USER_TOP - va)))
        return -1;
    if (len == 0)
        return 0;

    u64 end = va + len;
    for (u64 current = va; current < end; ) {
        struct section *s = section_at(pd, current);
        if (s != NULL && (current < s->begin ||
                          ((s->flags & ST_HEAP) && current >= s->end)))
            s = NULL;
        if (s == NULL) {
            u64 page_va = PAGE_BASE(current);
            PTEntriesPtr pte = get_pte(pd, page_va, false);
            if (page_va != 0 || (access & VM_ACCESS_WRITE) || pte == NULL ||
                !(*pte & PTE_VALID) || !(*pte & PTE_USER) ||
                ((access & VM_ACCESS_EXEC) && (*pte & PTE_HIGH_NX)))
                return -1;
            current = MIN(end, page_va + PAGE_SIZE);
            continue;
        }
        if (!section_allows(s, access))
            return -1;

        u64 page_va = PAGE_BASE(current);
        PTEntriesPtr pte = get_pte(pd, page_va, false);
        if ((access & VM_ACCESS_EXEC) && pte != NULL &&
            (*pte & PTE_VALID) && (*pte & PTE_HIGH_NX))
            return -1;
        if ((s->flags & ST_FILE) && s->fp != NULL &&
            (pte == NULL || !(*pte & PTE_VALID))) {
            u64 offset = s->offset + (page_va - s->begin);
            unalertable_acquire_sleeplock(&s->fp->ip->lock);
            bool in_file = offset < s->fp->ip->entry.num_bytes;
            release_sleeplock(&s->fp->ip->lock);
            if (!in_file)
                return -1;
        }
        u64 next = MIN(end, page_va + PAGE_SIZE);
        if ((s->flags & ST_HEAP) && current < s->end)
            next = MIN(next, s->end);
        current = next;
    }
    return 0;
}

int vm_check_resident_range(struct pgdir *pd, u64 va, usize len,
                            unsigned access)
{
    if (pd == NULL || (len != 0 && (va == 0 || va >= USER_TOP ||
                                    len > USER_TOP - va)))
        return -1;
    if (len == 0)
        return 0;

    u64 end = va + len;
    for (u64 page_va = PAGE_BASE(va); page_va < end;
         page_va += PAGE_SIZE) {
        struct section *s = section_at(pd, page_va);
        PTEntriesPtr pte = get_pte(pd, page_va, false);
        if ((s != NULL && !section_allows(s, access)) || pte == NULL ||
            !(*pte & PTE_VALID) || !(*pte & PTE_USER) ||
            ((access & VM_ACCESS_EXEC) && (*pte & PTE_HIGH_NX)) ||
            ((access & VM_ACCESS_WRITE) && (*pte & PTE_RO)))
            return -1;
        /* Bootstrap VA 0 is read-only and cannot be accessed for writes. */
        if (s == NULL && (page_va != 0 || (access & VM_ACCESS_WRITE)))
            return -1;
    }
    return 0;
}

int vm_prepare_user_range(struct pgdir *pd, u64 va, usize len,
                          unsigned access)
{
    if (vm_check_range(pd, va, len, access) != 0)
        return -1;
    if (len == 0)
        return 0;
    u64 end = va + len;
    for (u64 page_va = PAGE_BASE(va); page_va < end;
         page_va += PAGE_SIZE) {
        if (vm_ensure_page(pd, page_va, access) != 0)
            return -1;
    }
    return 0;
}

static void vm_stats_fill_faults(struct os_stats_v1 *stats)
{
    stats->vm_translation_faults =
        __atomic_load_n(&vm_translation_faults, __ATOMIC_RELAXED);
    stats->vm_permission_faults =
        __atomic_load_n(&vm_permission_faults, __ATOMIC_RELAXED);
    stats->vm_cow_faults = __atomic_load_n(&vm_cow_faults, __ATOMIC_RELAXED);
    stats->vm_zero_page_faults =
        __atomic_load_n(&vm_zero_page_faults, __ATOMIC_RELAXED);
    stats->vm_file_faults = __atomic_load_n(&vm_file_faults, __ATOMIC_RELAXED);
    stats->vm_mappings_live =
        __atomic_load_n(&vm_mappings_live, __ATOMIC_RELAXED);
    stats->vm_shared_pages_live =
        __atomic_load_n(&vm_shared_pages_live, __ATOMIC_RELAXED);
}

void vm_stats_fill(struct os_stats_v1 *stats)
{
    physical_page_stats(&stats->page_total, &stats->page_free, NULL);
    vm_stats_fill_faults(stats);
}

void vm_stats_fill_v2(struct os_stats_v2 *stats)
{
    physical_page_stats(&stats->v1.page_total, &stats->v1.page_free,
                        &stats->physical_page_allocations);
    vm_stats_fill_faults(&stats->v1);
}

static void section_hold_backing(struct section *s)
{
    if (s->fp != NULL)
        s->fp = file_dup(s->fp);
    if (s->anon != NULL)
        anon_backing_hold(s->anon);
}

void vm_register_section(struct pgdir *pd, struct section *s)
{
    _insert_into_list(&pd->section_head, &s->stnode);
    stat_inc(&vm_mappings_live);
}

int vm_init_shared_anon(struct section *s)
{
    s->anon = anon_backing_create();
    return s->anon == NULL ? -ENOMEM : 0;
}

static int page_range(u64 begin, u64 length, u64 *end)
{
    if (length == 0 || (begin & (PAGE_SIZE - 1)) != 0 || begin == 0 ||
        begin >= USER_TOP || length > USER_TOP - begin)
        return -1;
    u64 size = (length + PAGE_SIZE - 1) & ~(u64)(PAGE_SIZE - 1);
    if (size < length || size > USER_TOP - begin)
        return -1;
    *end = begin + size;
    return 0;
}

static bool range_mapped(struct pgdir *pd, u64 begin, u64 end)
{
    for (u64 va = begin; va < end; va += PAGE_SIZE) {
        if (section_at(pd, va) == NULL)
            return false;
    }
    return true;
}

static int reserve_split_nodes(struct pgdir *pd, u64 begin, u64 end,
                               ListNode *reserved)
{
    init_list_node(reserved);
    usize count = 0;
    _for_in_list(node, &pd->section_head) {
        struct section *s = container_of(node, struct section, stnode);
        count += s->begin < begin && begin < s->end;
        count += s->begin < end && end < s->end;
    }
    while (count-- != 0) {
        struct section *s = kalloc(sizeof(*s));
        if (s == NULL) {
            while (!_empty_list(reserved)) {
                ListNode *node = reserved->next;
                _detach_from_list(node);
                kfree(container_of(node, struct section, stnode));
            }
            return -ENOMEM;
        }
        _insert_into_list(reserved, &s->stnode);
    }
    return 0;
}

static struct section *take_split_node(ListNode *reserved)
{
    if (_empty_list(reserved))
        return NULL;
    ListNode *node = reserved->next;
    _detach_from_list(node);
    return container_of(node, struct section, stnode);
}

static void release_split_nodes(ListNode *reserved)
{
    while (!_empty_list(reserved)) {
        ListNode *node = reserved->next;
        _detach_from_list(node);
        kfree(container_of(node, struct section, stnode));
    }
}

static void free_section(struct section *s);
static bool sections_mergeable(const struct section *left,
                               const struct section *right)
{
    return left->end == right->begin && left->flags == right->flags &&
           left->prot == right->prot && left->max_prot == right->max_prot &&
           left->fp == right->fp && left->anon == right->anon &&
           left->offset + (left->end - left->begin) == right->offset;
}

static void merge_sections(struct pgdir *pd)
{
    bool merged;
    do {
        merged = false;
        _for_in_list(left_node, &pd->section_head) {
            struct section *left = container_of(left_node, struct section,
                                                stnode);
            _for_in_list(right_node, &pd->section_head) {
                struct section *right = container_of(right_node,
                                                     struct section, stnode);
                if (left == right || !sections_mergeable(left, right))
                    continue;
                left->end = right->end;
                left->length += right->length;
                _detach_from_list(&right->stnode);
                free_section(right);
                merged = true;
                break;
            }
            if (merged)
                break;
        }
    } while (merged);
}

static void split_section_at(struct pgdir *pd, u64 point,
                             ListNode *reserved)
{
    struct section *s = section_at(pd, point);
    ASSERT(s != NULL && point > s->begin && point < s->end);
    struct section *tail = take_split_node(reserved);
    ASSERT(tail != NULL);
    *tail = *s;
    init_list_node(&tail->stnode);
    section_hold_backing(tail);
    u64 delta = point - s->begin;
    tail->begin = point;
    tail->offset += delta;
    tail->length = delta >= s->length ? 0 : s->length - delta;
    s->end = point;
    s->length = MIN(s->length, delta);
    _merge_list(&s->stnode, &tail->stnode);
    stat_inc(&vm_mappings_live);
}

static int shared_page_pin(Inode *ip, u64 offset, void **page, bool *dirty)
{
    acquire_spinlock(&shared_page_lock);
    struct shared_page *sp = shared_page_find_locked(ip, offset);
    if (sp == NULL) {
        release_spinlock(&shared_page_lock);
        return 0;
    }
    sp->refs++;
    *page = sp->page;
    *dirty = sp->dirty;
    release_spinlock(&shared_page_lock);
    if (user_page_dup(*page) == NULL) {
        shared_page_drop(ip, offset);
        return -ENOMEM;
    }
    return 1;
}

static int shared_page_sync(struct section *s, u64 va)
{
    Inode *ip = s->fp->ip;
    u64 offset = s->offset + (va - s->begin);
    u64 delta = va - s->begin;
    usize mapped = delta >= s->length ? 0 : s->length - delta;
    usize limit = offset + MIN(mapped, (usize)PAGE_SIZE);
    unalertable_acquire_sleeplock(&ip->write_lock);
    int result = shared_page_sync_one_locked(ip, offset, limit);
    release_sleeplock(&ip->write_lock);
    return result;
}

static int sync_range(struct pgdir *pd, u64 begin, u64 end)
{
    _for_in_list(node, &pd->section_head) {
        struct section *s = container_of(node, struct section, stnode);
        if ((s->flags & (ST_FILE | ST_SHARED)) != (ST_FILE | ST_SHARED) ||
            s->fp == NULL || s->begin >= end || s->end <= begin)
            continue;
        u64 lo = MAX(begin, s->begin);
        u64 hi = MIN(end, s->end);
        for (u64 va = lo; va < hi; va += PAGE_SIZE) {
            int ret = shared_page_sync(s, va);
            if (ret != 0)
                return ret;
        }
    }
    return 0;
}

int copy_sections(ListNode *from_head, ListNode *to_head)
{
    init_list_node(to_head);
    _for_in_list(node, from_head) {
        if (node == from_head)
            continue;
        struct section *src = container_of(node, struct section, stnode);
        struct section *dst = kalloc(sizeof(*dst));
        if (dst == NULL)
            return -1;
        *dst = *src;
        init_list_node(&dst->stnode);
        section_hold_backing(dst);
        _insert_into_list(to_head, &dst->stnode);
        stat_inc(&vm_mappings_live);
    }
    return 0;
}

/* Drop one resident mapping. The caller must have established that the page
 * belongs to s. */
int unmap_page(struct pgdir *pd, struct section *s, u64 va)
{
    PTEntriesPtr pte = get_pte(pd, va, false);
    if (pte == NULL || !(*pte & PTE_VALID))
        return 0;

    void *page = (void *)P2K(PTE_ADDRESS(*pte));
    if ((s->flags & (ST_FILE | ST_SHARED)) == (ST_FILE | ST_SHARED) &&
        s->fp != NULL) {
        Inode *ip = s->fp->ip;
        unalertable_acquire_sleeplock(&ip->write_lock);
        int ret = shared_page_retire_alias(s, pd, va);
        if (ret != 0) {
            acquire_spinlock(&shared_page_lock);
            shared_page_writeback_error = ret;
            release_spinlock(&shared_page_lock);
            release_sleeplock(&ip->write_lock);
            return ret;
        }
        *pte = 0;
        arch_tlbi_vmalle1is();
        user_page_put(page);
        release_sleeplock(&ip->write_lock);
        return 0;
    }
    *pte = 0;
    arch_tlbi_vmalle1is();
    user_page_put(page);
    return 0;
}

static void free_section(struct section *s)
{
    if ((s->flags & ST_FILE) && s->fp != NULL)
        file_close(s->fp);
    anon_backing_drop(s->anon);
    __atomic_sub_fetch(&vm_mappings_live, 1, __ATOMIC_RELAXED);
    kfree(s);
}

void vm_discard_section(struct section *s)
{
    if ((s->flags & ST_FILE) && s->fp != NULL)
        file_close(s->fp);
    anon_backing_drop(s->anon);
    kfree(s);
}

int unmap_range(struct pgdir *pd, u64 begin, u64 end)
{
    if (begin >= end || begin >= USER_TOP || end > USER_TOP)
        return -1;
    begin = PAGE_BASE(begin);
    end = (end + PAGE_SIZE - 1) & ~(u64)(PAGE_SIZE - 1);
    if (end > USER_TOP)
        return -1;

    ListNode reserved;
    int ret = reserve_split_nodes(pd, begin, end, &reserved);
    if (ret != 0)
        return ret;
    ret = sync_range(pd, begin, end);
    if (ret != 0) {
        release_split_nodes(&reserved);
        return ret;
    }

    /* All allocations and fallible writeback finish before any PTE/VMA is
     * changed, so a split OOM or storage error leaves the range intact. */
    for (u64 point = begin; point < end; ) {
        struct section *s = section_at(pd, point);
        if (s == NULL) {
            for (ListNode *node = pd->section_head.next;
                 node != &pd->section_head; node = node->next) {
                struct section *candidate = container_of(
                    node, struct section, stnode);
                if (candidate->begin >= point && candidate->begin < end &&
                    (s == NULL || candidate->begin < s->begin))
                    s = candidate;
            }
            if (s == NULL)
                break;
            point = s->begin;
        }
        if (point > s->begin) {
            split_section_at(pd, point, &reserved);
            s = section_at(pd, point);
        }
        u64 hi = MIN(end, s->end);
        if (hi < s->end)
            split_section_at(pd, hi, &reserved);
        for (u64 va = point; va < hi; va += PAGE_SIZE) {
            int page_ret = unmap_page(pd, s, va);
            if (page_ret != 0) {
                release_split_nodes(&reserved);
                return page_ret;
            }
            prune_empty_tables(pd, va);
        }
        if (s->flags & ST_MMAP)
            pd->mmap_hint = MAX(pd->mmap_hint, hi);
        _detach_from_list(&s->stnode);
        free_section(s);
        point = hi;
    }
    release_split_nodes(&reserved);
    merge_sections(pd);
    arch_tlbi_vmalle1is();
    return 0;
}

void free_sections(struct pgdir *pd)
{
    /* Exit must reclaim even if best-effort shared-file writeback fails. */
    ListNode *node = pd->section_head.next;
    while (node != &pd->section_head) {
        struct section *s = container_of(node, struct section, stnode);
        ListNode *next = node->next;
        for (u64 va = s->begin; va < s->end; va += PAGE_SIZE) {
            if (unmap_page(pd, s, va) != 0) {
                printk("vm: shared mapping writeback failed at %p error=%d\n",
                       (void *)va, shared_page_last_writeback_error());
                PTEntriesPtr pte = get_pte(pd, va, false);
                if (pte != NULL && (*pte & PTE_VALID)) {
                    void *page = (void *)P2K(PTE_ADDRESS(*pte));
                    if ((s->flags & (ST_FILE | ST_SHARED)) ==
                            (ST_FILE | ST_SHARED) && s->fp != NULL)
                        shared_page_alias_drop(s->fp->ip,
                                               s->offset + va - s->begin,
                                               pd, va);
                    *pte = 0;
                    arch_tlbi_vmalle1is();
                    user_page_put(page);
                }
            }
        }
        _detach_from_list(&s->stnode);
        free_section(s);
        node = next;
    }
    arch_tlbi_vmalle1is();
}

static int discard_page(struct pgdir *pd, struct section *s, u64 va)
{
    PTEntriesPtr pte = get_pte(pd, va, false);
    if (pte == NULL || !(*pte & PTE_VALID))
        return 0;
    void *page = (void *)P2K(PTE_ADDRESS(*pte));
    if ((s->flags & (ST_FILE | ST_SHARED)) == (ST_FILE | ST_SHARED) &&
        s->fp != NULL) {
        Inode *ip = s->fp->ip;
        unalertable_acquire_sleeplock(&ip->write_lock);
        int ret = shared_page_retire_alias(s, pd, va);
        if (ret != 0) {
            acquire_spinlock(&shared_page_lock);
            shared_page_writeback_error = ret;
            release_spinlock(&shared_page_lock);
            release_sleeplock(&ip->write_lock);
            return ret;
        }
        *pte = 0;
        arch_tlbi_vmalle1is();
        user_page_put(page);
        release_sleeplock(&ip->write_lock);
        return 0;
    }
    /* Shared-anonymous backing owns a separate frame reference. Dropping this
     * PTE must preserve the frame for peers and for this alias's refault. */
    *pte = 0;
    arch_tlbi_vmalle1is();
    user_page_put(page);
    return 0;
}

int vm_msync(struct pgdir *pd, u64 begin, u64 length, int flags)
{
    const int sync = 4;
    const int async = 1;
    if (flags != sync && flags != async)
        return -EINVAL;
    u64 end;
    if (page_range(begin, length, &end) != 0)
        return -EINVAL;
    if (!range_mapped(pd, begin, end))
        return -ENOMEM;
    return sync_range(pd, begin, end);
}

/* Reclaim now-empty table pages bottom-up after the leaf PTE is cleared. */
static void prune_empty_tables(struct pgdir *pd, u64 va)
{
    if (pd->pt == NULL)
        return;
    PTEntriesPtr table = pd->pt;
    PTEntriesPtr tables[3];
    PTEntry *parents[3];
    for (int level = 0; level < 3; level++) {
        PTEntry *entry = &table[(va >> (39 - level * 9)) & 0x1ff];
        if (!(*entry & PTE_VALID) || (*entry & PTE_TABLE) != PTE_TABLE)
            return;
        parents[level] = entry;
        tables[level] = (PTEntriesPtr)P2K(PTE_ADDRESS(*entry));
        table = tables[level];
    }

    for (int level = 2; level >= 0; level--) {
        bool empty = true;
        for (int i = 0; i < N_PTE_PER_TABLE; i++) {
            if (tables[level][i] & PTE_VALID) {
                empty = false;
                break;
            }
        }
        if (!empty)
            return;
        *parents[level] = 0;
        arch_tlbi_vmalle1is();
        kfree_page(tables[level]);
    }
}

int vm_mprotect(struct pgdir *pd, u64 begin, u64 length, unsigned prot)
{
    if ((prot & ~(VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXEC)) != 0)
        return -EINVAL;
    /* AArch64 user mappings cannot express write-only or execute-only data
     * access; these permissions necessarily include user read access. */
    if (prot & (VM_PROT_WRITE | VM_PROT_EXEC))
        prot |= VM_PROT_READ;
    u64 end;
    if (page_range(begin, length, &end) != 0)
        return -EINVAL;
    if (!range_mapped(pd, begin, end))
        return -ENOMEM;

    for (u64 va = begin; va < end; va += PAGE_SIZE) {
        struct section *s = section_at(pd, va);
        if ((prot & ~s->max_prot) != 0)
            return -EACCES;
    }
    if (prot == 0) {
        int ret = sync_range(pd, begin, end);
        if (ret != 0)
            return ret;
    }

    ListNode reserved;
    int ret = reserve_split_nodes(pd, begin, end, &reserved);
    if (ret != 0)
        return ret;
    struct section *at_begin = section_at(pd, begin);
    if (at_begin != NULL && begin > at_begin->begin && begin < at_begin->end)
        split_section_at(pd, begin, &reserved);
    struct section *at_end = section_at(pd, end);
    if (at_end != NULL && end > at_end->begin && end < at_end->end)
        split_section_at(pd, end, &reserved);

    for (u64 va = begin; va < end; va += PAGE_SIZE) {
        struct section *s = section_at(pd, va);
        s->prot = prot;
        if (prot == 0)
            s->flags |= ST_NONE;
        else
            s->flags &= ~ST_NONE;
        if (prot & VM_PROT_EXEC)
            s->flags |= ST_EXEC;
        else
            s->flags &= ~ST_EXEC;
        if (prot & VM_PROT_WRITE)
            s->flags &= ~ST_RO;
        else
        s->flags |= ST_RO;

        PTEntriesPtr pte = get_pte(pd, va, false);
        if (pte == NULL || !(*pte & PTE_VALID)) {
            prune_empty_tables(pd, va);
            continue;
        }
        if (prot == 0) {
            *pte &= ~PTE_USER;
            continue;
        }
        *pte |= PTE_USER;
        if (prot & VM_PROT_EXEC)
            *pte &= ~PTE_HIGH_NX;
        else
            *pte |= PTE_HIGH_NX;
        bool shared_file = (s->flags & (ST_FILE | ST_SHARED)) ==
                           (ST_FILE | ST_SHARED);
        if (!(prot & VM_PROT_WRITE) || !(s->flags & ST_SHARED) || shared_file)
            *pte |= PTE_RO;
        else
            *pte &= ~PTE_RO;
    }
    release_split_nodes(&reserved);
    merge_sections(pd);
    arch_tlbi_vmalle1is();
    return 0;
}

int vm_madvise(struct pgdir *pd, u64 begin, u64 length, int advice)
{
    const int dontneed = 4;
    if (advice != dontneed)
        return -EINVAL;
    u64 end;
    if (page_range(begin, length, &end) != 0)
        return -EINVAL;
    if (!range_mapped(pd, begin, end))
        return -ENOMEM;
    int ret = sync_range(pd, begin, end);
    if (ret != 0)
        return ret;
    for (u64 va = begin; va < end; va += PAGE_SIZE) {
        ret = discard_page(pd, section_at(pd, va), va);
        if (ret != 0)
            return ret;
        prune_empty_tables(pd, va);
    }
    arch_tlbi_vmalle1is();
    return 0;
}

u64 sbrk(i64 size)
{
    Proc *p = thisproc();
    struct section *heap = NULL;
    _for_in_list(node, &p->pgdir.section_head) {
        struct section *s = container_of(node, struct section, stnode);
        if (s->flags & ST_HEAP && !(s->flags & ST_FILE) &&
            !(s->flags & ST_SWAP) && !(s->flags & ST_SHARED)) {
            heap = s;
            break;
        }
    }
    if (heap == NULL) {
        heap = kalloc(sizeof(*heap));
        if (heap == NULL)
            return (u64)-1;
        memset(heap, 0, sizeof(*heap));
        heap->flags = ST_HEAP;
        heap->begin = heap->end = HEAP_BASE;
        heap->prot = VM_PROT_READ | VM_PROT_WRITE;
        heap->max_prot = heap->prot;
        vm_register_section(&p->pgdir, heap);
    }

    u64 old_end = heap->end;
    if (size > 0) {
        u64 grow = (u64)size;
        if (grow > USER_TOP - old_end)
            return (u64)-1;
        u64 new_end = old_end + grow;
        u64 mapped_begin = PAGE_BASE(old_end);
        u64 mapped_end = (new_end + PAGE_SIZE - 1) & ~(u64)(PAGE_SIZE - 1);
        _for_in_list(node, &p->pgdir.section_head) {
            struct section *s = container_of(node, struct section, stnode);
            if (s != heap && s->begin < mapped_end && s->end > mapped_begin)
                return (u64)-1;
        }
        /* A resident first page can retain bytes from before a shrink or from
         * a forked COW frame. Clear newly exposed bytes before publishing the
         * larger break; untouched pages remain lazy. */
        u64 first_page = PAGE_BASE(old_end);
        PTEntriesPtr pte = get_pte(&p->pgdir, first_page, false);
        if (pte != NULL && (*pte & PTE_VALID)) {
            void *page = (void *)P2K(PTE_ADDRESS(*pte));
            if (page != get_zero_page()) {
                if ((*pte & PTE_RO) &&
                    resolve_user_cow(&p->pgdir, first_page) != 0)
                    return (u64)-1;
                pte = get_pte(&p->pgdir, first_page, false);
                usize tail = MIN((u64)PAGE_SIZE - VA_OFFSET(old_end),
                                 new_end - old_end);
                memset((u8 *)P2K(PTE_ADDRESS(*pte)) + VA_OFFSET(old_end), 0, tail);
            }
        }
        /* Anonymous pages are demand-filled by pgfault_handler(). */
        heap->end = new_end;
    } else if (size < 0) {
        u64 shrink = (u64)(-(size + 1)) + 1; /* also handles INT64_MIN */
        if (shrink > old_end - heap->begin)
            return (u64)-1;
        u64 new_end = old_end - shrink;
        u64 first = PAGE_BASE((new_end + PAGE_SIZE - 1));
        u64 last = PAGE_BASE((old_end + PAGE_SIZE - 1));
        for (u64 va = first; va < last; va += PAGE_SIZE)
            if (unmap_page(&p->pgdir, heap, va) != 0)
                return (u64)-1;
            else
                prune_empty_tables(&p->pgdir, va);
        if (first < last)
            arch_tlbi_vmalle1is();
        heap->end = new_end;
    }
    return old_end;
}

int pgfault_handler(u64 iss, bool instruction)
{
    Proc *p = thisproc();
    struct pgdir *pd = &p->pgdir;
    u64 fault = arch_get_far();
    u64 addr = PAGE_BASE(fault);
    PTEntriesPtr pte = get_pte(pd, addr, false);
    bool resident = pte != NULL && (*pte & PTE_VALID);
    unsigned access = instruction ? VM_ACCESS_EXEC
                                  : ((iss & DATA_ABORT_WNR)
                                         ? VM_ACCESS_WRITE
                                         : VM_ACCESS_READ);
    if (resident)
        stat_inc(&vm_permission_faults);
    else if (vm_check_range(pd, fault, 1, access) != 0)
        stat_inc(&vm_permission_faults);
    int ret = vm_ensure_page(pd, fault, access);
    return ret;
}
