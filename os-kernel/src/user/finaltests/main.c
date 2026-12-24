#include <common/os_stats.h>
#ifdef OS_LAB_FAULT_INJECTION
#include <common/os_fault.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#define TEST_PIPE_SIZE 4096
#define TEST_PAGE_SIZE 4096

_Static_assert(sizeof(struct os_stats_v1) == 280, "os_stats_v1 ABI size");
_Static_assert(offsetof(struct os_stats_v1, page_total) == 8,
               "os_stats_v1 counters offset");
_Static_assert(offsetof(struct os_stats_v1, virtio_write_requests) == 272,
               "os_stats_v1 final field offset");
_Static_assert(sizeof(struct os_proc_info_v1) == 32,
               "os_proc_info_v1 ABI size");
_Static_assert(offsetof(struct os_proc_info_v1, run_ticks) == 24,
               "os_proc_info_v1 run_ticks offset");

typedef int (*case_fn)(void);

struct test_case {
    const char *id;
    const char *family;
    case_fn run;
};

static int case_abi_layout(void)
{
    struct os_stats_v1 stats = {0};
    struct os_proc_info_v1 proc = {0};
    stats.version = OS_STATS_VERSION;
    stats.size = sizeof(stats);
    proc.version = OS_PROC_INFO_VERSION;
    proc.size = sizeof(proc);
    return stats.version == 1 && stats.size == 280 &&
                   proc.version == 1 && proc.size == 32
               ? 0
               : 1;
}

static int case_fd_dup_offset(void)
{
    static const char path[] = "final-fd-dup";
    static const char payload[] = "abcdef";
    char data[4] = {0};
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0)
        return 1;
    int dupfd = dup(fd);
    if (dupfd < 0 || write(fd, payload, sizeof(payload) - 1) !=
                         (ssize_t)(sizeof(payload) - 1) ||
        lseek(fd, 0, SEEK_SET) != 0 || read(dupfd, data, 2) != 2 ||
        memcmp(data, "ab", 2) != 0 || read(fd, data, 2) != 2 ||
        memcmp(data, "cd", 2) != 0) {
        close(fd);
        if (dupfd >= 0)
            close(dupfd);
        unlink(path);
        return 1;
    }
    int independent = open(path, O_RDONLY);
    int ok = independent >= 0 && read(independent, data, 2) == 2 &&
             memcmp(data, "ab", 2) == 0;
    if (independent >= 0)
        close(independent);
    close(dupfd);
    close(fd);
    unlink(path);
    return ok ? 0 : 1;
}

