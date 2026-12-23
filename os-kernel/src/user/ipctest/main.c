#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <stdint.h>

#define PIPE_ATOMIC 4096

static char writer_data[PIPE_ATOMIC];
static char pipe_data[PIPE_ATOMIC * 2];

static void require(int ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "ipctest: FAIL: %s (errno=%d)\n", what, errno);
        _exit(1);
    }
}

static void read_exact(int fd, char *buffer, size_t size)
{
    size_t done = 0;
    while (done < size) {
        ssize_t n = read(fd, buffer + done, size - done);
        require(n > 0, "read_exact");
        done += (size_t)n;
    }
}

static void expect_console_line(char *buffer, size_t size,
                                const char *expected, size_t expected_size,
                                const char *what)
{
    ssize_t n = read(0, buffer, size);
    require(n == (ssize_t)expected_size &&
            memcmp(buffer, expected, expected_size) == 0, what);
}

static void test_poll_and_ioctl(void)
{
    struct winsize ws;
    require(ioctl(0, TIOCGWINSZ, &ws) == 0 && ws.ws_row == 24 &&
            ws.ws_col == 80, "TIOCGWINSZ");
    errno = 0;
    require(ioctl(0, 0x1234, &ws) == -1 && errno == ENOTTY,
            "unknown ioctl ENOTTY");
    errno = 0;
    require(ioctl(99, TIOCGWINSZ, &ws) == -1 && errno == EBADF,
            "invalid ioctl fd EBADF");

    int p[2];
    require(pipe2(p, O_NONBLOCK) == 0, "pipe2 nonblocking");
    struct pollfd fds[2] = {
        { .fd = p[0], .events = POLLIN },
        { .fd = p[1], .events = POLLOUT },
    };
    struct timespec zero = {0, 0};
    require(ppoll(fds, 2, &zero, NULL) == 1 && fds[0].revents == 0 &&
            (fds[1].revents & POLLOUT), "per-fd empty pipe readiness");
    require(write(p[1], "x", 1) == 1, "poll seed write");
    require(ppoll(fds, 2, &zero, NULL) == 2 &&
            (fds[0].revents & POLLIN) && (fds[1].revents & POLLOUT),
            "per-fd readable and writable count");
    char byte;
    require(read(p[0], &byte, 1) == 1 && byte == 'x', "poll seed read");
    fds[0].fd = -1;
    fds[0].events = POLLIN;
    fds[1].fd = p[0];
    fds[1].events = POLLIN;
    require(ppoll(fds, 2, &zero, NULL) == 0 &&
            fds[0].revents == 0 && fds[1].revents == 0,
            "negative poll fd ignored beside empty descriptor");
    fds[1].fd = p[1];
    fds[1].events = POLLOUT;
    require(ppoll(fds, 2, &zero, NULL) == 1 &&
            fds[0].revents == 0 && (fds[1].revents & POLLOUT),
            "negative poll fd does not affect ready count");
    close(p[1]);
    fds[0].fd = p[0];
    fds[0].events = 0;
    require(ppoll(fds, 1, &zero, NULL) == 1 &&
            (fds[0].revents & POLLHUP), "pipe close HUP");
    close(p[0]);

    require(pipe2(p, O_NONBLOCK) == 0, "poll error pipe");
    close(p[0]);
    fds[0].fd = p[1];
    fds[0].events = POLLOUT;
    require(ppoll(fds, 1, &zero, NULL) == 1 &&
            (fds[0].revents & POLLERR) && !(fds[0].revents & POLLOUT),
            "closed pipe reader reports POLLERR only");
    close(p[1]);

    fds[0].fd = 99;
    fds[0].events = POLLIN | POLLOUT;
    require(ppoll(fds, 1, &zero, NULL) == 1 &&
            fds[0].revents == POLLNVAL, "POLLNVAL counted once per entry");
    int regular = open("ipcpoll", O_CREAT | O_RDWR | O_TRUNC, 0600);
    require(regular >= 0, "regular poll open");
    fds[0].fd = regular;
    fds[0].events = POLLIN | POLLOUT;
    require(ppoll(fds, 1, &zero, NULL) == 1 &&
            (fds[0].revents & POLLIN) && (fds[0].revents & POLLOUT),
            "one ready descriptor counted once for multiple events");
    close(regular);
    unlink("ipcpoll");
    errno = 0;
    require(ioctl(0, TIOCGWINSZ, NULL) == -1 && errno == EFAULT,
            "invalid TIOCGWINSZ pointer EFAULT");
    char *bad_fds = (char *)(uintptr_t)(-4096);
    errno = 0;
    require(ppoll((struct pollfd *)bad_fds, 1, &zero, NULL) == -1 &&
            errno == EFAULT, "invalid pollfd buffer EFAULT");
    struct timespec invalid = { .tv_sec = 0, .tv_nsec = 1000000000L };
    errno = 0;
    require(ppoll(NULL, 0, &invalid, NULL) == -1 && errno == EINVAL,
            "invalid ppoll nanoseconds EINVAL");
    errno = 0;
    require(ppoll(NULL, 0, &zero, (const sigset_t *)"unsupported") == -1 &&
            errno == EINVAL, "unsupported ppoll signal mask EINVAL");
    require(ppoll(NULL, 0, &zero, NULL) == 0,
            "zero-timeout ppoll with no descriptors");

    require(pipe(p) == 0, "poll wake pipe");
    int writer = fork();
    require(writer >= 0, "poll writer fork");
    if (writer == 0) {
        close(p[0]);
        require(write(p[1], "w", 1) == 1, "poll wake write");
        close(p[1]);
        _exit(0);
    }
    close(p[1]);
    fds[0].fd = p[0];
    fds[0].events = POLLIN;
    fds[0].revents = 0;
    require(ppoll(fds, 1, NULL, NULL) == 1 &&
            (fds[0].revents & POLLIN), "blocking poll wakes on pipe write");
    require(read(p[0], &byte, 1) == 1 && byte == 'w', "poll wake read");
    int status;
    require(waitpid(writer, &status, 0) == writer && WIFEXITED(status) &&
            WEXITSTATUS(status) == 0, "poll writer exits cleanly");
    close(p[0]);

    struct timespec delay = { .tv_sec = 0, .tv_nsec = 30000000 };
    struct timespec before, after;
    require(clock_gettime(CLOCK_MONOTONIC, &before) == 0,
            "monotonic clock before timeout");
    require(ppoll(NULL, 0, &delay, NULL) == 0,
            "finite ppoll timeout with no descriptors");
    require(clock_gettime(CLOCK_MONOTONIC, &after) == 0,
            "monotonic clock after timeout");
    long elapsed_ms = (after.tv_sec - before.tv_sec) * 1000 +
                      (after.tv_nsec - before.tv_nsec) / 1000000;
    require(elapsed_ms >= 20 && elapsed_ms < 2000,
            "ppoll timeout uses monotonic sleeping");
    puts("IPC_POLL_IOCTL: OK");
}

