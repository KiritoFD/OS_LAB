#include <aarch64/intrinsic.h>
#include <aarch64/mmu.h>
#include <common/rc.h>
#include <common/os_fault.h>
#include <common/spinlock.h>
#include <common/string.h>
#include <driver/memlayout.h>
#include <kernel/mem.h>

/**
 * Kernel memory allocator, in two layers.
 *
 * 1. kalloc_page()/kfree_page() -- physical frame allocator, O(1).
 *    Frames that have been released are kept on a singly linked list which is
 *    threaded through the frames themselves (a free frame stores the pointer to
 *    the next free frame in its first 8 bytes). Frames never handed out before
 *    are carved off the [end, PHYSTOP) range with a bump pointer, so no
 *    traversal is needed to find a free frame.
 *
 * 2. kalloc()/kfree() -- small object allocator, O(1).
 *    A request is rounded up to a power-of-two size class; every class owns a
 *    free list of equally sized blocks. The first time a class runs out of
 *    blocks, one physical page is turned into a slab of that class. Which class
 *    a page belongs to is recorded in slab_class[], so kfree() finds the class
 *    of a block with one array lookup instead of needing a per-block header.
 *    Blocks of a class are power-of-two aligned inside a page aligned page, so
 *    the alignment rule stated by the lab (2/4/8) always holds.
 *
 * All shared state is protected by spinlocks, the two locks are always taken in
 * the order slab_lock -> page_lock and never the other way round.
 */

RefCount kalloc_page_cnt;

/* End of the kernel image, provided by src/linker.ld */
extern char end[];

/* ------------------------------------------------------------------ */
/* physical frame allocator                                            */
/* ------------------------------------------------------------------ */

/* Number of physical pages between EXTMEM and PHYSTOP. */
#define NPAGE ((PHYSTOP - EXTMEM) / PAGE_SIZE)

/* slab_class[page] == 0 means "plain page", otherwise it stores class + 1. */
static u8 slab_class[NPAGE];

/* Number of user page-table references to each ordinary frame.  Kernel-only
 * frames and the permanent zero page keep a zero count.  Keeping this metadata
 * outside the frame leaves all 4096 bytes available to user code. */
static u32 user_page_refs[NPAGE];

static SpinLock page_lock;
static void *page_free_list;    /* head of the reclaimed frames */
static u64 page_free_list_count;
static u64 page_allocations;
static u64 page_first_page;      /* first frame managed by this allocator */
static u64 page_first_unused;   /* first frame never handed out (physical) */

#ifdef OS_LAB_FAULT_INJECTION
static int object_alloc_fail_after = -1;
static int page_alloc_fail_after = -1;