static int case_fd_flags_closed(void)
{
    int fd = open("echo", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return 1;
    int ok = (fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0 &&
             (fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY &&
             fcntl(fd, F_SETFD, 0) == 0 &&
             (fcntl(fd, F_GETFD) & FD_CLOEXEC) == 0;
    close(fd);
    errno = 0;
    if (fcntl(fd, F_DUPFD, 0) != -1 || errno != EBADF)
        ok = 0;
    return ok ? 0 : 1;
}

static int case_fd_limit_recovery(void)
{
    int fds[128];
    int count = 0;
    for (; count < (int)(sizeof(fds) / sizeof(fds[0])); count++) {
        int fd = open("echo", O_RDONLY);
        if (fd < 0)
            break;
        fds[count] = fd;
    }
    int exhausted_errno = errno;
    for (int i = 0; i < count; i++)
        close(fds[i]);
    int recovered = open("echo", O_RDONLY);
    if (recovered >= 0)
        close(recovered);
    return count >= 3 && count < (int)(sizeof(fds) / sizeof(fds[0])) &&
                   exhausted_errno == EMFILE && recovered >= 0
               ? 0
               : 1;
}

static int case_fd_append_shared_status(void)
{
    static const char path[] = "final-append";
    char data[8] = {0};
    unlink(path);
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    int append = fd < 0 ? -1 : open(path, O_WRONLY | O_APPEND);
    if (fd < 0 || append < 0) {
        if (fd >= 0)
            close(fd);
        if (append >= 0)
            close(append);
        unlink(path);
        return 1;
    }
    int append_flags = fcntl(append, F_GETFL);
    int ok = append_flags >= 0 && (append_flags & O_ACCMODE) == O_WRONLY &&
             (append_flags & O_APPEND) != 0 && write(fd, "base", 4) == 4 &&
             write(append, "!", 1) == 1 &&
             lseek(fd, 0, SEEK_SET) == 0 && read(fd, data, 5) == 5 &&
             memcmp(data, "base!", 5) == 0;
    close(append);
    close(fd);
    unlink(path);
    return ok ? 0 : 1;
}

static int case_path_dirfd(void)
{
    static const char directory[] = "final-dirfd";
    static const char child[] = "item";
    char data[4] = {0};
    unlinkat(AT_FDCWD, directory, AT_REMOVEDIR);
    if (mkdirat(AT_FDCWD, directory, 0700) != 0)
        return 1;
    int dirfd = open(directory, O_RDONLY | O_DIRECTORY);
    int fd = dirfd < 0 ? -1 : openat(dirfd, child, O_CREAT | O_EXCL | O_RDWR, 0600);
    int ok = fd >= 0 && write(fd, "path", 4) == 4 && lseek(fd, 0, SEEK_SET) == 0 &&
             read(fd, data, sizeof(data)) == (ssize_t)sizeof(data) &&
             memcmp(data, "path", sizeof(data)) == 0;
    if (fd >= 0)
        close(fd);
    if (dirfd >= 0) {
        ok = unlinkat(dirfd, child, 0) == 0 && ok;
        close(dirfd);
    }
    ok = unlinkat(AT_FDCWD, directory, AT_REMOVEDIR) == 0 && ok;
    return ok ? 0 : 1;
}

static int case_path_dot_and_parent(void)
{
    static const char dir_name[] = "final-path";
    rmdir(dir_name);
    if (mkdir(dir_name, 0700) != 0)
        return 1;
    int direct = open("./echo", O_RDONLY);
    int parent = open("final-path/../echo", O_RDONLY);
    int directory_fd = open(".", O_RDONLY | O_DIRECTORY);
    int ok = direct >= 0 && parent >= 0 && directory_fd >= 0;
    if (direct >= 0)
        close(direct);
    if (parent >= 0)
        close(parent);
    if (directory_fd >= 0)
        close(directory_fd);
    ok = rmdir(dir_name) == 0 && ok;
    return ok ? 0 : 1;
}

static int case_io_zero_length(void)
{
    int fd = open("echo", O_RDONLY);
    if (fd < 0)
        return 1;
    int read_result = (int)read(fd, NULL, 0);
    close(fd);
    int pipefd[2];
    if (pipe(pipefd) != 0)
        return 1;
    ssize_t pipe_read = read(pipefd[0], NULL, 0);
    ssize_t pipe_write = write(pipefd[1], NULL, 0);
    close(pipefd[0]);
    close(pipefd[1]);
    return read_result == 0 && pipe_read == 0 && pipe_write == 0 ? 0 : 1;
}

static int case_io_pread_pwrite_offset(void)
{
    static const char path[] = "final-pio";
    char data[5] = {0};
    unlink(path);
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0)
        return 1;
    int ok = write(fd, "abcd", 4) == 4;
    ok = pread(fd, data, 2, 1) == 2 && memcmp(data, "bc", 2) == 0 && ok;
    ok = lseek(fd, 0, SEEK_CUR) == 4 && ok;
    ok = pwrite(fd, "Z", 1, 2) == 1 && lseek(fd, 0, SEEK_CUR) == 4 && ok;
    ok = lseek(fd, 0, SEEK_SET) == 0 && read(fd, data, 4) == 4 &&
         memcmp(data, "abZd", 4) == 0 && ok;
    close(fd);
    unlink(path);
    return ok ? 0 : 1;
}

static int case_io_lazy_vector_pipe(void)
{
    static const char payload[] = "vector-data";
    static const char path[] = "lazyvec";
    unlink(path);
    int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0600);
    if (fd < 0 || write(fd, payload, sizeof(payload) - 1) !=
                      (ssize_t)(sizeof(payload) - 1))
        return 1;
    close(fd);

    unsigned char *read_buffer = mmap(NULL, 2 * TEST_PAGE_SIZE,
                                      PROT_READ | PROT_WRITE,
                                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    int read_fd = open(path, O_RDONLY);
    if (read_buffer == MAP_FAILED || read_fd < 0) {
        if (read_buffer != MAP_FAILED)
            munmap(read_buffer, 2 * TEST_PAGE_SIZE);
        if (read_fd >= 0)
            close(read_fd);
        unlink(path);
        return 1;
    }
    unsigned char *file_buffer = mmap(NULL, TEST_PAGE_SIZE, PROT_READ, MAP_PRIVATE,
                                      read_fd, 0);
    if (file_buffer == MAP_FAILED) {
        close(read_fd);
        munmap(read_buffer, 2 * TEST_PAGE_SIZE);
        unlink(path);
        return 1;
    }
    struct iovec read_iov[] = {
        {.iov_base = read_buffer + TEST_PAGE_SIZE - 3, .iov_len = 3},
        {.iov_base = read_buffer + TEST_PAGE_SIZE, .iov_len = sizeof(payload) - 4},
    };
    ssize_t read_count = readv(read_fd, read_iov, 2);
    close(read_fd);
    if (read_count != (ssize_t)(sizeof(payload) - 1) ||
        memcmp(read_buffer + TEST_PAGE_SIZE - 3, payload, sizeof(payload) - 1) != 0) {
        munmap(file_buffer, TEST_PAGE_SIZE);
        munmap(read_buffer, 2 * TEST_PAGE_SIZE);
        unlink(path);
        return 1;
    }
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        munmap(file_buffer, TEST_PAGE_SIZE);
        munmap(read_buffer, 2 * TEST_PAGE_SIZE);
        unlink(path);
        return 1;
    }
    struct iovec write_iov[] = {
        {.iov_base = file_buffer, .iov_len = 4},
        {.iov_base = file_buffer + 4, .iov_len = sizeof(payload) - 5},
    };
    ssize_t write_count = writev(pipefd[1], write_iov, 2);
    unsigned char *pipe_buffer = mmap(NULL, 2 * TEST_PAGE_SIZE,
                                      PROT_READ | PROT_WRITE,
                                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pipe_buffer == MAP_FAILED) {
        close(pipefd[0]);
        close(pipefd[1]);
        munmap(file_buffer, TEST_PAGE_SIZE);
        munmap(read_buffer, 2 * TEST_PAGE_SIZE);
        unlink(path);
        return 1;
    }
    struct iovec pipe_iov[] = {
        {.iov_base = pipe_buffer + TEST_PAGE_SIZE - 2, .iov_len = 2},
        {.iov_base = pipe_buffer + TEST_PAGE_SIZE, .iov_len = sizeof(payload) - 3},
    };
    ssize_t pipe_count = readv(pipefd[0], pipe_iov, 2);
    int ok = write_count == (ssize_t)(sizeof(payload) - 1) &&
             pipe_count == (ssize_t)(sizeof(payload) - 1) &&
             memcmp(pipe_buffer + TEST_PAGE_SIZE - 2, payload,
                    sizeof(payload) - 1) == 0;
    close(pipefd[0]);
    close(pipefd[1]);
    munmap(pipe_buffer, 2 * TEST_PAGE_SIZE);
    munmap(file_buffer, TEST_PAGE_SIZE);
    munmap(read_buffer, 2 * TEST_PAGE_SIZE);
    unlink(path);
    return ok ? 0 : 1;
}

static int case_stats_proc_snapshot(void)
{
    struct os_stats_v1 first = {0};
    struct os_stats_v1 second = {0};
    struct os_proc_info_v1 info = {0};
    if (syscall(501, OS_STATS_VERSION, &first, sizeof(first)) != 0 ||
        syscall(501, OS_STATS_VERSION, &second, sizeof(second)) != 0)
        return 1;
    if (first.version != OS_STATS_VERSION ||
        first.size != sizeof(first) || first.page_total == 0 ||
        first.page_free > first.page_total || first.blocks_total == 0 ||
        first.inodes_total == 0 || second.context_switches < first.context_switches)
        return 1;

    errno = 0;
    if (syscall(501, OS_STATS_VERSION + 1, &second, sizeof(second)) != -1 ||
        errno != EINVAL)
        return 1;
    errno = 0;
    if (syscall(501, OS_STATS_VERSION, &second, sizeof(second) - 1) != -1 ||
        errno != EINVAL)
        return 1;
    errno = 0;
    if (syscall(501, OS_STATS_VERSION, (void *)0x20000000ull,
                sizeof(second)) != -1 || errno != EFAULT)
        return 1;

    if (syscall(502, getpid(), &info) != 0 ||
        info.version != OS_PROC_INFO_VERSION || info.size != sizeof(info) ||
        info.pid != getpid() || info.ppid <= 0)
        return 1;
    errno = 0;
    if (syscall(502, -1, &info) != -1 || errno != ESRCH)
        return 1;
    errno = 0;
    if (syscall(502, getpid(), (void *)0x20000000ull) != -1 ||
        errno != EFAULT)
        return 1;
    return 0;
}

static int case_fs_truncate_zero_growth(void)
{
    static const char path[] = "final-trunc";
    char data[6] = {1, 1, 1, 1, 1, 1};
    struct stat st;
    unlink(path);
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0)
        return 1;
    int ok = write(fd, "abcdef", 6) == 6 && ftruncate(fd, 2) == 0 &&
             fstat(fd, &st) == 0 && st.st_size == 2 && ftruncate(fd, 6) == 0 &&
             lseek(fd, 0, SEEK_SET) == 0 && read(fd, data, sizeof(data)) == 6 &&
             data[0] == 'a' && data[1] == 'b' && data[2] == 0 &&
             data[3] == 0 && data[4] == 0 && data[5] == 0;
    close(fd);
    unlink(path);
    return ok ? 0 : 1;
}

