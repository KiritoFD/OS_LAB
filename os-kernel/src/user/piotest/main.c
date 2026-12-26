#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

/* Keep the static guest binary small enough for the course disk image. */
#define SAY(s) write(1, s "\n", sizeof(s "\n") - 1)
#define STR(n) #n
#define LINE(n) STR(n)
#define CHECK(expr) do { if (!(expr)) fail(LINE(__LINE__) "\n"); } while (0)

static void fail(const char *line)
{
    static const char prefix[] = "piotest: failed at line ";
    write(1, prefix, sizeof(prefix) - 1);
    write(1, line, strlen(line));
    _exit(1);
}

enum { PAGE = 4096, LIMIT = (12 + 128) * 512 };
static char pages[2 * PAGE] __attribute__((aligned(PAGE)));

static void cursor_test(int fd)
{
    int alias = dup(fd);
    CHECK(alias >= 0);
    char buf[8];
    CHECK(pread(fd, buf, sizeof(buf), 0) == 6 && !memcmp(buf, "hello\n", 6));
    CHECK(lseek(alias, 2, SEEK_SET) == 2);
    CHECK(pwrite(fd, "XY", 2, 1) == 2);
    CHECK(pread(alias, buf, sizeof(buf), 0) == 6 && !memcmp(buf, "hXYlo\n", 6));
    CHECK(read(fd, buf, 1) == 1 && buf[0] == 'Y');
    CHECK(lseek(alias, 0, SEEK_CUR) == 3);
    CHECK(write(alias, "!", 1) == 1 && lseek(fd, 0, SEEK_CUR) == 7);

    char *cross = pages + PAGE - 3;
    memset(cross, '*', 7);
    int pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        CHECK(pread(alias, cross, 7, 0) == 7 && !memcmp(cross, "hXYlo\n!", 7));
        CHECK(pwrite(alias, cross, 7, 7) == 7);
        _exit(0);
    }
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && status == 0);
    CHECK(!memcmp(cross, "*******", 7));
    CHECK(read(fd, buf, 7) == 7 && !memcmp(buf, "hXYlo\n!", 7));
    CHECK(close(alias) == 0);
    SAY("piotest: POSIX append, dup/fork cursor and cross-page COW OK");
}

static void error_test(int fd, const char *path)
{
    char c;
    CHECK(pread(-1, &c, 1, 0) == -1 && errno == EBADF);
    CHECK(pread(fd, &c, 1, -1) == -1 && errno == EINVAL);
    CHECK(pwrite(fd, "x", 1, -1) == -1 && errno == EINVAL);
    CHECK(pread(fd, &c, 1, 1LL << 32) == 0);
    CHECK(pwrite(fd, "x", 1, 1LL << 32) == -1 && errno == EFBIG);
    CHECK(pread(fd, NULL, 0, 0) == 0 && pwrite(fd, NULL, 0, LIMIT) == 0);
    CHECK(pread(fd, (char *)"ro", 1, 0) == -1 && errno == EFAULT);
    CHECK(pwrite(fd, NULL, 1, 0) == -1 && errno == EFAULT);
    int ro = open(path, O_RDONLY), wo = open(path, O_WRONLY);
    CHECK(ro >= 0 && wo >= 0);
    CHECK(pwrite(ro, "x", 1, 0) == -1 && errno == EBADF);
    CHECK(pread(wo, &c, 1, 0) == -1 && errno == EBADF);
    CHECK(close(ro) == 0 && close(wo) == 0);
    int dir = open("/", O_RDONLY);
    errno = 0;
    ssize_t dir_read = pread(dir, &c, 1, 0);
    if (dir < 0 || dir_read != -1 || errno != EISDIR) {
        printf("piotest: directory pread fd=%d result=%ld errno=%d\n",
               dir, (long)dir_read, errno);
        fail(LINE(__LINE__) "\n");
    }
    int close_dir = close(dir);
    if (close_dir != 0) {
        printf("piotest: close directory fd=%d errno=%d\n", close_dir, errno);
        fail(LINE(__LINE__) "\n");
    }
    int p[2];
    CHECK(pipe(p) == 0);
    CHECK(pread(p[0], &c, 1, 0) == -1 && errno == ESPIPE);
    CHECK(pwrite(p[1], "x", 1, 0) == -1 && errno == ESPIPE);
    CHECK(close(p[0]) == 0 && close(p[1]) == 0);
    CHECK(pread(0, &c, 1, 0) == -1 && errno == ESPIPE);
    CHECK(pwrite(1, "x", 1, 0) == -1 && errno == ESPIPE);
    CHECK(lseek(fd, 0, SEEK_CUR) == 14);
    SAY("piotest: 64-bit offsets, zero length, bad buffers, modes and types OK");
}

