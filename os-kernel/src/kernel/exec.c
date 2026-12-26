#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <common/string.h>
#include <common/defines.h>
#include <kernel/proc.h>
#include <kernel/sched.h>
#include <kernel/syscall.h>
#include <kernel/pt.h>
#include <kernel/mem.h>
#include <kernel/paging.h>
#include <fs/file.h>
#include <fs/inode.h>

#define MAX_ARGS 16
#define MAX_ARG_BYTES 2048
#define USER_STACK_TOP HEAP_BASE
#define USER_STACK_BOTTOM 0x800000ull

/* Validate the old vector one slot at a time. Store only addresses in the
 * new stack; argument text must never pass through the pathname buffer. */
static int push_vector(struct pgdir *pd, char *const vector[], u64 *sp,
                       u64 *words, usize *used)
{
    for (int i = 0; vector; i++) {
        char *text;
        if (!user_readable(&vector[i], sizeof(text)) ||
            copyin(&thisproc()->pgdir, &text, (void *)&vector[i], sizeof(text)))
            return -EFAULT;
        if (!text)
            break;
        if (i == MAX_ARGS)
            return -E2BIG;
        usize len = user_strlen(text, MAX_ARG_BYTES);
        if (!len)
            return user_readable(text, MAX_ARG_BYTES) ? -E2BIG : -EFAULT;
        *sp -= len;
        if (copyout(pd, (void *)*sp, text, len))
            return -ENOMEM;
        words[(*used)++] = *sp;
    }
    words[(*used)++] = 0;
    return 0;
}

static int build_stack(struct pgdir *pd, char *const argv[], char *const envp[], u64 *sp)
{
    struct section *stack = kalloc(sizeof(*stack));
    if (!stack)
        return -ENOMEM;
    *stack = (struct section){ .flags = ST_ANON, .begin = USER_STACK_BOTTOM,
        .end = USER_STACK_TOP, .length = USER_STACK_TOP - USER_STACK_BOTTOM };
    _insert_into_list(&pd->section_head, &stack->stnode);
    struct section *heap = kalloc(sizeof(*heap));
    if (!heap)
        return -ENOMEM;
    *heap = (struct section){ .flags = ST_HEAP, .begin = HEAP_BASE, .end = HEAP_BASE };
    _insert_into_list(&pd->section_head, &heap->stnode);

    /* argc, argv + NULL, envp + NULL and two auxiliary-vector pairs. */
    u64 words[2 * MAX_ARGS + 7];
    usize used = 1;
    *sp = USER_STACK_TOP;
    int ret = push_vector(pd, argv, sp, words, &used);
    if (ret)
        return ret;
    words[0] = used - 2;
    ret = push_vector(pd, envp, sp, words, &used);
    if (ret)
        return ret;
    words[used++] = AT_PAGESZ;
    words[used++] = PAGE_SIZE;
    words[used++] = AT_NULL;
    words[used++] = 0;
    *sp = (*sp - used * sizeof(u64)) & ~15ull;
    return copyout(pd, (void *)*sp, words, used * sizeof(u64)) ? -ENOMEM : 0;
}