static int case_pipe_nonblock_empty(void)
{
    int pipefd[2];
    char byte;
    if (pipe2(pipefd, O_NONBLOCK | O_CLOEXEC) != 0)
        return 1;
    errno = 0;
    int result = (int)read(pipefd[0], &byte, 1);
    int saved_errno = errno;
    close(pipefd[0]);
    close(pipefd[1]);
    return result == -1 && saved_errno == EAGAIN ? 0 : 1;
}

static int case_pipe_nonblock_full(void)
{
    int pipefd[2];
    char chunk[128];
    char drain[TEST_PIPE_SIZE];
    memset(chunk, 'F', sizeof(chunk));
    if (pipe2(pipefd, O_NONBLOCK) != 0)
        return 1;
    int ok = 1;
    for (int i = 0; i < TEST_PIPE_SIZE / (int)sizeof(chunk); i++)
        if (write(pipefd[1], chunk, sizeof(chunk)) != (ssize_t)sizeof(chunk))
            ok = 0;
    errno = 0;
    int result = (int)write(pipefd[1], "x", 1);
    int saved_errno = errno;
    ssize_t drained = read(pipefd[0], drain, sizeof(drain));
    close(pipefd[0]);
    close(pipefd[1]);
    return ok && result == -1 && saved_errno == EAGAIN &&
                   drained == (ssize_t)sizeof(drain)
               ? 0
               : 1;
}

static int case_pipe_small_nonblock_atomic(void)
{
    int pipefd[2];
    char prefix[TEST_PIPE_SIZE - 32];
    char drain[TEST_PIPE_SIZE];
    char record[64];
    memset(prefix, 'P', sizeof(prefix));
    memset(record, 'R', sizeof(record));
    if (pipe2(pipefd, O_NONBLOCK) != 0)
        return 1;
    int ok = write(pipefd[1], prefix, sizeof(prefix)) ==
             (ssize_t)sizeof(prefix);
    errno = 0;
    int result = (int)write(pipefd[1], record, sizeof(record));
    int saved_errno = errno;
    ssize_t drained = read(pipefd[0], drain, sizeof(drain));
    close(pipefd[0]);
    close(pipefd[1]);
    return ok && result == -1 && saved_errno == EAGAIN &&
                   drained == (ssize_t)sizeof(prefix) &&
                   memcmp(drain, prefix, sizeof(prefix)) == 0
               ? 0
               : 1;
}

static int case_pipe_epipe(void)
{
    int pipefd[2];
    if (pipe(pipefd) != 0)
        return 1;
    close(pipefd[0]);
    errno = 0;
    int result = (int)write(pipefd[1], "x", 1);
    int saved_errno = errno;
    close(pipefd[1]);
    return result == -1 && saved_errno == EPIPE ? 0 : 1;
}

static int case_pipe_buffered_eof(void)
{
    int pipefd[2];
    char data[5] = {0};
    if (pipe(pipefd) != 0)
        return 1;
    int ok = write(pipefd[1], "tail", 4) == 4;
    close(pipefd[1]);
    ssize_t first = read(pipefd[0], data, sizeof(data));
    char byte;
    ssize_t eof = read(pipefd[0], &byte, 1);
    close(pipefd[0]);
    return ok && first == 4 && memcmp(data, "tail", 4) == 0 && eof == 0
               ? 0
               : 1;
}

static int case_pipe_invalid_flags(void)
{
    int pipefd[2] = {-1, -1};
    errno = 0;
    int result = pipe2(pipefd, 0x40000000);
    int saved_errno = errno;
    if (result == 0) {
        close(pipefd[0]);
        close(pipefd[1]);
    }
    return result == -1 && saved_errno == EINVAL ? 0 : 1;
}