static void mapping_test(int fd)
{
    /* Cross the direct/indirect boundary and the 2 KiB kernel I/O chunks. */
    memset(pages, 'A', sizeof(pages));
    /* Leave a partial last page: unmapping must not move EOF. */
    const size_t len = sizeof(pages) - 17;
    CHECK(pwrite(fd, pages, len, 0) == len);
    char *map = mmap(NULL, sizeof(pages), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(map != MAP_FAILED);
    CHECK(map[PAGE - 1] == 'A' && map[PAGE] == 'A');
    map[PAGE - 1] = 'B';
    map[PAGE] = 'C';
    CHECK(pread(fd, pages, 2, PAGE - 1) == 2 && !memcmp(pages, "BC", 2));
    CHECK(pwrite(fd, "DE", 2, PAGE - 1) == 2 && !memcmp(map + PAGE - 1, "DE", 2));
    CHECK(munmap(map, sizeof(pages)) == 0);
    CHECK(pread(fd, pages, sizeof(pages), 1) == len - 1);
    CHECK(!memcmp(pages + PAGE - 2, "DE", 2));
    CHECK(lseek(fd, 0, SEEK_CUR) == 14);
    SAY("piotest: multi-chunk I/O and two-way MAP_SHARED visibility OK");
}

static void concurrent_test(int fd)
{
    CHECK(fcntl(fd, F_SETFL, 0) == 0);
    CHECK(lseek(fd, 0, SEEK_SET) == 0);
    int pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        for (int i = 0; i < 16; ++i)
            CHECK(pwrite(fd, "P", 1, PAGE + i) == 1);
        _exit(0);
    }
    for (int i = 0; i < 16; ++i)
        CHECK(write(fd, "S", 1) == 1);
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && status == 0);
    CHECK(lseek(fd, 0, SEEK_CUR) == 16);
    CHECK(pread(fd, pages, 16, 0) == 16 && !memcmp(pages, "SSSSSSSSSSSSSSSS", 16));
    CHECK(pread(fd, pages, 16, PAGE) == 16 && !memcmp(pages, "PPPPPPPPPPPPPPPP", 16));
    SAY("piotest: concurrent sequential and positioned writers OK");
}

static int new_file(const char *name)
{
    int fd = open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    CHECK(fd >= 0);
    return fd;
}

/* The host checks these four numbers against the stopped raw image. */
static void print_space(const struct statfs *st)
{
    unsigned long values[] = {st->f_blocks, st->f_bfree, st->f_files, st->f_ffree};
    char line[4 * 21 + 1], *p = line + sizeof(line);
    *--p = '\n';
    for (int i = 3; i >= 0; --i) {
        unsigned long n = values[i];
        do {
            *--p = '0' + n % 10;
            n /= 10;
        } while (n);
        *--p = ' ';
    }
    static const char prefix[] = "BA7: blocks/free inodes/free:";
    write(1, prefix, sizeof(prefix) - 1);
    write(1, p, line + sizeof(line) - p);
}

static const char *slot_name(unsigned n)
{
    static char path[] = "ba7-many/00000";
    for (int i = sizeof(path) - 2; path[i] != '/'; --i) {
        path[i] = '0' + n % 10;
        n /= 10;
    }
    return path;
}

static void inode_capacity_test(const struct statfs *base)
{
    /* Each empty file needs one slot but no file data. Only the directory
     * grows, by one block per 32 names (including '.' and '..'). */
    unsigned count = base->f_ffree - 1;
    unsigned blocks = (count + 2 + 31) / 32;
    CHECK(base->f_bfree >= blocks + (blocks > 12));
    CHECK(mkdir("ba7-many", 0700) == 0);
    for (unsigned i = 0; i < count; ++i)
        CHECK(close(new_file(slot_name(i))) == 0);
    struct statfs st;
    CHECK(statfs("ba7-many", &st) == 0 && st.f_ffree == 0 &&
          st.f_bfree + blocks + (blocks > 12) == base->f_bfree);
    for (unsigned i = 0; i < count; ++i)
        CHECK(unlink(slot_name(i)) == 0);
    CHECK(rmdir("ba7-many") == 0 && statfs(".", &st) == 0 && !memcmp(&st, base, sizeof(st)));
    SAY("BA7: last usable inode, directory growth and full reclamation OK");
}

