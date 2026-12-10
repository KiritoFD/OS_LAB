/* Native benchmark shim: compile the real common/spinlock.c on x86-64 without
 * assembling AArch64-only intrinsics. Kernel builds never include this file. */
#ifndef AARCH64_INTRINSIC_H
#define AARCH64_INTRINSIC_H

#include <common/defines.h>
#include <sched.h>

static inline void arch_yield(void)
{
    /* Keep the pause hint and allow the host scheduler to run another thread;
     * the kernel's yield instruction relies on hardware scheduling semantics. */
    __asm__ __volatile__("pause");
    sched_yield();
}

#endif
