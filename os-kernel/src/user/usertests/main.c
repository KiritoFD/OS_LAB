#define _GNU_SOURCE
#include <fs/defines.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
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

static void unlinked_directory_reference_test(int rootfd)
{
    const char *source = "ba-orphan-src";
    struct statfs before, held, after;
    require(fstatfs(rootfd, &before) == 0, "snapshot before orphan dirfd test");
    int source_fd = open(source, O_CREAT | O_EXCL | O_RDWR, 0600);
    require(source_fd >= 0 && close(source_fd) == 0,
            "prepare source for orphan dirfd operations");
    require(mkdir("ba-orphan-fd", 0700) == 0, "create orphan dirfd test");
    int dirfd = open("ba-orphan-fd", O_RDONLY | O_DIRECTORY);
    require(dirfd >= 0 &&
            unlinkat(AT_FDCWD, "ba-orphan-fd", AT_REMOVEDIR) == 0,
            "unlink directory held by dirfd");
    require(fstatfs(rootfd, &held) == 0, "snapshot held orphan dirfd");

    errno = 0;
    require(openat(dirfd, "child", O_CREAT | O_RDWR, 0600) == -1 &&
            errno == ENOENT, "openat cannot create below unlinked directory");
    errno = 0;
    require(mkdirat(dirfd, "sub", 0700) == -1 && errno == ENOENT,
            "mkdirat cannot resurrect unlinked directory");
    errno = 0;
    require(linkat(AT_FDCWD, source, dirfd, "link", 0) == -1 && errno == ENOENT,
            "linkat cannot insert into unlinked directory");
    errno = 0;
    require(renameat(AT_FDCWD, source, dirfd, "moved") == -1 &&
            errno == ENOENT, "renameat cannot insert into unlinked directory");
    struct stat st;
    errno = 0;
    require(fstatat(dirfd, "child", &st, 0) == -1 && errno == ENOENT,
            "unlinked dirfd contains no child");
    errno = 0;
    require(fstatat(dirfd, "link", &st, 0) == -1 && errno == ENOENT,
            "unlinked dirfd contains no hard link");
    errno = 0;
    require(fstatat(dirfd, "moved", &st, 0) == -1 && errno == ENOENT,
            "unlinked dirfd contains no renamed entry");
    require(fstatat(AT_FDCWD, source, &st, 0) == 0,
            "failed orphan rename preserved source");
    errno = 0;
    require(fstatat(dirfd, "link", &(struct stat){0}, 0) == -1 &&
            errno == ENOENT && fstatfs(rootfd, &after) == 0 &&
            after.f_bfree == held.f_bfree && after.f_ffree == held.f_ffree,
            "failed orphan dirfd operations allocated no resources");
    require(close(dirfd) == 0 && unlink(source) == 0,
            "release orphan dirfd and source file");
    require(fstatfs(rootfd, &after) == 0 &&
            after.f_bfree == before.f_bfree && after.f_ffree == before.f_ffree,
            "closing orphan dirfd reclaims its directory inode and block");

    require(fstatfs(rootfd, &before) == 0 &&
            mkdir("ba-orphan-cwd", 0700) == 0,
            "prepare orphan cwd test");
    int ready[2], resume[2];
    require(pipe2(ready, 0) == 0 && pipe2(resume, 0) == 0,
            "create orphan cwd synchronization pipes");
    int child = fork();
    require(child >= 0, "fork orphan cwd test");
    if (child == 0) {
        close(ready[0]);
        close(resume[1]);
        int changed = chdir("ba-orphan-cwd");
        if (write(ready[1], &changed, sizeof(changed)) !=
            (ssize_t)sizeof(changed))
            _exit(2);
        close(ready[1]);
        if (changed != 0)
            _exit(3);
        char signal;
        if (read(resume[0], &signal, sizeof(signal)) !=
            (ssize_t)sizeof(signal))
            _exit(4);
        close(resume[0]);
        char cwd[32];
        errno = 0;
        if (getcwd(cwd, sizeof(cwd)) != NULL || errno != ENOENT)
            _exit(5);
        errno = 0;
        if (open("child", O_CREAT | O_RDWR, 0600) != -1 || errno != ENOENT)
            _exit(6);
        if (chdir("/") != 0)
            _exit(7);
        _exit(0);
    }
    close(ready[1]);
    close(resume[0]);
    int changed = -1;
    require(read(ready[0], &changed, sizeof(changed)) ==
            (ssize_t)sizeof(changed) &&
            changed == 0, "child changed into directory before rmdir");
    close(ready[0]);
    int removed = unlinkat(AT_FDCWD, "ba-orphan-cwd", AT_REMOVEDIR);
    char signal = 'R';
    ssize_t resumed = write(resume[1], &signal, sizeof(signal));
    close(resume[1]);
    int status = 0;
    int waited = waitpid(child, &status, 0);
    require(removed == 0, "unlink directory held as child cwd");
    require(resumed == (ssize_t)sizeof(signal), "resume orphan cwd test");
    require(waited == child && WIFEXITED(status) &&
            WEXITSTATUS(status) == 0, "orphan cwd rejects relative creation");
    require(fstatfs(rootfd, &after) == 0 &&
            after.f_bfree == before.f_bfree && after.f_ffree == before.f_ffree,
            "exit from orphan cwd reclaims its directory inode and block");
    printf("RMDIR_RESOURCE_RECOVERY: OK\n");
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
    require(fcntl(dup3fd, F_DUPFD, 0) == -1 && errno == EBADF &&
            fcntl(dup3fd, F_DUPFD_CLOEXEC, 0) == -1 && errno == EBADF,
            "cannot duplicate a closed descriptor");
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
    fd = open("fd-closed", O_CREAT | O_RDWR, 0600);
    require(fd >= 0 && close(fd) == 0, "close descriptor before F_DUPFD");
    require(fcntl(fd, F_DUPFD, 0) == -1 && errno == EBADF,
            "F_DUPFD rejects a previously closed descriptor");
    require(fcntl(fd, F_DUPFD_CLOEXEC, 0) == -1 && errno == EBADF,
            "F_DUPFD_CLOEXEC rejects a previously closed descriptor");
    require(unlink("fd-closed") == 0, "remove closed-fd test file");
    printf("fd and *at test ok\n");
}

