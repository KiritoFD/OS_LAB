#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <common/os_stats.h>

extern int user_context_probe(void);
extern long execstate_launch(void);

static int check(int ok, const char *what)
{
    if (!ok) {
        printf("proctest: FAIL: %s (errno=%d)\n", what, errno);
        return -1;
    }
    return 0;
}

static int wait_status_test(void)
{
    int status = -1;
    pid_t pid = fork();
    if (pid < 0)
        return check(0, "fork wait-status child");
    if (pid == 0)
        _exit(37);

    if (check(waitpid(pid, (int *)1, 0) == -1 && errno == EFAULT,
              "invalid wait status preserves child") != 0)
        return -1;
    if (check(waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
              WEXITSTATUS(status) == 37, "specified wait and exit status") != 0)
        return -1;
    errno = 0;
    if (check(waitpid(pid, &status, WNOHANG) == -1 && errno == ECHILD,
              "repeat wait returns ECHILD") != 0)
        return -1;
    return 0;
}

static int no_child_wait_test(void)
{
    errno = 0;
    if (check(syscall(SYS_wait4, -1, NULL, WNOHANG, NULL) == -1 &&
                  errno == ECHILD,
              "raw wait4 with an empty child list returns ECHILD") != 0)
        return -1;
    errno = 0;
    return check(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD,
                 "wait with an empty child list returns ECHILD");
}

static int wait4_boundary_test(void)
{
    int unused;
    errno = 0;
    if (check(syscall(SYS_wait4, 0, NULL, 0, NULL) == -1 && errno == EINVAL,
              "raw wait4 rejects pid zero") != 0)
        return -1;
    errno = 0;
    if (check(syscall(SYS_wait4, -2, NULL, 0, NULL) == -1 && errno == EINVAL,
              "raw wait4 rejects pid below -1") != 0)
        return -1;
    errno = 0;
    if (check(syscall(SYS_wait4, -1, NULL, 2, NULL) == -1 && errno == EINVAL,
              "raw wait4 rejects unsupported options") != 0)
        return -1;
    errno = 0;
    if (check(syscall(SYS_wait4, -1, NULL, 0, &unused) == -1 && errno == EINVAL,
              "raw wait4 rejects non-NULL rusage") != 0)
        return -1;

    pid_t pid = fork();
    if (pid < 0)
        return check(0, "fork raw wait4 EFAULT child");
    if (pid == 0)
        _exit(38);

    errno = 0;
    if (check(syscall(SYS_wait4, pid, (int *)1, 0, NULL) == -1 &&
                  errno == EFAULT,
              "raw wait4 rejects invalid status pointer") != 0)
        return -1;
    int status;
    return check(syscall(SYS_wait4, pid, &status, 0, NULL) == pid &&
                     WIFEXITED(status) && WEXITSTATUS(status) == 38,
                 "raw wait4 EFAULT preserves child status");
}

static int wnohang_test(void)
{
    pid_t pid = fork();
    if (pid < 0)
        return check(0, "fork WNOHANG child");
    if (pid == 0) {
        struct timespec delay = { .tv_sec = 0, .tv_nsec = 200000000 };
        nanosleep(&delay, NULL);
        _exit(0);
    }

    int status = 0x1357;
    if (check(waitpid(pid, &status, WNOHANG) == 0,
              "WNOHANG does not block") != 0 ||
        check(status == 0x1357, "WNOHANG leaves status untouched") != 0)
        return -1;
    if (check(waitpid(pid, &status, 0) == pid && WIFEXITED(status),
              "blocking wait after WNOHANG") != 0)
        return -1;
    return 0;
}

static int out_of_order_wait_test(void)
{
    pid_t delayed = fork();
    if (delayed < 0)
        return check(0, "fork delayed wait child");
    if (delayed == 0) {
        struct timespec delay = { .tv_sec = 0, .tv_nsec = 150000000 };
        nanosleep(&delay, NULL);
        _exit(31);
    }

    pid_t fast = fork();
    if (fast < 0)
        return check(0, "fork fast wait child");
    if (fast == 0)
        _exit(32);

    struct timespec pause = { .tv_sec = 0, .tv_nsec = 30000000 };
    nanosleep(&pause, NULL);
    int status;
    if (check(waitpid(-1, &status, 0) == fast && WIFEXITED(status) &&
              WEXITSTATUS(status) == 32, "wait any reaps exited child") != 0)
        return -1;
    return check(waitpid(delayed, &status, 0) == delayed && WIFEXITED(status) &&
                     WEXITSTATUS(status) == 31,
                 "wait specified child after out-of-order reap");
}

