#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <common/string.h>
#include <common/defines.h>
#include <kernel/console.h>
#include <kernel/proc.h>
#include <kernel/sched.h>
#include <kernel/syscall.h>
#include <kernel/pt.h>
#include <kernel/mem.h>
#include <kernel/paging.h>
#include <kernel/printk.h>
#include <aarch64/intrinsic.h>
#include <aarch64/trap.h>
#include <fs/file.h>
#include <fs/inode.h>

extern int fdalloc(struct file *f);

#define MAX_ARGS 16
#define MAX_ARG_BYTES 2048
#define USER_STACK_TOP 0x1000000ull
#define USER_STACK_BOTTOM 0x800000ull

static int copy_user_bytes(struct pgdir *pd, const void *src, void *dst,
                           usize len)
{
    u8 *out = dst;
    u64 addr = (u64)src;
    while (len != 0) {
        PTEntriesPtr pte = get_pte(pd, addr, false);
        if (pte == NULL || !(*pte & PTE_VALID) || !(*pte & PTE_USER))
            return -EFAULT;
        usize n = PAGE_SIZE - (addr & 0xfff);
        if (n > len)
            n = len;
        memcpy(out, (u8 *)P2K(PTE_ADDRESS(*pte)) + (addr & 0xfff), n);
        out += n;
        addr += n;
        len -= n;
    }
    return 0;
}

static int copy_user_string(const char *src, char *dst, usize cap,
                            usize *result_len)
{
    usize len = user_strlen(src, cap);
    if (len == 0)
        return -EFAULT;
    /* user_strlen() includes the terminating NUL in its result. */
    if (len >= cap)
        return -E2BIG;
    if (!user_readable(src, len))
        return -EFAULT;
    int ret = copy_user_bytes(&thisproc()->pgdir, src, dst, len);
    if (ret != 0)
        return ret;
    *result_len = len;
    return 0;
}

static int count_user_vector(char *const *vector, int *count)
{
    int n = 0;
    if (vector == NULL) {
        *count = 0;
        return 0;
    }
    while (1) {
        if (!user_readable((const char *)vector + n * sizeof(char *),
                           sizeof(char *)))
            return -EFAULT;
        char *entry;
        if (copyin_prepared(&thisproc()->pgdir, &entry,
                   (void *)((u64)vector + n * sizeof(char *)),
                   sizeof(entry)) != 0)
            return -EFAULT;
        if (entry == NULL)
            break;
        if (n == MAX_ARGS)
            return -E2BIG;
        usize len = user_strlen(entry, MAX_ARG_BYTES + 1);
        if (len == 0)
            return -EFAULT;
        if (len > MAX_ARG_BYTES)
            return -E2BIG;
        n++;
    }
    *count = n;
    return 0;
}

