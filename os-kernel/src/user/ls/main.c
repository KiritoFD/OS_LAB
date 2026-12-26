#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static void print_entry(const char *name, const struct stat *st)
{
    printf("%-14s %x %lu %ld\n", name, st->st_mode, st->st_ino, st->st_size);
}

static int ls(const char *path)
{
    struct stat st;
    if (stat(path, &st) < 0) {
        fprintf(stderr, "ls: cannot stat %s\n", path);
        return 1;
    }
    if (!S_ISDIR(st.st_mode)) {
        const char *slash = strrchr(path, '/');
        print_entry(slash ? slash + 1 : path, &st);
        return 0;
    }

    DIR *dir = opendir(path);
    if (!dir) {
        fprintf(stderr, "ls: cannot open %s\n", path);
        return 1;
    }
    int failed = 0;
    for (;;) {
        errno = 0;
        struct dirent *de = readdir(dir);
        if (!de)
            break;
        if (fstatat(dirfd(dir), de->d_name, &st, 0) < 0) {
            fprintf(stderr, "ls: cannot stat %s/%s\n", path, de->d_name);
            failed = 1;
            continue;
        }
        print_entry(de->d_name, &st);
    }
    if (errno) {
        fprintf(stderr, "ls: cannot read %s\n", path);
        failed = 1;
    }
    closedir(dir);
    return failed;
}

int main(int argc, char *argv[])
{
    if (argc < 2)
        return ls(".");
    int failed = 0;
    for (int i = 1; i < argc; i++)
        failed |= ls(argv[i]);
    return failed;
}
