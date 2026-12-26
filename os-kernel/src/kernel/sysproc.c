#include <errno.h>
#include <kernel/mem.h>
#include <kernel/paging.h>
#include <kernel/printk.h>
#include <kernel/proc.h>
#include <kernel/sched.h>
#include <kernel/syscall.h>
#include <common/os_stats.h>
#include <driver/clock.h>
#include <aarch64/intrinsic.h>
#include <common/string.h>

/* Keep libc's wait header out of kernel translation units: it also declares
 * the user ABI kill(pid_t, sig), which is not the kernel process helper. */
#define WAIT4_WNOHANG 1

define_syscall(gettid) { return thisproc()->pid; }

define_syscall(getpid) { return thisproc()->pid; }

define_syscall(getppid)
{
    return proc_getppid();
}

define_syscall(set_tid_address, int *tidptr) {
    (void)tidptr;
    return thisproc()->pid;
}

/* Signal masks/handlers are not implemented; kill only supports process
 * liveness probes and termination. Do not pretend mask updates succeeded. */
define_syscall(sigprocmask) { return -EINVAL; }

define_syscall(rt_sigprocmask) { return -EINVAL; }

define_syscall(myyield) {
    yield();
    return 0;
}

define_syscall(yield) {
    yield();
    return 0;
}

define_syscall(kill, int pid, int sig)
{
    return proc_kill(pid, sig);
}

struct kernel_timespec {
    i64 tv_sec;
    i64 tv_nsec;
};

static u64 do_nanosleep(const struct kernel_timespec *req,
                        struct kernel_timespec *rem)
{
    struct kernel_timespec local;
    if (req == NULL || !user_readable(req, sizeof(*req)) ||
        copyin(&thisproc()->pgdir, &local, (void *)req, sizeof(local)) != 0)
        return (u64)-EFAULT;
    if (local.tv_sec < 0 || local.tv_nsec < 0 || local.tv_nsec >= 1000000000)
        return (u64)-EINVAL;

    u64 freq = get_clock_frequency();
    u64 fraction = ((u64)local.tv_nsec * freq + 999999999ull) / 1000000000ull;
    u64 seconds = (u64)local.tv_sec;
    if (seconds > (~0ull - fraction) / freq)
        return (u64)-EINVAL;
    u64 ticks = seconds * freq + fraction;
    u64 now = get_cntvct_el0();
    if (ticks > ~0ull - now)
        return (u64)-EINVAL;
    u64 deadline = now + ticks;
    int ret = proc_sleep_until(deadline);
    if (ret != 0 && rem != NULL && !user_writeable(rem, sizeof(*rem)))
        return (u64)-EFAULT;
    if (ret != 0 && rem != NULL) {
        u64 now = get_cntvct_el0();
        u64 left = deadline > now ? deadline - now : 0;
        struct kernel_timespec remain = {
            .tv_sec = (i64)(left / freq),
            .tv_nsec = (i64)(((left % freq) * 1000000000ull) / freq),
        };
        if (copyout(&thisproc()->pgdir, rem, &remain, sizeof(remain)) != 0)
            return (u64)-EFAULT;
    }
    return ret == 0 ? 0 : (u64)-EINTR;
}

define_syscall(nanosleep, const struct kernel_timespec *req,
               struct kernel_timespec *rem)
{
    return do_nanosleep(req, rem);
}

/* The raw Linux syscall ABI returns -errno. musl's clock_nanosleep wrapper
 * negates that result and exposes the required positive errno to callers. */
define_syscall(clock_nanosleep, int clockid, int flags,
               const struct kernel_timespec *req,
               struct kernel_timespec *rem)
{
    if (clockid != 0 && clockid != 1)
        return -EINVAL;
    if (flags != 0)
        return -EINVAL;
    return do_nanosleep(req, rem);
}

define_syscall(pstat) { return (u64)left_page_cnt(); }

define_syscall(os_stats, u32 version, void *out, usize size)
{
    if (version == OS_STATS_VERSION) {
        if (size < sizeof(struct os_stats_v1))
            return -EINVAL;
        if (out == NULL || !user_writeable(out, sizeof(struct os_stats_v1)))
            return -EFAULT;
        struct os_stats_v1 snapshot = {
            .version = OS_STATS_VERSION,
            .size = sizeof(snapshot),
        };
        proc_stats_fill(&snapshot);
        vm_stats_fill(&snapshot);
        fs_stats_fill(&snapshot);
        ipc_stats_fill(&snapshot);
        virtio_stats_fill(&snapshot);
        return copyout(&thisproc()->pgdir, out, &snapshot, sizeof(snapshot)) == 0
                   ? 0 : -EFAULT;
    }
    if (version == OS_STATS_VERSION_2) {
        if (size < sizeof(struct os_stats_v2))
            return -EINVAL;
        if (out == NULL || !user_writeable(out, sizeof(struct os_stats_v2)))
            return -EFAULT;
        struct os_stats_v2 snapshot = {
            .v1 = {
                .version = OS_STATS_VERSION_2,
                .size = sizeof(snapshot),
            },
        };
        proc_stats_fill(&snapshot.v1);
        vm_stats_fill_v2(&snapshot);
        fs_stats_fill(&snapshot.v1);
        ipc_stats_fill(&snapshot.v1);
        virtio_stats_fill(&snapshot.v1);
        return copyout(&thisproc()->pgdir, out, &snapshot, sizeof(snapshot)) == 0
                   ? 0 : -EFAULT;
    }
    return -EINVAL;
}

define_syscall(os_proc_info, int pid, struct os_proc_info_v1 *out)
{
    if (out == NULL || !user_writeable(out, sizeof(*out)))
        return -EFAULT;
    struct os_proc_info_v1 snapshot;
    int ret = proc_info_snapshot(pid, &snapshot);
    if (ret != 0)
        return ret;
    return copyout(&thisproc()->pgdir, out, &snapshot, sizeof(snapshot)) == 0
               ? 0 : -EFAULT;
}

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
    return execve(p, argv, envp);
}

define_syscall(wait4, int pid, int *wstatus, int options, void *rusage) {
    if (pid < -1 || pid == 0 || (options & ~WAIT4_WNOHANG) != 0)
        return -EINVAL;
    if (rusage != NULL)
        return -EINVAL;
    if (wstatus != NULL && !user_writeable(wstatus, sizeof(*wstatus)))
        return -EFAULT;

    int code;
    int signal = 0;
    int got = wait_pid(pid, &code, &signal, (options & WAIT4_WNOHANG) != 0);
    if (got == -EINTR)
        return -EINTR;
    if (got < 0)
        return -ECHILD;
    if (got > 0 && wstatus != NULL) {
        int status = signal != 0 ? signal & 0x7f : (code & 0xff) << 8;
        if (copyout(&thisproc()->pgdir, wstatus, &status, sizeof(status)) != 0)
            return -EFAULT;
    }
    return got;
}