static int case_poll_pipe_hup(void)
{
    int pipefd[2];
    if (pipe(pipefd) != 0)
        return 1;
    close(pipefd[1]);
    struct pollfd item = {.fd = pipefd[0], .events = POLLIN, .revents = 0};
    int ready = poll(&item, 1, 0);
    int ok = ready == 1 && (item.revents & POLLHUP) != 0;
    close(pipefd[0]);
    return ok ? 0 : 1;
}

static int case_exec_failure_preserves_fd(void)
{
    int fd = open("echo", O_RDONLY);
    if (fd < 0)
        return 1;
    char *argv[] = {"missing-program", NULL};
    errno = 0;
    int result = execve("final-no-such-executable", argv, NULL);
    int saved_errno = errno;
    char byte;
    ssize_t read_result = read(fd, &byte, 1);
    close(fd);
    return result == -1 && saved_errno == ENOENT && read_result == 1 ? 0 : 1;
}

static int read_full(int fd, char *buffer, size_t length)
{
    size_t offset = 0;
    while (offset < length) {
        ssize_t count = read(fd, buffer + offset, length - offset);
        if (count <= 0)
            return 1;
        offset += (size_t)count;
    }
    return 0;
}

static int case_pipe_atomic_small(void)
{
    int pipefd[2];
    char prefix[480];
    char received[128];
    memset(prefix, 'P', sizeof(prefix));
    if (pipe(pipefd) != 0 || write(pipefd[1], prefix, sizeof(prefix)) !=
                                  (ssize_t)sizeof(prefix))
        return 1;

    int writer_a = fork();
    if (writer_a < 0)
        return 1;
    if (writer_a == 0) {
        close(pipefd[0]);
        char data[64];
        memset(data, 'A', sizeof(data));
        int ok = write(pipefd[1], data, sizeof(data)) == (ssize_t)sizeof(data);
        close(pipefd[1]);
        exit(ok ? 0 : 1);
    }

    int writer_b = fork();
    if (writer_b < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return 1;
    }
    if (writer_b == 0) {
        close(pipefd[0]);
        char data[64];
        memset(data, 'B', sizeof(data));
        int ok = write(pipefd[1], data, sizeof(data)) == (ssize_t)sizeof(data);
        close(pipefd[1]);
        exit(ok ? 0 : 1);
    }

    close(pipefd[1]);
    char consumed[480];
    int ok = read_full(pipefd[0], consumed, sizeof(consumed)) == 0 &&
             read_full(pipefd[0], received, sizeof(received)) == 0;
    int status_a = 0;
    int status_b = 0;
    ok = waitpid(writer_a, &status_a, 0) == writer_a &&
         WIFEXITED(status_a) && WEXITSTATUS(status_a) == 0 && ok;
    ok = waitpid(writer_b, &status_b, 0) == writer_b &&
         WIFEXITED(status_b) && WEXITSTATUS(status_b) == 0 && ok;
    close(pipefd[0]);

    char first = received[0];
    char second = received[64];
    if (!((first == 'A' && second == 'B') ||
          (first == 'B' && second == 'A')))
        ok = 0;
    for (int i = 0; i < 64; i++)
        if (received[i] != first || received[64 + i] != second)
            ok = 0;
    return ok ? 0 : 1;
}

static int case_vm_anonymous_cow(void)
{
    unsigned char *memory = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED)
        return 1;
    int ok = memory[17] == 0;
    memory[17] = 'P';
    int child = fork();
    if (child < 0) {
        munmap(memory, 4096);
        return 1;
    }
    if (child == 0) {
        memory[17] = 'C';
        exit(memory[17] == 'C' ? 0 : 1);
    }
    int status = 0;
    ok = waitpid(child, &status, 0) == child && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0 && memory[17] == 'P' && ok;
    ok = munmap(memory, 4096) == 0 && ok;
    return ok ? 0 : 1;
}

static int case_proc_wait_status(void)
{
    int pipefd[2];
    if (pipe(pipefd) != 0)
        return 1;
    int child = fork();
    if (child < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return 1;
    }
    if (child == 0) {
        close(pipefd[1]);
        char byte;
        if (read(pipefd[0], &byte, 1) != 1)
            exit(2);
        close(pipefd[0]);
        exit(37);
    }
    close(pipefd[0]);
    int status = -1;
    int nohang = waitpid(child, &status, WNOHANG);
    int ok = nohang == 0;
    ok = write(pipefd[1], "x", 1) == 1 && ok;
    close(pipefd[1]);
    int waited = waitpid(child, &status, 0);
    ok = waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 37 && ok;
    errno = 0;
    int repeated = waitpid(child, &status, WNOHANG);
    ok = repeated == -1 && errno == ECHILD && ok;
    return ok ? 0 : 1;
}

static int case_exec_argv_env_cloexec(void)
{
    int keep_fd = open("echo", O_RDONLY);
    int close_fd = open("echo", O_RDONLY | O_CLOEXEC);
    if (keep_fd < 0 || close_fd < 0) {
        if (keep_fd >= 0)
            close(keep_fd);
        if (close_fd >= 0)
            close(close_fd);
        return 1;
    }
    int child = fork();
    if (child < 0) {
        close(keep_fd);
        close(close_fd);
        return 1;
    }
    if (child == 0) {
        char keep_text[16];
        char close_text[16];
        snprintf(keep_text, sizeof(keep_text), "%d", keep_fd);
        snprintf(close_text, sizeof(close_text), "%d", close_fd);
        char *argv[] = {"finaltests", "--exec-probe", keep_text, close_text,
                        NULL};
        char *envp[] = {"FINALTEST_EXEC_ENV=verified", NULL};
        execve("finaltests", argv, envp);
        exit(127);
    }
    close(keep_fd);
    close(close_fd);
    int status = -1;
    int waited = waitpid(child, &status, 0);
    return waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0
               ? 0
               : 1;
}

