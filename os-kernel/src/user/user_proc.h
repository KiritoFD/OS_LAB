#pragma once

/*
 * Inline system-call helpers for user-mode test code. The number goes in x8,
 * arguments in x0..x5; `svc #0` traps to EL1, and the kernel hands the
 * return value back in x0.
 */

static inline i64 _sys0(u64 nr)
{
    i64 ret;
    asm volatile("mov x8, %1\nsvc #0\nmov %0, x0"
                 : "=r"(ret)
                 : "r"(nr)
                 : "x0", "x8", "memory");
    return ret;
}

static inline i64 _sys1(u64 nr, u64 a0)
{
    i64 ret;
    asm volatile("mov x8, %2\nmov x0, %3\nsvc #0\nmov %0, x0"
                 : "=r"(ret)
                 : "r"(nr), "r"(a0)
                 : "x0", "x8", "memory");
    return ret;
}

#define SYS_print  0
#define SYS_exit   1
#define SYS_getpid 2
#define SYS_spawn  3
#define SYS_sleep  4
#define SYS_kill   5
#define SYS_wait   6

#define sys_print(s)      _sys1(SYS_print, (u64)(s))
#define sys_exit(c)       _sys1(SYS_exit, (u64)(c))
#define sys_getpid()      _sys0(SYS_getpid)
#define sys_spawn(e)      _sys1(SYS_spawn, (u64)(e))
#define sys_sleep(n)      _sys1(SYS_sleep, (u64)(n))
#define sys_kill(p)       _sys1(SYS_kill, (u64)(p))
#define sys_wait(codep)   _sys1(SYS_wait, (u64)(codep))
