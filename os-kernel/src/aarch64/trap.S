#define pushp(a, b) stp a, b, [sp, #-0x10]!
#define popp(a, b) ldp a, b, [sp], #0x10 

/* `exception_vector.S` send all traps here. */

/* UserContext: GPRs/system registers through 0x118, q0..q31 at 0x120,
 * then FPCR/FPSR at 0x320/0x328. */
#define UCTX_SIZE 0x330

.global trap_entry
trap_entry:
    sub sp, sp, #UCTX_SIZE

    stp x0, x1, [sp, #0x00]
    stp x2, x3, [sp, #0x10]
    stp x4, x5, [sp, #0x20]
    stp x6, x7, [sp, #0x30]
    stp x8, x9, [sp, #0x40]
    stp x10, x11, [sp, #0x50]
    stp x12, x13, [sp, #0x60]
    stp x14, x15, [sp, #0x70]
    stp x16, x17, [sp, #0x80]
    stp x18, x19, [sp, #0x90]
    stp x20, x21, [sp, #0xa0]
    stp x22, x23, [sp, #0xb0]
    stp x24, x25, [sp, #0xc0]
    stp x26, x27, [sp, #0xd0]
    stp x28, x29, [sp, #0xe0]
    str x30, [sp, #0xf0]

    /* sp_el0, elr_el1, spsr_el1, tpidr_el0 */
    mrs x9, sp_el0
    mrs x10, elr_el1
    mrs x11, spsr_el1
    stp x9, x10, [sp, #0xf8]
    str x11, [sp, #0x108]
    mrs x12, tpidr_el0
    str x12, [sp, #0x110]
    stp q0, q1, [sp, #0x120]
    stp q2, q3, [sp, #0x140]
    stp q4, q5, [sp, #0x160]
    stp q6, q7, [sp, #0x180]
    stp q8, q9, [sp, #0x1a0]
    stp q10, q11, [sp, #0x1c0]
    stp q12, q13, [sp, #0x1e0]
    stp q14, q15, [sp, #0x200]
    stp q16, q17, [sp, #0x220]
    stp q18, q19, [sp, #0x240]
    stp q20, q21, [sp, #0x260]
    stp q22, q23, [sp, #0x280]
    stp q24, q25, [sp, #0x2a0]
    stp q26, q27, [sp, #0x2c0]
    stp q28, q29, [sp, #0x2e0]
    stp q30, q31, [sp, #0x300]
    mrs x9, fpcr
    mrs x10, fpsr
    str x9, [sp, #0x320]
    str x10, [sp, #0x328]

    mov x0, sp
    bl trap_global_handler
    b trap_return

/* First entry of a user process. Called by proc_entry (which has already
 * released sched_lock and buried any corpse) with x0 = the address of the
 * fabricated UserContext on this process's kernel stack. Set sp to that
 * frame and jump into trap_return, which restores it and erets to EL0. */
.global user_entry_trampoline
user_entry_trampoline:
    mov sp, x0
    b trap_return

.global trap_return
trap_return:
    /* The interrupt handler has completed GIC EOI by now. Perform any timer
     * preemption before restoring this trap frame; sched_before_return() may
     * switch stacks and resumes here with the same frame still at sp. */
    bl sched_before_return
    ldp x9, x10, [sp, #0xf8]
    ldr x11, [sp, #0x108]
    msr sp_el0, x9
    msr elr_el1, x10
    msr spsr_el1, x11
    ldr x12, [sp, #0x110]
    msr tpidr_el0, x12
    ldr x9, [sp, #0x320]
    ldr x10, [sp, #0x328]
    msr fpcr, x9
    msr fpsr, x10
    ldp q0, q1, [sp, #0x120]
    ldp q2, q3, [sp, #0x140]
    ldp q4, q5, [sp, #0x160]
    ldp q6, q7, [sp, #0x180]
    ldp q8, q9, [sp, #0x1a0]
    ldp q10, q11, [sp, #0x1c0]
    ldp q12, q13, [sp, #0x1e0]
    ldp q14, q15, [sp, #0x200]
    ldp q16, q17, [sp, #0x220]
    ldp q18, q19, [sp, #0x240]
    ldp q20, q21, [sp, #0x260]
    ldp q22, q23, [sp, #0x280]
    ldp q24, q25, [sp, #0x2a0]
    ldp q26, q27, [sp, #0x2c0]
    ldp q28, q29, [sp, #0x2e0]
    ldp q30, q31, [sp, #0x300]

    ldp x0, x1, [sp, #0x00]
    ldp x2, x3, [sp, #0x10]
    ldp x4, x5, [sp, #0x20]
    ldp x6, x7, [sp, #0x30]
    ldp x8, x9, [sp, #0x40]
    ldp x10, x11, [sp, #0x50]
    ldp x12, x13, [sp, #0x60]
    ldp x14, x15, [sp, #0x70]
    ldp x16, x17, [sp, #0x80]
    ldp x18, x19, [sp, #0x90]
    ldp x20, x21, [sp, #0xa0]
    ldp x22, x23, [sp, #0xb0]
    ldp x24, x25, [sp, #0xc0]
    ldp x26, x27, [sp, #0xd0]
    ldp x28, x29, [sp, #0xe0]
    ldr x30, [sp, #0xf0]

    add sp, sp, #UCTX_SIZE

eret
