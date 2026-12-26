#include <kernel/sched.h>
#include <kernel/proc.h>
#include <kernel/mem.h>
#include <kernel/printk.h>
#include <aarch64/intrinsic.h>
#include <aarch64/mmu.h>
#include <kernel/cpu.h>
#include <common/rbtree.h>
#include <common/spinlock.h>

extern bool panic_flag;
extern Proc root_proc;

extern void swtch(KernelContext *new_ctx, KernelContext **old_ctx);

static void arm_sched_timer();

/**
 * One global lock protects both the process tree and the run queue.
 * Every path takes at most one other lock while holding it, and always in the
 * order (semaphore lock) -> sched_lock, so there is no deadlock.
 */
static SpinLock sched_lock;

/* Run queue of RUNNABLE processes (circular list of Proc::schinfo.rqnode). */
static ListNode run_queue;
/* Timed process sleepers are linked here only while sched_lock is held. */
static ListNode timed_sleepers;
static u64 context_switch_count;

/* Where a dying process saves its (never used again) context. It must not be
 * stored in the process itself: exit() marks the process ZOMBIE *before*
 * waking its parent up, so the parent may already have reaped it by the time
 * sched(ZOMBIE) runs, and writing the saved context into &this->kcontext
 * would then corrupt whoever got that memory next. */
static KernelContext *zombie_ctx[NCPU];
static bool resched_pending[NCPU];

/* The zombie whose final context switch was performed on this CPU and whose
 * memory is not free yet. Its kernel stack stays unreachable until the switch
 * has completed, so it can only be buried after that. */
static Proc *corpse[NCPU];

/*
 * Bury the corpse left by a dying process on this CPU, if any. Called with
 * sched_lock held, right after a context switch has completed: the switch is
 * what makes the dying process's kernel stack unreachable, so this is the
 * first point where its memory may be freed.
 */
static void reap_corpse()
{
    Proc *c = corpse[cpuid()];
    if (c == NULL)
        return;
    corpse[cpuid()] = NULL;
    if (c->reaped) {
        /* wait() has detached it from the tree and will not touch it again.
         * It deferred the pid recycling to this burial point (the process
         * was still switching away when wait() observed it). */
        int zpid = c->pid;
        proc_check_canary(c, "reap_corpse free");
        c->magic = PROC_MAGIC_FREED;
        kfree_page(c->kstack);
        kfree(c);
        free_pid(zpid);
    } else {
        /* Nobody has waited for it yet: the Proc is still linked in its
         * parent's children list and must stay valid. wait() observes
         * switched_away when it reaps and frees the memory then. */
        c->switched_away = true;
    }
}

void init_sched()
{
    init_spinlock(&sched_lock);
    init_list_node(&run_queue);
    init_list_node(&timed_sleepers);
    context_switch_count = 0;

    init_cpu_timers();

    /* Give every CPU its own idle process. An idle process is never enqueued;
     * pick_next() falls back to it when nothing else is runnable. */
    for (int i = 0; i < NCPU; i++) {
        Proc *idle = create_proc();
        if (idle == NULL)
            PANIC();
        idle->idle = true;
        idle->state = RUNNABLE;
        proc_publish(idle);
        cpus[i].sched.idle = idle;
        cpus[i].sched.proc = idle;
    }
}

Proc *thisproc()
{
    return cpus[cpuid()].sched.proc;
}

void init_schinfo(struct schinfo *p)
{
    init_list_node(&p->rqnode);
}

void acquire_sched_lock()
{
    acquire_spinlock(&sched_lock);
}

void release_sched_lock()
{
    release_spinlock(&sched_lock);
}

u64 sched_context_switches()
{
    acquire_sched_lock();
    u64 count = context_switch_count;
    release_sched_lock();
    return count;
}

bool is_zombie(Proc *p)
{
    bool r;
    acquire_sched_lock();
    r = p->state == ZOMBIE;
    release_sched_lock();
    return r;
}

bool is_unused(Proc *p)
{
    bool r;
    acquire_sched_lock();
    r = p->state == UNUSED;
    release_sched_lock();
    return r;
}

/* Caller holds sched_lock. `onalert` wakes DEEPSLEEPING processes only when
 * false (an alert such as kill must not wake an unalertable sleeper). */
