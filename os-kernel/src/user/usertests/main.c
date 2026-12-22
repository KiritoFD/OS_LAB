#include <fs/defines.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

char buf[8192];
char name[3];

void opentest(void)
{
    int fd;

    printf("open test\n");
    fd = open("echo", 0);
    if (fd < 0) {
        printf("open echo failed!\n");
        exit(1);
    }
    close(fd);
    fd = open("doesnotexist", 0);
    if (fd >= 0) {
        printf("open doesnotexist succeeded!\n");
        exit(0);
    }
    printf("open test ok\n");
}

void writetest(void)
{
    int fd;
    int i;

    printf("small file test\n");
    fd = open("small", O_CREAT | O_RDWR);
    if (fd >= 0) {
        printf("creat small succeeded; ok\n");
    } else {
        printf("error: creat small failed!\n");
        exit(1);
    }
    for (i = 0; i < 100; i++) {
        if (write(fd, "aaaaaaaaaa", 10) != 10) {
            printf("error: write aa %d new file failed\n", i);
            exit(1);
        }
        if (write(fd, "bbbbbbbbbb", 10) != 10) {
            printf("error: write bb %d new file failed\n", i);
            exit(1);
        }
    }
    printf("writes ok\n");
    close(fd);
    fd = open("small", O_RDONLY);
    if (fd >= 0) {
        printf("open small succeeded ok\n");
    } else {
        printf("error: open small failed!\n");
        exit(1);
    }
    i = read(fd, buf, 2000);
    if (i == 2000) {
        printf("read succeeded ok\n");
    } else {
        printf("read failed\n");
        exit(1);
    }
    close(fd);

    if (unlink("small") < 0) {
        printf("unlink small failed\n");
        exit(1);
    }
    printf("small file test ok\n");
}

void writetestbig(void)
{
    int i, fd, n;

    printf("big files test\n");

    fd = open("big", O_CREAT | O_RDWR);
    if (fd < 0) {
        printf("error: creat big failed!\n");
        exit(1);
    }

    for (i = 0; i < INODE_MAX_BLOCKS; i++) {
        ((int *)buf)[0] = i;
        if (write(fd, buf, 512) != 512) {
            printf("error: write big file failed\n");
            exit(1);
        }
    }

    close(fd);

    fd = open("big", O_RDONLY);
    if (fd < 0) {
        printf("error: open big failed!\n");
        exit(1);
    }

    n = 0;
    for (;;) {
        i = read(fd, buf, 512);
        if (i == 0) {
            if (n == INODE_MAX_BLOCKS - 1) {
                printf("read only %d blocks from big", n);
                exit(1);
            }
            break;
        } else if (i != 512) {
            printf("read failed %d\n", i);
            exit(1);
        }
        if (((int *)buf)[0] != n) {
            printf("read content of block %d is %d\n", n, ((int *)buf)[0]);
            exit(1);
        }
        n++;
    }
    close(fd);
    if (unlink("big") < 0) {
        printf("unlink big failed\n");
        exit(1);
    }
    printf("big files ok\n");
}

void createtest(void)
{
    int i, fd;

    printf("many creates, followed by unlink test\n");

    name[0] = 'a';
    name[2] = '\0';
    for (i = 0; i < 52; i++) {
        name[1] = '0' + i;
        fd = open(name, O_CREAT | O_RDWR);
        close(fd);
    }
    name[0] = 'a';
    name[2] = '\0';
    for (i = 0; i < 52; i++) {
        name[1] = '0' + i;
        unlink(name);
    }
    printf("many creates, followed by unlink; ok\n");
}

static void require(int condition, const char *message)
{
    if (!condition) {
        printf("error: %s (errno=%d)\n", message, errno);
        exit(1);
    }
}

