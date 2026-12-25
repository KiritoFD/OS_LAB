#include <kernel/proc.h>
#include <kernel/mem.h>
#include <kernel/sched.h>
#include <aarch64/intrinsic.h>
#include <aarch64/mmu.h>
#include <common/list.h>
#include <common/string.h>
#include <kernel/printk.h>
#include <kernel/paging.h>
#include <kernel/pt.h>
#include <fs/file.h>
#include <fs/inode.h>
#include <fs/fs.h>
#include <common/os_stats.h>
#include <errno.h>

Proc root_proc;

/* Keep the C trap frame and trap.S in lockstep. */
_Static_assert(sizeof(UserContext) == 0x330, "UserContext size mismatch");
_Static_assert(__builtin_offsetof(UserContext, tpidr_el0) == 0x110,
               "tpidr_el0 offset mismatch");
_Static_assert(__builtin_offsetof(UserContext, q) == 0x120,
               "SIMD register offset mismatch");
_Static_assert(__builtin_offsetof(UserContext, fpcr) == 0x320,
               "FPCR offset mismatch");
_Static_assert(__builtin_offsetof(UserContext, fpsr) == 0x328,
               "FPSR offset mismatch");

void kernel_entry();
void proc_entry();

/* In aarch64/swtch.S: first entry of a newly started process. */
void proc_entry_trampoline();
/* In aarch64/trap.S: restores a UserContext and erets to EL0. Used as the
 * first-entry return address of processes created by start_user_proc(). */
extern void trap_return();
extern void user_entry_trampoline();

/* Kernel stacks are one page; the idle processes never use theirs. */
#define KSTACK_SIZE PAGE_SIZE

/* Number of callee-saved slots swtch() pops from a fabricated context. */
#define KCONTEXT_SLOTS 12
_Static_assert(sizeof(UserContext) + KCONTEXT_SLOTS * sizeof(u64) <= KSTACK_SIZE,
               "initial kernel/user context exceeds the kernel stack");
/* Index of x30 (the address `ret` jumps to) in that layout. */
#define KCONTEXT_LR 1
/* Index of x19 / x20 in that layout. */
#define KCONTEXT_A0 10
#define KCONTEXT_A1 11

/* Canary: every live Proc carries this; the reaper and the scheduler check
 * it so a use-after-free of the Proc struct becomes an explicit report
 * instead of silent memory corruption. */

void proc_check_canary(Proc *p, const char *where)
{
    if (p != NULL && p->magic != PROC_MAGIC && p->magic != PROC_MAGIC_FREED) {
        printk("PROC CORRUPTION at %s: proc %p pid=%d magic=%llx state=%d\n",
               where, p, p->pid, p->magic, p->state);
    } else if (p != NULL && p->magic == PROC_MAGIC_FREED &&
               p->state != ZOMBIE) {
        printk("PROC USE-AFTER-FREE at %s: proc %p pid(reset)=%d state=%d\n",
               where, p, p->pid, p->state);
    }
}

/*
 * Pid allocation through a bitmap: a free bit is handed out, and a pid is
 * recycled when the process is finally reaped (wait() -> free_pid). A
 * monotonic counter never comes back, so with processes being created and
 * destroyed all the time it would eventually overflow; the bitmap keeps the
 * pid space bounded and reused. Guarded by the scheduler lock, which every
 * alloc/free path already holds around process-tree mutations.
 */
#define NBIT_PER_WORD 64
static u64 pid_bitmap[NBIT_PER_WORD]; /* 4096 pids */
static SpinLock pid_lock;

/* Flat registry of live processes: tree walks are fragile when zombies are
 * reaped concurrently, so kill() uses this instead. Indexed by pid-1. */
static Proc *proc_registry[NBIT_PER_WORD * 64];
static u64 process_fork_count;
static u64 process_exit_count;