static void statfs_test(void)
{
    struct statfs base, st;
    CHECK(statfs("/", &base) == 0 && base.f_bsize == 512 && base.f_frsize == 512);
    CHECK(base.f_bavail == base.f_bfree && base.f_namelen == 13);
    print_space(&base);
    CHECK(base.f_ffree >= 2 && base.f_ffree <= 65535 && base.f_bfree >= 3);
    int dir = open(".", O_RDONLY | O_DIRECTORY);
    CHECK(dir >= 0 && fstatfs(dir, &st) == 0 && !memcmp(&st, &base, sizeof(st)));
    CHECK(fstatfs(1, &st) == 0 && !memcmp(&st, &base, sizeof(st)));
    struct statvfs v;
    CHECK(statvfs("./piotest", &v) == 0 && v.f_favail == base.f_ffree &&
          v.f_bavail == base.f_bfree && v.f_namemax == 13);
    CHECK(statfs("", &st) == -1 && errno == ENOENT);
    CHECK(statfs("piotest/x", &st) == -1 && errno == ENOTDIR);
    CHECK(statfs("piotest/", &st) == -1 && errno == ENOTDIR);
    CHECK(statfs("abcdefghijklmn", &st) == -1 && errno == ENAMETOOLONG);
    memset(pages, '/', 256);
    CHECK(statfs(pages, &st) == -1 && errno == ENAMETOOLONG);
    CHECK(statfs(NULL, &st) == -1 && errno == EFAULT);
    /* musl clears *st before the call. Use the raw ABI to test copyout. */
    CHECK(syscall(SYS_statfs, "/", NULL) == -1 && errno == EFAULT);
    CHECK(syscall(SYS_fstatfs, dir, "ro") == -1 && errno == EFAULT);
    int pipefd[2];
    CHECK(pipe(pipefd) == 0 && fstatfs(pipefd[0], &st) == -1 && errno == EINVAL);
    CHECK(close(pipefd[0]) == 0 && close(pipefd[1]) == 0);
    CHECK(fstatfs(pipefd[0], &st) == -1 && errno == EBADF);
    SAY("BA7: musl statvfs, path, descriptor and buffer errors OK");

    int fd = new_file("ba7-data");
    CHECK(statfs("ba7-data", &st) == 0);
    if (st.f_ffree + 1 != base.f_ffree || st.f_bfree != base.f_bfree) {
        printf("piotest: statfs after create base_free=%lu current_free=%lu base_blocks=%lu current_blocks=%lu\n",
               base.f_ffree, st.f_ffree, base.f_bfree, st.f_bfree);
        fail(LINE(__LINE__) "\n");
    }
    CHECK(write(fd, "a", 1) == 1 && fstatfs(fd, &st) == 0 && st.f_bfree + 1 == base.f_bfree);
    CHECK(pwrite(fd, "b", 1, 12 * 512) == 1 && pwrite(fd, "c", 1, 12 * 512) == 1);
    CHECK(linkat(AT_FDCWD, "ba7-data", AT_FDCWD, "ba7-link", 0) == 0);
    CHECK(statfs("ba7-link", &st) == 0 && st.f_bfree + 3 == base.f_bfree &&
          st.f_ffree + 1 == base.f_ffree);
    int alias = dup(fd);
    CHECK(alias >= 0 && unlink("ba7-data") == 0 && unlink("ba7-link") == 0 && close(fd) == 0);
    CHECK(statfs("ba7-link", &st) == -1 && errno == ENOENT);
    CHECK(fstatfs(alias, &st) == 0 && st.f_bfree + 3 == base.f_bfree &&
          st.f_ffree + 1 == base.f_ffree && lseek(alias, 0, SEEK_CUR) == 1);
    CHECK(close(alias) == 0 && statfs(".", &st) == 0 && !memcmp(&st, &base, sizeof(st)));
    SAY("BA7: sparse data, indirect index, hard links and last close OK");

    char *cross = pages + PAGE - 8;
    memset(cross, '*', sizeof(st));
    int pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        CHECK(syscall(SYS_fstatfs, dir, cross) == 0 && !memcmp(cross, &base, sizeof(base)));
        for (int i = 0; i < 16; ++i)
            CHECK(mkdir("ba7-dir", 0700) == 0 && rmdir("ba7-dir") == 0);
        _exit(0);
    }
    /* Each mkdir/rmdir transaction changes one inode and one data block. */
    for (int i = 0; i < 512; ++i) {
        CHECK(fstatfs(dir, &st) == 0 && base.f_bfree - st.f_bfree <= 1 &&
              base.f_bfree - st.f_bfree == base.f_ffree - st.f_ffree);
    }
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && status == 0);
    for (size_t i = 0; i < sizeof(st); ++i)
        CHECK(cross[i] == '*');
    CHECK(fstatfs(dir, &st) == 0 && !memcmp(&st, &base, sizeof(st)) && close(dir) == 0);
    SAY("BA7: cross-page COW, concurrent directory accounting and recovery OK");
    inode_capacity_test(&base);
}

