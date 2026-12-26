#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static int copy(int fd)
{
    char buf[512];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return n;
        for (ssize_t done = 0; done < n;) {
            ssize_t wrote = write(1, buf + done, n - done);
            if (wrote < 0 && errno == EINTR)
                continue;
            if (wrote <= 0)
                return -1;
            done += wrote;
        }
    }
}

int main(int argc, char *argv[])
{
    if (argc == 1)
        return copy(0) < 0;
    int status = 0;
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        if (fd < 0 || copy(fd) < 0) {
            const char *msg = fd < 0 ? "cat: cannot open " : "cat: I/O error on ";
            write(2, msg, strlen(msg));
            write(2, argv[i], strlen(argv[i]));
            write(2, "\n", 1);
            status = 1;
        }
        if (fd >= 0)
            close(fd);
    }
    return status;
}