static void test_nonblocking_and_atomic(void)
{
    int p[2];
    require(pipe2(p, O_NONBLOCK) == 0, "available-data pipe");
    require(write(p[1], "abc", 3) == 3, "available-data write");
    require(read(p[0], pipe_data, PIPE_ATOMIC) == 3 &&
            memcmp(pipe_data, "abc", 3) == 0,
            "read returns current pipe contents without filling request");
    close(p[0]);
    close(p[1]);

    require(pipe2(p, O_NONBLOCK) == 0, "capacity pipe");
    memset(writer_data, 'F', sizeof(writer_data));
    require(write(p[1], "P", 1) == 1, "prime partial-capacity pipe");
    errno = 0;
    require(write(p[1], writer_data, sizeof(writer_data)) == -1 &&
            errno == EAGAIN, "4096-byte nonblocking write is atomic");
    char prefix;
    require(read(p[0], &prefix, 1) == 1 && prefix == 'P',
            "EAGAIN did not commit part of atomic write");
    require(write(p[1], writer_data, sizeof(writer_data)) == PIPE_ATOMIC,
            "4096-byte pipe write");
    errno = 0;
    require(write(p[1], "x", 1) == -1 && errno == EAGAIN,
            "full nonblocking write is all-or-nothing");
    read_exact(p[0], pipe_data, PIPE_ATOMIC);
    for (int i = 0; i < PIPE_ATOMIC; i++)
        require(pipe_data[i] == 'F', "4096-byte pipe contents");
    close(p[0]);
    errno = 0;
    require(write(p[1], "x", 1) == -1 && errno == EPIPE,
            "closed reader EPIPE");
    close(p[1]);

    require(pipe2(p, O_NONBLOCK) == 0, "large-write pipe");
    memset(pipe_data, 'L', sizeof(pipe_data));
    ssize_t large = write(p[1], pipe_data, sizeof(pipe_data));
    require(large == PIPE_ATOMIC, "large nonblocking write may short-write");
    require(read(p[0], pipe_data, PIPE_ATOMIC) == PIPE_ATOMIC,
            "read large short write");
    for (int i = 0; i < PIPE_ATOMIC; i++)
        require(pipe_data[i] == 'L', "large write committed only actual data");
    close(p[0]);
    close(p[1]);

    require(pipe(p) == 0, "atomic writers pipe");
    int first = fork();
    require(first >= 0, "first writer fork");
    if (first == 0) {
        close(p[0]);
        memset(writer_data, 'A', PIPE_ATOMIC);
        _exit(write(p[1], writer_data, PIPE_ATOMIC) == PIPE_ATOMIC ? 0 : 1);
    }
    int second = fork();
    require(second >= 0, "second writer fork");
    if (second == 0) {
        close(p[0]);
        memset(writer_data, 'B', PIPE_ATOMIC);
        _exit(write(p[1], writer_data, PIPE_ATOMIC) == PIPE_ATOMIC ? 0 : 1);
    }
    close(p[1]);
    read_exact(p[0], pipe_data, sizeof(pipe_data));
    int first_char = pipe_data[0];
    require(first_char == 'A' || first_char == 'B', "atomic block start");
    for (int i = 0; i < PIPE_ATOMIC; i++)
        require(pipe_data[i] == first_char, "first 4096-byte record atomic");
    int second_char = pipe_data[PIPE_ATOMIC];
    require(second_char != first_char &&
            (second_char == 'A' || second_char == 'B'),
            "second atomic record start");
    for (int i = PIPE_ATOMIC; i < PIPE_ATOMIC * 2; i++)
        require(pipe_data[i] == second_char, "second 4096-byte record atomic");
    int status;
    require(waitpid(first, &status, 0) == first && WIFEXITED(status) &&
            WEXITSTATUS(status) == 0, "first writer exits cleanly");
    require(waitpid(second, &status, 0) == second && WIFEXITED(status) &&
            WEXITSTATUS(status) == 0, "second writer exits cleanly");
    close(p[0]);
    puts("IPC_PIPE_ATOMIC: OK");
}