static void sync_test(void)
{
    int fd = new_file("ba3-sparse");
    CHECK(unlink("ba3-sparse") == 0 && fsync(fd) == 0);
    CHECK(pwrite(fd, "e", 1, sizeof(pages) - 1) == 1);
    char *map = mmap(NULL, sizeof(pages), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(map != MAP_FAILED && map[0] == 0 && map[sizeof(pages) - 1] == 'e');

    /* Fill the real disk. If allocation of a first indirect block leaves
     * one spare block, the next file can still use it as a direct block. */
    int fill[10], count = 0;
    for (;;) {
        CHECK(count < 10);
        int f = fill[count++] = new_file("ba3-fill");
        CHECK(unlink("ba3-fill") == 0);
        ssize_t n;
        do {
            n = write(f, pages, sizeof(pages));
        } while (n > 0);
        CHECK(n == -1 && (errno == ENOSPC || errno == EFBIG));
        off_t pos = lseek(f, 0, SEEK_CUR);
        CHECK(pos >= 0);
        if (!pos)
            break;
    }
    struct statfs st;
    CHECK(fstatfs(fd, &st) == 0 && !st.f_bfree && !st.f_bavail);
    SAY("BA7: full disk reports zero free blocks OK");
    map[sizeof(pages) - 1] = 'w';
    CHECK(fdatasync(fd) == 0); /* existing block and unchanged holes */
    map[0] = 'r';
    CHECK(fsync(fd) == -1 && errno == ENOSPC);
    CHECK(fdatasync(fd) == -1 && errno == ENOSPC);
    map[PAGE] = 'u';
    CHECK(munmap(map + PAGE, PAGE) == 0);
    while (count)
        CHECK(close(fill[--count]) == 0);
    CHECK(fsync(fd) == -1 && errno == ENOSPC); /* delayed unmap error */
    CHECK(fdatasync(fd) == 0 && lseek(fd, 0, SEEK_CUR) == 0);
    CHECK(munmap(map, PAGE) == 0 && read(fd, pages, sizeof(pages)) == sizeof(pages));
    CHECK(pages[0] == 'r' && pages[PAGE] == 0 && pages[sizeof(pages) - 1] == 'w');
    CHECK(close(fd) == 0 && fsync(fd) == -1 && errno == EBADF);
    CHECK(fdatasync(-1) == -1 && errno == EBADF);
    int p[2];
    CHECK(pipe(p) == 0 && fsync(p[1]) == -1 && errno == EINVAL);
    CHECK(close(p[0]) == 0 && close(p[1]) == 0);
    fd = open("/", O_RDONLY);
    CHECK(fd >= 0 && fdatasync(fd) == -1 && errno == EINVAL && close(fd) == 0);
    CHECK(fsync(1) == -1 && errno == EINVAL);
    SAY("BA3: fd errors, sparse ENOSPC, delayed error and retry OK");
}

static void check_eof_fault(volatile char *address)
{
    int child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        (void)*address;
        _exit(0);
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child &&
          WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV);
}

static void truncate_test(void)
{
    const char *path = "ba2-data";
    int fd = new_file(path);
    memset(pages, 'T', sizeof(pages));
    CHECK(write(fd, pages, sizeof(pages)) == sizeof(pages));
    CHECK(lseek(fd, 123, SEEK_SET) == 123);

    char *map = mmap(NULL, sizeof(pages), PROT_READ | PROT_WRITE,
                     MAP_SHARED, fd, 0);
    CHECK(map != MAP_FAILED && map[999] == 'T' && map[PAGE] == 'T');
    CHECK(ftruncate(fd, 1000) == 0);
    struct stat st;
    CHECK(fstat(fd, &st) == 0 && st.st_size == 1000 &&
          lseek(fd, 0, SEEK_CUR) == 123);
    CHECK(map[999] == 'T' && map[1000] == 0 && map[PAGE - 1] == 0);
    check_eof_fault(map + PAGE);

    CHECK(ftruncate(fd, 6000) == 0);
    CHECK(fstat(fd, &st) == 0 && st.st_size == 6000);
    for (int i = 1000; i < 6000; ++i)
        CHECK(map[i] == 0);
    map[4096] = 'M';
    CHECK(fsync(fd) == 0);
    CHECK(ftruncate(fd, 0) == 0 && fstat(fd, &st) == 0 && st.st_size == 0);
    check_eof_fault(map);
    check_eof_fault(map + PAGE);
    CHECK(truncate(path, 3000) == 0 &&
          fstat(fd, &st) == 0 && st.st_size == 3000 && map[2999] == 0);
    CHECK(munmap(map, sizeof(pages)) == 0);
    memset(pages, 'X', sizeof(pages));
    CHECK(pread(fd, pages, sizeof(pages), 0) == 3000);
    for (int i = 0; i < 3000; ++i)
        CHECK(pages[i] == 0);
    CHECK(ftruncate(fd, -1) == -1 && errno == EINVAL);
    CHECK(ftruncate(fd, LIMIT + 1) == -1 && errno == EFBIG);

    int ro = open(path, O_RDONLY);
    CHECK(ro >= 0 && ftruncate(ro, 1) == -1 && errno == EBADF && close(ro) == 0);
    int dir = open("/", O_RDONLY | O_DIRECTORY);
    CHECK(dir >= 0 && ftruncate(dir, 1) == -1 && errno == EINVAL && close(dir) == 0);
    int pipefd[2];
    CHECK(pipe(pipefd) == 0 && ftruncate(pipefd[1], 1) == -1 && errno == EINVAL);
    CHECK(close(pipefd[0]) == 0 && close(pipefd[1]) == 0);
    CHECK(truncate(NULL, 1) == -1 && errno == EFAULT);
    CHECK(unlink(path) == 0 && close(fd) == 0);
    SAY("BA2: shrink/grow zero fill, shared mappings and errors OK");
}