static int case_exec_course_programs(void)
{
    const char *programs[] = {"usertests", "mmaptest"};
    for (size_t i = 0; i < sizeof(programs) / sizeof(programs[0]); i++) {
        int child = fork();
        if (child < 0)
            return 1;
        if (child == 0) {
            char *argv[] = {(char *)programs[i], NULL};
            char *envp[] = {NULL};
            execve(programs[i], argv, envp);
            exit(127);
        }
        int status = -1;
        int waited = waitpid(child, &status, 0);
        if (waited != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            printf("GUEST_EXIT_STATUS program=%s family=course code=%d signal=%d\n",
                   programs[i], WIFEXITED(status) ? WEXITSTATUS(status) : -1,
                   WIFSIGNALED(status) ? WTERMSIG(status) : 0);
            return 1;
        }
        printf("GUEST_EXIT_STATUS program=%s family=course code=0 signal=0\n",
               programs[i]);
    }
    return 0;
}

static int exec_probe(int argc, char **argv)
{
    if (argc != 4 || strcmp(argv[1], "--exec-probe") != 0 ||
        strcmp(getenv("FINALTEST_EXEC_ENV") ?: "", "verified") != 0)
        return 2;
    int keep_fd = atoi(argv[2]);
    int close_fd = atoi(argv[3]);
    char byte;
    if (fcntl(keep_fd, F_GETFD) < 0 ||
        (fcntl(keep_fd, F_GETFD) & FD_CLOEXEC) != 0 ||
        read(keep_fd, &byte, 1) != 1)
        return 3;
    errno = 0;
    if (fcntl(close_fd, F_GETFD) != -1 || errno != EBADF)
        return 4;
    return 0;
}

static int case_fs_unlink_open(void)
{
    static const char path[] = "final-unlink";
    char data[5] = {0};
    unlink(path);
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0)
        return 1;
    int ok = write(fd, "alive", 5) == 5 && unlink(path) == 0 &&
             lseek(fd, 0, SEEK_SET) == 0 && read(fd, data, 5) == 5 &&
             memcmp(data, "alive", 5) == 0;
    close(fd);
    return ok ? 0 : 1;
}

static int case_fs_shared_truncate_coherence(void)
{
    static const char path[] = "maptrunc";
    unsigned char *initial = malloc(TEST_PAGE_SIZE);
    if (initial == NULL)
        return 1;
    memset(initial, 'A', TEST_PAGE_SIZE);
    unlink(path);
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0 || write(fd, initial, TEST_PAGE_SIZE) != TEST_PAGE_SIZE) {
        if (fd >= 0)
            close(fd);
        free(initial);
        unlink(path);
        return 1;
    }
    free(initial);

    unsigned char *first = mmap(NULL, TEST_PAGE_SIZE, PROT_READ | PROT_WRITE,
                                MAP_SHARED, fd, 0);
    unsigned char *alias = mmap(NULL, TEST_PAGE_SIZE, PROT_READ | PROT_WRITE,
                                MAP_SHARED, fd, 0);
    if (first == MAP_FAILED || alias == MAP_FAILED) {
        if (first != MAP_FAILED)
            munmap(first, TEST_PAGE_SIZE);
        if (alias != MAP_FAILED)
            munmap(alias, TEST_PAGE_SIZE);
        close(fd);
        unlink(path);
        return 1;
    }

    first[TEST_PAGE_SIZE - 1] = 'Z';
    int ok = alias[TEST_PAGE_SIZE - 1] == 'Z' && fsync(fd) == 0;
    if (ftruncate(fd, 128) != 0)
        ok = 0;
    if (first[0] != 'A' || alias[0] != 'A' ||
        first[TEST_PAGE_SIZE - 1] != 0 || alias[TEST_PAGE_SIZE - 1] != 0)
        ok = 0;
    if (ftruncate(fd, TEST_PAGE_SIZE) != 0 ||
        first[TEST_PAGE_SIZE - 1] != 0 || alias[TEST_PAGE_SIZE - 1] != 0)
        ok = 0;

    unsigned char byte = 0xff;
    if (pread(fd, &byte, 1, TEST_PAGE_SIZE - 1) != 1 || byte != 0)
        ok = 0;
    if (unlink(path) != 0)
        ok = 0;
    int replacement = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (replacement < 0 || write(replacement, "N", 1) != 1 ||
        first[0] != 'A' || alias[0] != 'A')
        ok = 0;
    if (replacement >= 0)
        close(replacement);
    close(fd);
    if (munmap(first, TEST_PAGE_SIZE) != 0 ||
        munmap(alias, TEST_PAGE_SIZE) != 0)
        ok = 0;
    unlink(path);
    return ok ? 0 : 1;
}

static int case_fs_truncate_whole_page_fault(void)
{
    static const char path[] = "mapfault";
    unsigned char page[TEST_PAGE_SIZE];
    memset(page, 'P', sizeof(page));
    unlink(path);
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0 || write(fd, page, sizeof(page)) != (ssize_t)sizeof(page) ||
        write(fd, page, sizeof(page)) != (ssize_t)sizeof(page)) {
        if (fd >= 0)
            close(fd);
        unlink(path);
        return 1;
    }
    unsigned char *mapping = mmap(NULL, 2 * TEST_PAGE_SIZE,
                                  PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED) {
        close(fd);
        unlink(path);
        return 1;
    }
    volatile unsigned char second = mapping[TEST_PAGE_SIZE];
    int child = fork();
    if (child < 0)
        return 1;
    if (child == 0) {
        if (ftruncate(fd, TEST_PAGE_SIZE) != 0)
            _exit(1);
        volatile unsigned char value = mapping[TEST_PAGE_SIZE];
        (void)value;
        _exit(0);
    }
    int status = -1;
    int ok = waitpid(child, &status, 0) == child &&
             (WIFSIGNALED(status) ||
              (WIFEXITED(status) && WEXITSTATUS(status) != 0));
    if (!ok)
        ok = ftruncate(fd, TEST_PAGE_SIZE) == 0;
    (void)second;
    munmap(mapping, 2 * TEST_PAGE_SIZE);
    close(fd);
    unlink(path);
    return ok ? 0 : 1;
}

