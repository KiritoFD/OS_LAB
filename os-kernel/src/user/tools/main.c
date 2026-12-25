#include <common/os_stats.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "../../fs/defines.h"

#define SYS_OS_STATS 501
#define SYS_OS_PROC_INFO 502

static const char *command_name(const char *path)
{
    const char *name = strrchr(path, '/');
    return name == NULL ? path : name + 1;
}

static int get_stats(struct os_stats_v1 *stats)
{
    memset(stats, 0, sizeof(*stats));
    if (syscall(SYS_OS_STATS, OS_STATS_VERSION, stats, sizeof(*stats)) < 0) {
        perror("os_stats");
        return -1;
    }
    return 0;
}

static int parse_int(const char *text, long *value)
{
    char *end;
    errno = 0;
    long parsed = strtol(text, &end, 10);
    if (errno != 0 || *text == 0 || *end != 0)
        return -1;
    *value = parsed;
    return 0;
}

static int tool_ps(void)
{
    puts("PID PPID STATE TICKS");
    for (int pid = 1; pid < 4096; pid++) {
        struct os_proc_info_v1 info = {0};
        if (syscall(SYS_OS_PROC_INFO, pid, &info) == 0)
            printf("%d %d %u %llu\n", info.pid, info.ppid, info.state,
                   (unsigned long long)info.run_ticks);
        else if (errno != ESRCH) {
            perror("os_proc_info");
            return 1;
        }
    }
    return 0;
}

static int tool_kill(int argc, char **argv)
{
    long pid;
    long sig = SIGTERM;
    if ((argc != 2 && argc != 3) || parse_int(argv[1], &pid) != 0 ||
        (argc == 3 && parse_int(argv[2], &sig) != 0)) {
        fprintf(stderr, "usage: kill PID [SIGNAL]\n");
        return 2;
    }
    if (kill((pid_t)pid, (int)sig) != 0) {
        perror("kill");
        return 1;
    }
    return 0;
}

static int tool_sleep(int argc, char **argv)
{
    long seconds;
    if (argc != 2 || parse_int(argv[1], &seconds) != 0 || seconds < 0 ||
        seconds > UINT32_MAX) {
        fprintf(stderr, "usage: sleep SECONDS\n");
        return 2;
    }
    struct timespec request = { .tv_sec = seconds, .tv_nsec = 0 };
    while (nanosleep(&request, &request) != 0) {
        if (errno != EINTR) {
            perror("nanosleep");
            return 1;
        }
    }
    return 0;
}

static int tool_free(void)
{
    struct os_stats_v1 s;
    if (get_stats(&s) != 0)
        return 1;
    printf("total: %llu pages (%llu MiB)\n",
           (unsigned long long)s.page_total,
           (unsigned long long)(s.page_total * 4 / 1024));
    printf("free:  %llu pages (%llu MiB)\n",
           (unsigned long long)s.page_free,
           (unsigned long long)(s.page_free * 4 / 1024));
    return 0;
}

static int tool_vmstat(void)
{
    struct os_stats_v2 s = {0};
    if (syscall(SYS_OS_STATS, OS_STATS_VERSION_2, &s, sizeof(s)) < 0) {
        perror("os_stats");
        return 1;
    }
    const struct os_stats_v1 *v1 = &s.v1;
    printf("pages: total=%llu free=%llu allocated-since-boot=%llu\n",
           (unsigned long long)v1->page_total,
           (unsigned long long)v1->page_free,
           (unsigned long long)s.physical_page_allocations);
    printf("page faults: translation=%llu permission=%llu cow=%llu zero=%llu file=%llu\n",
           (unsigned long long)v1->vm_translation_faults,
           (unsigned long long)v1->vm_permission_faults,
           (unsigned long long)v1->vm_cow_faults,
           (unsigned long long)v1->vm_zero_page_faults,
           (unsigned long long)v1->vm_file_faults);
    printf("mappings: %llu live, %llu shared pages\n",
           (unsigned long long)v1->vm_mappings_live,
           (unsigned long long)v1->vm_shared_pages_live);
    printf("processes: %llu live, %llu zombie, %llu forks, %llu exits\n",
           (unsigned long long)v1->processes_live,
           (unsigned long long)v1->processes_zombie,
           (unsigned long long)v1->process_forks,
           (unsigned long long)v1->process_exits);
    return 0;
}

