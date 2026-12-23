#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <common/string.h>
#include <common/defines.h>
#include <kernel/proc.h>
#include <kernel/sched.h>
#include <kernel/pt.h>
#include <kernel/mem.h>
#include <kernel/paging.h>
#include <fs/file.h>
#include <fs/inode.h>

#define MAX_ARGS 16
#define MAX_ARG_BYTES 2048
#define ARG_MAX_BYTES 8192
#define USER_STACK_TOP 0x1000000ull
#define USER_STACK_BOTTOM 0x800000ull

static int copy_user_bytes(struct pgdir *pd, const void *src, void *dst,
                           usize len)
{
    u64 addr = (u64)src;
    if (len != 0 && (addr == 0 || addr >= USER_TOP || len > USER_TOP - addr))
        return -EFAULT;
    if (vm_prepare_user_range(pd, addr, len, VM_ACCESS_READ) != 0)
        return -EFAULT;
    return copyin_prepared(pd, dst, (void *)src, len) == 0 ? 0 : -EFAULT;
}

static int user_string_length(const char *src, usize cap, usize *result_len)
{
    u64 addr = (u64)src;
    if (cap == 0)
        return -E2BIG;
    for (usize i = 0; i < cap; i++) {
        char c;
        if (copy_user_bytes(&thisproc()->pgdir, (void *)(addr + i), &c, 1) != 0)
            return -EFAULT;
        if (c == '\0') {
            *result_len = i + 1;
            return 0;
        }
    }
    return -E2BIG;
}