static int alloc_pid()
{
    acquire_spinlock(&pid_lock);
    for (int w = 0; w < NBIT_PER_WORD; w++) {
        /* __builtin_ctzll finds the lowest zero bit: the smallest free pid
         * of this word, so allocation stays roughly FIFO for reused pids. */
        u64 free_bits = ~pid_bitmap[w];
        if (free_bits) {
            int bit = __builtin_ctzll(free_bits);
            pid_bitmap[w] |= (u64)1 << bit;
            int pid = w * NBIT_PER_WORD + bit + 1; /* pid 0 reserved */
            release_spinlock(&pid_lock);
            return pid;
        }
    }
    release_spinlock(&pid_lock);
    return -1;
}

void free_pid(int pid)
{
    if (pid <= 0 || pid > NBIT_PER_WORD * 64)
        return;
    pid--;
    acquire_spinlock(&pid_lock);
    pid_bitmap[pid / NBIT_PER_WORD] &= ~((u64)1 << (pid % NBIT_PER_WORD));
    release_spinlock(&pid_lock);
}

// init_kproc initializes the kernel process
// NOTE: should call after kinit
void init_pid_alloc()
{
    init_spinlock(&pid_lock);
    memset(pid_bitmap, 0, sizeof(pid_bitmap));
    memset(proc_registry, 0, sizeof(proc_registry));
    process_fork_count = 0;
    process_exit_count = 0;
}

void init_kproc()
{
    if (init_proc(&root_proc) != 0)
        PANIC();
    /* Set the parent BEFORE start_proc: otherwise start_proc sees parent ==
     * NULL and inserts root_proc's own ptnode into root_proc.children,
     * making the tree self-referential and corrupting every tree walk. */
    root_proc.parent = &root_proc;
    start_proc(&root_proc, kernel_entry, 123456);
}

static int init_proc_with_cwd(Proc *p, Inode *cwd)
{
    memset(p, 0, sizeof(*p));
    p->pid = alloc_pid();
    if (p->pid < 0)
        return -EAGAIN;
    p->killed = false;
    p->idle = false;
    p->reaped = false;
    p->switched_away = false;
    p->timed_sleep = false;
    p->exitcode = 0;
    p->term_signal = 0;
    p->sleep_deadline = 0;
    p->state = UNUSED;
    p->magic = PROC_MAGIC;
    p->parent = NULL;
    p->ucontext = NULL;
    p->kcontext = NULL;
    init_pgdir(&p->pgdir);
    init_oftable(&p->oftable);
    init_sem(&p->childexit, 0);
    init_list_node(&p->children);
    init_list_node(&p->ptnode);
    init_list_node(&p->sleep_node);
    init_schinfo(&p->schinfo);

    /* kalloc() only serves blocks up to PAGE_SIZE/2, so take a whole page */
    p->kstack = kalloc_page();
    if (p->kstack == NULL) {
        free_pid(p->pid);
        return -ENOMEM;
    }
    memset(p->kstack, 0, KSTACK_SIZE);
    /* Every process starts in the FS root. inodes.root holds one reference
     * from init_inodes(); share it only after fallible stack allocation. */
    p->cwd = cwd != NULL ? inodes.share(cwd) : NULL;
    return 0;
}

int init_proc(Proc *p)
{
    return init_proc_with_cwd(p, inodes.root);
}

Proc *create_proc()
{
    Proc *p = kalloc(sizeof(Proc));
    if (p == NULL)
        return NULL;
    if (init_proc(p) != 0) {
        kfree(p);
        return NULL;
    }
    return p;
}

void proc_publish(Proc *p)
{
    acquire_sched_lock();
    proc_registry[p->pid - 1] = p;
    release_sched_lock();
}

void set_parent_to_this(Proc *proc)
{
    acquire_sched_lock();
    Proc *parent = thisproc();
    proc->parent = parent;
    proc_registry[proc->pid - 1] = proc;
    _insert_into_list(&parent->children, &proc->ptnode);
    release_sched_lock();
}

