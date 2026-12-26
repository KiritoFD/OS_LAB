#pragma once

#include <aarch64/mmu.h>
#include <kernel/proc.h>

#define ST_FILE 1
#define ST_SWAP (1 << 1)
#define ST_RO (1 << 2)
#define ST_HEAP (1 << 3)
#define ST_SHARED (1 << 4) /* MAP_SHARED: inherited writable pages are shared. */
#define ST_ANON (1 << 5)   /* demand-filled anonymous mmap, distinct from brk. */
#define ST_EXEC (1 << 6)   /* instruction fetch permitted; otherwise NX. */
#define ST_MMAP (1 << 7)   /* Only mmap-created regions can be replaced. */
#define ST_TEXT (ST_FILE | ST_RO | ST_EXEC)
#define ST_DATA ST_FILE
#define ST_BSS ST_FILE

/* User mappings stay below 1 GiB; the kernel occupies the high half. */
#define USER_TOP 0x40000000ull
#define HEAP_BASE 0x1000000ull

/* A sparse offset -> frame tree, never installed in TTBR0. Its entries own
 * one reference independently of the mappings in each process. */
struct anon_backing {
    RefCount refs;
    struct pgdir frames;
};

struct section {
    u64 flags;
    u64 begin;
    u64 end;
    ListNode stnode;

    /* File-backed sections keep the mapping alive after close(fd). */
    struct file *fp;
    struct anon_backing *anon;
    u64 offset;
    u64 length;
};

int pgfault_handler(u64 iss, bool instruction);
void init_sections(ListNode *section_head);
void free_sections(struct pgdir *pd);
int copy_sections(ListNode *from_head, ListNode *to_head);
u64 sbrk(i64 size);
u64 resize_heap(i64 size);

struct section *section_at(struct pgdir *pd, u64 va);
int resolve_user_page(struct pgdir *pd, u64 va, bool write);
int prepare_user_range(struct pgdir *pd, u64 addr, usize size, bool write);
void free_section(struct section *s);

/* Unmap the page-aligned intersection with [begin,end), splitting section
 * metadata as needed. Shared writable file pages are written back first. */
int unmap_range(struct pgdir *pd, u64 begin, u64 end);
void unmap_page(struct pgdir *pd, struct section *s, u64 va);

/* Registry operations used when a MAP_SHARED page is inherited by fork. */
int shared_page_hold(Inode *ip, u64 offset, void *page);
void shared_page_read(Inode *ip, u64 offset, void *buf, usize len);
/* A NULL source clears a newly exposed sparse range in resident pages. */
void shared_page_write(Inode *ip, u64 offset, const void *buf, usize len);
/* Caller holds ip->io_lock, but no inode data lock or log reservation. */
int shared_pages_sync(Inode *ip);
