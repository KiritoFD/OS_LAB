#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char *argv[])
{
    /* (Final) TODO BEGIN */
    static char buf[512];

    if (argc < 2) {
        /* No files: copy stdin to stdout line by line. */
        while (fgets(buf, sizeof(buf), stdin) != NULL)
            fputs(buf, stdout);
        return 0;
    }

    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        if (fd < 0) {
            fprintf(stderr, "cat: cannot open %s\n", argv[i]);
            continue;
        }
        ssize_t n;
        while ((n = read(fd, buf, sizeof(buf))) > 0) {
            if (write(1, buf, n) != n) {
                fprintf(stderr, "cat: write error\n");
                break;
            }
        }
        if (n < 0)
            fprintf(stderr, "cat: read error on %s\n", argv[i]);
        close(fd);
    }
    /* (Final) TODO END */
    return 0;
}