int start_proc(Proc *p, void (*entry)(u64), u64 arg)
{
    acquire_sched_lock();
    if (p->parent == NULL) {
        p->parent = &root_proc;
        _insert_into_list(&root_proc.children, &p->ptnode);
    }
    proc_registry[p->pid - 1] = p;
    int pid = p->pid;
    release_sched_lock();

    /*
     * Fabricate the kernel context of a process that has never run: fill in
     * the frame swtch() will pop. x30 is where `ret` jumps to, and
     * proc_entry_trampoline forwards x19/x20 as the arguments of
     * proc_entry(entry, arg).
     */
    u64 *stack = (u64 *)((char *)p->kstack + KSTACK_SIZE) - KCONTEXT_SLOTS;
    for (int i = 0; i < KCONTEXT_SLOTS; i++)
        stack[i] = 0;
    stack[KCONTEXT_LR] = (u64)proc_entry_trampoline;
    stack[KCONTEXT_A0] = (u64)entry;
    stack[KCONTEXT_A1] = arg;
    p->kcontext = (KernelContext *)stack;

    _activate_proc(p, false);
    return pid;
}

int start_user_proc_arg(Proc *p, u64 entry, u64 user_sp, u64 arg)
{
    /*
     * A user process has no kernel entry function: instead we fabricate a
     * UserContext on its kernel stack and make its first kernel context
     * return into trap_return, which restores that frame and erets to EL0.
     * This must NOT go through start_proc(), which would overwrite the
     * frame with a proc_entry_trampoline context.
     */
    acquire_sched_lock();
    if (p->parent == NULL) {
        p->parent = &root_proc;
        _insert_into_list(&root_proc.children, &p->ptnode);
    }
    proc_registry[p->pid - 1] = p;
    int pid = p->pid;
    release_sched_lock();

    UserContext *uctx = (UserContext *)((char *)p->kstack + KSTACK_SIZE) - 1;
    memset(uctx, 0, sizeof(UserContext));
    uctx->x0 = arg;
    uctx->elr_el1 = entry;
    uctx->sp_el0 = user_sp;
    uctx->spsr_el1 = 0; /* EL0t, interrupts enabled */

    /* KernelContext frame below the UserContext. swtch() pops x19..x30 in
     * six stp pairs, so the frame must be exactly KCONTEXT_SLOTS (12) u64s
     * with the LR slot holding trap_return. */
    u64 *frame = (u64 *)uctx - KCONTEXT_SLOTS;
    for (int i = 0; i < KCONTEXT_SLOTS; i++)
        frame[i] = 0;
    /* Route through proc_entry so it releases sched_lock and buries any
     * corpse before we eret to EL0. proc_entry tail-calls its `entry` with
     * `arg` in x0, so give it user_entry_trampoline and the uctx pointer:
     * proc_entry_trampoline -> proc_entry -> user_entry_trampoline -> eret. */
    frame[KCONTEXT_A0] = (u64)user_entry_trampoline;
    frame[KCONTEXT_A1] = (u64)uctx;
    frame[KCONTEXT_LR] = (u64)proc_entry_trampoline;
    p->kcontext = (KernelContext *)frame;
    p->ucontext = uctx;

    _activate_proc(p, false);
    return pid;
}

int start_user_proc(Proc *p, u64 entry, u64 user_sp)
{
    return start_user_proc_arg(p, entry, user_sp, 0);
}

int wait_pid(int pid, int *exitcode, int *term_signal, bool nohang)
{
    Proc *this = thisproc();

    while (1) {
        acquire_sched_lock();

        Proc *zombie = NULL;
        bool have_child = false;
        _for_in_list(node, &this->children)
        {
            Proc *child = container_of(node, Proc, ptnode);
            if (pid != -1 && child->pid != pid)
                continue;
            have_child = true;
            if (child->state == ZOMBIE) {
                zombie = child;
                break;
            }
        }

        if (zombie) {
            int child_pid = zombie->pid;
            int code = zombie->exitcode;
            int signal = zombie->term_signal;
            _detach_from_list(&zombie->ptnode);

            /*
             * The zombie may still be running its last few instructions on
             * its own kernel stack, so its memory may only be freed once the
             * scheduler has observed the final switch (switched_away). If it
             * has not yet, sched() buries the corpse after the switch.
             *
             * The pid must only be recycled when the Proc is actually
             * buried: freeing it earlier lets alloc_pid() hand it to a new
             * process while the dying one still runs with the same pid,
             * which corrupts the registry and the pid bitmap.
             */
            bool gone = zombie->switched_away;
            zombie->reaped = true;
            int zpid = zombie->pid;
            proc_registry[zpid - 1] = NULL;
            release_sched_lock();

            if (exitcode)
                *exitcode = code;
            if (term_signal)
                *term_signal = signal;

            if (gone) {
                proc_check_canary(zombie, "wait free");
                zombie->magic = PROC_MAGIC_FREED;
                kfree_page(zombie->kstack);
                kfree(zombie);
                free_pid(zpid);
            }
            /* gone == false: sched(ZOMBIE) -> reap_corpse() buries the corpse
             * and recycles the pid once the final switch has completed. */

            return child_pid;
        }

        if (!have_child || nohang) {
            release_sched_lock();
            return have_child ? 0 : -1;
        }

        release_sched_lock();
        /* Nothing to reap yet: sleep until a child posts childexit. The
         * counter is only bumped after the child has become a zombie, so a
         * wakeup can never be lost. */
        if (!wait_sem(&this->childexit))
            return -EINTR;
    }
}

