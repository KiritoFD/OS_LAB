#include <common/os_fault.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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
    fd = open("g06-after", O_CREAT | O_TRUNC | O_RDWR, 0600);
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
    int fd = open("g06-after", O_RDONLY);
    if (fd < 0 || read(fd, data, sizeof(data)) != sizeof(data))
        return 1;
    close(fd);
    for (size_t i = 0; i < sizeof(data); i++)
        if (data[i] != 'P')
            return 1;
    printf("G06_POSTCHECK: OK\n");
    return 0;
}

static int write_file(const char *path, char value)
{
    char data[2048];
    memset(data, value, sizeof(data));
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0)
        return 1;
    int ok = write(fd, data, sizeof(data)) == sizeof(data) && fsync(fd) == 0;
    if (close(fd) != 0)
        ok = 0;
    return ok ? 0 : 1;
}

static int file_is(const char *path, char value)
{
    char data[2048];
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    struct stat st;
    int ok = fstat(fd, &st) == 0 && st.st_size == sizeof(data) &&
             read(fd, data, sizeof(data)) == sizeof(data);
    if (close(fd) != 0)
        ok = 0;
    for (size_t i = 0; ok && i < sizeof(data); i++)
        ok = data[i] == value;
    return ok;
}

static int rename_crash_cut_command(int cut)
{
    if (mkdir("g06-src", 0700) != 0 || mkdir("g06-dst", 0700) != 0 ||
        mkdir("g06-src/sub", 0700) != 0 ||
        write_file("g06-src/sub/item", 'S') != 0)
        return 1;
    if (syscall(SYS_os_fault_inject, OS_FAULT_CACHE_CRASH_CUT, cut) != 0)
        return 1;
    int result = renameat(AT_FDCWD, "g06-src/sub", AT_FDCWD, "g06-dst/sub");
    printf("G06_RENAME_CUT_NOT_REACHED cut=%d result=%d errno=%d\n",
           cut, result, errno);
    return 2;
}

static int rename_file_crash_cut_command(int cut)
{
    if (mkdir("g06-src", 0700) != 0 || mkdir("g06-dst", 0700) != 0 ||
        write_file("g06-src/item", 'S') != 0 ||
        write_file("g06-dst/item", 'D') != 0 ||
        linkat(AT_FDCWD, "g06-dst/item", AT_FDCWD, "g06-dst/alias", 0) != 0)
        return 1;
    if (syscall(SYS_os_fault_inject, OS_FAULT_CACHE_CRASH_CUT, cut) != 0)
        return 1;
    int result = renameat(AT_FDCWD, "g06-src/item", AT_FDCWD, "g06-dst/item");
    printf("G06_RENAME_CUT_NOT_REACHED cut=%d result=%d errno=%d\n",
           cut, result, errno);
    return 2;
}

static int create_empty_file(const char *path)
{
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    return fd >= 0 && close(fd) == 0 ? 0 : 1;
}

static int rename_indirect_crash_cut_command(int cut)
{
    if (mkdir("g06-src", 0700) != 0 || mkdir("g06-dst", 0700) != 0 ||
        mkdir("g06-src/sub", 0700) != 0 ||
        write_file("g06-src/sub/item", 'S') != 0 ||
        create_empty_file("g06-dst/fill") != 0)
        return 1;

    /* 2 dot entries + fill + 381 hard links = 384 direct entries. */
    for (int i = 0; i < 381; i++) {
        char name[32];
        snprintf(name, sizeof(name), "g06-dst/f%03d", i);
        if (linkat(AT_FDCWD, "g06-dst/fill", AT_FDCWD, name, 0) != 0)
            return 1;
    }
    if (syscall(SYS_os_fault_inject, OS_FAULT_CACHE_CRASH_CUT, cut) != 0)
        return 1;
    int result = renameat(AT_FDCWD, "g06-src/sub", AT_FDCWD, "g06-dst/sub");
    printf("G06_RENAME_CUT_NOT_REACHED cut=%d result=%d errno=%d\n",
           cut, result, errno);
    return 2;
}

