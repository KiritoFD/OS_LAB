#pragma once

#include <kernel/proc.h>
#include <common/rbtree.h>

#define NCPU 4

struct sched {
    /* the process that is currently running on this CPU */
    Proc *proc;
    /* this CPU's idle process; never put on the run queue */
    Proc *idle;
};

/*
 * Per-CPU software timer. Nodes of one CPU's timer tree must never be
 * linked into another CPU's tree: the rb node lives inside the timer
 * structure itself.
 */
typedef void (*CpuTimerHandler)(u64); /* arg = now (clock ticks) */

typedef struct cpu_timer {
    struct rb_node_ node;
    u64 alarm; /* absolute expiry, in clock ticks */
    CpuTimerHandler handler;
} CpuTimer;

struct cpu {
    bool online;
    struct rb_root_ timer;
    struct sched sched;
    CpuTimer sched_timer; /* this CPU's scheduling quantum timer */
    u64 work;             /* scheduler accounting: number of quanta used */
};

extern struct cpu cpus[NCPU];

void set_cpu_on();
void set_cpu_off();

/* Add a timer to the CURRENT cpu's timer tree; fires `after_us` from now. */
void set_cpu_timer(CpuTimer *t, u64 after_us);

/* Reset all per-CPU timer trees; called once from init_sched. */
void init_cpu_timers();

/* Called from the clock interrupt on every CPU: run expired timers. */
void run_cpu_timers();
