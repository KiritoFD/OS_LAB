#include <aarch64/intrinsic.h>
#include <aarch64/mmu.h>
#include <common/defines.h>
#include <common/list.h>
#include <common/spinlock.h>
#include <common/string.h>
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

static int shared_page_get(Inode *ip, u64 offset, void **result);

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
    _for_in_list(node, &pd->section_head) {
        struct section *s = container_of(node, struct section, stnode);
        if (va >= s->begin && va < s->end)
            return s;
    }
    return NULL;
}

static void *shared_anon_page(struct anon_backing *backing, u64 offset)
{
    struct pgdir *frames = &backing->frames;
    acquire_spinlock(&frames->lock);
    PTEntriesPtr pte = get_pte(frames, offset, true);
    if (pte && !(*pte & PTE_VALID)) {
        void *page = user_page_alloc(true);
        if (page)
            *pte = K2P(page) | PTE_USER_DATA | PTE_HIGH_NX;
    }
    void *page = pte && (*pte & PTE_VALID)
        ? user_page_dup((void *)P2K(PTE_ADDRESS(*pte))) : NULL;
    release_spinlock(&frames->lock);
    return page;
}

static int resolve_user_cow(PTEntriesPtr pte)
{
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
    arch_tlbi_vmalle1is();
    user_page_put(old);
    return 0;
}

int prepare_user_range(struct pgdir *pd, u64 addr, usize size, bool write)
{
    if (!size)
        return 0;
    if (!pd || !addr || addr >= USER_TOP || size > USER_TOP - addr)
        return -1;
    u64 end = addr + size;
    /* Reject holes and protection violations before allocating any pages. */
    for (u64 pos = addr; pos < end;) {
        struct section *s = section_at(pd, pos);
        if (!s || (write && (s->flags & ST_RO)))
            return -1;
        pos = s->end;
    }
    for (u64 pos = addr; pos < end; pos = PAGE_BASE(pos) + PAGE_SIZE)
        if (resolve_user_page(pd, pos, write))
            return -1;
    return 0;
}

int resolve_user_page(struct pgdir *pd, u64 va, bool write)
{
    u64 addr = PAGE_BASE(va);
    struct section *s = section_at(pd, va);
    if (!s || (write && (s->flags & ST_RO)))
        return -1;

    PTEntriesPtr pte = get_pte(pd, addr, true);
    if (pte == NULL)
        return -1;
    if (*pte & PTE_VALID) {
        if (!(*pte & PTE_USER))
            return -1;
        return write ? resolve_user_cow(pte) : 0;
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
            usize got = inodes.read(s->fp->ip, (u8 *)page, offset, n);
            shared_page_read(s->fp->ip, offset, page, got);
            release_sleeplock(&s->fp->ip->lock);
            if (got != n || block_device_failed()) {
                user_page_put(page);
                return -1;
            }
        }
    } else if (s->anon) {
        page = shared_anon_page(s->anon, s->offset + addr - s->begin);
        if (page == NULL)
            return -1;
    } else {
        page = write ? user_page_alloc(true) : get_zero_page();
        if (page == NULL)
            return -1;
    }

    if (s->flags & ST_EXEC)
        flags &= ~PTE_HIGH_NX;
    if ((s->flags & ST_RO) || page == get_zero_page())
        flags |= PTE_RO;
    *pte = K2P(page) | flags;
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

/* Acquire both references before another CPU can drop the last mapping.
 * user_page_dup only increments a counter; it cannot allocate or sleep. */
static void *shared_page_ref_locked(struct shared_page *sp)
{
    void *page = user_page_dup(sp->page);
    if (page)
        sp->refs++;
    return page;
}

int shared_page_hold(Inode *ip, u64 offset, void *page)
{
    acquire_spinlock(&shared_page_lock);
    struct shared_page *sp = shared_page_find_locked(ip, offset);
    bool held = sp && sp->page == page && shared_page_ref_locked(sp);
    release_spinlock(&shared_page_lock);
    return held ? 0 : -1;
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
        u8 *dst = (u8 *)sp->page + (lo - sp->offset);
        if (buf)
            memcpy(dst, (const u8 *)buf + (lo - offset), hi - lo);
        else
            memset(dst, 0, hi - lo);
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
        *result = shared_page_ref_locked(sp);
        release_spinlock(&shared_page_lock);
        return *result ? 0 : -1;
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
    if (inodes.read(ip, (u8 *)page, offset, n) != n || block_device_failed()) {
        release_sleeplock(&ip->lock);
        user_page_put(page);
        return -1;
    }

    /* Publish before releasing the inode: a concurrent (p)write must either
     * precede the read above or update the published page. */
    acquire_spinlock(&shared_page_lock);
    sp = shared_page_find_locked(ip, offset);
    if (sp != NULL) {
        /* Another CPU populated the same file page while we were reading. */
        *result = shared_page_ref_locked(sp);
        release_spinlock(&shared_page_lock);
        release_sleeplock(&ip->lock);
        user_page_put(page);
        return *result ? 0 : -1;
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
            release_sleeplock(&ip->lock);
            *result = page;
            return 0;
        }
    }
    release_spinlock(&shared_page_lock);
    release_sleeplock(&ip->lock);
    user_page_put(page);
    return -1;
}

static void hold_backing(struct section *s)
{
    if (s->fp)
        file_dup(s->fp);
    if (s->anon)
        increment_rc(&s->anon->refs);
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
        hold_backing(dst);
        _insert_into_list(to_head, &dst->stnode);
    }
    return 0;
}