void pipetest(void)
{
    int p[2];
    char data[8] = {0};
    char full[4096];

    printf("pipe test\n");
    require(pipe2(p, O_CLOEXEC | O_NONBLOCK) == 0, "pipe2");
    require((fcntl(p[0], F_GETFD) & FD_CLOEXEC) != 0 &&
            (fcntl(p[1], F_GETFD) & FD_CLOEXEC) != 0,
            "pipe2 O_CLOEXEC");
    require(read(p[0], data, sizeof(data)) == -1 && errno == EAGAIN,
            "empty nonblocking pipe returns EAGAIN");
    require(write(p[1], "pipe", 4) == 4, "pipe write");
    require(fcntl(p[0], F_SETFL, 0) == 0 &&
            read(p[0], data, sizeof(data)) == 4 && !memcmp(data, "pipe", 4),
            "short blocking read with a live writer");
    close(p[1]);
    require(read(p[0], data, 4) == 0, "pipe EOF");
    close(p[0]);

    require(pipe2(p, O_NONBLOCK) == 0, "pipe2 nonblocking capacity");
    memset(full, 'F', sizeof(full));
    require(write(p[1], full, sizeof(full)) == (ssize_t)sizeof(full),
            "fill pipe buffer");
    require(write(p[1], "x", 1) == -1 && errno == EAGAIN,
            "full nonblocking pipe returns EAGAIN");
    require(read(p[0], full, sizeof(full)) == (ssize_t)sizeof(full),
            "drain pipe buffer");
    close(p[0]);
    require(write(p[1], "x", 1) == -1 && errno == EPIPE,
            "write without reader returns EPIPE");
    close(p[1]);

    require(pipe(p) == 0, "atomic pipe create");
    memset(full, 'P', 480);
    require(write(p[1], full, 480) == 480, "prime atomic pipe");
    int first = fork();
    require(first >= 0, "fork first pipe writer");
    if (first == 0) {
        close(p[0]);
        char block[64];
        memset(block, 'A', sizeof(block));
        int ok = write(p[1], block, sizeof(block)) == sizeof(block);
        close(p[1]);
        exit(ok ? 0 : 1);
    }
    int second = fork();
    require(second >= 0, "fork second pipe writer");
    if (second == 0) {
        close(p[0]);
        char block[64];
        memset(block, 'B', sizeof(block));
        int ok = write(p[1], block, sizeof(block)) == sizeof(block);
        close(p[1]);
        exit(ok ? 0 : 1);
    }
    close(p[1]);
    require(read(p[0], full, 480) == 480, "drain atomic pipe prefix");
    char blocks[128];
    /* The two records can arrive in separate reads. Validate every byte. */
    for (size_t done = 0; done < sizeof(blocks);) {
        ssize_t n = read(p[0], blocks + done, sizeof(blocks) - done);
        require(n > 0, "read atomic writer blocks");
        done += n;
    }
    int status;
    require(waitpid(first, &status, 0) == first && WIFEXITED(status) &&
            WEXITSTATUS(status) == 0, "first atomic writer completed");
    require(waitpid(second, &status, 0) == second && WIFEXITED(status) &&
            WEXITSTATUS(status) == 0, "second atomic writer completed");
    char a = blocks[0], b = blocks[64];
    require((a == 'A' && b == 'B') || (a == 'B' && b == 'A'),
            "pipe writes begin with separate writer blocks");
    for (int i = 0; i < 64; i++)
        require(blocks[i] == a && blocks[64 + i] == b,
                "small concurrent pipe writes are atomic");
    close(p[0]);
    printf("pipe_atomic_test: OK\n");
    /* Keep the last writer open in the parent. A child draining an empty
     * pipe must see EOF after close, including when it is already asleep. */
    require(pipe(p) == 0, "pipe for close wakeup");
    int ready[2];
    require(pipe(ready) == 0, "reader handshake");
    int pid = fork();
    require(pid >= 0, "fork reader");
    if (!pid) {
        close(p[1]);
        close(ready[0]);
        _exit(write(ready[1], "r", 1) == 1 && read(p[0], data, 1) == 0 ? 0 : 1);
    }
    close(p[0]);
    close(ready[1]);
    require(read(ready[0], data, 1) == 1 && data[0] == 'r', "reader ready");
    close(ready[0]);
    close(p[1]);
    require(waitpid(pid, &status, 0) == pid && status == 0, "reader sees EOF");
    printf("pipe_short_read_close_eof: OK\n");
    printf("pipe test ok\n");
}