static int rename_empty_crash_cut_command(int cut)
{
    if (mkdir("g06-src", 0700) != 0 || mkdir("g06-dst", 0700) != 0 ||
        mkdir("g06-src/sub", 0700) != 0 ||
        mkdir("g06-dst/sub", 0700) != 0 ||
        write_file("g06-src/sub/item", 'S') != 0 ||
        syscall(SYS_os_fault_inject, OS_FAULT_CACHE_CRASH_CUT, cut) != 0)
        return 1;
    int result = renameat(AT_FDCWD, "g06-src/sub", AT_FDCWD, "g06-dst/sub");
    printf("G06_RENAME_CUT_NOT_REACHED cut=%d result=%d errno=%d\n",
           cut, result, errno);
    return 2;
}

static int namespace_cut_command(const char *operation, int cut)
{
    int result = -1;
    int fd = -1;
    if (strcmp(operation, "create") == 0) {
        unlink("g06-ns-create");
        if (syscall(SYS_os_fault_inject, OS_FAULT_CACHE_CRASH_CUT, cut) != 0)
            return 1;
        fd = open("g06-ns-create", O_CREAT | O_EXCL | O_RDWR, 0600);
        result = fd < 0 ? -1 : close(fd);
    } else if (strcmp(operation, "unlink") == 0) {
        unlink("g06-ns-unlink");
        if (write_file("g06-ns-unlink", 'U') != 0 ||
            syscall(SYS_os_fault_inject, OS_FAULT_CACHE_CRASH_CUT, cut) != 0)
            return 1;
        result = unlink("g06-ns-unlink");
    } else if (strcmp(operation, "link") == 0) {
        unlink("g06-link-src");
        unlink("g06-link-dst");
        if (write_file("g06-link-src", 'L') != 0 ||
            syscall(SYS_os_fault_inject, OS_FAULT_CACHE_CRASH_CUT, cut) != 0)
            return 1;
        result = linkat(AT_FDCWD, "g06-link-src", AT_FDCWD,
                        "g06-link-dst", 0);
    } else if (strcmp(operation, "truncate") == 0) {
        unlink("g06-truncate");
        char data[4 * 512];
        memset(data, 'T', sizeof(data));
        fd = open("g06-truncate", O_CREAT | O_EXCL | O_RDWR, 0600);
        if (fd < 0 || write(fd, data, sizeof(data)) != sizeof(data) ||
            fsync(fd) != 0 ||
            syscall(SYS_os_fault_inject, OS_FAULT_CACHE_CRASH_CUT, cut) != 0)
            return 1;
        result = ftruncate(fd, 512);
        close(fd);
    } else {
        return 2;
    }
    printf("G06_NAMESPACE_CUT_NOT_REACHED operation=%s cut=%d result=%d errno=%d\n",
           operation, cut, result, errno);
    return 2;
}

