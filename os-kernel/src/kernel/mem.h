#pragma once
#include <aarch64/mmu.h>
#include <common/defines.h>
#include <common/list.h>
#include <common/rc.h>

#define PAGE_COUNT ((P2K(PHYSTOP) - PAGE_BASE((u64) & end)) / PAGE_SIZE - 1)

struct page {
    RefCount ref;
};

void kinit();
/* Legacy count of frames not yet issued by the bump allocator. */
u64 left_page_cnt();
/* Locked snapshot of allocator-managed physical pages, including its free list. */
/* `allocations` is optional for legacy snapshot versions. */
void physical_page_stats(u64 *total, u64 *free, u64 *allocations);

WARN_RESULT void *kalloc_page();
void kfree_page(void *);

WARN_RESULT void *kalloc(unsigned long long);
void kfree(void *);

WARN_RESULT void *get_zero_page();

#ifdef OS_LAB_FAULT_INJECTION
void kalloc_fail_after(int kind, int successful_allocations);
#endif

/* User-frame references support COW and MAP_SHARED without embedding metadata
 * in the frame itself. The permanent zero page is never released. */
WARN_RESULT void *user_page_alloc(bool zero);
WARN_RESULT void *user_page_dup(void *page);
void user_page_put(void *page);