static int count_user_vector(char *const *vector, u64 *values, int *count)
{
    int n = 0;
    if (vector == NULL) {
        *count = 0;
        return 0;
    }
    u64 base = (u64)vector;
    while (n <= MAX_ARGS) {
        if (base == 0 || base >= USER_TOP ||
            (u64)(n + 1) > (USER_TOP - base) / sizeof(char *))
            return -EFAULT;
        char *value;
        if (copy_user_bytes(&thisproc()->pgdir, (void *)(base + n * sizeof(char *)),
                            &value, sizeof(value)) != 0)
            return -EFAULT;
        if (value == NULL)
            break;
        if (n == MAX_ARGS)
            return -E2BIG;
        values[n] = (u64)value;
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
    int ret = user_string_length(path, sizeof(kpath), &path_len);
    if (ret != 0)
        return ret;
    ret = copy_user_bytes(&p->pgdir, path, kpath, path_len);
    if (ret != 0)
        return ret;

    u64 argv_ptr[MAX_ARGS], envp_ptr[MAX_ARGS];
    usize argv_len[MAX_ARGS], envp_len[MAX_ARGS];
    int argc, envc;
    ret = count_user_vector(argv, argv_ptr, &argc);
    if (ret != 0)
        return ret;
    ret = count_user_vector(envp, envp_ptr, &envc);
    if (ret != 0)
        return ret;
    usize argument_bytes = 0;
    for (int i = 0; i < argc; i++) {
        char *entry;
        ret = copyin_prepared(&p->pgdir, &entry,
                     (void *)((u64)argv + i * sizeof(char *)), sizeof(entry));
        if (ret != 0)
            return ret;
        usize len;
        ret = user_string_length(entry, MAX_ARG_BYTES + 1, &len);
        if (ret != 0)
            return ret;
        if (len > MAX_ARG_BYTES || len > ARG_MAX_BYTES - argument_bytes)
            return -E2BIG;
        argument_bytes += len;
        argv_ptr[i] = (u64)entry;
        argv_len[i] = len;
    }
    for (int i = 0; i < envc; i++) {
        char *entry;
        ret = copyin_prepared(&p->pgdir, &entry,
                     (void *)((u64)envp + i * sizeof(char *)), sizeof(entry));
        if (ret != 0)
            return ret;
        usize len;
        ret = user_string_length(entry, MAX_ARG_BYTES + 1, &len);
        if (ret != 0)
            return ret;
        if (len > MAX_ARG_BYTES || len > ARG_MAX_BYTES - argument_bytes)
            return -E2BIG;
        argument_bytes += len;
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
        ehdr.e_ehsize != sizeof(Elf64_Ehdr) ||
        ehdr.e_phnum == 0 || ehdr.e_phnum > 8) {
        ret = -ENOEXEC;
        goto fail;
    }

    Elf64_Phdr phdr[8];
    usize phsz = (usize)ehdr.e_phnum * sizeof(Elf64_Phdr);
    usize file_size = ip->entry.num_bytes;
    if (ehdr.e_phoff > file_size || phsz > file_size - ehdr.e_phoff) {
        ret = -ENOEXEC;
        goto fail;
    }
    if (inodes.read(ip, (u8 *)phdr, ehdr.e_phoff, phsz) != phsz) {
        ret = -ENOEXEC;
        goto fail;
    }

    bool entry_mapped = false;
    bool phdr_mapped = false;
    u64 phdr_addr = 0;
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
        if (vaddr == 0 || vaddr >= HEAP_BASE || memsz < filesz ||
            memsz > HEAP_BASE - vaddr ||
            memsz > USER_TOP - vaddr || filesz > USER_TOP - vaddr ||
            phdr[i].p_offset > file_size || filesz > file_size - phdr[i].p_offset ||
            (align > 1 && ((align & (align - 1)) != 0 ||
                           (vaddr & (align - 1)) !=
                               (phdr[i].p_offset & (align - 1)))) ||
            (memsz != 0 && (vaddr < USER_STACK_TOP &&
                            vaddr + memsz > USER_STACK_BOTTOM))) {
            ret = -ENOEXEC;
            goto fail;
        }
        if (memsz == 0)
            continue;
        if (ehdr.e_entry >= vaddr && ehdr.e_entry < vaddr + memsz &&
            (phdr[i].p_flags & PF_X))
            entry_mapped = true;
        if (ehdr.e_phoff >= phdr[i].p_offset &&
            phsz <= filesz &&
            ehdr.e_phoff - phdr[i].p_offset <= filesz - phsz) {
            phdr_addr = vaddr + (ehdr.e_phoff - phdr[i].p_offset);
            phdr_mapped = true;
        }

        u64 seg_end = vaddr + memsz;
        u64 file_end = vaddr + filesz;
        for (u64 va = PAGE_BASE(vaddr); va < seg_end; va += PAGE_SIZE) {
            PTEntriesPtr pte = get_pte(&new_pgdir, va, true);
            if (pte == NULL) {
                ret = -ENOMEM;
                goto fail;
            }
            if (*pte & PTE_VALID) {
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
    if (!entry_mapped || (ehdr.e_entry & 3) != 0) {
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
    u8 string_chunk[128];
    for (int i = 0; i < argc; i++) {
        sp -= argv_len[i];
        strp[i] = sp;
        for (usize j = 0; j < argv_len[i];) {
            usize n = MIN((usize)sizeof(string_chunk), argv_len[i] - j);
            ret = copy_user_bytes(&p->pgdir, (void *)(argv_ptr[i] + j),
                                  string_chunk, n);
            if (ret != 0 || copyout_build(&new_pgdir, (void *)(sp + j),
                                    string_chunk, n) != 0) {
                ret = ret != 0 ? ret : -ENOMEM;
                goto fail;
            }
            j += n;
        }
    }
    for (int i = 0; i < envc; i++) {
        sp -= envp_len[i];
        envstrp[i] = sp;
        for (usize j = 0; j < envp_len[i];) {
            usize n = MIN((usize)sizeof(string_chunk), envp_len[i] - j);
            ret = copy_user_bytes(&p->pgdir, (void *)(envp_ptr[i] + j),
                                  string_chunk, n);
            if (ret != 0 || copyout_build(&new_pgdir, (void *)(sp + j),
                                    string_chunk, n) != 0) {
                ret = ret != 0 ? ret : -ENOMEM;
                goto fail;
            }
            j += n;
        }
    }

    sp &= ~15ull;
    usize stackwords = 1 + (usize)argc + 1 + (usize)envc + 1 + 12;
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
    words[k++] = AT_PHDR;
    words[k++] = phdr_mapped ? phdr_addr : 0;
    words[k++] = AT_PHENT;
    words[k++] = sizeof(Elf64_Phdr);
    words[k++] = AT_PHNUM;
    words[k++] = ehdr.e_phnum;
    words[k++] = AT_PAGESZ;
    words[k++] = PAGE_SIZE;
    words[k++] = AT_ENTRY;
    words[k++] = ehdr.e_entry;
    words[k++] = AT_NULL;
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