static int namespace_recover_command(const char *operation)
{
    struct stat st;
    bool old_state = false, new_state = false;
    if (strcmp(operation, "create") == 0) {
        errno = 0;
        int exists = stat("g06-ns-create", &st) == 0;
        old_state = !exists && errno == ENOENT;
        new_state = exists && S_ISREG(st.st_mode) && st.st_size == 0;
    } else if (strcmp(operation, "unlink") == 0) {
        errno = 0;
        int exists = stat("g06-ns-unlink", &st) == 0;
        old_state = exists && file_is("g06-ns-unlink", 'U');
        new_state = !exists && errno == ENOENT;
    } else if (strcmp(operation, "link") == 0) {
        struct stat source, alias;
        int source_exists = stat("g06-link-src", &source) == 0;
        errno = 0;
        int alias_exists = stat("g06-link-dst", &alias) == 0;
        old_state = source_exists && source.st_nlink == 1 && !alias_exists &&
                    errno == ENOENT && file_is("g06-link-src", 'L');
        new_state = source_exists && alias_exists && source.st_nlink == 2 &&
                    alias.st_ino == source.st_ino &&
                    file_is("g06-link-src", 'L') &&
                    file_is("g06-link-dst", 'L');
    } else if (strcmp(operation, "truncate") == 0) {
        int fd = open("g06-truncate", O_RDONLY);
        if (fd >= 0 && fstat(fd, &st) == 0) {
            size_t expected = st.st_size == 2048 ? 2048 : 512;
            char data[2048];
            old_state = expected == 2048 && read(fd, data, expected) == expected;
            new_state = expected == 512 && read(fd, data, expected) == expected;
            for (size_t i = 0; old_state && i < expected; i++)
                old_state = data[i] == 'T';
            for (size_t i = 0; new_state && i < expected; i++)
                new_state = data[i] == 'T';
            close(fd);
        }
    } else {
        return 2;
    }
    if (old_state == new_state)
        return 1;
    printf("G06_RECOVER result=%s\n", old_state ? "OLD" : "NEW");
    if (write_file("g06-after", 'P') != 0 || !file_is("g06-after", 'P'))
        return 1;
    printf("G06_POST_RECOVERY: OK\n");
    return 0;
}

static int directory_move_is(const char *directory, const char *parent,
                             unsigned parent_links)
{
    struct stat moved, target_parent, dotdot;
    char dotdot_path[40], item_path[48];
    snprintf(dotdot_path, sizeof(dotdot_path), "%s/..", directory);
    snprintf(item_path, sizeof(item_path), "%s/item", directory);
    return stat(directory, &moved) == 0 && S_ISDIR(moved.st_mode) &&
           moved.st_nlink == 2 &&
           stat(parent, &target_parent) == 0 &&
           target_parent.st_nlink == parent_links &&
           stat(dotdot_path, &dotdot) == 0 &&
           dotdot.st_ino == target_parent.st_ino && file_is(item_path, 'S');
}

static int rename_empty_recover_command(void)
{
    struct stat source_parent, destination_parent, source, destination, dotdot;
    if (stat("g06-src", &source_parent) != 0 ||
        stat("g06-dst", &destination_parent) != 0 ||
        destination_parent.st_nlink != 3)
        return 1;

    errno = 0;
    int source_exists = stat("g06-src/sub", &source) == 0;
    if (source_exists) {
        if (source_parent.st_nlink != 3 ||
            !directory_move_is("g06-src/sub", "g06-src", 3) ||
            stat("g06-dst/sub", &destination) != 0 ||
            !S_ISDIR(destination.st_mode) || destination.st_nlink != 2 ||
            stat("g06-dst/sub/..", &dotdot) != 0 ||
            dotdot.st_ino != destination_parent.st_ino ||
            stat("g06-dst/sub/item", &destination) == 0 || errno != ENOENT)
            return 1;
        printf("G06_RENAME_RECOVER state=OLD\n");
    } else {
        if (errno != ENOENT || source_parent.st_nlink != 2 ||
            !directory_move_is("g06-dst/sub", "g06-dst", 3))
            return 1;
        printf("G06_RENAME_RECOVER state=NEW\n");
    }
    if (write_file("g06-after", 'P') != 0 || !file_is("g06-after", 'P'))
        return 1;
    printf("G06_RENAME_POST_RECOVERY: OK\n");
    return 0;
}

static int rename_crash_recover_command(void)
{
    struct stat source_parent, destination_parent, dotdot;
    if (stat("g06-src", &source_parent) != 0 ||
        stat("g06-dst", &destination_parent) != 0)
        return 1;

    if (directory_move_is("g06-src/sub", "g06-src", 3) &&
        destination_parent.st_nlink == 2 &&
        stat("g06-dst/sub", &dotdot) == -1 && errno == ENOENT) {
        if (stat("g06-src/sub/..", &dotdot) != 0 ||
            dotdot.st_ino != source_parent.st_ino)
            return 1;
        printf("G06_RENAME_RECOVER state=OLD\n");
    } else {
        errno = 0;
        int source = open("g06-src/sub", O_RDONLY | O_DIRECTORY);
        if (source >= 0 || errno != ENOENT || source_parent.st_nlink != 2 ||
            !directory_move_is("g06-dst/sub", "g06-dst", 3) ||
            stat("g06-dst/sub/..", &dotdot) != 0 ||
            dotdot.st_ino != destination_parent.st_ino)
            return 1;
        printf("G06_RENAME_RECOVER state=NEW\n");
    }

    if (write_file("g06-after", 'P') != 0 || !file_is("g06-after", 'P'))
        return 1;
    printf("G06_RENAME_POST_RECOVERY: OK\n");
    return 0;
}

