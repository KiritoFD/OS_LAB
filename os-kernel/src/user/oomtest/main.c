#include <common/os_fault.h>
#include <common/os_stats.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#define TEST_PAGE_SIZE 4096
#define CACHE_TEST_BLOCKS 48
#define CACHE_TEST_BLOCK_SIZE 512

typedef int (*case_fn)(void);

struct test_case {
    const char *id;
    const char *family;
    case_fn run;
};

static int open_fd_count(void)
{
    int count = 0;
    for (int fd = 0; fd < 128; fd++) {
        if (fcntl(fd, F_GETFD) != -1)
            count++;
    }
    return count;
}

static int case_pipe_rollback(void)
{
    int fd[2] = {-1, -1};
    if (pipe2(fd, 0) != 0 || close(fd[0]) != 0 || close(fd[1]) != 0)
        return 1;
    fd[0] = fd[1] = -1;
    int baseline = open_fd_count();
    if (syscall(SYS_os_fault_inject, OS_FAULT_ALLOC_OBJECT, 0) != 0)
        return 1;
    errno = 0;
    if (pipe2(fd, 0) != -1 || errno != ENOMEM || fd[0] != -1 || fd[1] != -1 ||
        open_fd_count() != baseline)
        return 1;
    if (syscall(SYS_os_fault_inject, OS_FAULT_ALLOC_PAGE, 0) != 0)
        return 1;
    errno = 0;
    if (pipe2(fd, 0) != -1 || errno != ENOMEM || fd[0] != -1 || fd[1] != -1 ||
        open_fd_count() != baseline)
        return 1;
    if (pipe2(fd, O_CLOEXEC) != 0)
        return 1;
    if (close(fd[0]) != 0 || close(fd[1]) != 0)
        return 1;
    return open_fd_count() == baseline ? 0 : 1;
}

static int case_fork_rollback(void)
{
    if (syscall(SYS_os_fault_inject, OS_FAULT_ALLOC_OBJECT, 0) != 0)
        return 1;
    errno = 0;
    if (fork() != -1 || errno != ENOMEM)
        return 1;
    if (syscall(SYS_os_fault_inject, OS_FAULT_ALLOC_PAGE, 1) != 0)
        return 1;
    errno = 0;
    if (fork() != -1 || errno != ENOMEM)
        return 1;

    int child = fork();
    if (child < 0)
        return 1;
    if (child == 0)
        _exit(0);
    int status = 0;
    return waitpid(child, &status, 0) == child && WIFEXITED(status) &&
                   WEXITSTATUS(status) == 0
               ? 0
               : 1;
}

static int case_exec_preserves_process(void)
{
    volatile int marker = 0x4731;
    char *argv[] = {"finaltests", NULL};
    errno = 0;
    if (syscall(SYS_os_fault_inject, OS_FAULT_ALLOC_PAGE, 0) != 0)
        return 1;
    execve("finaltests", argv, NULL);
    return errno == ENOMEM && marker == 0x4731 ? 0 : 1;
}

static int case_cache_object_reclaim(void)
{
    const char path[] = "oom-cache";
    char block[CACHE_TEST_BLOCK_SIZE] = {0};
    block[0] = 'C';
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR);
    if (fd < 0)
        return 100 + errno;
    for (int i = 0; i < CACHE_TEST_BLOCKS; i++) {
        if (write(fd, block, sizeof(block)) != sizeof(block))
            return 150 + errno;
    }
    if (close(fd) != 0)
        return 170 + errno;
    fd = open(path, O_RDONLY);
    if (fd < 0 || lseek(fd, 0, SEEK_SET) != 0)
        return 190 + errno;

    struct os_stats_v1 before = {0};
    struct os_stats_v1 after = {0};
    if (syscall(501, OS_STATS_VERSION, &before, sizeof(before)) != 0 ||
        syscall(SYS_os_fault_inject, OS_FAULT_ALLOC_OBJECT, 1) != 0)
        return 5;
    char value = 0;
    errno = 0;
    ssize_t result = read(fd, &value, 1);
    int read_errno = errno;
    if (syscall(SYS_os_fault_inject, OS_FAULT_ALLOC_OBJECT, -1) != 0 ||
        syscall(501, OS_STATS_VERSION, &after, sizeof(after)) != 0 ||
        close(fd) != 0 || unlink(path) != 0)
        return 6;
    return result == 1 && value == 'C' && read_errno == 0 &&
                   after.cache_misses > before.cache_misses
               ? 0
               : 7;
}

