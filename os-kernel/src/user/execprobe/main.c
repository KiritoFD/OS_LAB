#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    const char *env = getenv("EXEC_PROBE");
    if (argc != 4 || strcmp(argv[1], "exec-arg") != 0 ||
        env == NULL || strcmp(env, "hello") != 0)
        return 10;

    int keep = atoi(argv[2]);
    int cloexec = atoi(argv[3]);
    char byte;
    if (read(keep, &byte, 1) != 1 || byte != '1')
        return 11;
    errno = 0;
    if (fcntl(cloexec, F_GETFD) != -1 || errno != EBADF)
        return 12;

    puts("execprobe PASS");
    return 0;
}