static void sync_flags_test(void)
{
    const char *path = "ba8-sync";
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR | O_SYNC, 0600);
    CHECK(fd >= 0 && (fcntl(fd, F_GETFL) & O_SYNC) == O_SYNC);
    CHECK(write(fd, "sync", 4) == 4);
    int alias = dup(fd);
    CHECK(alias >= 0 && (fcntl(alias, F_GETFL) & O_SYNC) == O_SYNC);
    CHECK(close(fd) == 0 && pwrite(alias, "D", 1, 0) == 1);
    int set_result = fcntl(alias, F_SETFL, O_APPEND);
    int sync_flags = fcntl(alias, F_GETFL);
    if (set_result != 0 || (sync_flags & O_SYNC) != O_SYNC ||
        !(sync_flags & O_APPEND)) {
        printf("piotest: sync flags set=%d flags=%x O_SYNC=%x O_APPEND=%x\n",
               set_result, sync_flags, O_SYNC, O_APPEND);
        fail(LINE(__LINE__) "\n");
    }
    CHECK(close(alias) == 0);

    fd = open(path, O_RDWR | O_DSYNC);
    CHECK(fd >= 0 && (fcntl(fd, F_GETFL) & O_DSYNC) == O_DSYNC);
    CHECK(fcntl(fd, F_SETFL, O_NONBLOCK) == 0 && fcntl(fd, F_SETFL, 0) == 0);
    CHECK((fcntl(fd, F_GETFL) & (O_NONBLOCK | O_SYNC)) == O_DSYNC);
    CHECK(lseek(fd, 0, SEEK_END) == 4 && write(fd, "!", 1) == 1 && close(fd) == 0);
    fd = open(path, O_RDONLY);
    CHECK(fd >= 0 && read(fd, pages, 8) == 5 && !memcmp(pages, "Dync!", 5));
    CHECK(close(fd) == 0 && unlink(path) == 0);
    CHECK(open(path, O_CREAT | O_WRONLY | O_ASYNC, 0600) == -1 && errno == EINVAL);
    SAY("BA8: O_SYNC/O_DSYNC status and committed writes OK");
}

static void cwd_test(void)
{
    char path[128];
    CHECK(syscall(SYS_getcwd, path, sizeof(path)) == 2 && !strcmp(path, "/"));
    CHECK(mkdir("ba4-a", 0700) == 0 && mkdir("ba4-a/b", 0700) == 0 &&
          mkdir("ba4-a/b/c", 0700) == 0);
    CHECK(chdir("ba4-a/b/c") == 0 &&
          syscall(SYS_getcwd, path, sizeof(path)) == sizeof("/ba4-a/b/c") &&
          !strcmp(path, "/ba4-a/b/c"));
    CHECK(syscall(SYS_getcwd, path, 4) == -1 && errno == ERANGE);
    CHECK(syscall(SYS_getcwd, (char *)1, sizeof(path)) == -1 && errno == EFAULT);
    CHECK(chdir("/") == 0 && syscall(SYS_getcwd, path, sizeof(path)) == 2 &&
          !strcmp(path, "/"));

    CHECK(mkdir("ba4-gone", 0700) == 0 && chdir("ba4-gone") == 0);
    CHECK(rmdir("../ba4-gone") == 0);
    CHECK(syscall(SYS_getcwd, path, sizeof(path)) == -1 && errno == ENOENT);
    CHECK(chdir("/") == 0 && rmdir("ba4-a/b/c") == 0 &&
          rmdir("ba4-a/b") == 0 && rmdir("ba4-a") == 0);
    SAY("BA4: root, deep cwd, ERANGE, bad buffer and deleted cwd OK");
}

static void fd_exhaust_test(void)
{
    const char *path = "ba10-data";
    int fd = new_file(path);
    CHECK(write(fd, "keep", 4) == 4 && close(fd) == 0);

    int held[64];
    int count = 0;
    while (count < (int)(sizeof(held) / sizeof(held[0]))) {
        int next = open(path, O_RDONLY);
        if (next < 0) {
            CHECK(errno == EMFILE);
            break;
        }
        held[count++] = next;
    }
    CHECK(count > 0 && count < (int)(sizeof(held) / sizeof(held[0])));
    CHECK(open(path, O_WRONLY | O_TRUNC) == -1 && errno == EMFILE);
    CHECK(open("ba10-new", O_CREAT | O_WRONLY, 0600) == -1 && errno == EMFILE);
    struct stat st;
    CHECK(stat(path, &st) == 0 && st.st_size == 4);
    CHECK(stat("ba10-new", &st) == -1 && errno == ENOENT);
    while (count)
        CHECK(close(held[--count]) == 0);

    fd = open(path, O_RDONLY);
    CHECK(fd >= 0 && read(fd, pages, 4) == 4 && !memcmp(pages, "keep", 4));
    CHECK(close(fd) == 0 && unlink(path) == 0);
    SAY("BA10: fd exhaustion leaves truncate/create side-effect free and recovers");
}

enum { SYNC_LEN = 2 * PAGE - 17 };