void fdtest(void)
{
    int dirfd, fd, dupfd, replacefd, dup3fd;
    struct stat st;
    char data[16] = {0};
    struct iovec iov[2];

    printf("fd and *at test\n");
    unlinkat(AT_FDCWD, "fd-dir", AT_REMOVEDIR);
    require(mkdir("fd-dir", 0700) == 0, "mkdir fd-dir");
    dirfd = open("fd-dir", O_RDONLY | O_DIRECTORY);
    require(dirfd >= 0, "open fd-dir");
    fd = openat(dirfd, "item", O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
    require(fd >= 0, "openat create item");
    require((fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0, "O_CLOEXEC");
    require(write(fd, "abc", 3) == 3, "write item");
    require(lseek(fd, 0, SEEK_SET) == 0, "lseek item");
    require(read(fd, data, 3) == 3 && memcmp(data, "abc", 3) == 0,
            "read item");
    require(fstatat(dirfd, "item", &st, 0) == 0 && st.st_size == 3,
            "newfstatat item");
    require(openat(dirfd, "item", O_CREAT | O_EXCL | O_RDWR, 0600) == -1 &&
            errno == EEXIST, "O_EXCL existing");
    require(unlinkat(dirfd, "item", AT_REMOVEDIR) == -1,
            "AT_REMOVEDIR on regular file");

    dupfd = fcntl(fd, F_DUPFD, 0);
    require(dupfd >= 0 && (fcntl(dupfd, F_GETFD) & FD_CLOEXEC) == 0,
            "F_DUPFD clears FD_CLOEXEC");
    close(dupfd);

    printf("dup3 test\n");
    replacefd = openat(dirfd, "replace", O_CREAT | O_RDWR, 0600);
    require(replacefd >= 0 && write(replacefd, "victim", 6) == 6,
            "prepare dup3 target descriptor");
    /* The target is open on another file, so dup3 must replace that handle. */
    dup3fd = dup3(fd, replacefd, O_CLOEXEC);
    require(dup3fd == replacefd &&
            (fcntl(dup3fd, F_GETFD) & FD_CLOEXEC) != 0,
            "dup3 replaces target and installs FD_CLOEXEC");
    require(dup3(dup3fd, dup3fd, 0) == -1 && errno == EINVAL,
            "dup3 rejects identical descriptors");
    require(fcntl(dup3fd, F_SETFD, 0) == 0 &&
            dup3(fd, dup3fd, 0) == dup3fd &&
            (fcntl(dup3fd, F_GETFD) & FD_CLOEXEC) == 0,
            "dup3 replaces target and clears FD_CLOEXEC");
    require(write(dup3fd, "d", 1) == 1, "dup3 shares open-file offset");
    require(lseek(fd, 0, SEEK_SET) == 0 &&
            read(dup3fd, data, 4) == 4 && memcmp(data, "abcd", 4) == 0,
            "dup3 shares open-file description");
    close(dup3fd);
    close(fd);
    printf("dup3 test ok\n");

    iov[0].iov_base = "hello";
    iov[0].iov_len = 5;
    iov[1].iov_base = " world";
    iov[1].iov_len = 6;
    fd = openat(dirfd, "vector", O_CREAT | O_RDWR, 0600);
    require(fd >= 0, "openat vector");
    require(writev(fd, iov, 2) == 11, "writev");
    require(lseek(fd, 0, SEEK_SET) == 0, "lseek vector");
    memset(data, 0, sizeof(data));
    iov[0].iov_base = data;
    iov[0].iov_len = 5;
    iov[1].iov_base = data + 5;
    iov[1].iov_len = 6;
    require(readv(fd, iov, 2) == 11 && memcmp(data, "hello world", 11) == 0,
            "readv");
    close(fd);
    require(unlinkat(dirfd, "vector", 0) == 0, "unlinkat vector");
    require(unlinkat(dirfd, "item", 0) == 0, "unlinkat item");
    require(unlinkat(dirfd, "replace", 0) == 0, "unlink dup3 target file");

    require(mkdirat(dirfd, "sub", 0700) == 0, "mkdirat sub");
    require(unlinkat(dirfd, "sub", 0) == -1, "unlink directory without flag");
    require(unlinkat(dirfd, "sub", AT_REMOVEDIR) == 0, "rmdir sub");
    close(dirfd);
    require(unlinkat(AT_FDCWD, "fd-dir", AT_REMOVEDIR) == 0, "rmdir fd-dir");
    require(close(-1) == -1 && errno == EBADF, "close invalid fd");
    require(fcntl(-1, F_DUPFD, 0) == -1 && errno == EBADF,
            "F_DUPFD rejects invalid fd");
    printf("fd and *at test ok\n");
}

void pipetest(void)
{
    int p[2];
    char data[8] = {0};

    printf("pipe test\n");
    require(pipe2(p, O_CLOEXEC | O_NONBLOCK) == 0, "pipe2");
    require((fcntl(p[0], F_GETFD) & FD_CLOEXEC) != 0 &&
            (fcntl(p[1], F_GETFD) & FD_CLOEXEC) != 0,
            "pipe2 O_CLOEXEC");
    require(write(p[1], "pipe", 4) == 4, "pipe write");
    require(read(p[0], data, 4) == 4 && memcmp(data, "pipe", 4) == 0,
            "pipe read");
    close(p[1]);
    require(read(p[0], data, 4) == 0, "pipe EOF");
    close(p[0]);
    printf("pipe test ok\n");
}

int main(int argc, char *argv[])
{
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("usertests starting\n");

    opentest();
    writetest();
    writetestbig();
    createtest();
    fdtest();
    pipetest();

    printf("usertests: all tests succeeded\n");
    exit(0);
}
