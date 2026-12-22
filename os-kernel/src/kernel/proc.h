#pragma once

#include <common/defines.h>
#include <common/list.h>
#include <common/sem.h>
#include <common/rbtree.h>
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
 * x0..x30 at 0..248, then sp_el0, elr_el1, spsr_el1, tpidr_el0.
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
    __attribute__((aligned(16))) u64 q0[2];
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
    int pid;
    int exitcode;
    enum procstate state;
    u64 magic; /* canary: catches use-after-free of the Proc struct */
    Semaphore childexit;
    ListNode children;
    ListNode ptnode;
    struct Proc *parent;
    struct schinfo schinfo;
    struct pgdir pgdir;
    void *kstack;
    UserContext *ucontext;
    KernelContext *kcontext;
    struct oftable oftable;
    Inode *cwd;
} Proc;

void init_pid_alloc();
void free_pid(int pid);
void init_kproc();
void init_proc(Proc *);
void proc_check_canary(Proc *, const char *where);
WARN_RESULT Proc *create_proc();
void set_parent_to_this(Proc *);
int start_proc(Proc *, void (*entry)(u64), u64 arg);
int start_user_proc(Proc *, u64 entry, u64 user_sp);
int start_user_proc_arg(Proc *, u64 entry, u64 user_sp, u64 arg);
NO_RETURN void exit(int code);
WARN_RESULT int wait(int *exitcode);
WARN_RESULT int wait_pid(int pid, int *exitcode, bool nohang);
WARN_RESULT int kill(int pid);
WARN_RESULT int fork();