static void sync_prepare(void)
{
    int f = new_file("ba3-fsync"), d = new_file("ba3-data");
    CHECK(pwrite(f, "e", 1, SYNC_LEN - 1) == 1 && pwrite(d, "d", 1, PAGE) == 1);
    /* Fork before mmap: the child has no mapping to flush on exit. */
    int ready[2];
    CHECK(pipe(ready) == 0);
    int pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        int ro = open("ba3-fsync", O_RDONLY);
        CHECK(ro >= 0 && close(ready[1]) == 0 && read(ready[0], pages, 1) == 1);
        CHECK(fsync(ro) == 0);
        _exit(0);
    }
    volatile char *a = mmap(NULL, sizeof(pages), PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
    volatile char *priv = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE, f, 0);
    CHECK(a != MAP_FAILED && priv != MAP_FAILED && close(f) == 0);
    priv[1] = 'p';
    a[0] = a[PAGE - 1] = a[PAGE] = a[6144] = a[SYNC_LEN - 1] = 'F';
    a[SYNC_LEN] = '!';
    CHECK(write(ready[1], "!", 1) == 1);
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && status == 0);
    a[0] = 'X'; /* syncing the second inode must not publish this change */
    volatile char *b = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, d, PAGE);
    CHECK(b != MAP_FAILED && b[0] == 'd');
    b[1] = '!'; /* EOF padding must not survive into a new sparse gap. */
    CHECK(pwrite(d, "e", 1, SYNC_LEN - 1) == 1 && b[1] == 0);
    b[0] = b[2048] = 'D';
    CHECK(fdatasync(d) == 0);
    b[0] = 'X';
    CHECK(a[0] == 'X' && priv[1] == 'p' && b[0] == 'X');
    SAY("BA3: synced, mappings still live");
    /* The host kills QEMU here, before munmap/exit can write either X. */
    CHECK(read(0, pages, 1) == 1);
}

static void sync_check(void)
{
    int f = open("ba3-fsync", O_RDONLY), d = open("ba3-data", O_RDONLY);
    CHECK(f >= 0 && d >= 0);
    CHECK(read(f, pages, sizeof(pages)) == SYNC_LEN);
    for (int i = 0; i < SYNC_LEN; i++) {
        int changed = !i || i == PAGE - 1 || i == PAGE || i == 6144 || i == SYNC_LEN - 1;
        CHECK(pages[i] == (changed ? 'F' : 0));
    }
    CHECK(read(d, pages, sizeof(pages)) == SYNC_LEN);
    for (int i = 0; i < SYNC_LEN; i++)
        CHECK(pages[i] == (i == PAGE || i == 6144 ? 'D' : i == SYNC_LEN - 1 ? 'e' : 0));
    CHECK(close(f) == 0 && close(d) == 0);
    CHECK(unlink("ba3-fsync") == 0 && unlink("ba3-data") == 0);
    SAY("BA3: reboot verified fsync, fdatasync, private isolation and EOF OK");
}

static void sync_io_error(void)
{
    /* The test runner injects a write failure in the first redo sector. */
    int fd = open("ba3-fsync", O_RDWR);
    CHECK(fd >= 0 && fsync(fd) == 0);
    char *map = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(map != MAP_FAILED && map[0] == 'F');
    CHECK(fdatasync(fd) == 0); /* clean page must not trigger injection */
    map[0] = '?';
    CHECK(fsync(fd) == -1 && errno == EIO);
    CHECK(fdatasync(fd) == -1 && errno == EIO);
    CHECK(pwrite(fd, "x", 1, 0) == -1 && errno == EIO);
    CHECK(unlink("ba3-fsync") == -1 && errno == EIO);
    struct statfs st;
    CHECK(fstatfs(fd, &st) == -1 && errno == EIO);
    CHECK(statfs("/", &st) == -1 && errno == EIO);
    SAY("BA7: failed checkpoint returns EIO OK");
    SAY("BA3: VirtIO write failure reported as EIO OK");
}