static int rename_file_crash_recover_command(void)
{
    struct stat source, destination, alias, source_parent, destination_parent;
    if (stat("g06-src", &source_parent) != 0 ||
        stat("g06-dst", &destination_parent) != 0 ||
        source_parent.st_nlink != 2 || destination_parent.st_nlink != 2)
        return 1;

    if (stat("g06-src/item", &source) == 0) {
        if (stat("g06-dst/item", &destination) != 0 ||
            stat("g06-dst/alias", &alias) != 0 ||
            source.st_nlink != 1 || destination.st_nlink != 2 ||
            alias.st_ino != destination.st_ino ||
            !file_is("g06-src/item", 'S') || !file_is("g06-dst/item", 'D') ||
            !file_is("g06-dst/alias", 'D'))
            return 1;
        printf("G06_RENAME_RECOVER state=OLD\n");
    } else {
        if (errno != ENOENT || stat("g06-dst/item", &destination) != 0 ||
            stat("g06-dst/alias", &alias) != 0 ||
            destination.st_nlink != 1 || alias.st_nlink != 1 ||
            destination.st_ino == alias.st_ino ||
            !file_is("g06-dst/item", 'S') || !file_is("g06-dst/alias", 'D'))
            return 1;
        printf("G06_RENAME_RECOVER state=NEW\n");
    }

    if (write_file("g06-after", 'P') != 0 || !file_is("g06-after", 'P'))
        return 1;
    printf("G06_RENAME_POST_RECOVERY: OK\n");
    return 0;
}

static int rename_crash_postcheck_command(void)
{
    if (!file_is("g06-after", 'P'))
        return 1;
    printf("G06_RENAME_POSTCHECK: OK\n");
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
    if (argc == 4 && strcmp(argv[1], "namespace-cut") == 0)
        return namespace_cut_command(argv[2], atoi(argv[3]));
    if (argc == 3 && strcmp(argv[1], "namespace-recover") == 0)
        return namespace_recover_command(argv[2]);
    if (argc == 3 && strcmp(argv[1], "rename-cut") == 0)
        return rename_crash_cut_command(atoi(argv[2]));
    if (argc == 3 && strcmp(argv[1], "rename-indirect-cut") == 0)
        return rename_indirect_crash_cut_command(atoi(argv[2]));
    if (argc == 3 && strcmp(argv[1], "rename-empty-cut") == 0)
        return rename_empty_crash_cut_command(atoi(argv[2]));
    if (argc == 3 && strcmp(argv[1], "rename-file-cut") == 0)
        return rename_file_crash_cut_command(atoi(argv[2]));
    if (argc == 2 && strcmp(argv[1], "rename-recover") == 0)
        return rename_crash_recover_command();
    if (argc == 2 && strcmp(argv[1], "rename-empty-recover") == 0)
        return rename_empty_recover_command();
    if (argc == 2 && strcmp(argv[1], "rename-file-recover") == 0)
        return rename_file_crash_recover_command();
    if (argc == 2 && strcmp(argv[1], "rename-postcheck") == 0)
        return rename_crash_postcheck_command();
    fprintf(stderr, "usage: crashtest crash-cut N|crash-recover|crash-postcheck|rename-cut N|rename-recover|rename-postcheck|rename-file-cut N|rename-file-recover|namespace-cut OP N|namespace-recover OP\n");
    return 2;
}
