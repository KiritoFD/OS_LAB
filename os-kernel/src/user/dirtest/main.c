#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

/* Avoid pulling the full static printf implementation into the lab image. */
#define CHECK(expr) do {                         \
    if (!(expr)) {                               \
        puts("dirtest: failed: " #expr);         \
        exit(1);                                 \
    }                                            \
} while (0)

static long dents(int fd, void *buf, size_t size)
{
    return syscall(SYS_getdents64, fd, buf, size);
}

static void create_file(int fd, const char *name)
{
    int file = openat(fd, name, O_CREAT | O_EXCL | O_WRONLY, 0600);
    CHECK(file >= 0);
    CHECK(close(file) == 0);
}

static void raw_test(int fd)
{
    struct dirent de;
    const char *long_name = "abcdefghijklm";
    create_file(fd, "hole");
    create_file(fd, long_name);
    create_file(fd, "medium");
    create_file(fd, "tail");
    CHECK(unlinkat(fd, "hole", 0) == 0);
    CHECK(unlinkat(fd, "tail", 0) == 0);

    int file = openat(fd, "medium", O_RDONLY);
    CHECK(file >= 0);
    CHECK(dents(file, &de, sizeof(de)) == -1 && errno == ENOTDIR);
    CHECK(close(file) == 0);
    CHECK(dents(file, &de, sizeof(de)) == -1 && errno == EBADF);
    CHECK(dents(fd, NULL, 24) == -1 && errno == EFAULT);
    CHECK(dents(fd, (void *)"read-only", 24) == -1 && errno == EFAULT);
    CHECK(dents(fd, &de, 0) == -1 && errno == EINVAL);
    CHECK(dents(fd, &de, 23) == -1 && errno == EINVAL);
    CHECK(lseek(fd, 0, SEEK_CUR) == 0);

    int alias = dup(fd);
    CHECK(alias >= 0);
    memset(&de, 0xa5, sizeof(de));
    CHECK(dents(alias, &de, 47) == 24);
    CHECK(de.d_reclen == 24 && de.d_off == 16 && !strcmp(de.d_name, "."));
    CHECK(de.d_type == DT_DIR);
    for (int i = 21; i < 24; ++i)
        CHECK(((unsigned char *)&de)[i] == 0);
    CHECK(((unsigned char *)&de)[24] == 0xa5);
    CHECK(close(alias) == 0);

    /* The child advances the shared cursor, but its cross-page output must
     * not overwrite either of the parent's private pages. */
    static unsigned char pages[8192] __attribute__((aligned(4096)));
    unsigned char *cross = pages + 4096 - 8;
    memset(cross, 0xa5, 24);
    int pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        CHECK(dents(fd, cross, 24) == 24);
        memcpy(&de, cross, 24);
        CHECK(de.d_off == 32 && !strcmp(de.d_name, ".."));
        _exit(0);
    }
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && status == 0);
    for (int i = 0; i < 24; ++i)
        CHECK(cross[i] == 0xa5);

    CHECK(dents(fd, &de, 39) == -1 && errno == EINVAL);
    long after_short = lseek(fd, 0, SEEK_CUR);
    if (after_short != 32)
        printf("dirtest: cursor after short record=%ld expected=32\n", after_short);
    CHECK(after_short == 32);
    CHECK(dents(fd, &de, 40) == 40);
    CHECK(de.d_off == 64 && de.d_reclen == 40 && !strcmp(de.d_name, long_name));
    CHECK(de.d_type == DT_REG);
    struct stat st;
    CHECK(fstatat(fd, long_name, &st, 0) == 0 && st.st_ino == de.d_ino);
    CHECK(dents(fd, &de, sizeof(de)) == 32);
    CHECK(de.d_off == 80 && de.d_reclen == 32 && !strcmp(de.d_name, "medium"));
    CHECK(dents(fd, &de, sizeof(de)) == 0 && lseek(fd, 0, SEEK_CUR) == 96);
    CHECK(dents(fd, &de, sizeof(de)) == 0);

    /* The original teaching ABI uses 16-byte slots, including deleted ones. */
    struct { uint16_t ino; char name[14]; } slot;
    CHECK(lseek(fd, 1, SEEK_SET) == 1);
    CHECK(dents(fd, &de, sizeof(de)) == -1 && errno == EINVAL);
    CHECK(lseek(fd, 32, SEEK_SET) == 32);
    CHECK(read(fd, &slot, sizeof(slot)) == sizeof(slot) && slot.ino == 0);
    CHECK(read(fd, &slot, sizeof(slot)) == sizeof(slot) && slot.ino == st.st_ino);
    CHECK(!strcmp(slot.name, long_name));
    CHECK(unlinkat(fd, long_name, 0) == 0);
    CHECK(unlinkat(fd, "medium", 0) == 0);
    puts("dirtest: ABI, holes, errors, dup/fork and legacy read OK");
}