static int wait_copyout_cow_test(void)
{
    unsigned char *map = mmap(NULL, 2 * 4096, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (map == MAP_FAILED)
        return check(0, "mmap wait status pages");
    int *statusp = (int *)(map + 4094);
    map[4093] = map[4098] = 0;

    pid_t pid = fork();
    if (pid < 0)
        return check(0, "fork wait COW child");
    if (pid == 0)
        _exit(41);
    if (check(waitpid(pid, statusp, 0) == pid, "wait writes cross-page status") != 0)
        return -1;
    int status;
    memcpy(&status, statusp, sizeof(status));
    if (check(WIFEXITED(status) && WEXITSTATUS(status) == 41,
              "cross-page COW wait status") != 0)
        return -1;
    return check(munmap(map, 2 * 4096) == 0, "unmap wait status pages");
}

static int pid_reuse_test(void)
{
    pid_t seen[128];
    int seen_count = 0;
    bool reused = false;
    for (int i = 0; i < (int)(sizeof(seen) / sizeof(seen[0])); i++) {
        pid_t pid = fork();
        if (pid < 0)
            return check(0, "fork for PID reuse");
        if (pid == 0)
            _exit(0);
        int status;
        if (check(waitpid(pid, &status, 0) == pid && WIFEXITED(status),
                  "wait before PID reuse") != 0)
            return -1;
        for (int prior = 0; prior < seen_count; prior++)
            reused |= seen[prior] == pid;
        seen[seen_count++] = pid;
        syscall(SYS_sched_yield);
    }
    return check(reused, "reaped PID is reusable after process churn");
}

static int kill_test(void)
{
    pid_t pid = fork();
    if (pid < 0)
        return check(0, "fork kill child");
    if (pid == 0) {
        struct timespec delay = { .tv_sec = 5, .tv_nsec = 0 };
        nanosleep(&delay, NULL);
        _exit(99);
    }

    if (check(kill(pid, 0) == 0, "kill signal-zero liveness") != 0 ||
        check(kill(pid, SIGINT) == -1 && errno == EINVAL,
              "unsupported signal rejected") != 0)
        return -1;

    struct timespec pause = { .tv_sec = 0, .tv_nsec = 30000000 };
    nanosleep(&pause, NULL);
    if (check(kill(pid, SIGTERM) == 0, "SIGTERM wakes nanosleep") != 0)
        return -1;
    int status;
    if (check(waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) &&
              WTERMSIG(status) == SIGTERM, "wait reports SIGTERM") != 0)
        return -1;

    pid = fork();
    if (pid < 0)
        return check(0, "fork SIGKILL child");
    if (pid == 0) {
        struct timespec delay = { .tv_sec = 5, .tv_nsec = 0 };
        nanosleep(&delay, NULL);
        _exit(98);
    }
    nanosleep(&pause, NULL);
    if (check(kill(pid, SIGKILL) == 0, "SIGKILL wakes nanosleep") != 0)
        return -1;
    return check(waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) &&
                     WTERMSIG(status) == SIGKILL,
                 "wait reports SIGKILL");
}

static int user_fault_signal_test(void)
{
    pid_t pid = fork();
    if (pid < 0)
        return check(0, "fork faulting child");
    if (pid == 0) {
        *(volatile int *)0x50000000ull = 1;
        _exit(87);
    }
    int status;
    return check(waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) &&
                     WTERMSIG(status) == SIGSEGV,
                 "user fault is reported as SIGSEGV");
}

static int unsupported_signal_test(void)
{
    struct os_proc_info_v1 info;
    int root_pid = -1;
    int idle_pid = -1;
    for (int pid = 1; pid <= 32 && (root_pid < 0 || idle_pid < 0); pid++) {
        if (syscall(502, pid, &info) != 0)
            continue;
        if (info.ppid == info.pid)
            root_pid = pid;
        if (info.flags & 2)
            idle_pid = pid;
    }
    if (check(root_pid > 0 && idle_pid > 0, "find protected root/idle") != 0)
        return -1;
    errno = 0;
    if (check(kill(root_pid, SIGTERM) == -1 && errno == EPERM,
              "root process is protected") != 0)
        return -1;
    errno = 0;
    if (check(kill(idle_pid, SIGTERM) == -1 && errno == EPERM,
              "idle process is protected") != 0)
        return -1;
    errno = 0;
    if (check(kill(getpid(), SIGINT) == -1 && errno == EINVAL,
              "unsupported signal to self is rejected") != 0)
        return -1;
    errno = 0;
    if (check(kill(0, 0) == -1 && errno == EINVAL,
              "process-group zero is rejected") != 0)
        return -1;
    errno = 0;
    if (check(kill(99999, 0) == -1 && errno == ESRCH,
              "invalid large PID returns ESRCH") != 0)
        return -1;
    errno = 0;
    if (check(syscall(SYS_rt_sigprocmask, SIG_BLOCK, NULL, NULL, 8) == -1 &&
              errno == EINVAL, "unimplemented signal masks are rejected") != 0)
        return -1;
    errno = 0;
    return check(kill(-1, SIGTERM) == -1 && errno == EINVAL,
                 "process-group kill is unsupported");
}