static int case_fs_shared_fsync_inode(void)
{
    static const char path[] = "shared-fsync";
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0 || write(fd, "A", 1) != 1) {
        if (fd >= 0)
            close(fd);
        unlink(path);
        return 1;
    }
    int go[2], ready[2], done[2];
    if (pipe(go) != 0) {
        close(fd);
        unlink(path);
        return 1;
    }
    if (pipe(ready) != 0) {
        close(go[0]);
        close(go[1]);
        close(fd);
        unlink(path);
        return 1;
    }
    if (pipe(done) != 0) {
        close(go[0]);
        close(go[1]);
        close(ready[0]);
        close(ready[1]);
        close(fd);
        unlink(path);
        return 1;
    }
    char *mapping = mmap(NULL, TEST_PAGE_SIZE, PROT_READ | PROT_WRITE,
                         MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED || mapping[0] != 'A') {
        if (mapping != MAP_FAILED)
            munmap(mapping, TEST_PAGE_SIZE);
        close(go[0]); close(go[1]);
        close(ready[0]); close(ready[1]);
        close(done[0]); close(done[1]);
        close(fd);
        unlink(path);
        return 1;
    }

    int child = fork();
    if (child < 0) {
        munmap(mapping, TEST_PAGE_SIZE);
        close(fd);
        close(go[0]); close(go[1]);
        close(ready[0]); close(ready[1]);
        close(done[0]); close(done[1]);
        unlink(path);
        return 1;
    }
    if (child == 0) {
        close(go[1]);
        close(ready[0]);
        close(done[1]);
        char signal;
        if (read(go[0], &signal, 1) != 1)
            _exit(1);
        mapping[0] = 'C';
        if (write(ready[1], "r", 1) != 1 ||
            read(done[0], &signal, 1) != 1 ||
            munmap(mapping, TEST_PAGE_SIZE) != 0)
            _exit(1);
        _exit(0);
    }

    close(go[0]);
    close(ready[1]);
    close(done[0]);
    int ok = munmap(mapping, TEST_PAGE_SIZE) == 0;
    if (write(go[1], "g", 1) != 1)
        ok = 0;
    char signal;
    struct os_stats_v1 before = {0}, after = {0};
    bool child_ready = read(ready[0], &signal, 1) == 1;
    if (!child_ready ||
        syscall(501, OS_STATS_VERSION, &before, sizeof(before)) != 0 ||
        fsync(fd) != 0 ||
        syscall(501, OS_STATS_VERSION, &after, sizeof(after)) != 0 ||
        after.log_commits <= before.log_commits)
        ok = 0;
    if (child_ready && write(done[1], "d", 1) != 1)
        ok = 0;
    int status = -1;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
        WEXITSTATUS(status) != 0)
        ok = 0;
    char value = 0;
    if (pread(fd, &value, 1, 0) != 1 || value != 'C')
        ok = 0;
    close(go[1]);
    close(ready[0]);
    close(done[1]);
    close(fd);
    unlink(path);
    return ok ? 0 : 1;
}

static int case_fs_shared_fsync_enospc(void)
{
    static const char path[] = "fsync-enospc";
    char filler_paths[64][16] = {{0}};
    unsigned char filler[2048];
    memset(filler, 0x5a, sizeof(filler));
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0 || ftruncate(fd, TEST_PAGE_SIZE) != 0) {
        if (fd >= 0)
            close(fd);
        unlink(path);
        return 1;
    }
    unsigned char *mapping = mmap(NULL, TEST_PAGE_SIZE,
                                  PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED) {
        close(fd);
        unlink(path);
        return 1;
    }
    mapping[0] = 'R';

    int filler_count = 0;
    bool exhausted = false;
    bool fill_failed = false;
    while (filler_count < 64) {
        snprintf(filler_paths[filler_count], sizeof(filler_paths[0]),
                 "fill%02d", filler_count);
        int filler_fd = open(filler_paths[filler_count],
                             O_CREAT | O_EXCL | O_WRONLY, 0600);
        if (filler_fd < 0) {
            exhausted = errno == ENOSPC;
            fill_failed = !exhausted;
            break;
        }
        filler_count++;
        bool file_full = false;
        for (;;) {
            ssize_t written = write(filler_fd, filler, sizeof(filler));
            if (written > 0)
                continue;
            if (written < 0 && errno == EFBIG) {
                file_full = true;
                break;
            }
            if (written < 0 && errno == ENOSPC) {
                exhausted = true;
                break;
            }
            fill_failed = true;
            break;
        }
        close(filler_fd);
        if (exhausted)
            break;
        if (fill_failed || !file_full)
            break;
    }

    int ok = exhausted && !fill_failed;
    errno = 0;
    if (!ok || fsync(fd) != -1 || errno != ENOSPC)
        ok = 0;
    errno = 0;
    if (msync(mapping, TEST_PAGE_SIZE, MS_SYNC) != -1 || errno != ENOSPC)
        ok = 0;
    errno = 0;
    if (munmap(mapping, TEST_PAGE_SIZE) != -1 || errno != ENOSPC)
        ok = 0;
    if (filler_paths[0][0] == '\0' || unlink(filler_paths[0]) != 0)
        ok = 0;
    else
        filler_paths[0][0] = '\0';
    if (fsync(fd) != 0 || msync(mapping, TEST_PAGE_SIZE, MS_SYNC) != 0 ||
        munmap(mapping, TEST_PAGE_SIZE) != 0)
        ok = 0;
    close(fd);
    fd = open(path, O_RDONLY);
    unsigned char value = 0;
    if (fd < 0 || pread(fd, &value, 1, 0) != 1 || value != 'R')
        ok = 0;
    if (fd >= 0)
        close(fd);

    for (int i = 0; i < filler_count; i++)
        if (filler_paths[i][0] != '\0')
            unlink(filler_paths[i]);
    unlink(path);
    return ok ? 0 : 1;
}

