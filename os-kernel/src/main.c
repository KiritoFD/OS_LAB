#include <aarch64/intrinsic.h>
#include <common/string.h>
#include <driver/uart.h>
#include <kernel/core.h>
#include <kernel/cpu.h>
#include <kernel/mem.h>
#include <kernel/printk.h>
#include <kernel/sched.h>
#include <driver/interrupt.h>
#include <kernel/proc.h>
#include <driver/gicv3.h>
#include <driver/timer.h>
#include <driver/clock.h>
#include <driver/virtio.h>
#include <fs/fs.h>
#include <kernel/console.h>
#include <kernel/syscall.h>

static volatile bool boot_secondary_cpus = false;

void main()
{
    if (cpuid() == 0) {
        extern char edata[], end[];
        memset(edata, 0, (usize)(end - edata));

        init_interrupt();
        uart_init();
        printk_init();

        gicv3_init();
        gicv3_init_percpu();

        kinit();
        init_syscall();
        init_pid_alloc();
        init_sched();
        init_sched_timer();

        /* Enable the clock only after the scheduler state (cpus[], run
         * queue) is initialized: the timer interrupt calls
         * run_cpu_timers() which reads thisproc() and the timer tree. */
        init_clock();
        set_clock_handler(run_cpu_timers);

        virtio_init();
        init_kproc();
        smp_init();
        console_init();

        arch_fence();
        boot_secondary_cpus = true;
    } else {
        while (!boot_secondary_cpus)
            ;
        arch_fence();
        gicv3_init_percpu();
        init_clock();
        set_clock_handler(run_cpu_timers);
        init_sched_timer();
    }

    set_return_addr(idle_entry);
}
