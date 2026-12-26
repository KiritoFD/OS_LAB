#include <aarch64/trap.h>
#include <aarch64/intrinsic.h>
#include <kernel/sched.h>
#include <kernel/syscall.h>
#include <kernel/printk.h>
#include <driver/interrupt.h>
#include <kernel/proc.h>
#include <kernel/paging.h>

/* spsr_el1.M[3:0] == 0b0000 means the trap came from EL0. Everything else
 * (kernel traps) must not trigger the killed-exit path: a kernel trap frame
 * will be unwound by its own handler, and calling exit() here would try to
 * schedule away with the trap still half-handled. */
#define SPSR_M_MASK 0xF
#define SPSR_M_EL0 0x0

void trap_global_handler(UserContext *context)
{
    /* EL1 interrupts nest on the kernel stack while an EL0 syscall may be
     * using the process's saved user frame (notably Exec and fork). Keep that
     * frame stable; only a trap whose saved SPSR selects EL0 is a user frame. */
    if ((context->spsr_el1 & SPSR_M_MASK) == SPSR_M_EL0)
        thisproc()->ucontext = context;

    u64 esr = arch_get_esr();
    u64 ec = esr >> ESR_EC_SHIFT;
    u64 iss = esr & ESR_ISS_MASK;
    u64 ir = esr & ESR_IR_MASK;

    arch_reset_esr();

    switch (ec) {
    case ESR_EC_UNKNOWN: {
        if (ir)
            PANIC();
        else
            interrupt_global_handler();
    } break;
    case ESR_EC_SVC64: {
        /* x8 carries the syscall number, x0..x5 the arguments; the return
         * value lands back in x0 before we eret to user mode. */
        syscall_entry(context);
    } break;
    case ESR_EC_IABORT_EL0:
    case ESR_EC_DABORT_EL0: {
        /* User-mode page fault: demand paging / COW / mmap / swap. */
        if (pgfault_handler(iss, ec == ESR_EC_IABORT_EL0) != 0) {
            /* A fault we cannot satisfy is a bug in the user program (or a
             * genuine OOM): kill only the offender. This trap frame came
             * from EL0, so the delayed-kill path below can safely unwind
             * it via exit() instead of taking down the whole kernel. */
            printk("Page fault: unhandled esr=%llx iss=%llx far=%p pid=%d\n",
                   esr, iss, (void *)arch_get_far(), thisproc()->pid);
            thisproc()->term_signal = 11; /* SIGSEGV */
            __atomic_store_n(&thisproc()->killed, true, __ATOMIC_RELEASE);
        }
    } break;
    case ESR_EC_IABORT_EL1:
    case ESR_EC_DABORT_EL1: {
        /* Kernel page faults are always fatal. */
        printk("Kernel page fault: esr=%llx far=%p elr=%p pid=%d\n",
               esr, (void *)arch_get_far(), (void *)arch_get_elr(),
               thisproc()->pid);
        PANIC();
    } break;
    default: {
        printk("Unknwon exception %llu\n", ec);
        PANIC();
    }
    }

    /*
     * Delayed kill: a process that was marked killed leaves through here
     * only when the trap came from user mode and we are about to eret back
     * into it. In-kernel traps finish first, so we never exit while holding
     * some subsystem's lock or mid-handler.
     */
    Proc *this = thisproc();
    if (proc_is_killed(this) &&
        (context->spsr_el1 & SPSR_M_MASK) == SPSR_M_EL0)
        exit_signal(this->term_signal != 0 ? this->term_signal : 9);
}

NO_RETURN void trap_error_handler(u64 type)
{
    printk("Unknown trap type %llu\n", type);
    PANIC();
}
