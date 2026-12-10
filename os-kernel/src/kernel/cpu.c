#include <kernel/cpu.h>
#include <kernel/printk.h>
#include <kernel/sched.h>
#include <kernel/proc.h>
#include <aarch64/mmu.h>
#include <aarch64/intrinsic.h>
#include <common/string.h>

struct cpu cpus[NCPU];

void set_cpu_on()
{
    ASSERT(!_arch_disable_trap());
    // disable the lower-half address to prevent stupid errors
    extern PTEntries invalid_pt;
    arch_set_ttbr0(K2P(&invalid_pt));
    extern char exception_vector[];
    arch_set_vbar(exception_vector);
    arch_reset_esr();
    cpus[cpuid()].online = true;
    cpus[cpuid()].work = 0;
    printk("CPU %lld: hello\n", cpuid());
}

void set_cpu_off()
{
    _arch_disable_trap();
    cpus[cpuid()].online = false;
    printk("CPU %lld: stopped\n", cpuid());
}

/* ------------------------------------------------------------------ */
/* Per-CPU software timers, kept in an rbtree keyed on absolute expiry  */
/* ------------------------------------------------------------------ */

static bool timer_cmp(rb_node a, rb_node b)
{
    CpuTimer *ta = container_of(a, CpuTimer, node);
    CpuTimer *tb = container_of(b, CpuTimer, node);
    return ta->alarm <= tb->alarm;
}

void init_cpu_timers()
{
    for (int i = 0; i < NCPU; i++)
        cpus[i].timer.rb_node = NULL;
}

void set_cpu_timer(CpuTimer *t, u64 after_us)
{
    u64 freq = get_clock_frequency();
    t->alarm = get_cntvct_el0() + after_us * (freq / 1000000);
    t->node.rb_left = t->node.rb_right = NULL;
    /* One node, one tree: a CpuTimer must never be pending twice. */
    struct rb_root_ *root = &cpus[cpuid()].timer;
    _rb_insert(&t->node, root, timer_cmp);
}

static void fire_expired(struct cpu *c)
{
    while (c->timer.rb_node) {
        rb_node first = _rb_first(&c->timer);
        CpuTimer *t = container_of(first, CpuTimer, node);
        if (t->alarm > get_cntvct_el0())
            break;
        _rb_erase(first, &c->timer);
        /* Handlers may re-arm themselves (the scheduler timer does); erasing
         * before calling keeps that re-entrant use safe. */
        t->handler(t->alarm);
    }
}

void run_cpu_timers()
{
    /* Interrupt context: interrupts are already masked on this CPU. */
    struct cpu *c = &cpus[cpuid()];
    fire_expired(c);
}