int wait(int *exitcode)
{
    return wait_pid(-1, exitcode, NULL, false);
}

void proc_stats_fill(struct os_stats_v1 *stats)
{
    acquire_sched_lock();
    stats->processes_live = 0;
    stats->processes_zombie = 0;
    for (int i = 0; i < NBIT_PER_WORD * 64; i++) {
        Proc *p = proc_registry[i];
        if (p == NULL)
            continue;
        stats->processes_live++;
        if (p->state == ZOMBIE)
            stats->processes_zombie++;
    }
    stats->process_forks = process_fork_count;
    stats->process_exits = process_exit_count;
    release_sched_lock();
    stats->context_switches = sched_context_switches();
}

int proc_info_snapshot(int pid, struct os_proc_info_v1 *info)
{
    if (pid <= 0 || pid > NBIT_PER_WORD * 64)
        return -ESRCH;

    acquire_sched_lock();
    Proc *p = proc_registry[pid - 1];
    if (p == NULL || p->state == UNUSED) {
        release_sched_lock();
        return -ESRCH;
    }

    struct os_proc_info_v1 snapshot = {
        .version = OS_PROC_INFO_VERSION,
        .size = sizeof(snapshot),
        .pid = p->pid,
        .ppid = p->parent != NULL ? p->parent->pid : 0,
        .state = (u32)p->state,
        .flags = (proc_is_killed(p) ? 1u : 0u) | (p->idle ? 2u : 0u),
        .run_ticks = p->run_ticks,
    };
    *info = snapshot;
    release_sched_lock();
    return 0;
}

NO_RETURN void exit(int code)
{
    Proc *this = thisproc();
    this->exitcode = code;

    /*
     * Release the user page table while we are still the owner and before
     * becoming a zombie. The CPU has already stopped using this pgdir for
     * address translation once we execute in kernel mode (TTBR0 is only
     * loaded when entering user space via attach_pgdir); freeing here means
     * no one can ever reach these tables through us afterwards.
     */
    if (this->pgdir.pt != NULL)
        free_pgdir(&this->pgdir);

    /*
     * Close every open file: a process exiting while it still holds, say,
     * the write end of a pipe would keep the reader waiting for data that
     * can never come. Also drop the reference on the cwd inode.
     */
    free_oftable(&this->oftable);
    if (this->cwd != NULL) {
        OpContext ctx;
        bcache.begin_op(&ctx);
        inodes.put(&ctx, this->cwd);
        bcache.end_op(&ctx);
        this->cwd = NULL;
    }

    acquire_sched_lock();

    if (this->timed_sleep) {
        _detach_from_list(&this->sleep_node);
        this->timed_sleep = false;
    }

    /* Every process must stay reachable from root_proc, so our children are
     * re-parented to root_proc instead of being orphaned. */
    bool has_orphan_zombie = false;
    while (!_empty_list(&this->children)) {
        ListNode *node = this->children.next;
        Proc *child = container_of(node, Proc, ptnode);
        _detach_from_list(node);
        child->parent = &root_proc;
        _insert_into_list(&root_proc.children, &child->ptnode);
        has_orphan_zombie |= child->state == ZOMBIE;
    }

    Proc *parent = this->parent;

    /* Become a zombie *before* waking the parent: a woken parent is then
     * guaranteed to find us and can never miss the notification. */
    this->state = ZOMBIE;
    process_exit_count++;

    release_sched_lock();

    /* Wake the parent without holding sched_lock (activate_proc needs it). */
    post_sem(&parent->childexit);
    if (has_orphan_zombie)
        post_sem(&root_proc.childexit);

    /*
     * sched() requires its caller to hold sched_lock on entry — it releases
     * the lock after switching away, so the next process resumes and lets
     * go of a lock it *knows* is held. Calling sched() locklessly (as this
     * code once did) makes the next process release an unheld lock and
     * allows two CPUs into the scheduler concurrently, corrupting the run
     * queue and permanently wedging sched_lock. Re-acquire before leaving.
     */
    acquire_sched_lock();
    sched(ZOMBIE);

    PANIC(); // prevent the warning of 'no_return function returns'
}

