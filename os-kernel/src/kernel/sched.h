#pragma once

#include <kernel/proc.h>

void init_sched();
void init_schinfo(struct schinfo *);
/* Per-CPU software scheduling quantum timers (preemption). */
void init_sched_timer();

bool _activate_proc(Proc *, bool onalert);
/* Activate a process when the caller already holds sched_lock. */
void activate_proc_locked(Proc *);
/* onalert == true must not wake an unalertable DEEPSLEEPING process. */
void activate_proc_locked_ex(Proc *, bool onalert);
#define activate_proc(proc) _activate_proc(proc, false)
#define alert_proc(proc) _activate_proc(proc, true)

WARN_RESULT bool is_zombie(Proc *);
WARN_RESULT bool is_unused(Proc *);
void acquire_sched_lock();
void release_sched_lock();
void sched(enum procstate new_state);
/* Safe preemption point called by trap_return after interrupt EOI. */
void sched_before_return();
/* Sleep until an absolute virtual-counter deadline without polling. */
WARN_RESULT int sched_sleep_until(u64 deadline);
WARN_RESULT u64 sched_context_switches();

// MUST call lock_for_sched() before sched() !!!
#define yield() (acquire_sched_lock(), sched(RUNNABLE))

WARN_RESULT Proc *thisproc();
