#pragma once

#include <aarch64/mmu.h>
#include <common/list.h>
#include <common/spinlock.h>

struct pgdir {
    PTEntriesPtr pt;
    SpinLock lock;
    ListNode section_head;
    u64 mmap_hint;
};

void init_pgdir(struct pgdir *pgdir);
WARN_RESULT PTEntriesPtr get_pte(struct pgdir *pgdir, u64 va, bool alloc);
void free_pgdir(struct pgdir *pgdir);
void attach_pgdir(struct pgdir *pgdir);
void vmmap(struct pgdir *pd, u64 va, void *ka, u64 flags);
int copyout(struct pgdir *pd, void *va, void *p, usize len);
/* No allocation/fault-in: the caller must have prepared the full range. */
int copyout_prepared(struct pgdir *pd, void *va, const void *p, usize len);
/* Exec-only; requires a writable section marked ST_BUILD. */
int copyout_build(struct pgdir *pd, void *va, const void *p, usize len);
int copyin(struct pgdir *pd, void *dst, void *va, usize len);
/* No allocation/fault-in: the caller must have prepared the full range. */
int copyin_prepared(struct pgdir *pd, void *dst, void *va, usize len);
