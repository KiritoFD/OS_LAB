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

static int unsupported_signal_test(void)
{
    errno = 0;
    if (check(syscall(SYS_rt_sigprocmask, SIG_BLOCK, NULL, NULL, 8) == -1 &&
              errno == EINVAL, "unimplemented signal masks are rejected") != 0)
        return -1;
    errno = 0;
    return check(kill(-1, SIGTERM) == -1 && errno == EINVAL,
                 "process-group kill is unsupported");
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

int main(void)
{
    int context_result;
    if (check(getppid() > 0, "getppid") != 0 ||
        check(kill(getpid(), 0) == 0, "self liveness") != 0 ||
        check(wait_status_test() == 0, "wait4 semantics") != 0 ||
        check(wnohang_test() == 0, "WNOHANG semantics") != 0 ||
        check(out_of_order_wait_test() == 0, "out-of-order wait semantics") != 0 ||
        check(wait_copyout_cow_test() == 0, "wait status COW semantics") != 0 ||
        check(kill_test() == 0, "kill semantics") != 0 ||
        check(unsupported_signal_test() == 0, "limited signal ABI") != 0 ||
        check(exec_test() == 0, "Exec semantics") != 0)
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
    if (check(syscall(501, OS_STATS_VERSION + 1, &stats, sizeof(stats)) == -1 &&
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
    puts("proctest: all tests succeeded");
    return 0;
}
