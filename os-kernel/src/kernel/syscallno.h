#pragma once

#include <sys/syscall.h>
#include <common/os_fault.h>

#ifndef SYS_yield
#define SYS_yield 124
#endif
#ifndef SYS_myreport
#define SYS_myreport 499
#endif
#ifndef SYS_pstat
#define SYS_pstat 500
#endif
#ifndef SYS_sbrk
#define SYS_sbrk 12
#endif
#ifndef SYS_brk
#define SYS_brk 214
#endif
#ifndef SYS_mprotect
#define SYS_mprotect 226
#endif
#ifndef SYS_getpid
#define SYS_getpid 172
#endif
#ifndef SYS_getppid
#define SYS_getppid 173
#endif
#ifndef SYS_kill
#define SYS_kill 129
#endif
#ifndef SYS_nanosleep
#define SYS_nanosleep 101
#endif
#ifndef SYS_clock_nanosleep
#define SYS_clock_nanosleep 115
#endif

#ifndef SYS_clone
#define SYS_clone 220
#endif
#ifndef SYS_myexit
#define SYS_myexit 457
#endif
#ifndef SYS_myyield
#define SYS_myyield 459
#endif

#ifndef SYS_exit
#define SYS_exit 93
#endif
#ifndef SYS_execve
#define SYS_execve 221
#endif

#ifndef SYS_tid_address
#define SYS_tid_address 96
#endif
#ifndef SYS_ioctl
#define SYS_ioctl 29
#endif
#ifndef SYS_dup3
#define SYS_dup3 24
#endif
#ifndef SYS_sigprocmask
#define SYS_sigprocmask 135
#endif
#ifndef SYS_wait4
#define SYS_wait4 260
#endif
#ifndef SYS_exit_group
#define SYS_exit_group 94
#endif
#ifndef SYS_unlinkat
#define SYS_unlinkat 35
#endif

/* Keep the positional-I/O ABI explicit even when the generated musl syscall
 * header is not present in a host-side kernel compile. */
#ifndef SYS_pread64
#define SYS_pread64 67
#endif
#ifndef SYS_pwrite64
#define SYS_pwrite64 68
#endif

#ifndef SYS_os_stats
#define SYS_os_stats 501
#endif
#ifndef SYS_os_proc_info
#define SYS_os_proc_info 502
#endif

// Find more in musl/arch/aarch64/bits/syscall.h.
