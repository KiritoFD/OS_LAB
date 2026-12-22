#include <aarch64/intrinsic.h>
#include <common/string.h>
#include <kernel/mem.h>
#include <kernel/paging.h>
#include <kernel/pt.h>
#include <kernel/printk.h>

/* The user VA space is the low half. Only bits [47:12] are translated; a
 * 4KB-granule 4-level table indexes them 9 bits at a time, L0 at the top. */
#define PT_INDEX_LEVEL(va, level) \
    (((va) >> (39 - 9 * (level))) & (N_PTE_PER_TABLE - 1))

PTEntriesPtr get_pte(struct pgdir *pgdir, u64 va, bool alloc)
{
    PTEntriesPtr table = pgdir->pt;

    if (table == NULL) {
        if (!alloc)
            return NULL;
        table = kalloc_page();
        if (table == NULL)
            return NULL;
        memset(table, 0, PAGE_SIZE);
        pgdir->pt = table;
    }

    for (int level = 0; level < 3; level++) {
        PTEntry *pte = &table[PT_INDEX_LEVEL(va, level)];

        if (!(*pte & PTE_VALID)) {
            if (!alloc)
                return NULL;
            void *next = kalloc_page();
            if (next == NULL)
                return NULL;
            memset(next, 0, PAGE_SIZE);
            *pte = K2P(next) | PTE_TABLE;
        }

        table = (PTEntriesPtr)P2K(PTE_ADDRESS(*pte));
    }
    return &table[PT_INDEX_LEVEL(va, 3)];
}

void init_pgdir(struct pgdir *pgdir)
{
    pgdir->pt = NULL;
    pgdir->mmap_hint = 0x1000000ull;
    init_spinlock(&pgdir->lock);
    init_list_node(&pgdir->section_head);
}

/* Recursively release page-table pages and any remaining user data pages.
 * Section-backed mappings are normally released by free_sections(); this leaf
 * pass also covers the initial stack and any mapping without section metadata. */
static void free_table(PTEntriesPtr table, int level)
{
    if (level < 3) {
        for (int i = 0; i < N_PTE_PER_TABLE; i++) {
            PTEntry pte = table[i];
            if ((pte & PTE_VALID) && (pte & PTE_TABLE) == PTE_TABLE)
                free_table((PTEntriesPtr)P2K(PTE_ADDRESS(pte)), level + 1);
        }
    } else {
        for (int i = 0; i < N_PTE_PER_TABLE; i++) {
            PTEntry pte = table[i];
            if ((pte & PTE_VALID) && (pte & PTE_USER))
                user_page_put((void *)P2K(PTE_ADDRESS(pte)));
        }
    }
    kfree_page(table);
}

void free_pgdir(struct pgdir *pgdir)
{
    free_sections(pgdir);
    if (pgdir->pt == NULL)
        return;
    free_table(pgdir->pt, 0);
    pgdir->pt = NULL;
    arch_tlbi_vmalle1is();
}

void attach_pgdir(struct pgdir *pgdir)
{
    extern PTEntries invalid_pt;
    if (pgdir->pt)
        arch_set_ttbr0(K2P(pgdir->pt));
    else
        arch_set_ttbr0(K2P(&invalid_pt));
}

static int copyout_checked(struct pgdir *pd, void *va, const void *p,
                           usize len, bool prepared);

void vmmap(struct pgdir *pd, u64 va, void *ka, u64 flags)
{
    PTEntriesPtr pte = get_pte(pd, va, true);
    ASSERT(pte != NULL);
    *pte = K2P(ka) | flags | PTE_VALID;
}

/*
 * Copy len bytes from p to user address va in page table pgdir.
 * Allocate physical pages if required.
 */
static int copyout_checked(struct pgdir *pd, void *va, const void *p,
                           usize len, bool prepared)
{
    const u8 *src = p;
    u64 addr = (u64)va;
    int ret = prepared
                  ? vm_check_resident_range(pd, addr, len, VM_ACCESS_WRITE)
                  : vm_prepare_user_range(pd, addr, len, VM_ACCESS_WRITE);
    if (ret != 0)
        return -1;
    while (len > 0) {
        PTEntriesPtr pte = get_pte(pd, addr, false);
        ASSERT(pte != NULL && (*pte & PTE_VALID) && (*pte & PTE_USER) &&
               !(*pte & PTE_RO));
        u8 *dst = (u8 *)P2K(PTE_ADDRESS(*pte)) + (addr & 0xfff);
        usize n = PAGE_SIZE - (addr & 0xfff);
        if (n > len)
            n = len;
        memcpy(dst, src, n);
        src += n;
        addr += n;
        len -= n;
    }
    return 0;
}

int copyout(struct pgdir *pd, void *va, void *p, usize len)
{
    return copyout_checked(pd, va, p, len, false);
}

int copyout_prepared(struct pgdir *pd, void *va, const void *p, usize len)
{
    return copyout_checked(pd, va, p, len, true);
}

int copyout_build(struct pgdir *pd, void *va, const void *p, usize len)
{
    u64 begin = (u64)va;
    if (pd == NULL || (len != 0 && (begin == 0 || begin >= USER_TOP ||
                                    len > USER_TOP - begin)))
        return -1;
    u64 end = begin + len;
    for (u64 current = begin; current < end; ) {
        struct section *s = section_at(pd, current);
        if (s == NULL || !(s->flags & ST_BUILD) ||
            !(s->prot & VM_PROT_WRITE) || (s->flags & ST_NONE))
            return -1;
        current = MIN(end, s->end);
    }
    return copyout_checked(pd, va, p, len, false);
}

/* Copy len bytes from user address va into the kernel buffer dst. */
static int copyin_checked(struct pgdir *pd, void *dst, void *va, usize len,
                          bool prepared)
{
    u8 *out = dst;
    u64 addr = (u64)va;
    int ret = prepared
                  ? vm_check_resident_range(pd, addr, len, VM_ACCESS_READ)
                  : vm_prepare_user_range(pd, addr, len, VM_ACCESS_READ);
    if (ret != 0)
        return -1;
    while (len > 0) {
        PTEntriesPtr pte = get_pte(pd, addr, false);
        ASSERT(pte != NULL && (*pte & PTE_VALID) && (*pte & PTE_USER));
        u8 *src = (u8 *)P2K(PTE_ADDRESS(*pte)) + (addr & 0xfff);
        usize n = PAGE_SIZE - (addr & 0xfff);
        if (n > len)
            n = len;
        memcpy(out, src, n);
        out += n;
        addr += n;
        len -= n;
    }
    return 0;
}

int copyin(struct pgdir *pd, void *dst, void *va, usize len)
{
    return copyin_checked(pd, dst, va, len, false);
}

int copyin_prepared(struct pgdir *pd, void *dst, void *va, usize len)
{
    return copyin_checked(pd, dst, va, len, true);
}