static void hard_link_test(const char *source)
{
    const char *dir = "ba5-dir";
    const char *inside = "ba5-dir/alias";
    const char *root_alias = "ba5-alias";
    struct stat first;
    struct stat second;
    struct stat parent_stat;
    CHECK(mkdir(dir, 0700) == 0);
    int dirfd = open(dir, O_RDONLY | O_DIRECTORY);
    CHECK(dirfd >= 0);
    CHECK(linkat(AT_FDCWD, source, dirfd, "alias", 0) == 0);
    CHECK(stat(source, &first) == 0 && stat(inside, &second) == 0 &&
          first.st_ino == second.st_ino && first.st_nlink == 2);

    int fd = open(inside, O_WRONLY);
    CHECK(fd >= 0 && write(fd, "!", 1) == 1 && close(fd) == 0);
    fd = open(source, O_RDONLY);
    char content[32] = {0};
    CHECK(fd >= 0 && read(fd, content, sizeof(content) - 1) > 0 &&
          strchr(content, '!') != NULL && close(fd) == 0);

    CHECK(linkat(AT_FDCWD, source, dirfd, "alias", 0) == -1 &&
          errno == EEXIST);
    CHECK(linkat(AT_FDCWD, ".", AT_FDCWD, root_alias, 0) == -1 &&
          errno == EISDIR);
    CHECK(linkat(AT_FDCWD, dir, AT_FDCWD, root_alias, 0) == -1 &&
          errno == EISDIR);
    CHECK(linkat(AT_FDCWD, source, AT_FDCWD, root_alias, 1) == -1 &&
          errno == EINVAL);
    CHECK(linkat(-1, source, AT_FDCWD, root_alias, 0) == -1 &&
          errno == EBADF);
    CHECK(renameat(-1, source, AT_FDCWD, root_alias) == -1 && errno == EBADF);
    CHECK(renameat(AT_FDCWD, source, -1, root_alias) == -1 && errno == EBADF);
    CHECK(renameat(AT_FDCWD, source, AT_FDCWD, dir) == -1 && errno == EISDIR);
    CHECK(renameat(AT_FDCWD, dir, AT_FDCWD, source) == -1 && errno == ENOTDIR);
    CHECK(renameat(AT_FDCWD, source, dirfd, "alias") == 0 &&
          stat(source, &first) == 0 && first.st_nlink == 2);

    CHECK(unlink(source) == 0);
    CHECK(stat(inside, &first) == 0 && first.st_nlink == 1);
    int replaced = open(root_alias, O_CREAT | O_EXCL | O_WRONLY, 0600);
    CHECK(replaced >= 0 && close(replaced) == 0);
    CHECK(renameat(dirfd, "alias", AT_FDCWD, root_alias) == 0);
    CHECK(stat(inside, &second) == -1 && errno == ENOENT &&
          stat(root_alias, &second) == 0 && first.st_ino == second.st_ino &&
          second.st_nlink == 1);
    CHECK(renameat(AT_FDCWD, "missing", AT_FDCWD, root_alias) == -1 &&
          errno == ENOENT);
    CHECK(unlink(root_alias) == 0);
    CHECK(close(dirfd) == 0 && rmdir(dir) == 0);

    CHECK(mkdir("ba6-a", 0700) == 0 && mkdir("ba6-b", 0700) == 0 &&
          mkdir("ba6-a/sub", 0700) == 0);
    CHECK(rename("ba6-a/sub", "ba6-a") == -1 && errno == ENOTEMPTY);
    CHECK(rename("ba6-a/sub", "ba6-a/.") == -1 && errno == EINVAL);
    char too_long[257];
    memset(too_long, 'x', sizeof(too_long) - 1);
    too_long[sizeof(too_long) - 1] = 0;
    CHECK(rename("ba6-a/sub", too_long) == -1 && errno == ENAMETOOLONG);
    CHECK(chdir(too_long) == -1 && errno == ENAMETOOLONG);
    CHECK(mkdir("ba6-gone", 0700) == 0);
    int gone = open("ba6-gone", O_DIRECTORY | O_RDONLY);
    CHECK(gone >= 0 && rmdir("ba6-gone") == 0);
    CHECK(renameat(AT_FDCWD, "ba6-a/sub", gone, "lost") == -1 && errno == ENOENT);
    CHECK(close(gone) == 0 && stat("ba6-a/sub", &first) == 0);
    SAY("BA6: parent alias, invalid paths and detached dirfd OK");
    CHECK(mkdir("ba6-b/occupied", 0700) == 0);
    int child = open("ba6-b/occupied/file", O_CREAT | O_WRONLY, 0600);
    CHECK(child >= 0 && close(child) == 0);
    CHECK(renameat(AT_FDCWD, "ba6-a/sub", AT_FDCWD,
                   "ba6-b/occupied") == -1 && errno == ENOTEMPTY);
    CHECK(unlink("ba6-b/occupied/file") == 0 && rmdir("ba6-b/occupied") == 0);
    char cwd[64];
    CHECK(chdir("ba6-a/sub") == 0);
    CHECK(renameat(AT_FDCWD, "/ba6-a/sub", AT_FDCWD, "/ba6-b/sub") == 0);
    CHECK(syscall(SYS_getcwd, cwd, sizeof(cwd)) == sizeof("/ba6-b/sub") &&
          !strcmp(cwd, "/ba6-b/sub"));
    CHECK(stat("/ba6-a", &first) == 0 && first.st_nlink == 2 &&
          stat("/ba6-b", &second) == 0 && second.st_nlink == 3 &&
          stat("/ba6-b/sub/..", &parent_stat) == 0 &&
          parent_stat.st_ino == second.st_ino);
    CHECK(renameat(AT_FDCWD, "/ba6-b/sub", AT_FDCWD, "/ba6-b/renamed") == 0 &&
          syscall(SYS_getcwd, cwd, sizeof(cwd)) == sizeof("/ba6-b/renamed") &&
          !strcmp(cwd, "/ba6-b/renamed") &&
          stat("/ba6-b", &second) == 0 && second.st_nlink == 3);
    CHECK(renameat(AT_FDCWD, "/ba6-b/renamed", AT_FDCWD,
                   "/ba6-b/renamed/loop") == -1 && errno == EINVAL);
    CHECK(renameat(AT_FDCWD, "/ba6-b/renamed", AT_FDCWD,
                   "/ba6-b/renamed") == 0);
    CHECK(mkdir("/ba6-b/empty", 0700) == 0 &&
          renameat(AT_FDCWD, "/ba6-b/renamed", AT_FDCWD, "/ba6-b/empty") == 0 &&
          chdir("/") == 0 && rmdir("ba6-b/empty") == 0);
    CHECK(rmdir("ba6-b") == 0 && rmdir("ba6-a") == 0);
    SAY("piotest: hard-link identity, dirfd, errors and lifecycle OK");
    SAY("piotest: rename replacement, nonempty target, cycle and parent links OK");
}