int execve(const char *path, char *const argv[], char *const envp[])
{
    Proc *p = thisproc();
    char kpath[256];
    usize path_len;
    int ret = copy_user_string(path, kpath, sizeof(kpath), &path_len);
    if (ret != 0)
        return ret;
    (void)path_len;

    int argc, envc;
    ret = count_user_vector(argv, &argc);
    if (ret != 0)
        return ret;
    ret = count_user_vector(envp, &envc);
    if (ret != 0)
        return ret;

    u64 argv_ptr[MAX_ARGS], envp_ptr[MAX_ARGS];
    usize argv_len[MAX_ARGS], envp_len[MAX_ARGS];
    for (int i = 0; i < argc; i++) {
        char *entry;
        ret = copyin_prepared(&p->pgdir, &entry,
                     (void *)((u64)argv + i * sizeof(char *)), sizeof(entry));
        if (ret != 0)
            return ret;
        usize len = user_strlen(entry, MAX_ARG_BYTES + 1);
        if (len == 0)
            return -EFAULT;
        if (len > MAX_ARG_BYTES)
            return -E2BIG;
        argv_ptr[i] = (u64)entry;
        argv_len[i] = len;
    }
    for (int i = 0; i < envc; i++) {
        char *entry;
        ret = copyin_prepared(&p->pgdir, &entry,
                     (void *)((u64)envp + i * sizeof(char *)), sizeof(entry));
        if (ret != 0)
            return ret;
        usize len = user_strlen(entry, MAX_ARG_BYTES + 1);
        if (len == 0)
            return -EFAULT;
        if (len > MAX_ARG_BYTES)
            return -E2BIG;
        envp_ptr[i] = (u64)entry;
        envp_len[i] = len;
    }

    Inode *ip = namei(kpath, NULL);
    if (ip == NULL)
        return -ENOENT;

    struct pgdir new_pgdir;
    init_pgdir(&new_pgdir);
    inodes.sync(NULL, ip, false);

    Elf64_Ehdr ehdr;
    if (inodes.read(ip, (u8 *)&ehdr, 0, sizeof(ehdr)) != sizeof(ehdr)) {
        ret = -ENOEXEC;
        goto fail;
    }
    if (memcmp(ehdr.e_ident, ELFMAG, SELFMAG) != 0 ||
        ehdr.e_ident[EI_CLASS] != ELFCLASS64 ||
        ehdr.e_ident[EI_DATA] != ELFDATA2LSB ||
        ehdr.e_ident[EI_VERSION] != EV_CURRENT ||
        ehdr.e_type != ET_EXEC || ehdr.e_machine != EM_AARCH64 ||
        ehdr.e_version != EV_CURRENT || ehdr.e_phentsize != sizeof(Elf64_Phdr) ||
        ehdr.e_phnum == 0 || ehdr.e_phnum > 8) {
        ret = -ENOEXEC;
        goto fail;
    }

    Elf64_Phdr phdr[8];
    usize phsz = (usize)ehdr.e_phnum * sizeof(Elf64_Phdr);
    if (inodes.read(ip, (u8 *)phdr, ehdr.e_phoff, phsz) != phsz) {
        ret = -ENOEXEC;
        goto fail;
    }

    bool entry_mapped = false;
    for (int i = 0; i < ehdr.e_phnum; i++) {
        if (phdr[i].p_type != PT_LOAD)
            continue;
        u64 vaddr = phdr[i].p_vaddr;
        u64 memsz = phdr[i].p_memsz;
        u64 filesz = phdr[i].p_filesz;
        if (vaddr == 0 || vaddr >= USER_TOP || memsz < filesz ||
            memsz > USER_TOP - vaddr || filesz > USER_TOP - vaddr ||
            phdr[i].p_offset > USER_TOP ||
            filesz > USER_TOP - phdr[i].p_offset) {
            ret = -ENOEXEC;
            goto fail;
        }
        if (ehdr.e_entry >= vaddr && ehdr.e_entry < vaddr + memsz &&
            (phdr[i].p_flags & PF_X))
            entry_mapped = true;

        u64 seg_end = vaddr + memsz;
        u64 file_end = vaddr + filesz;
        for (u64 va = PAGE_BASE(vaddr); va < seg_end; va += PAGE_SIZE) {
            PTEntriesPtr pte = get_pte(&new_pgdir, va, true);
            if (pte == NULL || (*pte & PTE_VALID)) {
                ret = -ENOEXEC;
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
        sec->prot = ((phdr[i].p_flags & PF_R) ? VM_PROT_READ : 0) |
                    ((phdr[i].p_flags & PF_W) ? VM_PROT_WRITE : 0) |
                    ((phdr[i].p_flags & PF_X) ? VM_PROT_EXEC : 0);
        if (sec->prot & (VM_PROT_WRITE | VM_PROT_EXEC))
            sec->prot |= VM_PROT_READ;
        sec->max_prot = sec->prot;
        sec->begin = PAGE_BASE(vaddr);
        sec->end = PAGE_BASE((seg_end + PAGE_SIZE - 1));
        vm_register_section(&new_pgdir, sec);
    }
    if (!entry_mapped) {
        ret = -ENOEXEC;
        goto fail;
    }
    /* Build the AArch64 startup stack in the new address space. */
    u64 sp = USER_STACK_TOP;
    struct section *stack = kalloc(sizeof(*stack));
    struct section *guard = kalloc(sizeof(*guard));
    if (stack == NULL || guard == NULL) {
        kfree(stack);
        kfree(guard);
        ret = -ENOMEM;
        goto fail;
    }
    memset(stack, 0, sizeof(*stack));
    stack->flags = ST_ANON | ST_BUILD;
    stack->begin = USER_STACK_BOTTOM;
    stack->end = USER_STACK_TOP;
    stack->length = USER_STACK_TOP - USER_STACK_BOTTOM;
    stack->prot = VM_PROT_READ | VM_PROT_WRITE;
    stack->max_prot = stack->prot;
    vm_register_section(&new_pgdir, stack);
    memset(guard, 0, sizeof(*guard));
    guard->flags = ST_NONE;
    guard->begin = USER_STACK_BOTTOM - PAGE_SIZE;
    guard->end = USER_STACK_BOTTOM;
    guard->length = PAGE_SIZE;
    vm_register_section(&new_pgdir, guard);

    u64 strp[MAX_ARGS], envstrp[MAX_ARGS];
    /* Copy old user pages -> kernel byte -> new user page. */
    for (int i = 0; i < argc; i++) {
        sp -= argv_len[i];
        strp[i] = sp;
        for (usize j = 0; j < argv_len[i]; j++) {
            u8 c;
            ret = copy_user_bytes(&p->pgdir,
                                  (void *)(argv_ptr[i] + j), &c, 1);
            if (ret != 0 || copyout_build(&new_pgdir, (void *)(sp + j), &c, 1) != 0) {
                ret = ret != 0 ? ret : -ENOMEM;
                goto fail;
            }
        }
    }
    for (int i = 0; i < envc; i++) {
        sp -= envp_len[i];
        envstrp[i] = sp;
        for (usize j = 0; j < envp_len[i]; j++) {
            u8 c;
            ret = copy_user_bytes(&p->pgdir,
                                  (void *)(envp_ptr[i] + j), &c, 1);
            if (ret != 0 || copyout_build(&new_pgdir, (void *)(sp + j), &c, 1) != 0) {
                ret = ret != 0 ? ret : -ENOMEM;
                goto fail;
            }
        }
    }

    sp &= ~15ull;
    usize stackwords = 1 + (usize)argc + 1 + (usize)envc + 1 + 2;
    sp -= 8 * stackwords;
    sp &= ~15ull;
    u64 *words = kalloc(sizeof(u64) * stackwords);
    if (words == NULL) {
        ret = -ENOMEM;
        goto fail;
    }
    usize k = 0;
    words[k++] = (u64)argc;
    for (int i = 0; i < argc; i++)
        words[k++] = strp[i];
    words[k++] = 0;
    for (int i = 0; i < envc; i++)
        words[k++] = envstrp[i];
    words[k++] = 0;
    words[k++] = 0; /* AT_NULL */
    words[k++] = 0;
    if (copyout_build(&new_pgdir, (void *)sp, words, 8 * stackwords) != 0) {
        kfree(words);
        ret = -ENOMEM;
        goto fail;
    }
    kfree(words);
    stack->flags &= ~ST_BUILD;

    /* No further executable reads are needed. Drop its inode lock before
     * CLOEXEC descriptors are closed (one may refer to this same inode). */
    inodes.unlock(ip);
    inodes.put(NULL, ip);
    ip = NULL;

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
    u64 old_head = (u64)&new_pgdir.section_head;
    u64 new_head = (u64)&p->pgdir.section_head;
    _for_in_list(node, &p->pgdir.section_head) {
        if ((u64)node->prev == old_head)
            node->prev = (ListNode *)new_head;
        if ((u64)node->next == old_head)
            node->next = (ListNode *)new_head;
    }
    attach_pgdir(&p->pgdir);

    UserContext *ctx = p->ucontext;
    ctx->x0 = ctx->x1 = ctx->x2 = 0;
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