static int tool_iostat(void)
{
    struct os_stats_v1 s;
    if (get_stats(&s) != 0)
        return 1;
    printf("block requests: %llu reads, %llu writes, %llu commits\n",
           (unsigned long long)s.block_reads,
           (unsigned long long)s.block_writes,
           (unsigned long long)s.log_commits);
    printf("virtio requests: %llu total, %llu reads, %llu writes\n",
           (unsigned long long)s.virtio_requests,
           (unsigned long long)s.virtio_read_requests,
           (unsigned long long)s.virtio_write_requests);
    printf("pipe bytes: %llu read, %llu written; waits=%llu\n",
           (unsigned long long)s.pipe_bytes_read,
           (unsigned long long)s.pipe_bytes_written,
           (unsigned long long)s.pipe_waits);
    printf("console bytes: %llu received, %llu transmitted\n",
           (unsigned long long)s.console_rx_bytes,
           (unsigned long long)s.console_tx_bytes);
    return 0;
}

static int tool_df(void)
{
    struct os_stats_v1 s;
    if (get_stats(&s) != 0)
        return 1;
    printf("blocks: %llu total, %llu free, block-size %lu\n",
           (unsigned long long)s.blocks_total,
           (unsigned long long)s.blocks_free, 512ul);
    printf("inodes: %llu total, %llu free\n",
           (unsigned long long)s.inodes_total,
           (unsigned long long)s.inodes_free);
    return 0;
}

static int tool_pwd(void)
{
    char names[64][FILE_NAME_MAX_LENGTH + 1];
    int depth = 0;
    for (;;) {
        int current = open(".", O_RDONLY);
        int parent = open("..", O_RDONLY);
        struct stat here, above;
        if (current < 0 || parent < 0 || fstat(current, &here) != 0 ||
            fstat(parent, &above) != 0) {
            perror("pwd");
            if (current >= 0)
                close(current);
            if (parent >= 0)
                close(parent);
            return 1;
        }
        if (here.st_ino == above.st_ino) {
            close(current);
            close(parent);
            break;
        }

        DirEntry entry;
        bool found = false;
        while (read(parent, &entry, sizeof(entry)) == sizeof(entry)) {
            if (entry.inode_no != here.st_ino || entry.inode_no == 0)
                continue;
            if (depth == (int)(sizeof(names) / sizeof(names[0]))) {
                fprintf(stderr, "pwd: path too deep\n");
                close(current);
                close(parent);
                return 1;
            }
            memcpy(names[depth], entry.name, FILE_NAME_MAX_LENGTH);
            names[depth][FILE_NAME_MAX_LENGTH] = 0;
            depth++;
            found = true;
            break;
        }
        close(current);
        close(parent);
        if (!found) {
            fprintf(stderr, "pwd: current directory has no parent entry\n");
            return 1;
        }
        if (chdir("..") != 0) {
            perror("pwd");
            return 1;
        }
    }

    char path[64 * (FILE_NAME_MAX_LENGTH + 1) + 2];
    size_t used = 0;
    path[used++] = '/';
    while (depth > 0) {
        const char *name = names[--depth];
        size_t length = strlen(name);
        if (used + length + (depth != 0) >= sizeof(path)) {
            fprintf(stderr, "pwd: path too long\n");
            return 1;
        }
        memcpy(path + used, name, length);
        used += length;
        if (depth != 0)
            path[used++] = '/';
    }
    path[used] = 0;
    puts(path);
    return 0;
}

static int tool_rm(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: rm FILE...\n");
        return 2;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        if (unlink(argv[i]) != 0) {
            perror(argv[i]);
            status = 1;
        }
    }
    return status;
}

