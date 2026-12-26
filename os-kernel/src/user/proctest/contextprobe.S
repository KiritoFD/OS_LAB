.arch armv8-a+simd

.macro SET_Q reg, value
    movi v\reg\().16b, #\value
.endm

.macro CHECK_Q reg, value, scratch
    movi v\scratch\().16b, #\value
    cmeq v\scratch\().16b, v\reg\().16b, v\scratch\().16b
    umov x10, v\scratch\().d[0]
    cmn x10, #1
    mov x0, #(\reg + 10)
    b.ne .Lcontext_bad
    umov x10, v\scratch\().d[1]
    cmn x10, #1
    mov x0, #(\reg + 10)
    b.ne .Lcontext_bad
.endm

.global user_context_probe
user_context_probe:
    stp x29, x30, [sp, #-16]!
    stp x19, x20, [sp, #-16]!
    stp x21, x22, [sp, #-16]!
    stp x23, x24, [sp, #-16]!
    stp x25, x26, [sp, #-16]!
    stp x27, x28, [sp, #-16]!
    sub sp, sp, #32
    mrs x10, tpidr_el0
    str x10, [sp]
    mrs x10, fpcr
    str x10, [sp, #8]
    mrs x10, fpsr
    str x10, [sp, #16]
    mov x23, #0x1234
    msr tpidr_el0, x23
    mov x10, #0x00400000
    msr fpcr, x10
    mov x10, #0x1f
    msr fpsr, x10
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

    mov x1, #1
    mov x2, #2
    mov x3, #3
    mov x4, #4
    mov x5, #5
    mov x6, #6
    mov x7, #7
    mov x9, #9
    mov x11, #11
    mov x12, #12
    mov x13, #13
    mov x14, #14
    mov x15, #15
    mov x16, #16
    mov x17, #17
    mov x18, #18
    mov x20, #20
    mov x21, #21
    mov x22, #22
    mov x24, #24
    mov x25, #25
    mov x26, #26
    mov x27, #27
    mov x28, #28
    mov x19, #64
.Lcontext_yield:
    mov x8, #124
    svc #0
    subs x19, x19, #1
    b.ne .Lcontext_yield

    mov x10, #20
.Ltimer_outer:
    movz x11, #0x4240
    movk x11, #0x000f, lsl #16
.Ltimer_inner:
    subs x11, x11, #1
    b.ne .Ltimer_inner
    subs x10, x10, #1
    b.ne .Ltimer_outer

    sub sp, sp, #16
    mov x10, #0
    movz x11, #0xd180
    movk x11, #0x08f0, lsl #16
    stp x10, x11, [sp]
    mov x0, sp
    mov x1, #0
    mov x8, #101
    svc #0
    add sp, sp, #16
    mov x1, #1
    mov x11, #11
    cmp x8, #101
    b.ne .Lgpr_bad

    cmp x1, #1
    b.ne .Lgpr_bad
    cmp x2, #2
    b.ne .Lgpr_bad
    cmp x3, #3
    b.ne .Lgpr_bad
    cmp x4, #4
    b.ne .Lgpr_bad
    cmp x5, #5
    b.ne .Lgpr_bad
    cmp x6, #6
    b.ne .Lgpr_bad
    cmp x7, #7
    b.ne .Lgpr_bad
    cmp x9, #9
    b.ne .Lgpr_bad
    cmp x11, #11
    b.ne .Lgpr_bad
    cmp x12, #12
    b.ne .Lgpr_bad
    cmp x13, #13
    b.ne .Lgpr_bad
    cmp x14, #14
    b.ne .Lgpr_bad
    cmp x15, #15
    b.ne .Lgpr_bad
    cmp x16, #16
    b.ne .Lgpr_bad
    cmp x17, #17
    b.ne .Lgpr_bad
    cmp x18, #18
    b.ne .Lgpr_bad
    cmp x19, #0
    b.ne .Lgpr_bad
    cmp x20, #20
    b.ne .Lgpr_bad
    cmp x21, #21
    b.ne .Lgpr_bad
    cmp x22, #22
    b.ne .Lgpr_bad
    mov x10, #0x1234
    cmp x23, x10
    b.ne .Lgpr_bad
    cmp x24, #24
    b.ne .Lgpr_bad
    cmp x25, #25
    b.ne .Lgpr_bad
    cmp x26, #26
    b.ne .Lgpr_bad
    cmp x27, #27
    b.ne .Lgpr_bad
    cmp x28, #28
    b.ne .Lgpr_bad
    ldr x10, [sp, #112]
    cmp x29, x10
    b.ne .Lgpr_bad
    ldr x10, [sp, #120]
    cmp x30, x10
    b.ne .Lgpr_bad
    mrs x10, tpidr_el0
    cmp x10, x23
    b.ne .Ltls_bad
    mov x10, #0x00400000
    mrs x11, fpcr
    cmp x11, x10
    b.ne .Lfpcr_bad
    mrs x10, fpsr
    cmp x10, #0x1f
    b.ne .Lfpsr_bad

    mov x10, #0x1f1f
    movk x10, #0x1f1f, lsl #16
    movk x10, #0x1f1f, lsl #32
    movk x10, #0x1f1f, lsl #48
    umov x11, v30.d[0]
    cmp x11, x10
    b.ne .Lq30_bad
    umov x11, v30.d[1]
    cmp x11, x10
    b.ne .Lq30_bad
    mov x10, #0x2020
    movk x10, #0x2020, lsl #16
    movk x10, #0x2020, lsl #32
    movk x10, #0x2020, lsl #48
    umov x11, v31.d[0]
    cmp x11, x10
    b.ne .Lq31_bad
    umov x11, v31.d[1]
    cmp x11, x10
    b.ne .Lq31_bad
    CHECK_Q 0, 1, 31
    CHECK_Q 1, 2, 31
    CHECK_Q 2, 3, 31
    CHECK_Q 3, 4, 31
    CHECK_Q 4, 5, 31
    CHECK_Q 5, 6, 31
    CHECK_Q 6, 7, 31
    CHECK_Q 7, 8, 31
    CHECK_Q 8, 9, 31
    CHECK_Q 9, 10, 31
    CHECK_Q 10, 11, 31
    CHECK_Q 11, 12, 31
    CHECK_Q 12, 13, 31
    CHECK_Q 13, 14, 31
    CHECK_Q 14, 15, 31
    CHECK_Q 15, 16, 31
    CHECK_Q 16, 17, 31
    CHECK_Q 17, 18, 31
    CHECK_Q 18, 19, 31
    CHECK_Q 19, 20, 31
    CHECK_Q 20, 21, 31
    CHECK_Q 21, 22, 31
    CHECK_Q 22, 23, 31
    CHECK_Q 23, 24, 31
    CHECK_Q 24, 25, 31
    CHECK_Q 25, 26, 31
    CHECK_Q 26, 27, 31
    CHECK_Q 27, 28, 31
    CHECK_Q 28, 29, 31
    CHECK_Q 29, 30, 31
    mov x0, #0
    b .Lcontext_done

.Lcontext_bad:
    b .Lcontext_done
.Lq30_bad:
    mov x0, #40
    b .Lcontext_done
.Lq31_bad:
    mov x0, #41
    b .Lcontext_done
.Lgpr_bad:
    mov x0, #1
    b .Lcontext_done
.Ltls_bad:
    mov x0, #2
    b .Lcontext_done
.Lfpcr_bad:
    mov x0, #3
    b .Lcontext_done
.Lfpsr_bad:
    mov x0, #4
.Lcontext_done:
    ldr x10, [sp]
    msr tpidr_el0, x10
    ldr x10, [sp, #8]
    msr fpcr, x10
    ldr x10, [sp, #16]
    msr fpsr, x10
    add sp, sp, #32
    ldp x27, x28, [sp], #16
    ldp x25, x26, [sp], #16
    ldp x23, x24, [sp], #16
    ldp x21, x22, [sp], #16
    ldp x19, x20, [sp], #16
    ldp x29, x30, [sp], #16
    ret
