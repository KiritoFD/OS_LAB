#define pushp(a, b) stp a, b, [sp, #-0x10]!
#define popp(a, b) ldp a, b, [sp], #0x10 

/* `exception_vector.S` send all traps here. */

/* Size of `struct UserContext`: 304 bytes. tpidr_el0 is at 0x110 and q0 is
 * 16-byte aligned at 0x120 so the SIMD immediate offset is encodable. */
#define UCTX_SIZE 0x130

.global trap_entry
trap_entry:
// TODO: save UserContext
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
    str q0, [sp, #0x120]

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
// TODO: restore UserContext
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
    ldr q0, [sp, #0x120]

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
