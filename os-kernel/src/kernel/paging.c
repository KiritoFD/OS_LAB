#include <aarch64/intrinsic.h>
#include <aarch64/mmu.h>
#include <common/defines.h>
#include <common/list.h>
#include <common/spinlock.h>
#include <common/string.h>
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
#define SHARED_PAGE_SLOTS 1024

struct shared_page {
    bool used;
    usize inode_no;
    u64 offset;
    void *page;
    u32 refs;
};

/* MAP_SHARED mappings of the same file page share one physical frame. The
 * registry reference is held once per mapping; user_page_refs accounts for the
 * actual page-table references independently. */
static struct shared_page shared_pages[SHARED_PAGE_SLOTS];
static SpinLock shared_page_lock;
static bool shared_pages_ready;

void init_sections(ListNode *section_head)
{
    init_list_node(section_head);
    if (!shared_pages_ready) {
        init_spinlock(&shared_page_lock);
        memset(shared_pages, 0, sizeof(shared_pages));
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
    /* The initial stack has no section metadata. A valid mapping there is
     * writable; its PTE may be read-only solely to implement COW. */
    return s == NULL || !(s->flags & ST_RO);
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
    user_page_put(old);
    arch_tlbi_vmalle1is();
    return 0;
}

static struct shared_page *shared_page_find_locked(Inode *ip, u64 offset)
{
    for (int i = 0; i < SHARED_PAGE_SLOTS; i++) {
        struct shared_page *sp = &shared_pages[i];
        if (sp->used && sp->inode_no == ip->inode_no && sp->offset == offset)
            return sp;
    }
    return NULL;
}

int shared_page_hold(Inode *ip, u64 offset, void *page)
{
    acquire_spinlock(&shared_page_lock);
    struct shared_page *sp = shared_page_find_locked(ip, offset);
    if (sp == NULL || sp->page != page) {
        release_spinlock(&shared_page_lock);
        return -1;
    }
    sp->refs++;
    release_spinlock(&shared_page_lock);
    if (user_page_dup(page) == NULL) {
        acquire_spinlock(&shared_page_lock);
        sp->refs--;
        release_spinlock(&shared_page_lock);
        return -1;
    }
    return 0;
}

/* Overlay bytes from any live MAP_SHARED pages belonging to ip. */
void shared_page_read(Inode *ip, u64 offset, void *buf, usize len)
{
    u64 end = offset + len;
    acquire_spinlock(&shared_page_lock);
    for (int i = 0; i < SHARED_PAGE_SLOTS; i++) {
        struct shared_page *sp = &shared_pages[i];
        if (!sp->used || sp->inode_no != ip->inode_no)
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
void shared_page_write(Inode *ip, u64 offset, const void *buf, usize len)
{
    u64 end = offset + len;
    acquire_spinlock(&shared_page_lock);
    for (int i = 0; i < SHARED_PAGE_SLOTS; i++) {
        struct shared_page *sp = &shared_pages[i];
        if (!sp->used || sp->inode_no != ip->inode_no)
            continue;
        u64 page_end = sp->offset + PAGE_SIZE;
        if (sp->offset >= end || page_end <= offset)
            continue;
        u64 lo = MAX(offset, sp->offset);
        u64 hi = MIN(end, page_end);
        memcpy((u8 *)sp->page + (lo - sp->offset),
               (const u8 *)buf + (lo - offset), hi - lo);
    }
    release_spinlock(&shared_page_lock);
}

static void shared_page_drop(Inode *ip, u64 offset)
{
    acquire_spinlock(&shared_page_lock);
    struct shared_page *sp = shared_page_find_locked(ip, offset);
    if (sp != NULL && --sp->refs == 0)
        memset(sp, 0, sizeof(*sp));
    release_spinlock(&shared_page_lock);
}

/* Return a shared file page with one additional mapping reference. */
static int shared_page_get(Inode *ip, u64 offset, void **result)
{
    acquire_spinlock(&shared_page_lock);
    struct shared_page *sp = shared_page_find_locked(ip, offset);
    if (sp != NULL) {
        void *page = sp->page;
        sp->refs++;
        release_spinlock(&shared_page_lock);
        if (user_page_dup(page) == NULL) {
            acquire_spinlock(&shared_page_lock);
            sp->refs--;
            release_spinlock(&shared_page_lock);
            return -1;
        }
        *result = page;
        return 0;
    }
    release_spinlock(&shared_page_lock);

    void *page = user_page_alloc(true);
    if (page == NULL)
        return -1;
    unalertable_acquire_sleeplock(&ip->lock);
    usize n = PAGE_SIZE;
    if (offset >= ip->entry.num_bytes)
        n = 0;
    else if (n > ip->entry.num_bytes - offset)
        n = ip->entry.num_bytes - offset;
    inodes.read(ip, (u8 *)page, offset, n);
    release_sleeplock(&ip->lock);

    acquire_spinlock(&shared_page_lock);
    sp = shared_page_find_locked(ip, offset);
    if (sp != NULL) {
        /* Another CPU populated the same file page while we were reading. */
        void *winner = sp->page;
        sp->refs++;
        release_spinlock(&shared_page_lock);
        user_page_put(page);
        if (user_page_dup(winner) == NULL) {
            acquire_spinlock(&shared_page_lock);
            sp->refs--;
            release_spinlock(&shared_page_lock);
            return -1;
        }
        *result = winner;
        return 0;
    }
    for (int i = 0; i < SHARED_PAGE_SLOTS; i++) {
        if (!shared_pages[i].used) {
            sp = &shared_pages[i];
            sp->used = true;
            sp->inode_no = ip->inode_no;
            sp->offset = offset;
            sp->page = page;
            sp->refs = 1;
            release_spinlock(&shared_page_lock);
            *result = page;
            return 0;
        }
    }
    release_spinlock(&shared_page_lock);
    user_page_put(page);
    return -1;
}

int copy_sections(ListNode *from_head, ListNode *to_head)
{
    init_list_node(to_head);
    _for_in_list(node, from_head) {
        struct section *src = container_of(node, struct section, stnode);
        struct section *dst = kalloc(sizeof(*dst));
        if (dst == NULL)
            return -1;
        *dst = *src;
        init_list_node(&dst->stnode);
        if (dst->fp != NULL)
            dst->fp = file_dup(dst->fp);
        _insert_into_list(to_head, &dst->stnode);
    }
    return 0;
}

static bool shared_writable(struct section *s)
{
    return (s->flags & ST_FILE) && (s->flags & ST_SHARED) &&
           !(s->flags & ST_RO) && s->fp != NULL && s->fp->writable;
}

/* Drop one resident mapping. The caller must have established that the page
 * belongs to s. */
void unmap_page(struct pgdir *pd, struct section *s, u64 va)
{
    PTEntriesPtr pte = get_pte(pd, va, false);
    if (pte == NULL || !(*pte & PTE_VALID))
        return;

    void *page = (void *)P2K(PTE_ADDRESS(*pte));
    void *mapped_page = page;
    if (shared_writable(s) && page != get_zero_page()) {
        u64 delta = va - s->begin;
        u64 n = PAGE_SIZE;
        if (delta >= s->length)
            n = 0;
        else if (n > s->length - delta)
            n = s->length - delta;
        if (n != 0) {
            /* A 4 KiB page spans eight 512-byte filesystem blocks. Together
             * with inode/bitmap metadata that can exceed OP_MAX_NUM_BLOCKS,
             * so split writeback into bounded logging transactions. */
            while (n != 0) {
                usize chunk = MIN(n, (usize)(4 * BLOCK_SIZE));
                OpContext ctx;
                bcache.begin_op(&ctx);
                unalertable_acquire_sleeplock(&s->fp->ip->lock);
                inodes.write(&ctx, s->fp->ip, (u8 *)page,
                             s->offset + delta, chunk);
                release_sleeplock(&s->fp->ip->lock);
                bcache.end_op(&ctx);
                page = (u8 *)page + chunk;
                delta += chunk;
                n -= chunk;
            }
        }
    }
    if ((s->flags & ST_FILE) && (s->flags & ST_SHARED) && s->fp != NULL)
        shared_page_drop(s->fp->ip, s->offset + (va - s->begin));
    user_page_put(mapped_page);
    *pte = 0;
}

static void free_section(struct section *s)
{
    if ((s->flags & ST_FILE) && s->fp != NULL)
        file_close(s->fp);
    kfree(s);
}

int unmap_range(struct pgdir *pd, u64 begin, u64 end)
{
    if (begin >= end || begin >= USER_TOP || end > USER_TOP)
        return -1;
    begin = PAGE_BASE(begin);
    end = PAGE_BASE((end + PAGE_SIZE - 1));

    ListNode *node = pd->section_head.next;
    while (node != &pd->section_head) {
        struct section *s = container_of(node, struct section, stnode);
        ListNode *next = node->next;
        if (s->begin < end && s->end > begin) {
            u64 lo = begin > s->begin ? begin : s->begin;
            u64 hi = end < s->end ? end : s->end;
            bool left = s->begin < lo;
            bool right = hi < s->end;
            struct section *tail = NULL;
            if (left && right) {
                /* Allocate before changing any mapping so failure leaves the
                 * original section and its page tables untouched. */
                tail = kalloc(sizeof(*tail));
                if (tail == NULL)
                    return -1;
            }
            for (u64 va = lo; va < hi; va += PAGE_SIZE)
                unmap_page(pd, s, va);

            if (left && right) {
                *tail = *s;
                init_list_node(&tail->stnode);
                if (tail->fp != NULL)
                    tail->fp = file_dup(tail->fp);
                tail->begin = hi;
                tail->offset += hi - s->begin;
                tail->length -= hi - s->begin;
                _insert_into_list(&pd->section_head, &tail->stnode);
                s->end = lo;
                s->length = lo - s->begin;
            } else if (left) {
                s->end = lo;
                s->length = lo - s->begin;
            } else if (right) {
                u64 removed = hi - s->begin;
                s->begin = hi;
                s->offset += removed;
                s->length -= removed;
            } else {
                _detach_from_list(&s->stnode);
                free_section(s);
            }
        }
        node = next;
    }
    arch_tlbi_vmalle1is();
    return 0;
}

void free_sections(struct pgdir *pd)
{
    unmap_range(pd, 0, USER_TOP);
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
        _insert_into_list(&p->pgdir.section_head, &heap->stnode);
    }

    u64 old_end = heap->end;
    if (size > 0) {
        u64 grow = (u64)size;
        if (grow > USER_TOP - old_end)
            return (u64)-1;
        /* Anonymous pages are demand-filled by pgfault_handler(). */
        heap->end = old_end + grow;
    } else if (size < 0) {
        u64 shrink = (u64)(-(size + 1)) + 1; /* also handles INT64_MIN */
        if (shrink > old_end - heap->begin)
            return (u64)-1;
        u64 new_end = old_end - shrink;
        u64 first = PAGE_BASE((new_end + PAGE_SIZE - 1));
        u64 last = PAGE_BASE((old_end + PAGE_SIZE - 1));
        for (u64 va = first; va < last; va += PAGE_SIZE)
            unmap_page(&p->pgdir, heap, va);
        if (first < last)
            arch_tlbi_vmalle1is();
        heap->end = new_end;
    }
    return old_end;
}

int pgfault_handler(u64 iss)
{
    Proc *p = thisproc();
    struct pgdir *pd = &p->pgdir;
    u64 fault = arch_get_far();
    u64 addr = PAGE_BASE(fault);
    struct section *s = section_at(pd, addr);
    if (s == NULL) {
        printk("pgfault: unhandled addr=%p pid=%d\n", (void *)fault, p->pid);
        return -1;
    }

    PTEntriesPtr pte = get_pte(pd, addr, true);
    if (pte == NULL)
        return -1;

    if (*pte & PTE_VALID) {
        if (!(*pte & PTE_RO) || !(iss & DATA_ABORT_WNR) ||
            resolve_user_cow(pd, addr) != 0)
            return -1;
        return 0;
    }

    void *page;
    u64 flags = PTE_USER_DATA | PTE_HIGH_NX | PTE_VALID;
    if (s->flags & ST_FILE) {
        u64 offset = s->offset + (addr - s->begin);
        if (s->flags & ST_SHARED) {
            if (shared_page_get(s->fp->ip, offset, &page) != 0)
                return -1;
        } else {
            page = user_page_alloc(true);
            if (page == NULL)
                return -1;
            unalertable_acquire_sleeplock(&s->fp->ip->lock);
            usize n = PAGE_SIZE;
            if (offset >= s->fp->ip->entry.num_bytes)
                n = 0;
            else if (n > s->fp->ip->entry.num_bytes - offset)
                n = s->fp->ip->entry.num_bytes - offset;
            inodes.read(s->fp->ip, (u8 *)page, offset, n);
            release_sleeplock(&s->fp->ip->lock);
        }
    } else if (s->flags & ST_SHARED) {
        /* Shared anonymous mappings need a real shared frame: mapping the
         * permanent zero page writable would let one process corrupt every
         * other process's zero-filled memory. */
        page = user_page_alloc(true);
        if (page == NULL)
            return -1;
    } else {
        /* Private anonymous heap/stack/mmap and swap pages start on the
         * permanent zero page. The read-only PTE turns the first write into
         * COW. */
        page = get_zero_page();
        if (page == NULL)
            return -1;
    }

    /* Private writable mappings start read-only so their first write performs
     * COW. Shared writable file pages remain writable in every process. */
    if (s->flags & ST_EXEC)
        flags &= ~PTE_HIGH_NX;
    if (s->flags & ST_RO)
        flags |= PTE_RO;
    else if (!(s->flags & ST_SHARED))
        flags |= PTE_RO;
    *pte = K2P(page) | flags;
    arch_tlbi_vmalle1is();
    return 0;
}