static bool allocation_should_fail(int *countdown)
{
    int remaining = __atomic_load_n(countdown, __ATOMIC_RELAXED);
    while (remaining >= 0) {
        int next = remaining == 0 ? -1 : remaining - 1;
        if (__atomic_compare_exchange_n(countdown, &remaining, next, false,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            return remaining == 0;
    }
    return false;
}

void kalloc_fail_after(int kind, int successful_allocations)
{
    int *countdown = kind == OS_FAULT_ALLOC_OBJECT
                         ? &object_alloc_fail_after
                         : &page_alloc_fail_after;
    __atomic_store_n(countdown, successful_allocations, __ATOMIC_RELAXED);
}
#endif

/* Physical page number of a kernel virtual address, in [0, NPAGE). */
static INLINE usize page_no(void *p)
{
    return (usize)(K2P(p) - EXTMEM) / PAGE_SIZE;
}

void kinit()
{
    init_rc(&kalloc_page_cnt);
    init_spinlock(&page_lock);

    page_free_list = NULL;
    page_free_list_count = 0;
    page_allocations = 0;
    page_first_page = round_up((u64)K2P((u64)end), PAGE_SIZE);
    page_first_unused = page_first_page;
}

void *kalloc_page()
{
#ifdef OS_LAB_FAULT_INJECTION
    if (allocation_should_fail(&page_alloc_fail_after))
        return NULL;
#endif
    void *p = NULL;

    acquire_spinlock(&page_lock);
    if (page_free_list) {
        p = page_free_list;
        page_free_list = *(void **)p;
        page_free_list_count--;
    } else if (page_first_unused < PHYSTOP) {
        p = (void *)P2K(page_first_unused);
        page_first_unused += PAGE_SIZE;
    }
    if (p)
        page_allocations++;
    release_spinlock(&page_lock);

    if (!p)
        return NULL;

    increment_rc(&kalloc_page_cnt);
    slab_class[page_no(p)] = 0;
    return p;
}

void kfree_page(void *p)
{
    if (!p)
        return;

    slab_class[page_no(p)] = 0;

    acquire_spinlock(&page_lock);
    *(void **)p = page_free_list;
    page_free_list = p;
    page_free_list_count++;
    release_spinlock(&page_lock);

    decrement_rc(&kalloc_page_cnt);
}

/* ------------------------------------------------------------------ */
/* small object allocator                                              */
/* ------------------------------------------------------------------ */

#define SLAB_MIN_SHIFT 4 /* smallest block: 16 bytes */
#define SLAB_NCLASS 8    /* 16, 32, 64, ..., 2048 (== PAGE_SIZE / 2) */

static void *slab_free[SLAB_NCLASS];
static SpinLock slab_lock;

/* Index of the smallest class that can hold `size` bytes. */
static INLINE int slab_class_of(usize size)
{
    int i = 0;

    while ((1ull << (SLAB_MIN_SHIFT + i)) < size)
        i++;

    return i;
}

/* Turn one fresh page into a slab of class `ci` and return its block list. */
static void *slab_grow(int ci)
{
    u64 bsize = 1ull << (SLAB_MIN_SHIFT + ci);
    void *pg = kalloc_page();

    if (!pg)
        return NULL;

    slab_class[page_no(pg)] = (u8)(ci + 1);

    void *head = NULL;
    for (u64 off = 0; off + bsize <= PAGE_SIZE; off += bsize) {
        void *blk = (void *)((u64)pg + off);
        *(void **)blk = head;
        head = blk;
    }

    return head;
}

void *kalloc(unsigned long long size)
{
    if (size == 0 || size > PAGE_SIZE / 2)
        return NULL;

#ifdef OS_LAB_FAULT_INJECTION
    if (allocation_should_fail(&object_alloc_fail_after))
        return NULL;
#endif

    int ci = slab_class_of((usize)size);

    acquire_spinlock(&slab_lock);
    if (!slab_free[ci]) {
        slab_free[ci] = slab_grow(ci);
        if (!slab_free[ci]) {
            release_spinlock(&slab_lock);
            return NULL;
        }
    }
    void *p = slab_free[ci];
    slab_free[ci] = *(void **)p;
    release_spinlock(&slab_lock);

    return p;
}

void kfree(void *ptr)
{
    if (!ptr)
        return;

    u8 tag = slab_class[page_no(ptr)];
    if (tag == 0)
        return; /* not a block handed out by kalloc() */

    int ci = tag - 1;

    acquire_spinlock(&slab_lock);
    *(void **)ptr = slab_free[ci];
    slab_free[ci] = ptr;
    release_spinlock(&slab_lock);
}

/* Number of physical pages still unused by the frame allocator. Used by the
 * pstat syscall to report free memory to user programs. */
u64 left_page_cnt()
{
    return (PHYSTOP - page_first_unused) / PAGE_SIZE;
}

/* Snapshot the frames managed by the allocator, including reclaimed frames.
 * Keep both values under page_lock so an allocation/free cannot be counted in
 * neither or both sides of the snapshot. */
void physical_page_stats(u64 *total, u64 *free, u64 *allocations)
{
    acquire_spinlock(&page_lock);
    *total = (PHYSTOP - page_first_page) / PAGE_SIZE;
    *free = page_free_list_count +
            (PHYSTOP - page_first_unused) / PAGE_SIZE;
    if (allocations)
        *allocations = page_allocations;
    release_spinlock(&page_lock);
}

/* A single shared zero page, used for anonymous COW / swap mappings. */
static void *zero_page;

void *get_zero_page()
{
    acquire_spinlock(&page_lock);
    if (zero_page == NULL) {
        release_spinlock(&page_lock);
        void *p = kalloc_page();
        if (p == NULL)
            return NULL;
        memset(p, 0, PAGE_SIZE);
        acquire_spinlock(&page_lock);
        if (zero_page == NULL)
            zero_page = p;
        else {
            release_spinlock(&page_lock);
            kfree_page(p);
            return zero_page;
        }
    }
    void *ret = zero_page;
    release_spinlock(&page_lock);
    return ret;
}

/* Allocate a frame owned by one user mapping. */
void *user_page_alloc(bool zero)
{
    void *page = kalloc_page();
    if (page == NULL)
        return NULL;
    if (zero)
        memset(page, 0, PAGE_SIZE);
    acquire_spinlock(&page_lock);
    user_page_refs[page_no(page)] = 1;
    release_spinlock(&page_lock);
    return page;
}

/* Add one page-table reference to an existing user frame. */
void *user_page_dup(void *page)
{
    if (page == NULL)
        return NULL;
    acquire_spinlock(&page_lock);
    if (page == zero_page) {
        release_spinlock(&page_lock);
        return page;
    }
    usize no = page_no(page);
    if (no >= NPAGE || user_page_refs[no] == 0) {
        release_spinlock(&page_lock);
        return NULL;
    }
    user_page_refs[no]++;
    release_spinlock(&page_lock);
    return page;
}

/* Drop one user mapping reference, releasing the frame at the last reference. */
void user_page_put(void *page)
{
    if (page == NULL)
        return;
    acquire_spinlock(&page_lock);
    if (page == zero_page) {
        release_spinlock(&page_lock);
        return;
    }
    usize no = page_no(page);
    if (no >= NPAGE || user_page_refs[no] == 0) {
        release_spinlock(&page_lock);
        return;
    }
    bool last = --user_page_refs[no] == 0;
    release_spinlock(&page_lock);
    if (last)
        kfree_page(page);
}
