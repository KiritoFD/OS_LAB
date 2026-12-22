#pragma once

#include <sys/syscall.h>

#define SYS_yield 124
#define SYS_myreport 499
#define SYS_pstat 500
#define SYS_sbrk 12
#define SYS_brk 214
#define SYS_mprotect 226
#define SYS_getpid 172
#define SYS_getppid 173
#define SYS_kill 129
#define SYS_nanosleep 101
#define SYS_clock_nanosleep 115

#define SYS_clone 220
#define SYS_myexit 457
#define SYS_myyield 459

#define SYS_exit 93
#define SYS_execve 221

#define SYS_tid_address 96
#define SYS_ioctl 29
#define SYS_dup3 24
#define SYS_sigprocmask 135
#define SYS_wait4 260
#define SYS_exit_group 94
#define SYS_unlinkat 35

/* Keep the positional-I/O ABI explicit even when the generated musl syscall
 * header is not present in a host-side kernel compile. */
#ifndef SYS_pread64
#define SYS_pread64 67
#endif
#ifndef SYS_pwrite64
#define SYS_pwrite64 68
#endif

#define SYS_os_stats 501
#define SYS_os_proc_info 502

// Find more in musl/arch/aarch64/bits/syscall.h.