static int tool_touch(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: touch FILE...\n");
        return 2;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_WRONLY | O_CREAT, 0666);
        if (fd < 0) {
            perror(argv[i]);
            status = 1;
        } else {
            close(fd);
        }
    }
    return status;
}

static int tool_wc(int argc, char **argv)
{
    bool lines_only = false, words_only = false, bytes_only = false;
    int arg = 1;
    while (arg < argc && argv[arg][0] == '-') {
        if (strcmp(argv[arg], "-l") == 0)
            lines_only = true;
        else if (strcmp(argv[arg], "-w") == 0)
            words_only = true;
        else if (strcmp(argv[arg], "-c") == 0)
            bytes_only = true;
        else {
            fprintf(stderr, "usage: wc [-l|-w|-c] [FILE]\n");
            return 2;
        }
        arg++;
    }
    if (arg + 1 < argc) {
        fprintf(stderr, "usage: wc [-l|-w|-c] [FILE]\n");
        return 2;
    }
    int fd = arg < argc ? open(argv[arg], O_RDONLY) : STDIN_FILENO;
    if (fd < 0) {
        perror(argv[arg]);
        return 1;
    }
    unsigned long long lines = 0, words = 0, bytes = 0;
    bool in_word = false;
    char buffer[512];
    ssize_t n;
    while ((n = read(fd, buffer, sizeof(buffer))) > 0) {
        bytes += (unsigned long long)n;
        for (ssize_t i = 0; i < n; i++) {
            unsigned char c = (unsigned char)buffer[i];
            if (c == '\n')
                lines++;
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
                c == '\v' || c == '\f')
                in_word = false;
            else if (!in_word) {
                words++;
                in_word = true;
            }
        }
    }
    if (n < 0) {
        perror("read");
        if (fd != STDIN_FILENO)
            close(fd);
        return 1;
    }
    if (fd != STDIN_FILENO)
        close(fd);
    if (lines_only)
        printf("%llu\n", lines);
    else if (words_only)
        printf("%llu\n", words);
    else if (bytes_only)
        printf("%llu\n", bytes);
    else
        printf("%llu %llu %llu\n", lines, words, bytes);
    return 0;
}

static int tool_mv(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: mv SOURCE DESTINATION\n");
        return 2;
    }
    if (rename(argv[1], argv[2]) != 0) {
        perror("mv");
        return 1;
    }
    return 0;
}

static int tool_ln(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: ln TARGET LINK_NAME\n");
        return 2;
    }
    if (link(argv[1], argv[2]) != 0) {
        perror("ln");
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *name = command_name(argv[0]);
    if (strcmp(name, "tools") == 0) {
        if (argc < 2) {
            fprintf(stderr, "usage: tools COMMAND [ARGS...]\n");
            return 2;
        }
        name = argv[1];
        argv++;
        argc--;
    }

    if (strcmp(name, "ps") == 0)
        return tool_ps();
    if (strcmp(name, "kill") == 0)
        return tool_kill(argc, argv);
    if (strcmp(name, "sleep") == 0)
        return tool_sleep(argc, argv);
    if (strcmp(name, "free") == 0)
        return tool_free();
    if (strcmp(name, "vmstat") == 0)
        return tool_vmstat();
    if (strcmp(name, "df") == 0)
        return tool_df();
    if (strcmp(name, "iostat") == 0)
        return tool_iostat();
    if (strcmp(name, "pwd") == 0)
        return tool_pwd();
    if (strcmp(name, "rm") == 0)
        return tool_rm(argc, argv);
    if (strcmp(name, "touch") == 0)
        return tool_touch(argc, argv);
    if (strcmp(name, "wc") == 0)
        return tool_wc(argc, argv);
    if (strcmp(name, "mv") == 0)
        return tool_mv(argc, argv);
    if (strcmp(name, "ln") == 0)
        return tool_ln(argc, argv);
    fprintf(stderr, "%s: command not found\n", name);
    return 127;
}