NO_RETURN void exit_signal(int sig)
{
    thisproc()->term_signal = sig;
    exit(-1);
}

int proc_kill(int pid, int sig)
{
    /*
     * Delayed termination: mark the target and wake it up; the target exits
     * itself when it next returns to user mode (trap.c checks `killed`).
     * We must never free or otherwise touch the target's resources here --
     * it may be mid-trap on another CPU right now.
     *
     * Look the target up in the flat pid registry rather than walking the
     * process tree: the tree can be in flux (a zombie being reaped while
     * its parent is killed), and the registry is stable under sched_lock.
     */
    if (pid <= 0 || sig < 0 || sig > 64)
        return -EINVAL;
    if (pid > NBIT_PER_WORD * 64)
        return -ESRCH;

    acquire_sched_lock();
    Proc *target = proc_registry[pid - 1];
    if (target == NULL ||
        target->state == UNUSED || target->state == ZOMBIE) {
        release_sched_lock();
        return -ESRCH;
    }
    if (target == &root_proc || target->idle) {
        release_sched_lock();
        return -EPERM;
    }
    if (sig == 0) {
        release_sched_lock();
        return 0;
    }
    if (sig != 9 && sig != 15) {
        release_sched_lock();
        return -EINVAL;
    }
    target->term_signal = sig;
    __atomic_store_n(&target->killed, true, __ATOMIC_RELEASE);
    if (target->timed_sleep) {
        _detach_from_list(&target->sleep_node);
        target->timed_sleep = false;
    }
    /* Wake a sleeping target inline: alert_proc() would try to take
     * sched_lock again (we already hold it) and deadlock. A DEEPSLEEPING
     * process stays asleep until its uninterruptible I/O has completed. */
    activate_proc_locked_ex(target, true);
    release_sched_lock();
    return 0;
}

int kill(int pid)
{
    return proc_kill(pid, 9);
}

int proc_sleep_until(u64 deadline)
{
    return sched_sleep_until(deadline);
}

int proc_getppid()
{
    acquire_sched_lock();
    Proc *parent = thisproc()->parent;
    int pid = parent != NULL ? parent->pid : 0;
    release_sched_lock();
    return pid;
}

/*
 * Create a new process copying the current one. The child gets its own page
 * table with the parent's mappings reproduced (each data page copied), a
 * copy of the trap frame, and duplicated file-descriptor references.
 * The child returns 0; the parent returns the child's pid.
 */
extern void user_entry_trampoline();