static void enqueue_proc(Proc *p)
{
    ListNode *node = &p->schinfo.rqnode;
    if (node->prev != node || node->next != node) {
        printk("RQ DOUBLE INSERT pid=%d state=%d cpu=%lld caller=%p prev=%p next=%p\n",
               p->pid, p->state, cpuid(), __builtin_return_address(0),
               node->prev, node->next);
    }
    _insert_into_list(run_queue.prev, node);
}

static void activate_proc_locked_impl(Proc *p, bool onalert)
{
    if (p->state == SLEEPING || p->state == UNUSED ||
        (p->state == DEEPSLEEPING && !onalert)) {
        p->state = RUNNABLE;
        enqueue_proc(p);
    }
}

bool _activate_proc(Proc *p, bool onalert)
{
    bool activated = false;

    acquire_spinlock(&sched_lock);
    if (p->state == RUNNING || p->state == RUNNABLE) {
        /* already schedulable, nothing to do */
    } else if (p->state == SLEEPING || p->state == UNUSED ||
               (p->state == DEEPSLEEPING && !onalert)) {
        activate_proc_locked_impl(p, onalert);
        activated = true;
    }
    release_spinlock(&sched_lock);

    return activated;
}

/* Internal variant for callers that already hold sched_lock (kill()). */
void activate_proc_locked_ex(Proc *p, bool onalert)
{
    activate_proc_locked_impl(p, onalert);
}

void activate_proc_locked(Proc *p)
{
    activate_proc_locked_ex(p, false);
}

static void update_this_state(enum procstate new_state)
{
    auto this = thisproc();
    this->state = new_state;

    /* A RUNNING process is not on the run queue (pick_next() takes it off),
     * so a process that becomes runnable again goes back to the tail. The
     * idle process never enters the run queue. */
    if (new_state == RUNNABLE && !this->idle) {
        /* Insert at the TAIL (run_queue.prev) so a yielding process does not
         * immediately get picked again. _insert_into_list() inserts after
         * the given node, i.e. at the head, which starves other runnable
         * processes when only two are present. */
        enqueue_proc(this);
    }
}

int sched_sleep_until(u64 deadline)
{
    Proc *p = thisproc();
    acquire_sched_lock();
    if (proc_is_killed(p) || deadline <= get_cntvct_el0()) {
        bool interrupted = proc_is_killed(p);
        release_sched_lock();
        return interrupted ? -1 : 0;
    }

    ASSERT(!p->timed_sleep);
    ASSERT(p->sleep_node.next == &p->sleep_node &&
           p->sleep_node.prev == &p->sleep_node);
    p->sleep_deadline = deadline;
    p->timed_sleep = true;
    _insert_into_list(timed_sleepers.prev, &p->sleep_node);
    sched(SLEEPING);

    acquire_sched_lock();
    if (p->timed_sleep) {
        _detach_from_list(&p->sleep_node);
        p->timed_sleep = false;
    }
    bool interrupted = proc_is_killed(p);
    release_sched_lock();
    return interrupted ? -1 : 0;
}

/* Called by each CPU's scheduler timer. No user or filesystem pointers are
 * followed here; all process state and queue mutations are under sched_lock. */
static void wake_timed_sleepers()
{
    u64 now = get_cntvct_el0();
    acquire_sched_lock();
    ListNode *node = timed_sleepers.next;
    while (node != &timed_sleepers) {
        ListNode *next = node->next;
        Proc *p = container_of(node, Proc, sleep_node);
        if (p->sleep_deadline <= now) {
            _detach_from_list(node);
            p->timed_sleep = false;
            if (p->state == SLEEPING)
                activate_proc_locked_ex(p, false);
        }
        node = next;
    }
    release_sched_lock();
}

static Proc *pick_next()
{
    if (!_empty_list(&run_queue)) {
        ListNode *node = run_queue.next;
        Proc *p = container_of(node, Proc, schinfo.rqnode);
        proc_check_canary(p, "pick_next");
        _detach_from_list(node);
        if (p->state == RUNNABLE)
            return p;
        /* Stale node (a killed proc may have been re-queued after it was
         * already RUNNING by a timer fire); skip it and try again. */
        return pick_next();
    }
    return cpus[cpuid()].sched.idle;
}