static void test_close_wakeup(void)
{
    int p[2], sync[2];
    require(pipe(sync) == 0, "reader synchronization pipe");
    require(pipe(p) == 0, "reader close-race pipe");
    int reader = fork();
    require(reader >= 0, "reader fork");
    if (reader == 0) {
        close(sync[0]);
        close(p[1]);
        require(write(sync[1], "r", 1) == 1, "reader ready signal");
        close(sync[1]);
        char byte;
        _exit(read(p[0], &byte, 1) == 0 ? 0 : 1);
    }
    close(sync[1]);
    char ready;
    require(read(sync[0], &ready, 1) == 1 && ready == 'r',
            "wait for reader to enter blocking path");
    close(sync[0]);
    close(p[0]);
    close(p[1]);
    int status;
    require(waitpid(reader, &status, 0) == reader && WIFEXITED(status) &&
            WEXITSTATUS(status) == 0, "close wakes empty reader with EOF");

    require(pipe(sync) == 0, "writer synchronization pipe");
    require(pipe(p) == 0, "writer close-race pipe");
    memset(writer_data, 'W', sizeof(writer_data));
    require(write(p[1], writer_data, sizeof(writer_data)) == PIPE_ATOMIC,
            "fill pipe before blocked writer");
    int writer = fork();
    require(writer >= 0, "blocked writer fork");
    if (writer == 0) {
        close(sync[0]);
        close(p[0]);
        require(write(sync[1], "w", 1) == 1, "writer ready signal");
        close(sync[1]);
        errno = 0;
        ssize_t result = write(p[1], "x", 1);
        _exit(result == -1 && errno == EPIPE ? 0 : 1);
    }
    close(sync[1]);
    require(read(sync[0], &ready, 1) == 1 && ready == 'w',
            "wait for writer to enter blocking path");
    close(sync[0]);
    for (volatile unsigned long spin = 0; spin < 5000000; spin++)
        ;
    close(p[0]);
    int writer_status;
    require(waitpid(writer, &writer_status, 0) == writer &&
            WIFEXITED(writer_status) && WEXITSTATUS(writer_status) == 0,
            "close wakes full-pipe writer with EPIPE");
    close(p[1]);
    puts("IPC_CLOSE_WAKE: OK");
}