struct test_dirent64 {
    uint64_t ino;
    int64_t off;
    uint16_t reclen;
    uint8_t type;
    char name[];
} __attribute__((packed));

static void filesystem_bonus_test(void)
{
    struct stat st;
    struct statfs fs_before, fs_after;
    struct statfs dirs_before, dirs_after;
    char buffer[32] = {0};
    const char *source = "ba-src";
    const char *linked = "ba-link";
    const char *renamed = "ba-dest";
    unlink(source);
    unlink(linked);
    unlink(renamed);

    int rootfd = open("/", O_RDONLY | O_DIRECTORY);
    require(rootfd >= 0 && fstatfs(rootfd, &dirs_before) == 0,
            "snapshot filesystem before rmdir");
    require(mkdir("ba-rmdir", 0700) == 0 &&
            unlinkat(AT_FDCWD, "ba-rmdir", AT_REMOVEDIR) == 0,
            "remove empty directory");
    require(fstatfs(rootfd, &dirs_after) == 0 &&
            dirs_after.f_ffree == dirs_before.f_ffree &&
            dirs_after.f_bfree == dirs_before.f_bfree,
            "rmdir reclaims its inode and directory block");
    unlinked_directory_reference_test(rootfd);
    require(close(rootfd) == 0, "close filesystem accounting descriptor");

    int fd = open(source, O_CREAT | O_EXCL | O_RDWR, 0600);
    require(fd >= 0, "BA create source");
    require(fcntl(fd, F_GETFL) == O_RDWR, "F_GETFL preserves access mode");
    require(fcntl(fd, F_SETFL, O_APPEND | O_NONBLOCK | O_SYNC) == 0,
            "F_SETFL mutable flags");
    require((fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDWR &&
            (fcntl(fd, F_GETFL) & (O_APPEND | O_NONBLOCK | O_SYNC)) ==
                (O_APPEND | O_NONBLOCK | O_SYNC),
            "F_SETFL preserves access mode and saves sync flags");
    require(write(fd, "abcdef", 6) == 6, "BA source write");
    require(fsync(fd) == 0 && fdatasync(fd) == 0, "sync calls");

    require(pread(fd, buffer, 2, 2) == 2 && memcmp(buffer, "cd", 2) == 0,
            "pread explicit offset");
    require(lseek(fd, 0, SEEK_CUR) == 6, "pread preserves shared offset");
    require(pwrite(fd, "XY", 2, 1) == 2, "pwrite explicit offset");
    require(lseek(fd, 0, SEEK_CUR) == 6, "pwrite preserves shared offset");
    require(pread(fd, buffer, 6, 0) == 6 && memcmp(buffer, "aXYdef", 6) == 0,
            "pwrite changes visible file contents");

    char full[4096];
    memset(full, 'Q', sizeof(full));
    require(write(fd, full, sizeof(full)) == sizeof(full), "fill blocks before shrink");
    require(fstatfs(fd, &fs_before) == 0 && fs_before.f_blocks > 0 &&
            fs_before.f_bfree < fs_before.f_blocks,
            "fstatfs real block counts");
    require(ftruncate(fd, 2) == 0 && fstat(fd, &st) == 0 && st.st_size == 2,
            "ftruncate shrinks file");
    require(fstatfs(fd, &fs_after) == 0 && fs_after.f_bfree > fs_before.f_bfree,
            "ftruncate shrink reclaims data blocks");
    require(ftruncate(fd, 4096) == 0, "ftruncate grows file");
    memset(buffer, 0xff, sizeof(buffer));
    require(pread(fd, buffer, sizeof(buffer), 2) == sizeof(buffer),
            "read grown zero range");
    for (unsigned i = 0; i < sizeof(buffer); i++)
        require(buffer[i] == 0, "truncate growth reads as zero");
    require(fstatfs(fd, &fs_before) == 0 && fs_before.f_bfree == fs_after.f_bfree,
            "sparse truncate growth has zero-filled contents without allocation");

    require(linkat(AT_FDCWD, source, AT_FDCWD, linked, 0) == 0,
            "linkat creates hard link");
    require(fstatat(AT_FDCWD, linked, &st, 0) == 0 && st.st_nlink == 2,
            "hard link shares inode and nlink");
    require(renameat(AT_FDCWD, linked, AT_FDCWD, renamed) == 0,
            "renameat moves hard link atomically");
    require(fstatat(AT_FDCWD, linked, &st, 0) == -1 && errno == ENOENT,
            "rename removes old name");
    require(fstatat(AT_FDCWD, renamed, &st, 0) == 0 && st.st_nlink == 2,
            "rename preserves shared inode links");
    require(renameat(AT_FDCWD, source, AT_FDCWD, renamed) == 0 &&
            fstatat(AT_FDCWD, source, &st, 0) == 0,
            "rename of two names for one inode is a no-op");
    require(unlink(source) == 0, "unlink first hard link");
    require(pread(fd, buffer, 2, 0) == 2 && buffer[0] == 'a' && buffer[1] == 'X',
            "open inode survives unlink");
    int victim = open("ba-victim", O_CREAT | O_TRUNC | O_RDWR, 0600);
    require(victim >= 0 && write(victim, "V", 1) == 1,
            "prepare rename replacement target");
    require(renameat(AT_FDCWD, renamed, AT_FDCWD, "ba-victim") == 0,
            "rename atomically replaces regular target");
    require(fstat(victim, &st) == 0 && st.st_size == 1,
            "replaced target remains alive through its open fd");
    require(unlink("ba-victim") == 0, "unlink renamed final name");
    close(victim);
    close(fd);

    require(mkdir("ba-dir", 0700) == 0, "BA mkdir");
    int dirfd = open("ba-dir", O_RDONLY | O_DIRECTORY);
    require(dirfd >= 0, "BA open directory");
    require(chdir("ba-dir") == 0, "BA chdir before rename");
    require(renameat(AT_FDCWD, "/ba-dir", AT_FDCWD, "/ba-dir-moved") == 0,
            "rename current directory backing name");
    int inside = openat(dirfd, "inside", O_CREAT | O_RDWR, 0600);
    require(inside >= 0, "openat relative create");
    close(inside);
    require(getcwd(buffer, sizeof(buffer)) != NULL &&
            strcmp(buffer, "/ba-dir-moved") == 0,
            "getcwd reflects renamed directory");
    require(chdir("/") == 0, "BA return root");
    require(getcwd(buffer, sizeof(buffer)) != NULL && strcmp(buffer, "/") == 0,
            "getcwd root path");
    require(getcwd(buffer, 1) == NULL && errno == ERANGE,
            "getcwd reports insufficient output space");

    require(renameat(AT_FDCWD, "/ba-dir-moved", AT_FDCWD,
                     "/ba-dir-moved/loop") == -1 && errno == EINVAL,
            "rename rejects moving a directory below itself");
    require(renameat(AT_FDCWD, "ba-dir-moved", AT_FDCWD, "ba-blocker") == 0,
            "move directory before nonempty replacement check");
    require(mkdir("ba-target", 0700) == 0, "create nonempty-target parent");
    require(mkdir("ba-target/child", 0700) == 0, "create nonempty target child");
    require(renameat(AT_FDCWD, "ba-blocker", AT_FDCWD, "ba-target") == -1 &&
            errno == ENOTEMPTY,
            "rename refuses nonempty directory replacement");
    require(renameat(AT_FDCWD, "ba-blocker", AT_FDCWD, "ba-dir-moved") == 0,
            "restore renamed directory test name");
    require(unlinkat(AT_FDCWD, "ba-target/child", AT_REMOVEDIR) == 0,
            "remove replacement child");
    require(unlinkat(AT_FDCWD, "ba-target", AT_REMOVEDIR) == 0,
            "remove replacement parent");

    require(mkdir("ba-parent", 0700) == 0 && mkdir("ba-other", 0700) == 0,
            "create rename parents");
    require(mkdir("ba-parent/sub", 0700) == 0, "create cross-parent source");
    require(renameat(AT_FDCWD, "ba-parent/sub", AT_FDCWD, "ba-other/sub") == 0,
            "rename moves directory across parents");
    struct stat parent_st;
    require(fstatat(AT_FDCWD, "ba-other/sub/..", &st, 0) == 0 &&
            fstatat(AT_FDCWD, "ba-other", &parent_st, 0) == 0 &&
            st.st_ino == parent_st.st_ino,
            "cross-parent rename updates directory ..");
    require(unlinkat(AT_FDCWD, "ba-other/sub", AT_REMOVEDIR) == 0 &&
            unlinkat(AT_FDCWD, "ba-parent", AT_REMOVEDIR) == 0 &&
            unlinkat(AT_FDCWD, "ba-other", AT_REMOVEDIR) == 0,
            "remove cross-parent rename test directories");

    require(mkdir("ba-blocker", 0700) == 0 &&
            mkdir("ba-target", 0700) == 0 &&
            mkdir("ba-target/child", 0700) == 0,
            "create nonempty rename target");
    require(renameat(AT_FDCWD, "ba-blocker", AT_FDCWD, "ba-target") == -1 &&
            errno == ENOTEMPTY,
            "rename refuses to replace nonempty directory");
    require(unlinkat(AT_FDCWD, "ba-target/child", AT_REMOVEDIR) == 0 &&
            unlinkat(AT_FDCWD, "ba-target", AT_REMOVEDIR) == 0 &&
            unlinkat(AT_FDCWD, "ba-blocker", AT_REMOVEDIR) == 0,
            "remove nonempty rename test directories");

    char dents[128];
    require(syscall(SYS_getdents64, dirfd, dents, 8) == -1 && errno == EINVAL,
            "getdents64 rejects undersized first record");
    long dent_bytes = syscall(SYS_getdents64, dirfd, dents, sizeof(dents));
    require(dent_bytes > 0, "getdents64 directory entries");
    bool found_inside = false;
    for (long off = 0; off < dent_bytes;) {
        struct test_dirent64 *de = (struct test_dirent64 *)(dents + off);
        require(de->reclen >= 24 && (de->reclen & 7) == 0 &&
                off + de->reclen <= dent_bytes, "getdents64 record bounds/alignment");
        if (strcmp(de->name, "inside") == 0)
            found_inside = true;
        off += de->reclen;
    }
    require(found_inside, "getdents64 returns live directory entry");
    require(syscall(SYS_getdents64, dirfd, dents, sizeof(dents)) == 0,
            "getdents64 returns zero at EOF");
    require(fstatfs(dirfd, &fs_after) == 0 && fs_after.f_files > 0,
            "fstatfs directory descriptor");
    require(unlinkat(dirfd, "inside", 0) == 0, "remove test entry");
    close(dirfd);
    require(unlinkat(AT_FDCWD, "ba-dir-moved", AT_REMOVEDIR) == 0,
            "remove test directory");

    int guard = open("ba-guard", O_CREAT | O_TRUNC | O_RDWR, 0600);
    require(guard >= 0 && write(guard, "KEEP", 4) == 4,
            "prepare FD exhaustion guard");
    close(guard);
    int fillers[64];
    int nfill = 0;
    while (nfill < (int)(sizeof(fillers) / sizeof(fillers[0]))) {
        fillers[nfill] = open("ba-guard", O_RDONLY);
        if (fillers[nfill] < 0)
            break;
        nfill++;
    }
    require(nfill > 0 && errno == EMFILE, "fill process FD table");
    require(open("ba-guard", O_WRONLY | O_TRUNC) == -1 && errno == EMFILE,
            "openat FD exhaustion has no truncate side effect");
    require(open("ba-create", O_CREAT | O_RDWR, 0600) == -1 &&
            errno == EMFILE, "openat FD exhaustion rejects create before mutation");
    for (int i = 0; i < nfill; i++)
        close(fillers[i]);
    fd = open("ba-guard", O_RDONLY);
    require(fd >= 0 && read(fd, buffer, 4) == 4 && memcmp(buffer, "KEEP", 4) == 0,
            "openat EMFILE preserved existing contents");
    close(fd);
    require(unlink("ba-guard") == 0, "remove FD exhaustion guard");
    require(open("ba-create", O_RDONLY) == -1 && errno == ENOENT,
            "openat EMFILE left no created name");
    printf("FILESYSTEM_BONUS: OK\n");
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
    filesystem_bonus_test();

    printf("usertests: all tests succeeded\n");
    exit(0);
}