static int run_program(char *const argv[])
{
    int child = fork();
    if (child < 0)
        return -1;
    if (child == 0) {
        execve(argv[0], argv, NULL);
        exit(127);
    }
    int status = -1;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status);
}

static int case_tools_commands(void)
{
    static char *noarg_tools[] = {
        "ps", "free", "vmstat", "df", "iostat", "pwd", NULL,
    };
    for (char **name = noarg_tools; *name != NULL; name++) {
        char *argv[] = {*name, NULL};
        if (run_program(argv) != 0)
            return 1;
    }

    char sleep_pid[16];
    snprintf(sleep_pid, sizeof(sleep_pid), "%d", getpid());
    char *sleep_argv[] = {"sleep", "0", NULL};
    char *kill_argv[] = {"kill", sleep_pid, "0", NULL};
    if (run_program(sleep_argv) != 0 || run_program(kill_argv) != 0)
        return 1;

    unlink("tool-a");
    unlink("tool-b");
    unlink("tool-c");
    char *touch_argv[] = {"touch", "tool-a", NULL};
    char *link_argv[] = {"ln", "tool-a", "tool-b", NULL};
    char *move_argv[] = {"mv", "tool-b", "tool-c", NULL};
    char *wc_argv[] = {"wc", "-c", "tool-c", NULL};
    char *rm_a_argv[] = {"rm", "tool-a", NULL};
    char *rm_c_argv[] = {"rm", "tool-c", NULL};
    if (run_program(touch_argv) != 0 || run_program(link_argv) != 0 ||
        run_program(move_argv) != 0 || run_program(wc_argv) != 0 ||
        run_program(rm_a_argv) != 0 || run_program(rm_c_argv) != 0)
        return 1;
    return 0;
}

static int case_poll_pipe_ready(void)
{
    int pipefd[2];
    if (pipe(pipefd) != 0)
        return 1;
    struct pollfd item = {.fd = pipefd[0], .events = POLLIN, .revents = 0};
    int empty = poll(&item, 1, 0);
    int ok = empty == 0 && item.revents == 0 &&
             write(pipefd[1], "x", 1) == 1;
    item.events = POLLIN;
    item.revents = 0;
    int ready = poll(&item, 1, 0);
    char byte = 0;
    ok = ready == 1 && item.revents == POLLIN &&
         read(pipefd[0], &byte, 1) == 1 && byte == 'x' && ok;
    close(pipefd[1]);
    close(pipefd[0]);
    return ok ? 0 : 1;
}

static int case_poll_invalid_fd(void)
{
    struct pollfd item = {.fd = 63, .events = POLLIN, .revents = 0};
    if (poll(&item, 1, 0) != 1 || (item.revents & POLLNVAL) == 0)
        return 1;
    item.fd = -1;
    item.revents = 0;
    return poll(&item, 1, 0) == 0 && item.revents == 0 ? 0 : 1;
}

static int case_ioctl_console_winsize(void)
{
    struct winsize ws = {0};
    int fd = open("console", O_RDWR);
    if (fd < 0 || ioctl(fd, TIOCGWINSZ, &ws) != 0 ||
        ws.ws_row != 24 || ws.ws_col != 80) {
        if (fd >= 0)
            close(fd);
        return 1;
    }
    errno = 0;
    int invalid = ioctl(fd, 0x7fffffff, &ws);
    int saved_errno = errno;
    close(fd);
    return invalid == -1 && saved_errno == ENOTTY ? 0 : 1;
}

static int case_pressure_resources(void)
{
    for (int iteration = 0; iteration < 1000; iteration++) {
        int fd = open("press", O_CREAT | O_TRUNC | O_RDWR, 0600);
        if (fd < 0)
            return 1;
        if (write(fd, &iteration, sizeof(iteration)) !=
                (ssize_t)sizeof(iteration) ||
            close(fd) != 0 || unlink("press") != 0)
            return 1;
        int pipefd[2];
        int copy = iteration;
        int value = 0;
        if (pipe(pipefd) != 0)
            return 1;
        int ok = write(pipefd[1], &copy, sizeof(copy)) ==
                     (ssize_t)sizeof(copy) &&
                 read(pipefd[0], &value, sizeof(value)) ==
                     (ssize_t)sizeof(value) &&
                 value == iteration;
        close(pipefd[0]);
        close(pipefd[1]);
        if (!ok)
            return 1;
    }
    return 0;
}

#ifdef OS_LAB_FAULT_INJECTION
static int crash_cut_command(int cut)
{
    char old_data[2048];
    char new_data[2048];
    memset(old_data, 'O', sizeof(old_data));
    memset(new_data, 'N', sizeof(new_data));
    unlink("g06-target");
    int fd = open("g06-target", O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0 || write(fd, old_data, sizeof(old_data)) != sizeof(old_data) ||
        fsync(fd) != 0 || close(fd) != 0)
        return 1;
    fd = open("g06-target", O_RDWR);
    if (fd < 0)
        return 1;
    if (syscall(SYS_os_fault_inject, OS_FAULT_CACHE_CRASH_CUT, cut) != 0)
        return 1;
    ssize_t written = pwrite(fd, new_data, sizeof(new_data), 0);
    close(fd);
    printf("G06_CRASH_CUT_NOT_REACHED cut=%d written=%ld\n", cut,
           (long)written);
    return 2;
}

