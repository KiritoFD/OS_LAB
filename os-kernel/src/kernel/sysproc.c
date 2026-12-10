#include <kernel/mem.h>
#include <kernel/paging.h>
#include <kernel/printk.h>
#include <kernel/proc.h>
#include <kernel/sched.h>
#include <kernel/syscall.h>

define_syscall(gettid) { return thisproc()->pid; }

define_syscall(getpid) { return thisproc()->pid; }

define_syscall(set_tid_address, int *tidptr) {
    (void)tidptr;
    return thisproc()->pid;
}

define_syscall(sigprocmask) { return 0; }

define_syscall(rt_sigprocmask) { return 0; }

define_syscall(myyield) {
    yield();
    return 0;
}

define_syscall(yield) {
    yield();
    return 0;
}

define_syscall(pstat) { return (u64)left_page_cnt(); }

define_syscall(sbrk, i64 size) { return sbrk(size); }

/* musl's allocator uses brk(2), while the lab interface is sbrk(). Keep both
 * views on the same lazy heap section. A failed brk leaves the old break. */
define_syscall(brk, u64 addr) {
    u64 old = sbrk(0);
    if (addr == 0 || addr == old)
        return old;
    if (addr < HEAP_BASE || addr > USER_TOP)
        return old;
    i64 delta = addr >= old ? (i64)(addr - old) : -(i64)(old - addr);
    if (sbrk(delta) == (u64)-1)
        return old;
    return addr;
}

define_syscall(clone, int flag, void *childstk) {
    if (flag != 17) {
        printk("sys_clone: flags other than SIGCHLD are not supported.\n");
        return -1;
    }
    (void)childstk;
    return fork();
}

define_syscall(myexit, int n) { exit(n); }

define_syscall(exit, int n) { exit(n); }

define_syscall(exit_group, int n) { exit(n); }

int execve(const char *path, char *const argv[], char *const envp[]);
define_syscall(execve, const char *p, void *argv, void *envp) {
    if (!user_strlen(p, 256))
        return -1;
    return execve(p, argv, envp);
}

define_syscall(wait4, int pid, int options, int *wstatus, void *rusage) {
    /* musl passes WEXITED/WTRAPPED etc. in options and sometimes a pid;
     * we support "wait for any child". The exit code is reported in
     * wstatus the Linux way (bits 15..8). */
    (void)pid;
    (void)options;
    (void)rusage;
    int code;
    int got = wait(&code);
    if (got < 0)
        return -1;
    if (wstatus != NULL && user_writeable(wstatus, sizeof(int)))
        *wstatus = (code & 0xff) << 8;
    return got;
}
