#include <common/os_fault.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
    if (fd < 0 || syscall(SYS_os_fault_inject, OS_FAULT_CACHE_CRASH_CUT, cut) != 0)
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
    printf("G06_STAGE open=%d errno=%d\n", fd, errno);
    if (fd < 0 || write(fd, after, sizeof(after)) != sizeof(after) ||
        fsync(fd) != 0 || lseek(fd, 0, SEEK_SET) != 0 ||
        read(fd, data, sizeof(data)) != sizeof(data))
        return 1;
    printf("G06_STAGE postwrite=OK\n");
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

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc == 3 && strcmp(argv[1], "crash-cut") == 0)
        return crash_cut_command(atoi(argv[2]));
    if (argc == 2 && strcmp(argv[1], "crash-recover") == 0)
        return crash_recover_command();
    if (argc == 2 && strcmp(argv[1], "crash-postcheck") == 0)
        return crash_postcheck_command();
    fprintf(stderr, "usage: crashtest crash-cut N|crash-recover|crash-postcheck\n");
    return 2;
}