static int copy_page_table(PTEntriesPtr src, PTEntriesPtr dst, int level,
                           u64 va, struct pgdir *from, struct pgdir *to)
{
    for (int i = 0; i < N_PTE_PER_TABLE; i++) {
        PTEntry pte = src[i];
        if (!(pte & PTE_VALID))
            continue;
        u64 child_va = va | ((u64)i << (39 - 9 * level));
        if (level < 3) {
            if ((pte & PTE_TABLE) != PTE_TABLE)
                continue;
            PTEntriesPtr next = kalloc_page();
            if (next == NULL)
                return -1;
            memset(next, 0, PAGE_SIZE);
            dst[i] = K2P(next) | PTE_TABLE;
            if (copy_page_table((PTEntriesPtr)P2K(PTE_ADDRESS(pte)), next,
                                level + 1, child_va, from, to) != 0)
                return -1;
            continue;
        }

        void *page = (void *)P2K(PTE_ADDRESS(pte));
        struct section *s = section_at(from, child_va);
        bool shared_file = s != NULL && (s->flags & ST_FILE) &&
                           (s->flags & ST_SHARED) && s->fp != NULL;
        if (page == get_zero_page()) {
            /* The permanent zero page has no mutable user reference. */
        } else if (shared_file) {
            Inode *ip = s->fp->ip;
            unalertable_acquire_sleeplock(&ip->write_lock);
            if (shared_page_hold_locked(
                    ip, s->offset + (child_va - s->begin), page,
                    to, child_va) != 0) {
                release_sleeplock(&ip->write_lock);
                return -1;
            }
            u64 flags = PTE_FLAGS(pte);
            dst[i] = K2P(page) | flags | PTE_VALID;
            release_sleeplock(&ip->write_lock);
            continue;
        } else if (user_page_dup(page) == NULL) {
            return -1;
        }

        u64 flags = PTE_FLAGS(pte);
        if (!(shared_file || (s != NULL && (s->flags & ST_SHARED))))
            flags |= PTE_RO;
        if (!(shared_file || (s != NULL && (s->flags & ST_SHARED))))
            src[i] = (PTE_ADDRESS(pte) | flags | PTE_VALID);
        dst[i] = K2P(page) | flags | PTE_VALID;
    }
    return 0;
}

static int copy_proc_pages(struct pgdir *from, struct pgdir *to)
{
    if (from->pt == NULL)
        return 0;
    PTEntriesPtr root = kalloc_page();
    if (root == NULL)
        return -1;
    memset(root, 0, PAGE_SIZE);
    to->pt = root;
    int ret = copy_page_table(from->pt, root, 0, 0, from, to);
    arch_tlbi_vmalle1is();
    return ret;
}

int fork()
{
    Proc *parent = thisproc();
    Proc *child = kalloc(sizeof(*child));
    if (child == NULL)
        return -ENOMEM;
    int ret = init_proc_with_cwd(child, parent->cwd);
    if (ret != 0) {
        kfree(child);
        return ret;
    }

    /* Fresh page table with COW/shared mappings. */
    if (copy_sections(&parent->pgdir.section_head,
                      &child->pgdir.section_head) != 0 ||
        copy_proc_pages(&parent->pgdir, &child->pgdir) != 0) {
        ret = -ENOMEM;
        goto fail;
    }

    /* Copy the trap frame. */
    UserContext *uctx = (UserContext *)((char *)child->kstack + PAGE_SIZE) - 1;
    if (parent->ucontext != NULL)
        *uctx = *parent->ucontext;
    else
        memset(uctx, 0, sizeof(*uctx));
    uctx->x0 = 0; /* child returns 0 from fork */

    /* Kernel context enters through proc_entry -> user_entry_trampoline. */
    u64 *frame = (u64 *)uctx - 12;
    memset(frame, 0, 12 * sizeof(u64));
    frame[10] = (u64)user_entry_trampoline;
    frame[11] = (u64)uctx;
    frame[1] = (u64)proc_entry_trampoline;
    child->kcontext = (KernelContext *)frame;
    child->ucontext = uctx;

    /* Duplicate file descriptors. */
    for (int i = 0; i < NOFILE; i++) {
        if (parent->oftable.fd[i] != NULL) {
            child->oftable.fd[i] = file_dup(parent->oftable.fd[i]);
            child->oftable.fdflags[i] = parent->oftable.fdflags[i];
        }
    }
    set_parent_to_this(child);
    acquire_sched_lock();
    process_fork_count++;
    release_sched_lock();
    int pid = child->pid;
    _activate_proc(child, false);
    return pid;

fail:
    free_pgdir(&child->pgdir);
    if (child->cwd != NULL) {
        OpContext ctx;
        bcache.begin_op(&ctx);
        inodes.put(&ctx, child->cwd);
        bcache.end_op(&ctx);
    }
    int dead_pid = child->pid;
    child->magic = PROC_MAGIC_FREED;
    kfree_page(child->kstack);
    kfree(child);
    free_pid(dead_pid);
    return ret;
}
