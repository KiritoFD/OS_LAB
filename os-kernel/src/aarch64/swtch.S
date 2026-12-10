// Do kernel-mode context switch
// x0 (first parameter): new context ptr
// x1 (second parameter): addr to save old context ptr
//
// A KernelContext is represented by a kernel stack pointer.  We push the
// callee-saved registers onto our own stack, remember that stack pointer in
// *x1, then restore the registers of the new context from the stack x0
// points to.  The stack layout, from the lowest address, is:
//
//      [ x29 x30 ] [ x27 x28 ] [ x25 x26 ] [ x23 x24 ] [ x21 x22 ] [ x19 x20 ]
//        ^ sp                                                     (higher addr)
//
// so a freshly created context (see start_proc) only has to fill in x30
// (where `ret` jumps to) plus x19/x20.

#define pushp(a, b) stp a, b, [sp, #-0x10]!
#define popp(a, b) ldp a, b, [sp], #0x10 

.globl swtch
swtch:
// TODO: save and restore KernelContext
    pushp(x19, x20)
    pushp(x21, x22)
    pushp(x23, x24)
    pushp(x25, x26)
    pushp(x27, x28)
    pushp(x29, x30)

    mov x2, sp
    str x2, [x1]        // *old_ctx = saved sp

    mov sp, x0          // switch to the new kernel stack

    popp(x29, x30)
    popp(x27, x28)
    popp(x25, x26)
    popp(x23, x24)
    popp(x21, x22)
    popp(x19, x20)

ret

// First entry of a newly started process.
//
// swtch() only restores x19-x30, so `start_proc` puts the entry function in
// x19 and its argument in x20.  `proc_entry` releases the scheduler lock and
// then "returns" into the entry function with the argument in x0 (it uses
// set_return_addr for that), so it is in fact a tail call.
.globl proc_entry_trampoline
proc_entry_trampoline:
    mov x0, x19
    mov x1, x20
    bl proc_entry
    // proc_entry never comes back; the entry function exits via exit().
    brk #0