/* No hardware dirty bits: compare against the underlying inode, not the
 * read(2) view which already includes this mapping. In particular, clean
 * zero-filled holes must not consume disk space during sync or unmap. */
static int writeback_blocks(OpContext *ctx, Inode *ip, u8 *data, usize pos, usize end)
{
    u8 old[BLOCK_SIZE];
    while (pos < end) {
        usize n = MIN(end - pos, (usize)BLOCK_SIZE);
        if (inodes.read(ip, old, pos, n) != n || block_device_failed())
            return -EIO;
        if (memcmp(old, data, n) && inodes.write(ctx, ip, data, pos, n) != n)
            return -ENOSPC;
        pos += n;
        data += n;
    }
    return 0;
}

/* Page-aligned start. Keep the same four-data-block transaction budget as
 * ordinary writes, and never include the padding beyond the current EOF. */
static int writeback_page(Inode *ip, u8 *page, usize pos, usize len)
{
    usize end = pos + len;
    while (pos < end) {
        OpContext ctx;
        bcache.begin_op(&ctx);
        inodes.lock(ip);
        end = MIN(end, (usize)ip->entry.num_bytes);
        usize next = MIN(end, pos + 4 * BLOCK_SIZE);
        int result = writeback_blocks(&ctx, ip, page, pos, next);
        inodes.unlock(ip);
        bcache.end_op(&ctx);
        if (block_device_failed())
            return -EIO;
        if (result || next == end)
            return result;
        page += next - pos;
        pos = next;
    }
    return 0;
}

int shared_pages_sync(Inode *ip)
{
    if (block_device_failed())
        return -EIO;
    /* io_lock excludes every drop for this inode, so the frame stays live
     * while the registry spinlock is released for blocking I/O. New faults
     * can still publish pages; we never walk another process's page table. */
    acquire_spinlock(&shared_page_lock);
    for (int i = 0; i < SHARED_PAGE_SLOTS; i++) {
        struct shared_page *sp = &shared_pages[i];
        if (!sp->used || sp->inode_no != ip->inode_no)
            continue;
        u8 *page = sp->page;
        usize offset = sp->offset;
        release_spinlock(&shared_page_lock);
        int result = writeback_page(ip, page, offset, PAGE_SIZE);
        if (result)
            return result;
        acquire_spinlock(&shared_page_lock);
    }
    release_spinlock(&shared_page_lock);

    int result = ip->writeback_error;
    ip->writeback_error = 0;
    return result;
}

/* Drop one resident mapping. The caller must have established that the page
 * belongs to s. */
void unmap_page(struct pgdir *pd, struct section *s, u64 va)
{
    PTEntriesPtr pte = get_pte(pd, va, false);
    if (pte == NULL || !(*pte & PTE_VALID))
        return;

    void *page = (void *)P2K(PTE_ADDRESS(*pte));
    if ((s->flags & ST_FILE) && (s->flags & ST_SHARED) && s->fp != NULL) {
        Inode *ip = s->fp->ip;
        u64 delta = va - s->begin;
        unalertable_acquire_sleeplock(&ip->io_lock);
        if (!(s->flags & ST_RO) && s->fp->writable && delta < s->length) {
            usize n = MIN((u64)PAGE_SIZE, s->length - delta);
            int error = writeback_page(ip, page, s->offset + delta, n);
            if (error)
                ip->writeback_error = error;
        }
        shared_page_drop(ip, s->offset + delta);
        release_sleeplock(&ip->io_lock);
    }
    *pte = 0;
    arch_tlbi_vmalle1is();
    user_page_put(page);
}

void free_section(struct section *s)
{
    if ((s->flags & ST_FILE) && s->fp != NULL)
        file_close(s->fp);
    if (s->anon && decrement_rc(&s->anon->refs)) {
        free_pgdir(&s->anon->frames);
        kfree(s->anon);
    }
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
                hold_backing(tail);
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
    return 0;
}

void free_sections(struct pgdir *pd)
{
    unmap_range(pd, 0, USER_TOP);
}

u64 sbrk(i64 size)
{
    return size % PAGE_SIZE ? (u64)-1 : resize_heap(size);
}

u64 resize_heap(i64 size)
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
    if (!heap)
        return (u64)-1;

    u64 old_end = heap->end;
    if (size > 0) {
        u64 grow = (u64)size;
        if (grow > USER_TOP - old_end)
            return (u64)-1;
        _for_in_list(node, &p->pgdir.section_head) {
            struct section *s = container_of(node, struct section, stnode);
            if (s != heap && s->begin < old_end + grow && s->end > old_end)
                return (u64)-1;
        }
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
        heap->end = new_end;
    }
    return old_end;
}

int pgfault_handler(u64 iss, bool instruction)
{
    struct pgdir *pd = &thisproc()->pgdir;
    u64 fault = arch_get_far();
    struct section *s = section_at(pd, fault);
    if (!s || (instruction && !(s->flags & ST_EXEC)))
        return -1;
    /* FSC 0b0001xx: translation fault. 0b0011xx: permission fault. */
    u64 kind = iss & 0x3c;
    bool write = !instruction && (iss & DATA_ABORT_WNR);
    if (kind != 4 && !(kind == 12 && write))
        return -1;
    return resolve_user_page(pd, fault, write);
}
