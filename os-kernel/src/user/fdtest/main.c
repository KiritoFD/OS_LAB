#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int ofd_shared_flags(void)
{
    static const char path[] = "fdofd";
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    int dupfd = fd < 0 ? -1 : dup(fd);
    int sync_pipe[2];
    if (fd < 0 || dupfd < 0 || pipe(sync_pipe) != 0)
        return 1;

    int ok = (fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDWR;
    int child = fork();
    if (child < 0)
        return 1;
    if (child == 0) {
        close(sync_pipe[0]);
        int flags = fcntl(dupfd, F_GETFL);
        int result = flags >= 0 &&
                     fcntl(dupfd, F_SETFL,
                           flags | O_APPEND | O_NONBLOCK) == 0;
        char signal = result ? 'r' : 'e';
        write(sync_pipe[1], &signal, 1);
        _exit(result ? 0 : 1);
    }
    close(sync_pipe[1]);
    char signal = 0;
    if (read(sync_pipe[0], &signal, 1) != 1 || signal != 'r')
        ok = 0;
    int shared = fcntl(fd, F_GETFL);
    if ((shared & O_ACCMODE) != O_RDWR ||
        (shared & (O_APPEND | O_NONBLOCK)) != (O_APPEND | O_NONBLOCK))
        ok = 0;
    if (fcntl(dupfd, F_SETFL, shared & ~(O_APPEND | O_NONBLOCK)) != 0)
        ok = 0;
    int cleared = fcntl(fd, F_GETFL);
    if ((cleared & O_ACCMODE) != O_RDWR ||
        (cleared & (O_APPEND | O_NONBLOCK)) != 0)
        ok = 0;
    int status = -1;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
        WEXITSTATUS(status) != 0)
        ok = 0;
    close(sync_pipe[0]);
    close(dupfd);
    close(fd);
    unlink(path);
    return ok ? 0 : 1;
}

static int exhaustion_rollback(void)
{
    static const char path[] = "fdroll";
    int fds[128];
    int count = 0;
    int target = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    ssize_t target_write = target < 0 ? -1 : write(target, "keep", 4);
    if (target < 0 || target_write != 4)
        return 1;
    fds[count++] = target;
    while (count < (int)(sizeof(fds) / sizeof(fds[0]))) {
        int fd = open("echo", O_RDONLY);
        if (fd < 0)
            break;
        fds[count++] = fd;
    }
    int ok = count > 1 && count < (int)(sizeof(fds) / sizeof(fds[0])) &&
             errno == EMFILE;
    errno = 0;
    int trunc = open(path, O_TRUNC | O_RDWR);
    if (trunc != -1 || errno != EMFILE) {
        ok = 0;
    }
    char data[5] = {0};
    if (lseek(target, 0, SEEK_SET) != 0 || read(target, data, 4) != 4 ||
        memcmp(data, "keep", 4) != 0) {
        ok = 0;
    }

    int pipefd[2] = {1234, 5678};
    errno = 0;
    if (pipe2(pipefd, 0) != -1 || errno != EMFILE ||
        pipefd[0] != 1234 || pipefd[1] != 5678) {
        ok = 0;
    }
    close(fds[1]);
    fds[1] = -1;
    pipefd[0] = 1234;
    pipefd[1] = 5678;
    errno = 0;
    if (pipe2(pipefd, 0) != -1 || errno != EMFILE ||
        pipefd[0] != 1234 || pipefd[1] != 5678) {
        ok = 0;
    }
    for (int i = 0; i < count; i++)
        if (fds[i] >= 0)
            close(fds[i]);
    if (pipe2(pipefd, 0) != 0) {
        ok = 0;
    }
    else {
        close(pipefd[0]);
        close(pipefd[1]);
    }
    unlink(path);
    return ok ? 0 : 1;
}

struct fd_case {
    const char *id;
    const char *family;
    int (*run)(void);
};

static const struct fd_case cases[] = {
    {"fd-ofd-shared-flags", "fd", ofd_shared_flags},
    {"fd-exhaustion-rollback", "fd", exhaustion_rollback},
};

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    int failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int child = fork();
        int status = -1;
        int result = child < 0 ? 1 :
                     child == 0 ? (exit(cases[i].run()), 1) :
                                  (waitpid(child, &status, 0) != child ||
                                   !WIFEXITED(status) || WEXITSTATUS(status));
        if (result) {
            printf("GUEST_CASE id=%s result=FAIL\n", cases[i].id);
            failures++;
        } else {
            printf("GUEST_CASE id=%s result=PASS\n", cases[i].id);
        }
    }
    printf("GUEST_FAMILY family=%s cases=%zu failures=%d\n",
           cases[0].family,
           sizeof(cases) / sizeof(cases[0]), failures);
    printf("GUEST_EXIT_STATUS program=fdtest family=%s code=%d signal=0\n",
           cases[0].family,
           failures ? 1 : 0);
    return failures ? 1 : 0;
}
