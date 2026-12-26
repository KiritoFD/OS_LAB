.arch armv8-a+simd

.macro CHECK_ZERO reg, scratch
    umov x10, v\reg\().d[0]
    cbz x10, .Lzero0\@
    mov x0, #(\reg + 40)
    b .Lexit
.Lzero0\@:
    umov x10, v\reg\().d[1]
    cbz x10, .Lzero1\@
    mov x0, #(\reg + 40)
    b .Lexit
.Lzero1\@:
.endm

.global _start
_start:
    cbnz x23, .Lfail_x23
    mrs x10, tpidr_el0
    cbnz x10, .Lfail_tls
    mrs x10, fpcr
    cbnz x10, .Lfail_fpcr
    mrs x10, fpsr
    cbnz x10, .Lfail_fpsr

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
    b .Lexit
.Lfail_tls:
    mov x0, #30
    b .Lexit
.Lfail_fpcr:
    mov x0, #31
    b .Lexit
.Lfail_fpsr:
    mov x0, #32
    b .Lexit
.Lexit:
    mov x8, #93
    svc #0
    brk #0

.Lfail_x23:
    mov x0, #23
    b .Lexit

.section .rodata
pass_message:
    .ascii "execstateprobe PASS\n"
