#pragma once

#include <common/defines.h>
#include <common/list.h>
#include <common/sem.h>
#include <common/rbtree.h>
#include <common/os_stats.h>
#include <kernel/pt.h>
#include <fs/file.h>
#include <fs/inode.h>

enum procstate { UNUSED, RUNNABLE, RUNNING, SLEEPING, DEEPSLEEPING, ZOMBIE };

/* Proc canary values: every live Proc carries PROC_MAGIC; the reaper marks
 * freed structs with PROC_MAGIC_FREED so use-after-free is caught loudly. */
#define PROC_MAGIC 0x504F434Full     /* "PROC" */
#define PROC_MAGIC_FREED 0x4445524Full /* "DERF" */

/**
 * User context (trap frame), built on the kernel stack by `trap_entry` in
 * aarch64/trap.S. The field order MUST match the offsets used there:
 * x0..x30 at 0..248, then sp_el0, elr_el1, spsr_el1, tpidr_el0,
 * q0..q31, FPCR and FPSR. The layout is consumed by trap.S.
 */
typedef struct UserContext {
    u64 x0, x1, x2, x3, x4, x5, x6, x7;
    u64 x8, x9, x10, x11, x12, x13, x14, x15;
    u64 x16, x17, x18, x19, x20, x21, x22, x23;
    u64 x24, x25, x26, x27, x28, x29, x30;
    u64 sp_el0;
    u64 elr_el1;
    u64 spsr_el1;
    u64 tpidr_el0;
    __attribute__((aligned(16))) u64 q[32][2];
    u64 fpcr;
    u64 fpsr;
} UserContext;

/** A KernelContext is a saved kernel stack pointer; swtch() owns its slots. */
typedef struct KernelContext {
    u64 saved_sp;
} KernelContext;

// embeded data for procs
struct schinfo {
    ListNode rqnode;
};

typedef struct Proc {
    bool killed;
    bool idle;
    /* Zombie reaping bookkeeping (used by wait() and sched()). */
    bool reaped;
    bool switched_away;
    bool timed_sleep;
    int pid;
    int exitcode;
    int term_signal;
    u64 sleep_deadline;
    u64 run_ticks;
    enum procstate state;
    u64 magic; /* canary: catches use-after-free of the Proc struct */
    Semaphore childexit;
    WaitData sem_wait;
    ListNode children;
    ListNode ptnode;
    ListNode sleep_node;
    struct Proc *parent;
    struct schinfo schinfo;
    struct pgdir pgdir;
    void *kstack;
    UserContext *ucontext;
    KernelContext *kcontext;
    struct oftable oftable;
    Inode *cwd;
} Proc;

static ALWAYS_INLINE bool proc_is_killed(Proc *p)
{
    return __atomic_load_n(&p->killed, __ATOMIC_ACQUIRE);
}

void init_pid_alloc();
void free_pid(int pid);
void init_kproc();
int init_proc(Proc *);
void proc_check_canary(Proc *, const char *where);
WARN_RESULT Proc *create_proc();
void proc_publish(Proc *p);
void set_parent_to_this(Proc *);
int start_proc(Proc *, void (*entry)(u64), u64 arg);
int start_user_proc(Proc *, u64 entry, u64 user_sp);
int start_user_proc_arg(Proc *, u64 entry, u64 user_sp, u64 arg);
NO_RETURN void exit(int code);
NO_RETURN void exit_signal(int sig);
WARN_RESULT int wait(int *exitcode);
WARN_RESULT int wait_pid(int pid, int *exitcode, int *term_signal, bool nohang);
WARN_RESULT int proc_kill(int pid, int sig);
/* Legacy in-kernel test hook: terminate with the historical kill status. */
WARN_RESULT int kill(int pid);
WARN_RESULT int proc_sleep_until(u64 deadline);
WARN_RESULT int proc_getppid();
WARN_RESULT int proc_info_snapshot(int pid, struct os_proc_info_v1 *info);
WARN_RESULT int fork();