static int nanosleep_argument_test(void)
{
    struct timespec request = { .tv_sec = 0, .tv_nsec = 1000000000 };
    errno = 0;
    if (check(nanosleep(&request, NULL) == -1 && errno == EINVAL,
              "nanosleep rejects nanoseconds outside range") != 0)
        return -1;
    request.tv_sec = -1;
    request.tv_nsec = 0;
    errno = 0;
    if (check(nanosleep(&request, NULL) == -1 && errno == EINVAL,
              "nanosleep rejects negative seconds") != 0)
        return -1;

    request.tv_sec = 0;
    request.tv_nsec = 1;
    int ret = clock_nanosleep((clockid_t)-1, 0, &request, NULL);
    if (check(ret == EINVAL, "clock_nanosleep returns positive EINVAL for clock") != 0)
        return -1;
    ret = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &request, NULL);
    if (check(ret == EINVAL,
              "clock_nanosleep rejects unsupported absolute-time flag") != 0)
        return -1;
    request.tv_nsec = 1000000000;
    return check(clock_nanosleep(CLOCK_MONOTONIC, 0, &request, NULL) == EINVAL,
                 "clock_nanosleep returns positive EINVAL for request");
}

struct interrupted_sleep {
    volatile int started;
    struct timespec remaining;
};

static int nanosleep_remainder_test(void)
{
    struct interrupted_sleep *shared = mmap(
        NULL, 4096, PROT_READ | PROT_WRITE,
        MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (shared == MAP_FAILED)
        return check(0, "mmap shared nanosleep remainder");
    shared->started = 0;
    shared->remaining.tv_sec = -1;
    shared->remaining.tv_nsec = -1;

    pid_t pid = fork();
    if (pid < 0)
        return check(0, "fork nanosleep interruption child");
    if (pid == 0) {
        const struct timespec request = { .tv_sec = 5, .tv_nsec = 0 };
        shared->started = 1;
        clock_nanosleep(CLOCK_MONOTONIC, 0, &request, &shared->remaining);
        _exit(70);
    }

    const struct timespec pause = { .tv_sec = 0, .tv_nsec = 100000000 };
    for (int attempt = 0; attempt < 100 && !shared->started; attempt++)
        nanosleep(&pause, NULL);
    if (!shared->started) {
        kill(pid, SIGKILL);
        int unused;
        waitpid(pid, &unused, 0);
        return check(0, "nanosleep child reached interruption point");
    }
    if (check(kill(pid, SIGTERM) == 0, "interrupt nanosleep child") != 0)
        return -1;

    int status;
    if (check(waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) &&
              WTERMSIG(status) == SIGTERM, "interrupted sleeper status") != 0)
        return -1;
    bool valid_remaining = shared->remaining.tv_sec >= 0 &&
                           shared->remaining.tv_sec <= 5 &&
                           shared->remaining.tv_nsec >= 0 &&
                           shared->remaining.tv_nsec < 1000000000 &&
                           (shared->remaining.tv_sec > 0 ||
                            shared->remaining.tv_nsec > 0);
    if (check(valid_remaining, "nanosleep stores interrupted remainder") != 0)
        return -1;
    return check(munmap(shared, 4096) == 0, "unmap nanosleep remainder");
}

static int exec_test(void)
{
    const char *path = "proctest.exec";
    const char *bad_path = "badexec";
    int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0600);
    if (fd < 0 || write(fd, "012345", 6) != 6 || close(fd) != 0)
        return check(0, "create Exec offset file");
    fd = open(bad_path, O_CREAT | O_TRUNC | O_WRONLY, 0600);
    if (fd < 0 || write(fd, "not an ELF", 10) != 10 || close(fd) != 0)
        return check(0, "create malformed ELF");

    int keep = open(path, O_RDONLY);
    int cloexec = open(path, O_RDONLY);
    char first;
    if (keep < 0 || cloexec < 0 || read(keep, &first, 1) != 1 || first != '0' ||
        fcntl(cloexec, F_SETFD, FD_CLOEXEC) != 0)
        return check(0, "prepare Exec descriptors");

    pid_t pid = fork();
    if (pid < 0)
        return check(0, "fork successful Exec child");
    if (pid == 0) {
        char keep_arg[16], clo_arg[16];
        snprintf(keep_arg, sizeof(keep_arg), "%d", keep);
        snprintf(clo_arg, sizeof(clo_arg), "%d", cloexec);
        char *const argv[] = { "execprobe", "exec-arg", keep_arg, clo_arg, NULL };
        char *const envp[] = { "EXEC_PROBE=hello", NULL };
        execve("execprobe", argv, envp);
        _exit(20);
    }

    int status;
    if (check(waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
              WEXITSTATUS(status) == 0, "Exec argv/envp/CLOEXEC") != 0)
        return -1;
    char next;
    if (check(read(keep, &next, 1) == 1 && next == '2',
              "fork/exec shared open-file offset") != 0)
        return -1;

    pid = fork();
    if (pid < 0)
        return check(0, "fork failed Exec child");
    if (pid == 0) {
        char *const argv[] = { "malformed-exec-probe", NULL };
        execve(bad_path, argv, NULL);
        if (errno != ENOEXEC)
            _exit(22);
        int flags = fcntl(cloexec, F_GETFD);
        char byte;
        if (flags < 0 || !(flags & FD_CLOEXEC) ||
            read(cloexec, &byte, 1) != 1 || byte != '0')
            _exit(21);
        _exit(0);
    }
    if (check(waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
              WEXITSTATUS(status) == 0, "failed Exec rollback") != 0)
        return -1;

    close(keep);
    close(cloexec);
    unlink(path);
    unlink(bad_path);
    return 0;
}