static int case_shared_page_cleanup(void)
{
    const char path[] = "oom-share";
    const char warm_path[] = "oom-warm";
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR);
    if (fd < 0)
        return 100 + errno;
    if (ftruncate(fd, TEST_PAGE_SIZE) != 0)
        return 120 + errno;
    if (write(fd, "S", 1) != 1)
        return 140 + errno;
    if (close(fd) != 0)
        return 160 + errno;
    fd = open(path, O_RDWR);
    if (fd < 0)
        return 2;
    int warm_fd = open(warm_path, O_CREAT | O_TRUNC | O_RDWR);
    if (warm_fd < 0 || ftruncate(warm_fd, TEST_PAGE_SIZE) != 0 ||
        write(warm_fd, "A", 1) != 1)
        return 3;
    char *area = mmap(NULL, 3 * TEST_PAGE_SIZE, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (area == MAP_FAILED)
        return 4;
    area[0] = 'P';
    volatile char *mapping = mmap(area + TEST_PAGE_SIZE, TEST_PAGE_SIZE,
                                  PROT_READ | PROT_WRITE,
                                  MAP_SHARED | MAP_FIXED, fd, 0);
    volatile char *warm_mapping = mmap(area + 2 * TEST_PAGE_SIZE,
                                       TEST_PAGE_SIZE,
                                       PROT_READ | PROT_WRITE,
                                       MAP_SHARED | MAP_FIXED, warm_fd, 0);
    char warm;
    if (mapping == MAP_FAILED || warm_mapping == MAP_FAILED ||
        warm_mapping[0] != 'A' || pread(fd, &warm, sizeof(warm), 0) != 1 ||
        close(fd) != 0 || close(warm_fd) != 0)
        return 5;

    const int kinds[] = {OS_FAULT_ALLOC_PAGE, OS_FAULT_ALLOC_OBJECT};
    const int after[] = {0, 1};
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        int child = fork();
        if (child < 0)
            return 6;
        if (child == 0) {
            if (syscall(SYS_os_fault_inject, kinds[i], after[i]) != 0)
                _exit(2);
            volatile char value = mapping[0];
            (void)value;
            _exit(0);
        }
        int status = 0;
        if (waitpid(child, &status, 0) != child)
            return 20;
        if (!WIFSIGNALED(status))
            return WIFEXITED(status) ? 30 + WEXITSTATUS(status) : 40;
        if (WTERMSIG(status) != SIGSEGV)
            return 50 + WTERMSIG(status);
    }

    int ok = area[0] == 'P' && mapping[0] == 'S' && warm_mapping[0] == 'A' &&
             munmap((void *)mapping, TEST_PAGE_SIZE) == 0 &&
             munmap((void *)warm_mapping, TEST_PAGE_SIZE) == 0 &&
             munmap(area, TEST_PAGE_SIZE) == 0;
    unlink(path);
    unlink(warm_path);
    return ok ? 0 : 60;
}

static const struct test_case cases[] = {
    {"oom-pipe2-rollback", "oom", case_pipe_rollback},
    {"oom-fork-rollback", "oom", case_fork_rollback},
    {"oom-exec-preserves-process", "oom", case_exec_preserves_process},
    {"oom-cache-object-reclaim", "oom", case_cache_object_reclaim},
    {"oom-shared-page-cleanup", "oom", case_shared_page_cleanup},
};

int main(void)
{
    int failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        /* The Exec failpoint runs in the freshly exec'd test process. Forking
         * a wrapper first would leave its stack COW and consume the page
         * failpoint before execve reaches its new address space. */
        if (cases[i].run == case_exec_preserves_process) {
            int code = cases[i].run();
            if (code != 0) {
                printf("GUEST_CASE id=%s result=FAIL code=%d signal=0\n",
                       cases[i].id, code);
                failures++;
            } else {
                printf("GUEST_CASE id=%s result=PASS\n", cases[i].id);
            }
            continue;
        }

        int child = fork();
        if (child < 0) {
            printf("GUEST_CASE id=%s result=FAIL detail=fork\n", cases[i].id);
            failures++;
            continue;
        }
        if (child == 0)
            _exit(cases[i].run());
        int status = 0;
        if (waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
            WEXITSTATUS(status) != 0) {
            int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            int signal_number = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
            printf("GUEST_CASE id=%s result=FAIL code=%d signal=%d\n",
                   cases[i].id, code, signal_number);
            failures++;
        } else {
            printf("GUEST_CASE id=%s result=PASS\n", cases[i].id);
        }
    }
    printf("GUEST_FAMILY family=oom cases=%d failures=%d\n",
           (int)(sizeof(cases) / sizeof(cases[0])), failures);
    printf("GUEST_EXIT_STATUS program=oomtest family=%s code=%d signal=0\n",
           cases[0].family,
           failures ? 1 : 0);
    return failures ? 1 : 0;
}