static void test_device_wait_write(void)
{
    int console = open("console", O_RDWR);
    int ready[2];
    require(console >= 0 && pipe(ready) == 0,
            "console device wait/write setup");
    int reader = fork();
    require(reader >= 0, "console device reader fork");
    if (reader == 0) {
        close(ready[0]);
        require(write(ready[1], "r", 1) == 1,
                "console device reader ready signal");
        close(ready[1]);
        char byte;
        (void)read(console, &byte, 1);
        _exit(0);
    }
    close(ready[1]);
    char signal_byte;
    require(read(ready[0], &signal_byte, 1) == 1 && signal_byte == 'r',
            "console device reader entered wait");
    close(ready[0]);
    require(write(console, "D22", 3) == 3,
            "console device writer was blocked by reader");
    require(kill(reader, SIGKILL) == 0,
            "terminate blocked console device reader");
    int status = -1;
    require(waitpid(reader, &status, 0) == reader,
            "reap blocked console device reader");
    close(console);
    puts("D22_DEVICE_WAIT_WRITE: OK");
}

int main(void)
{
    test_poll_and_ioctl();
    test_nonblocking_and_atomic();
    test_close_wakeup();
    test_device_wait_write();

    char input[200];
    puts("IPC_WAIT_EOF");
    fflush(stdout);
    ssize_t n = read(0, input, sizeof(input));
    require(n == 7 && memcmp(input, "payload", 7) == 0,
            "Ctrl-D preserves buffered bytes");
    require(read(0, input, sizeof(input)) == 0, "one-shot Ctrl-D EOF");
    puts("CONSOLE_EOF_ONESHOT: OK");

    puts("IPC_WAIT_FULL");
    fflush(stdout);
    n = read(0, input, sizeof(input));
    require(n == 127, "full ring submits 127-byte segment");
    for (int i = 0; i < 127; i++)
        require(input[i] == 'x', "full ring content");
    puts("CONSOLE_FULL_RING: OK");
    puts("CONSOLE_RING_WRAP: OK");

    puts("IPC_WAIT_FULL_EOF");
    fflush(stdout);
    n = read(0, input, sizeof(input));
    require(n == 127, "full ring preserves bytes before Ctrl-D");
    for (int i = 0; i < 127; i++)
        require(input[i] == 'x', "full ring Ctrl-D content");
    require(read(0, input, sizeof(input)) == 0,
            "full ring Ctrl-D is consumed by following read");
    puts("CONSOLE_FULL_EOF: OK");

    puts("IPC_WAIT_RESUME");
    fflush(stdout);
    n = read(0, input, sizeof(input));
    require(n == 7 && memcmp(input, "resume\n", 7) == 0,
            "console accepts input after EOF and full line");
    puts("CONSOLE_RESUME: OK");

    puts("IPC_WAIT_D05_LINES");
    fflush(stdout);
    expect_console_line(input, sizeof(input), "cr\n", 3,
                        "CR normalizes to one newline");
    expect_console_line(input, sizeof(input), "lf\n", 3,
                        "LF commits one line");
    expect_console_line(input, sizeof(input), "crlf\n", 5,
                        "CRLF normalizes to one newline");
    expect_console_line(input, sizeof(input), "after\n", 6,
                        "CRLF leaves no extra empty line");
    puts("CONSOLE_LINE_ENDINGS: OK");

    puts("IPC_WAIT_D05_EDIT");
    fflush(stdout);
    expect_console_line(input, sizeof(input), "aC\n", 3,
                        "backspace edits the current line");
    expect_console_line(input, sizeof(input), "aC\n", 3,
                        "delete edits the current line");
    expect_console_line(input, sizeof(input), "keep\n", 5,
                        "Ctrl-U clears the current line");
    puts("CONSOLE_EDIT_KEYS: OK");

    puts("IPC_WAIT_D05_LONG");
    fflush(stdout);
    n = read(0, input, sizeof(input));
    require(n == 127, "overlong line submits the full ring segment");
    for (int i = 0; i < 127; i++)
        require(input[i] == 'L', "overlong line keeps only the ring segment");
    puts("CONSOLE_LONG_LINE: OK");

    puts("IPC_WAIT_D05_RECOVER");
    fflush(stdout);
    expect_console_line(input, sizeof(input), "recover\n", 8,
                        "console recovers after an overlong line");
    puts("CONSOLE_LONG_LINE_RECOVERY: OK");
    puts("IPCTEST: OK");
    return 0;
}