static void update_this_proc(Proc *p)
{
    cpus[cpuid()].sched.proc = p;

    /*
     * Keep TTBR0_EL1 in sync with the user address space of the process we
     * are about to run. Kernel-only processes and the idle process have no
     * pgdir, so we install invalid_pt: lower-half accesses then fault, which
     * is what the baseline did and is what we want for the kernel.
     *
     * arch_set_ttbr0() issues dsb/isb plus tlbi vmalle1is itself, so the
     * switch is visible to both this CPU and any other CPU running the same
     * process before we return into user mode.
     */
    extern PTEntries invalid_pt;
    u64 ttbr0 = K2P(&invalid_pt);
    if (p->pgdir.pt != NULL)
        ttbr0 = K2P(p->pgdir.pt);
    arch_set_ttbr0(ttbr0);
}

// A simple scheduler.
// You are allowed to replace it with whatever you like.
// call with sched_lock
void sched(enum procstate new_state)
{
    auto this = thisproc();
    /* A timer may have requested preemption while this process was handling a
     * syscall. If the syscall sleeps (or exits) it never reaches trap_return,
     * so the request must not leak to whichever process is switched in next. */
    resched_pending[cpuid()] = false;
    /*
     * exit() marks a process as ZOMBIE before waking its parent up (so that
     * the parent is guaranteed to see the zombie and can never miss the
     * wakeup), therefore the state may already be new_state here.
     */
    ASSERT(this->state == RUNNING || this->state == new_state);

    /*
     * A process carrying the killed flag must not go to sleep: its wakeup
     * may already have been consumed by kill()'s activate_proc, so sleeping
     * now could block forever and the killed check in trap_return would
     * never run. Instead, return immediately (still holding the lock! the
     * caller's convention is that sched() releases it) so the process runs
     * on towards the user-mode boundary where it will exit itself. The real
     * exit path and unalertable waits are the exceptions: a killed process
     * must still exit as a zombie or finish a bounded critical I/O section.
     */
    if (proc_is_killed(this) && new_state != ZOMBIE &&
        new_state != DEEPSLEEPING) {
        release_sched_lock();
        return;
    }

    /*
     * A dying process must not touch its own Proc any more: the parent may
     * have reaped it already (see the comment on zombie_ctx). Save the
     * context into the per-CPU slot and never look at `this` again.
     */
    if (new_state == ZOMBIE) {
        auto next = pick_next();
        update_this_proc(next);
        /* The idle process may already be RUNNING (it never leaves the CPU
         * through the run queue); that is fine for a zombie's last switch. */
        ASSERT(next->state == RUNNABLE || next->idle);
        next->state = RUNNING;
        /* The switch below is the last thing this process ever does; after
         * it, the stack it is running on becomes garbage that only the next
         * context may free (see reap_corpse). */
        corpse[cpuid()] = this;
        if (next != this) {
            context_switch_count++;
            swtch(next->kcontext, &zombie_ctx[cpuid()]);
        } else {
            release_sched_lock();
        }
        PANIC(); // the context of a zombie is never resumed
    }

    update_this_state(new_state);
    auto next = pick_next();
    update_this_proc(next);
    ASSERT(next->state == RUNNABLE || next->idle);
    next->state = RUNNING;
    if (next != this) {
        context_switch_count++;
        swtch(next->kcontext, &this->kcontext);
        /* Resumed here after a real switch: whatever died on this CPU since
         * its stack became unreachable can be buried now. */
        reap_corpse();
    }
    release_sched_lock();
}

u64 proc_entry(void (*entry)(u64), u64 arg)
{
    /* A freshly created process enters here while still holding the lock the
     * dying process that switched to it left behind — bury that corpse first. */
    reap_corpse();
    release_sched_lock();
    /* A newly switched-to process inherits DAIF from the process that
     * switched away (often the idle process, which runs with traps off).
     * Re-enable interrupts before entering the kernel entry function so
     * device drivers (e.g. virtio-blk) can receive their IRQs. */
    /* NOTE: do not enable traps here; a pending timer IRQ delivered at this
     * point (before the new process's stack is fully set up) can deadlock.
     * Device I/O uses polling, so interrupts are not required. */
    /* Tail-call the entry function directly. This is more robust than the
     * set_return_addr() trick, which depends on the compiler's frame layout. */
    entry(arg);
    PANIC(); /* entry functions never return */
}

