.arch armv8-a+simd

.macro SET_Q reg, value
    movi v\reg\().16b, #\value
.endm

.global execstate_launch
execstate_launch:
    stp x29, x30, [sp, #-16]!
    stp x19, x20, [sp, #-16]!
    stp x21, x22, [sp, #-16]!
    stp x23, x24, [sp, #-16]!
    stp x25, x26, [sp, #-16]!
    stp x27, x28, [sp, #-16]!
    sub sp, sp, #16
    adr x10, execstate_path
    str x10, [sp]
    str xzr, [sp, #8]

    SET_Q 0, 1
    SET_Q 1, 2
    SET_Q 2, 3
    SET_Q 3, 4
    SET_Q 4, 5
    SET_Q 5, 6
    SET_Q 6, 7
    SET_Q 7, 8
    SET_Q 8, 9
    SET_Q 9, 10
    SET_Q 10, 11
    SET_Q 11, 12
    SET_Q 12, 13
    SET_Q 13, 14
    SET_Q 14, 15
    SET_Q 15, 16
    SET_Q 16, 17
    SET_Q 17, 18
    SET_Q 18, 19
    SET_Q 19, 20
    SET_Q 20, 21
    SET_Q 21, 22
    SET_Q 22, 23
    SET_Q 23, 24
    SET_Q 24, 25
    SET_Q 25, 26
    SET_Q 26, 27
    SET_Q 27, 28
    SET_Q 28, 29
    SET_Q 29, 30
    SET_Q 30, 31
    SET_Q 31, 32
    mov x10, #0x1234
    msr tpidr_el0, x10
    mov x10, #0x00400000
    msr fpcr, x10
    mov x10, #0x1f
    msr fpsr, x10

    adr x0, execstate_path
    mov x1, sp
    mov x2, xzr
    mov x8, #221
    svc #0

    add sp, sp, #16
    ldp x27, x28, [sp], #16
    ldp x25, x26, [sp], #16
    ldp x23, x24, [sp], #16
    ldp x21, x22, [sp], #16
    ldp x19, x20, [sp], #16
    ldp x29, x30, [sp], #16
    ret

.section .rodata
execstate_path:
    .asciz "estate"
