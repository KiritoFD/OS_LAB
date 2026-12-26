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
#define ST_NONE (1 << 7)   /* PROT_NONE: retain the VMA, not resident access. */
#define ST_MMAP (1 << 8)   /* User-created mmap VMA, replaceable by MAP_FIXED. */
#define ST_BUILD (1 << 9)  /* Exec-only authorized initial stack construction. */
#define ST_TEXT (ST_FILE | ST_RO | ST_EXEC)
#define ST_DATA ST_FILE
#define ST_BSS ST_FILE

#define VM_PROT_READ  (1u << 0)
#define VM_PROT_WRITE (1u << 1)
#define VM_PROT_EXEC  (1u << 2)

#define VM_ACCESS_READ  VM_PROT_READ
#define VM_ACCESS_WRITE VM_PROT_WRITE
#define VM_ACCESS_EXEC  VM_PROT_EXEC

/* User mappings stay below 1 GiB; the kernel occupies the high half. */
#define USER_TOP 0x40000000ull
#define HEAP_BASE 0x1000000ull

struct section {
    u64 flags;
    u64 begin;
    u64 end;
    ListNode stnode;

    /* File-backed sections keep the mapping alive after close(fd). */
    struct file *fp;
    u64 offset;
    u64 length;

    /* Current and maximum permissions. max_prot records the original backing
     * capability so mprotect cannot manufacture write/execute access. */
    u8 prot;
    u8 max_prot;

    /* Shared anonymous mappings hold a sparse page-indexed backing object. */
    struct anon_backing *anon;
};

int pgfault_handler(u64 iss, bool instruction);
void init_sections(ListNode *section_head);
void free_sections(struct pgdir *pd);
int copy_sections(ListNode *from_head, ListNode *to_head);
void vm_register_section(struct pgdir *pd, struct section *s);
int vm_init_shared_anon(struct section *s);
void vm_discard_section(struct section *s);
u64 sbrk(i64 size);

struct section *section_at(struct pgdir *pd, u64 va);
bool user_mapping_writable(struct pgdir *pd, u64 va);
int resolve_user_cow(struct pgdir *pd, u64 va);
int vm_check_range(struct pgdir *pd, u64 va, usize len, unsigned access);
int vm_check_resident_range(struct pgdir *pd, u64 va, usize len,
                            unsigned access);
int vm_ensure_page(struct pgdir *pd, u64 va, unsigned access);
int vm_copyout_page(struct pgdir *pd, u64 va, const void *src, usize len);
int vm_prepare_user_range(struct pgdir *pd, u64 va, usize len,
                          unsigned access);

int vm_mprotect(struct pgdir *pd, u64 begin, u64 length, unsigned prot);
int vm_msync(struct pgdir *pd, u64 begin, u64 length, int flags);
int vm_madvise(struct pgdir *pd, u64 begin, u64 length, int advice);

/* Unmap the page-aligned intersection with [begin,end), splitting section
 * metadata as needed. Shared writable file pages are written back first. */
int unmap_range(struct pgdir *pd, u64 begin, u64 end);
int unmap_page(struct pgdir *pd, struct section *s, u64 va);

/* Registry operations used when a MAP_SHARED page is inherited by fork. */
/* The caller holds ip->write_lock through shared alias and child-PTE publish. */
int shared_page_hold_locked(Inode *ip, u64 offset, void *page,
                            struct pgdir *pd, u64 va);
void shared_page_read(Inode *ip, u64 offset, void *buf, usize len);
/* Caller holds ip->write_lock. Revoke writable aliases before updating frames. */
void shared_page_write(Inode *ip, u64 offset, const void *buf, usize len,
                       usize old_size);
int shared_page_sync_inode(Inode *ip);
int shared_page_last_writeback_error(void);
/* The caller must hold ip->write_lock. `limit` bounds flushed file offsets. */
int shared_page_sync_inode_locked(Inode *ip, usize limit);
/* The caller must hold ip->write_lock and have completed inode truncate. */
void shared_page_truncate(Inode *ip, usize old_size, usize new_size);