static void entry_name(char name[14], int i)
{
    strcpy(name, "dir-entry-000");
    name[11] = '0' + i / 10;
    name[12] = '0' + i % 10;
}

static void stream_test(int fd, const char *path)
{
    /* 56 long names force a refill of musl's 2048-byte directory buffer. */
    enum { FILE_COUNT = 56 };
    char name[14];
    for (int i = 0; i < FILE_COUNT; ++i) {
        entry_name(name, i);
        create_file(fd, name);
    }
    DIR *dir = opendir(path);
    CHECK(dir != NULL);
    struct dirent *de = readdir(dir);
    CHECK(de && !strcmp(de->d_name, "."));
    long cookie = telldir(dir);
    de = readdir(dir);
    CHECK(de && de->d_type == DT_DIR && !strcmp(de->d_name, ".."));
    for (int i = 0; i < FILE_COUNT; ++i) {
        entry_name(name, i);
        de = readdir(dir);
        CHECK(de && de->d_type == DT_REG && de->d_reclen == 40);
        CHECK(!strcmp(de->d_name, name));
    }
    errno = 0;
    CHECK(!readdir(dir) && !errno);
    seekdir(dir, cookie);
    de = readdir(dir);
    CHECK(de && !strcmp(de->d_name, ".."));
    rewinddir(dir);
    de = readdir(dir);
    CHECK(de && !strcmp(de->d_name, "."));
    CHECK(closedir(dir) == 0);
    CHECK(lseek(fd, 0, SEEK_CUR) == 64);
    for (int i = 0; i < FILE_COUNT; ++i) {
        entry_name(name, i);
        CHECK(unlinkat(fd, name, 0) == 0);
    }
    puts("dirtest: readdir refill, telldir, seekdir and rewinddir OK");
}

int main(int argc, char **argv)
{
    /* qtests already created an empty directory for ls. Reuse and remove
     * that fixture so each repeat does not permanently consume a block. */
    const char *path = "ba9-dir";
    if (argc == 1) {
        CHECK(mkdir(path, 0700) == 0);
    } else {
        CHECK(argc == 3 && !strcmp(argv[1], "--fixture"));
        path = argv[2];
        CHECK(!strncmp(path, "qt-dir-", 7) && !strchr(path, '/'));
    }
    int fd = open(path, O_RDONLY | O_DIRECTORY);
    CHECK(fd >= 0);
    struct stat st;
    CHECK(fstat(fd, &st) == 0 && st.st_size == 32);
    raw_test(fd);
    stream_test(fd, path);
    CHECK(unlinkat(AT_FDCWD, path, AT_REMOVEDIR) == 0);
    CHECK(fstat(fd, &st) == 0 && st.st_nlink == 0);
    struct dirent de;
    CHECK(dents(fd, &de, sizeof(de)) == -1 && errno == ENOENT);
    CHECK(openat(fd, "gone", O_CREAT | O_WRONLY, 0600) == -1 && errno == ENOENT);
    CHECK(close(fd) == 0);
    DIR *root = opendir("/");
    CHECK(root != NULL);
    struct dirent *entry;
    while ((entry = readdir(root)) != NULL) {
        if (!strcmp(entry->d_name, "console"))
            break;
    }
    CHECK(entry && entry->d_type == DT_CHR);
    CHECK(closedir(root) == 0);
    puts("dirtest: directory, file, device types and last close OK");
    puts("dirtest: all tests succeeded");
    return 0;
}