int execve(const char *path, char *const argv[], char *const envp[])
{
    Proc *p = thisproc();
    char kpath[256];
    usize path_len = user_strlen(path, sizeof(kpath));
    if (!path_len || copyin(&p->pgdir, kpath, (void *)path, path_len))
        return -EFAULT;
    kpath[path_len - 1] = 0;
    int ret;

    Inode *ip = namei(kpath, NULL);
    if (ip == NULL)
        return -ENOENT;

    struct pgdir new_pgdir;
    init_pgdir(&new_pgdir);
    Elf64_Ehdr ehdr;
    if (ip->entry.type != INODE_REGULAR ||
        inodes.read(ip, (u8 *)&ehdr, 0, sizeof(ehdr)) != sizeof(ehdr)) {
        ret = -ENOEXEC;
        goto fail;
    }
    if (memcmp(ehdr.e_ident, ELFMAG, SELFMAG) != 0 ||
        ehdr.e_ident[EI_CLASS] != ELFCLASS64 ||
        ehdr.e_ident[EI_DATA] != ELFDATA2LSB ||
        ehdr.e_ident[EI_VERSION] != EV_CURRENT ||
        ehdr.e_type != ET_EXEC || ehdr.e_machine != EM_AARCH64 ||
        ehdr.e_version != EV_CURRENT || ehdr.e_phentsize != sizeof(Elf64_Phdr) ||
        ehdr.e_ehsize != sizeof(ehdr) || (ehdr.e_entry & 3) ||
        ehdr.e_phnum == 0 || ehdr.e_phnum > 8) {
        ret = -ENOEXEC;
        goto fail;
    }

    Elf64_Phdr phdr[8];
    usize phsz = (usize)ehdr.e_phnum * sizeof(Elf64_Phdr);
    usize file_size = ip->entry.num_bytes;
    if (ehdr.e_phoff > file_size || phsz > file_size - ehdr.e_phoff ||
        inodes.read(ip, (u8 *)phdr, ehdr.e_phoff, phsz) != phsz) {
        ret = -ENOEXEC;
        goto fail;
    }

    bool entry_mapped = false;
    for (int i = 0; i < ehdr.e_phnum; i++) {
        if (phdr[i].p_type == PT_INTERP || phdr[i].p_type == PT_DYNAMIC) {
            ret = -ENOEXEC;
            goto fail;
        }
        if (phdr[i].p_type != PT_LOAD)
            continue;
        u64 vaddr = phdr[i].p_vaddr;
        u64 memsz = phdr[i].p_memsz;
        u64 filesz = phdr[i].p_filesz;
        u64 align = phdr[i].p_align;
        if (vaddr < PAGE_SIZE || vaddr >= USER_STACK_BOTTOM || memsz < filesz ||
            memsz > USER_STACK_BOTTOM - vaddr || phdr[i].p_offset > file_size ||
            filesz > file_size - phdr[i].p_offset ||
            (align > 1 && ((align & (align - 1)) ||
                ((vaddr ^ phdr[i].p_offset) & (align - 1))))) {
            ret = -ENOEXEC;
            goto fail;
        }
        if (!memsz)
            continue;
        if (ehdr.e_entry >= vaddr && ehdr.e_entry < vaddr + filesz &&
            (phdr[i].p_flags & PF_X))
            entry_mapped = true;

        u64 seg_end = vaddr + memsz;
        u64 file_end = vaddr + filesz;
        for (u64 va = PAGE_BASE(vaddr); va < seg_end; va += PAGE_SIZE) {
            PTEntriesPtr pte = get_pte(&new_pgdir, va, true);
            if (pte == NULL || (*pte & PTE_VALID)) {
                ret = pte ? -ENOEXEC : -ENOMEM;
                goto fail;
            }
            u64 lo = vaddr > va ? vaddr : va;
            u64 hi = va + PAGE_SIZE;
            if (file_end < hi)
                hi = file_end;
            bool zero_fill = lo >= hi;
            void *page = zero_fill ? get_zero_page() : user_page_alloc(true);
            if (page == NULL) {
                ret = -ENOMEM;
                goto fail;
            }
            if (lo < hi) {
                usize foff = phdr[i].p_offset + (lo - vaddr);
                usize want = hi - lo;
                if (inodes.read(ip, (u8 *)page + (lo - va), foff, want) !=
                    want) {
                    user_page_put(page);
                    ret = -ENOEXEC;
                    goto fail;
                }
            }
            /* Every private executable/data page starts read-only. Writable
             * segments COW on their first write; read-only segments fault. */
            u64 perm = PTE_USER_DATA | PTE_RO | PTE_VALID;
            if (!(phdr[i].p_flags & PF_X))
                perm |= PTE_HIGH_NX;
            *pte = K2P(page) | perm;
        }

        struct section *sec = kalloc(sizeof(*sec));
        if (sec == NULL) {
            ret = -ENOMEM;
            goto fail;
        }
        memset(sec, 0, sizeof(*sec));
        sec->flags = (phdr[i].p_flags & PF_W) ? 0 : ST_RO;
        if (phdr[i].p_flags & PF_X)
            sec->flags |= ST_EXEC;
        sec->begin = PAGE_BASE(vaddr);
        sec->end = PAGE_BASE((seg_end + PAGE_SIZE - 1));
        sec->offset = phdr[i].p_offset;
        sec->length = filesz;
        _insert_into_list(&new_pgdir.section_head, &sec->stnode);
    }
    if (!entry_mapped) {
        ret = -ENOEXEC;
        goto fail;
    }
    /* argv/envp can fault in pages of the executable itself. */
    inodes.unlock(ip);
    inodes.put(NULL, ip);
    ip = NULL;
    u64 sp;
    ret = build_stack(&new_pgdir, argv, envp, &sp);
    if (ret)
        goto fail;

    /* Commit point: all validation and copies succeeded. */
    for (int fd = 0; fd < NOFILE; fd++) {
        if ((p->oftable.fdflags[fd] & FD_CLOEXEC) &&
            p->oftable.fd[fd] != NULL) {
            File *f = p->oftable.fd[fd];
            p->oftable.fd[fd] = NULL;
            p->oftable.fdflags[fd] = 0;
            file_close(f);
        }
    }

    free_pgdir(&p->pgdir);
    p->pgdir = new_pgdir;
    ListNode *head = &p->pgdir.section_head;
    head->next->prev = head->prev->next = head;
    attach_pgdir(&p->pgdir);

    UserContext *ctx = p->ucontext;
    memset(ctx, 0, sizeof(*ctx));
    ctx->sp_el0 = sp;
    ctx->elr_el1 = ehdr.e_entry;
    ctx->spsr_el1 = 0;
    return 0;

fail:
    if (ip != NULL) {
        inodes.unlock(ip);
        inodes.put(NULL, ip);
    }
    free_pgdir(&new_pgdir);
    return ret;
}