static int exec_state_reset_test(void)
{
    pid_t pid = fork();
    if (pid < 0)
        return check(0, "fork Exec state-reset child");
    if (pid == 0) {
        long ret = execstate_launch();
        printf("execstate_launch returned %ld\n", ret);
        _exit(23);
    }

    int status;
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status))
        return check(0, "wait for Exec state-reset child");
    if (WEXITSTATUS(status) != 0) {
        printf("execstateprobe exit=%d\n", WEXITSTATUS(status));
        return check(0, "Exec resets TLS/SIMD/FP at new entry");
    }
    return 0;
}

int main(int argc, char **argv)
{
    int functional = argc == 2 && !strcmp(argv[1], "--functional");
    if (argc != 1 && !functional)
        return 2;
    int context_result;
    if (check(getppid() > 0, "getppid") != 0 ||
        check(kill(getpid(), 0) == 0, "self liveness") != 0 ||
        check(no_child_wait_test() == 0, "empty child wait semantics") != 0 ||
        check(wait4_boundary_test() == 0, "raw wait4 boundary semantics") != 0 ||
        check(wait_status_test() == 0, "wait4 semantics") != 0 ||
        check(wnohang_test() == 0, "WNOHANG semantics") != 0 ||
        check(out_of_order_wait_test() == 0, "out-of-order wait semantics") != 0 ||
        check(wait_copyout_cow_test() == 0, "wait status COW semantics") != 0 ||
        (!functional && check(pid_reuse_test() == 0, "PID reuse stress") != 0) ||
        check(kill_test() == 0, "kill semantics") != 0 ||
        check(user_fault_signal_test() == 0, "SIGSEGV wait status") != 0 ||
        check(unsupported_signal_test() == 0, "limited signal ABI") != 0 ||
        check(nanosleep_argument_test() == 0, "nanosleep argument validation") != 0 ||
        check(nanosleep_remainder_test() == 0, "nanosleep interrupted remainder") != 0 ||
        check(exec_test() == 0, "Exec semantics") != 0 ||
        check(exec_state_reset_test() == 0, "Exec context reset") != 0)
        return 1;
    context_result = user_context_probe();
    if (context_result != 0) {
        printf("proctest: context probe returned %d\n", context_result);
        return check(0, "GPR/SIMD syscall context") != 0;
    }

    struct os_stats_v1 stats;
    if (check(syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) == 0 &&
              stats.version == OS_STATS_VERSION && stats.process_forks > 0,
              "versioned process stats") != 0)
        return 1;
    errno = 0;
    if (check(syscall(501, OS_STATS_VERSION_2 + 1, &stats, sizeof(stats)) == -1 &&
              errno == EINVAL, "unsupported stats version") != 0)
        return 1;
    errno = 0;
    if (check(syscall(501, OS_STATS_VERSION, &stats, sizeof(stats) - 1) == -1 &&
              errno == EINVAL, "undersized stats output") != 0)
        return 1;
    struct os_proc_info_v1 info;
    if (check(syscall(502, getpid(), &info) == 0 && info.pid == getpid() &&
              info.ppid == getppid(), "protected process snapshot") != 0)
        return 1;
    errno = 0;
    if (check(syscall(502, -1, &info) == -1 && errno == ESRCH,
              "missing process info returns ESRCH") != 0)
        return 1;

    struct timespec delay = { .tv_sec = 0, .tv_nsec = 10000000 };
    if (check(nanosleep(&delay, NULL) == 0, "monotonic nanosleep") != 0)
        return 1;
    puts(functional ? "proctest: functional tests succeeded (PID stress skipped)"
                    : "proctest: all tests succeeded");
    return 0;
}
