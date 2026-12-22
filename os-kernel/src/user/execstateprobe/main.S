.arch armv8-a+simd

.macro CHECK_ZERO reg, scratch
    movi v\scratch\().16b, #0
    cmeq v\scratch\().16b, v\reg\().16b, v\scratch\().16b
    umov x10, v\scratch\().d[0]
    cmn x10, #1
    b.ne .Lfail
    umov x10, v\scratch\().d[1]
    cmn x10, #1
    b.ne .Lfail
.endm

.global _start
_start:
    cbnz x23, .Lfail
    mrs x10, tpidr_el0
    cbnz x10, .Lfail
    mrs x10, fpcr
    cbnz x10, .Lfail
    mrs x10, fpsr
    cbnz x10, .Lfail

    CHECK_ZERO 31, 30
    CHECK_ZERO 30, 31
    CHECK_ZERO 0, 31
    CHECK_ZERO 1, 31
    CHECK_ZERO 2, 31
    CHECK_ZERO 3, 31
    CHECK_ZERO 4, 31
    CHECK_ZERO 5, 31
    CHECK_ZERO 6, 31
    CHECK_ZERO 7, 31
    CHECK_ZERO 8, 31
    CHECK_ZERO 9, 31
    CHECK_ZERO 10, 31
    CHECK_ZERO 11, 31
    CHECK_ZERO 12, 31
    CHECK_ZERO 13, 31
    CHECK_ZERO 14, 31
    CHECK_ZERO 15, 31
    CHECK_ZERO 16, 31
    CHECK_ZERO 17, 31
    CHECK_ZERO 18, 31
    CHECK_ZERO 19, 31
    CHECK_ZERO 20, 31
    CHECK_ZERO 21, 31
    CHECK_ZERO 22, 31
    CHECK_ZERO 23, 31
    CHECK_ZERO 24, 31
    CHECK_ZERO 25, 31
    CHECK_ZERO 26, 31
    CHECK_ZERO 27, 31
    CHECK_ZERO 28, 31
    CHECK_ZERO 29, 31

    mov x0, #1
    adr x1, pass_message
    mov x2, #20
    mov x8, #64
    svc #0
    mov x0, #0
    b .Lexit

.Lfail:
    mov x0, #2
    adr x1, fail_message
    mov x2, #20
    mov x8, #64
    svc #0
    mov x0, #1
.Lexit:
    mov x8, #93
    svc #0
    brk #0

.section .rodata
pass_message:
    .ascii "execstateprobe PASS\n"
fail_message:
    .ascii "execstateprobe FAIL\n"