/* ------------------------------------------------------------------ */
/* Preemptive round-robin on top of the per-CPU timer                   */
/* ------------------------------------------------------------------ */

/*
 * Scheduling quantum. 10 ms is short enough that 22 competing processes
 * interleave smoothly and long enough that the per-tick bookkeeping does
 * not dominate the run.
 */
#define SCHED_QUANTUM_US (10 * 1000)

static void sched_timer_fire(u64 now);

/*
 * (Re-)arm this CPU's scheduling timer. Called at boot and from within the
 * timer callback BEFORE any switch: by the time the callback resumes, this
 * process may have migrated, so the re-arm must happen while we still know
 * which CPU we are on and before touching process state.
 */
static void arm_sched_timer()
{
    /* The CpuTimer lives inside struct cpu: one node, one tree, so it is
     * always safe to re-insert on the same CPU it belongs to. */
    set_cpu_timer(&cpus[cpuid()].sched_timer, SCHED_QUANTUM_US);
}

/* Interrupt handlers must not switch stacks before the GIC interrupt has
 * been acknowledged as complete. The timer only requests preemption here;
 * trap_return performs the switch after interrupt_global_handler() has sent
 * EOI. One flag per CPU because the interrupted process belongs to that CPU. */

void sched_before_return()
{
    int cpu = cpuid();
    Proc *this = thisproc();
    /* A device IRQ can make work runnable just before idle's WFI. Check
     * after EOI rather than waiting a whole timer quantum for each completion. */
    if (!resched_pending[cpu] && !this->idle)
        return;
    resched_pending[cpu] = false;

    if (proc_is_killed(this) || this->state != RUNNING) {
        return;
    }

    /* Interrupts are masked in trap_return, so the state cannot change
     * between the check above and sched(). As usual, sched() releases the
     * lock on both the switch-away and the resume paths. */
    acquire_sched_lock();
    if (this->idle && _empty_list(&run_queue)) {
        release_sched_lock();
        return;
    }
    sched(RUNNABLE);
}

static void sched_timer_fire(u64 now)
{
    (void)now;
    /*
     * Preemption request only. Called from the clock interrupt with interrupts
     * masked, after fire_expired() has erased the rbtree node, so re-arming is
     * safe. Never switch stacks here: interrupt_global_handler() still has to
     * send GIC EOI, and entering another process before that loses timer IRQs.
     *
     * Kernel code may hold subsystem locks, so only a trap from EL0 requests
     * preemption. Idle and the root kernel loop must also be preempted here:
     * QEMU can resume a virtual-timer exception directly at the interrupted
     * WFI, without running the yield() that follows it in the loop. Pointing
     * all three kinds of runnable process at this post-EOI safe point keeps
     * newly activated work from being stranded on an otherwise idle CPU.
     */
    arm_sched_timer();
    cpus[cpuid()].work++;
    wake_timed_sleepers();
    Proc *this = thisproc();
    acquire_sched_lock();
    if (this->state == RUNNING)
        this->run_ticks++;
    release_sched_lock();
    /* ucontext is intentionally the last EL0 frame: trap.c leaves it alone
     * while servicing nested EL1 IRQs so fork/Exec retain the syscall frame.
     * The current interrupt origin is SPSR_EL1, not that retained frame. */
    u64 interrupted_spsr;
    asm volatile("mrs %0, spsr_el1" : "=r"(interrupted_spsr));
    bool from_user = (interrupted_spsr & 0xF) == 0;
    if ((from_user || this->idle || this == &root_proc) &&
        this->state == RUNNING && !proc_is_killed(this)) {
        resched_pending[cpuid()] = true;
    }
}

void init_sched_timer()
{
    for (int i = 0; i < NCPU; i++) {
        cpus[i].sched_timer.handler = sched_timer_fire;
    }
    /* Each CPU arms its own timer: the rbtree node lives in that CPU's
     * struct cpu, so inserting from CPU 0 into another CPU's tree would
     * corrupt both trees. main() calls init_sched_timer() on every CPU. */
    arm_sched_timer();
}