static int crash_recover_command(void)
{
    char data[2048];
    int fd = open("g06-target", O_RDONLY);
    if (fd < 0 || read(fd, data, sizeof(data)) != sizeof(data))
        return 1;
    close(fd);
    char value = data[0];
    if (value != 'O' && value != 'N')
        return 1;
    for (size_t i = 1; i < sizeof(data); i++)
        if (data[i] != value)
            return 1;
    printf("G06_RECOVER result=%s\n", value == 'O' ? "OLD" : "NEW");

    char after[2048];
    memset(after, 'P', sizeof(after));
    fd = open("g06-after-recovery", O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0 || write(fd, after, sizeof(after)) != sizeof(after) ||
        fsync(fd) != 0 || lseek(fd, 0, SEEK_SET) != 0 ||
        read(fd, data, sizeof(data)) != sizeof(data))
        return 1;
    close(fd);
    for (size_t i = 0; i < sizeof(data); i++)
        if (data[i] != 'P')
            return 1;
    printf("G06_POST_RECOVERY: OK\n");
    return 0;
}

static int crash_postcheck_command(void)
{
    char data[2048];
    int fd = open("g06-after-recovery", O_RDONLY);
    if (fd < 0 || read(fd, data, sizeof(data)) != sizeof(data))
        return 1;
    close(fd);
    for (size_t i = 0; i < sizeof(data); i++)
        if (data[i] != 'P')
            return 1;
    printf("G06_POSTCHECK: OK\n");
    return 0;
}
#endif

static const struct test_case cases[] = {
    {"abi-layout", "abi", case_abi_layout},
    {"stats-proc-snapshot", "abi", case_stats_proc_snapshot},
    {"fd-dup-offset", "fd", case_fd_dup_offset},
    {"fd-flags-closed", "fd", case_fd_flags_closed},
    {"fd-limit-recovery", "fd", case_fd_limit_recovery},
    {"fd-append-shared-status", "fd", case_fd_append_shared_status},
    {"path-dirfd", "path", case_path_dirfd},
    {"path-dot-parent", "path", case_path_dot_and_parent},
    {"io-zero-length", "io", case_io_zero_length},
    {"io-pread-pwrite-offset", "io", case_io_pread_pwrite_offset},
    {"io-lazy-vector-pipe", "io", case_io_lazy_vector_pipe},
    {"fs-truncate-zero-growth", "fs", case_fs_truncate_zero_growth},
    {"pipe-nonblock-empty", "pipe", case_pipe_nonblock_empty},
    {"pipe-nonblock-full", "pipe", case_pipe_nonblock_full},
    {"pipe-small-nonblock-atomic", "pipe", case_pipe_small_nonblock_atomic},
    {"pipe-epipe", "pipe", case_pipe_epipe},
    {"pipe-buffered-eof", "pipe", case_pipe_buffered_eof},
    {"pipe-invalid-flags", "pipe", case_pipe_invalid_flags},
    {"pipe-atomic-small", "pipe", case_pipe_atomic_small},
    {"vm-anonymous-cow", "vm", case_vm_anonymous_cow},
    {"proc-wait-status", "proc", case_proc_wait_status},
    {"exec-argv-env-cloexec", "exec", case_exec_argv_env_cloexec},
    {"course-exec-exit-status", "course", case_exec_course_programs},
    {"fs-unlink-open", "fs", case_fs_unlink_open},
    {"fs-shared-truncate-coherence", "fs", case_fs_shared_truncate_coherence},
    {"fs-truncate-whole-page-fault", "fs", case_fs_truncate_whole_page_fault},
    {"fs-shared-fsync-inode", "fs", case_fs_shared_fsync_inode},
    {"fs-shared-fsync-enospc", "fs", case_fs_shared_fsync_enospc},
    {"poll-pipe-ready", "poll", case_poll_pipe_ready},
    {"poll-pipe-hup", "poll", case_poll_pipe_hup},
    {"poll-invalid-fd", "poll", case_poll_invalid_fd},
    {"ioctl-console-winsize", "poll", case_ioctl_console_winsize},
    {"exec-failure-preserves-fd", "exec", case_exec_failure_preserves_fd},
    {"pressure-resources-1000", "pressure", case_pressure_resources},
    {"tools-commands", "tools", case_tools_commands},
};

static int run_case(const struct test_case *test)
{
    int child = fork();
    if (child < 0) {
        printf("GUEST_CASE id=%s result=FAIL detail=fork\n", test->id);
        return 1;
    }
    if (child == 0)
        exit(test->run());
    int status = 0;
    int waited = waitpid(child, &status, 0);
    if (waited != child) {
        printf("GUEST_CASE id=%s result=FAIL detail=wait\n", test->id);
        return 1;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        int signal_number = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
        printf("GUEST_CASE id=%s result=FAIL code=%d signal=%d\n", test->id,
               code, signal_number);
        return 1;
    }
    printf("GUEST_CASE id=%s result=PASS\n", test->id);
    return 0;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 1 && strcmp(argv[1], "--exec-probe") == 0)
        return exec_probe(argc, argv);
#ifdef OS_LAB_FAULT_INJECTION
    if (argc == 3 && strcmp(argv[1], "crash-cut") == 0)
        return crash_cut_command(atoi(argv[2]));
    if (argc == 2 && strcmp(argv[1], "crash-recover") == 0)
        return crash_recover_command();
    if (argc == 2 && strcmp(argv[1], "crash-postcheck") == 0)
        return crash_postcheck_command();
#endif
    if (argc != 2) {
        fprintf(stderr, "usage: finaltests FAMILY\n");
        return 2;
    }

    const char *family = argv[1];
    int selected = 0;
    int failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (strcmp(cases[i].family, family) != 0 &&
            strcmp(family, "all") != 0)
            continue;
        selected++;
        failures += run_case(&cases[i]);
    }
    if (selected == 0) {
        fprintf(stderr, "unknown or empty test family: %s\n", family);
        return 2;
    }
    printf("GUEST_FAMILY family=%s cases=%d failures=%d\n", family, selected,
           failures);
    printf("GUEST_EXIT_STATUS program=finaltests family=%s code=%d signal=0\n",
           family, failures ? 1 : 0);
    return failures ? 1 : 0;
}