static void tool_errors(void)
{
    static const struct {
        char *command, *argument;
        int expected;
    } errors[] = {
        {"ps", "bad", 2}, {"free", "bad", 2}, {"vmstat", "bad", 2},
        {"df", "bad", 2}, {"iostat", "bad", 2}, {"pwd", "bad", 2},
        {"kill", "NaN", 2}, {"sleep", "-1", 2}, {"rm", NULL, 2},
        {"touch", NULL, 2}, {"wc", "-x", 2}, {"ln", NULL, 2},
        {"mv", NULL, 2}, {"wc", "bc-missing", 1}, {"rm", "bc-missing", 1},
    };
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); ++i) {
        int child = fork();
        CHECK(child >= 0);
        if (!child) {
            char *args[] = {errors[i].command, errors[i].argument, NULL};
            execve(args[0], args, NULL);
            _exit(127);
        }
        int status;
        CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
              WEXITSTATUS(status) == errors[i].expected);
    }
    SAY("BC: 13 usage errors and 2 missing-file statuses OK");
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        if (!strcmp(argv[1], "--statfs"))
            statfs_test();
        else if (!strcmp(argv[1], "--tool-errors"))
            tool_errors();
        else if (!strcmp(argv[1], "--sync"))
            sync_test();
        else if (!strcmp(argv[1], "--sync-prepare"))
            sync_prepare();
        else if (!strcmp(argv[1], "--sync-check"))
            sync_check();
        else if (!strcmp(argv[1], "--sync-io-error"))
            sync_io_error();
        else if (!strcmp(argv[1], "--truncate"))
            truncate_test();
        else if (!strcmp(argv[1], "--sync-flags"))
            sync_flags_test();
        else if (!strcmp(argv[1], "--cwd"))
            cwd_test();
        else if (!strcmp(argv[1], "--fd-exhaust"))
            fd_exhaust_test();
        else
            return 1;
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "--link-fixture")) {
        hard_link_test(argv[2]);
        SAY("piotest: all tests succeeded");
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "--cleanup")) {
        CHECK(unlink(argv[2]) == 0);
        SAY("piotest: cleanup OK");
        return 0;
    }
    const char *path = "ba1-data";
    int fd;
    if (argc == 1) {
        fd = open(path, O_CREAT | O_EXCL | O_RDWR | O_APPEND, 0600);
        CHECK(fd >= 0 && write(fd, "hello\n", 6) == 6);
    } else {
        /* Reuse the per-run shell redirection file. Check its name here and
         * its contents in cursor_test before overwriting and unlinking it. */
        CHECK(argc == 3 && !strcmp(argv[1], "--fixture"));
        path = argv[2];
        CHECK(!strncmp(path, "qt-", 3));
        size_t digits = strspn(path + 3, "0123456789abcdef");
        CHECK(digits && !strcmp(path + 3 + digits, ".txt"));
        fd = open(path, O_RDWR | O_APPEND);
        CHECK(fd >= 0);
    }
    cursor_test(fd);
    error_test(fd, path);
    mapping_test(fd);
    concurrent_test(fd);
    CHECK(pwrite(fd, "end!", 4, LIMIT - 3) == 3);
    CHECK(pwrite(fd, "x", 1, LIMIT) == -1 && errno == EFBIG);
    CHECK(close(fd) == 0);
    fd = open(path, O_RDWR);
    CHECK(fd >= 0 && unlink(path) == 0);
    struct stat st;
    CHECK(fstat(fd, &st) == 0 && st.st_size == LIMIT && st.st_nlink == 0);
    CHECK(pread(fd, pages, sizeof(pages), LIMIT - sizeof(pages)) == sizeof(pages));
    for (size_t i = 0; i < sizeof(pages) - 3; ++i)
        CHECK(pages[i] == 0);
    CHECK(!memcmp(pages + sizeof(pages) - 3, "end", 3));
    CHECK(pwrite(fd, "z", 1, 0) == 1 && read(fd, pages, 1) == 1 && pages[0] == 'z');
    CHECK(close(fd) == 0);
    SAY("piotest: sparse gap, short write, reopen and unlink OK");
    SAY("piotest: all tests succeeded");
    return 0;
}
