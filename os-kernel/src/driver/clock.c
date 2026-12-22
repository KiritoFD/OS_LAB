#include <aarch64/intrinsic.h>
#include <kernel/sched.h>
#include <driver/base.h>
#include <driver/clock.h>
#include <driver/interrupt.h>
#include <kernel/printk.h>
#include <driver/timer.h>
#include <driver/uart.h>
#include <kernel/ipc.h>

static struct {
    ClockHandler handler;
} clock;

void init_clock()
{
    // reserve one second for the first time.
    enable_timer();
    reset_clock(10);
}

void reset_clock(u64 interval_ms)
{
    u64 interval_clk = interval_ms * get_clock_frequency() / 1000;
    ASSERT(interval_clk <= 0x7fffffff);
    set_cntv_tval_el0(interval_clk);
}

void set_clock_handler(ClockHandler handler)
{
    clock.handler = handler;
    set_interrupt_handler(TIMER_IRQ, invoke_clock_handler);
}

void invoke_clock_handler()
{
    if (!clock.handler)
        PANIC();
    /* Reload before calling the handler: the timer is level-sensitive and
     * stays asserted until cntv_tval_el0 is reprogrammed. */
    reset_clock(10);
    /* The PL011 data register is destructive on read. Polling it from every
     * CPU's timer lets two CPUs pass the RX-not-empty check and inject a
     * spurious byte. CPU 0 is the sole console input drainer. */
    if (cpuid() == 0)
        uart_poll();
    clock.handler();
    if (cpuid() == 0)
        ipc_poll_tick();
}

u64 get_timestamp_ms()
{
    return get_timestamp() * 1000 / get_clock_frequency();
}
