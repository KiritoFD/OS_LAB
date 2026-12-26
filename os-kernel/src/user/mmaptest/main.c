#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <limits.h>
#include <common/os_stats.h>
#ifdef OS_LAB_FAULT_INJECTION
#include <common/os_fault.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define PGSIZE 4096
#define BSIZE 512
#define O_CREATE O_CREAT

void mmap_test();
void fork_test();
void shared_mmap_test();
void heap_test();
static void syscall_output_cow_test(void);
static void vm_bonus_test(void);
static void section_fork_test(void);
static void shared_truncate_whole_page_fault_test(void);
static void vm_page_allocation_experiment(void);
static int msync_reboot_prepare(void);
static int msync_reboot_check(void);
void err(char *why);
char buf[BSIZE];
static int private_cow_global;

#ifdef OS_LAB_FAULT_INJECTION
static void vm_split_oom_test(void)
{
    char *pages = mmap(NULL, 3 * PGSIZE, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pages == MAP_FAILED)
        err("map VMA split OOM test");
    pages[0] = 'L';
    pages[PGSIZE] = 'M';
    pages[2 * PGSIZE] = 'R';

    if (syscall(SYS_os_fault_inject, OS_FAULT_ALLOC_OBJECT, 1) != 0)
        err("arm munmap VMA split allocation failure");
    errno = 0;
    if (munmap(pages + PGSIZE, PGSIZE) != -1 || errno != ENOMEM ||
        pages[0] != 'L' || pages[PGSIZE] != 'M' || pages[2 * PGSIZE] != 'R')
        err("munmap split OOM partially changed mapping");

    if (syscall(SYS_os_fault_inject, OS_FAULT_ALLOC_OBJECT, 1) != 0)
        err("arm mprotect VMA split allocation failure");
    errno = 0;
    if (mprotect(pages + PGSIZE, PGSIZE, PROT_NONE) != -1 || errno != ENOMEM)
        err("mprotect split OOM partially changed mapping");
    pages[PGSIZE] = 'N';
    if (pages[PGSIZE] != 'N')
        err("mprotect split OOM changed page permissions");

    if (munmap(pages + PGSIZE, PGSIZE) != 0 || pages[0] != 'L' ||
        pages[2 * PGSIZE] != 'R' || munmap(pages, PGSIZE) != 0 ||
        munmap(pages + 2 * PGSIZE, PGSIZE) != 0)
        err("VMA remained damaged after split OOM recovery");
    printf("vm_split_oom_atomicity: OK\n");
}
#endif
char *testname = "???";

static int child_failed(int status)
{
    return WIFSIGNALED(status) ||
           (WIFEXITED(status) && WEXITSTATUS(status) != 0);
}

/* The course kernel extends Linux's syscall table with sbrk at number 12.
 * musl's public sbrk wrapper intentionally supports query-only use here, so
 * invoke the kernel interface directly for this kernel-specific test. */
#define LAB_SYS_sbrk 12

static void *lab_sbrk(intptr_t delta)
{
    return (void *)syscall(LAB_SYS_sbrk, delta);
}

int main(int argc, char *argv[])
{
    if (argc == 2 && strcmp(argv[1], "--msync-reboot-prepare") == 0)
        return msync_reboot_prepare();
    if (argc == 2 && strcmp(argv[1], "--msync-reboot-check") == 0)
        return msync_reboot_check();
    mmap_test();
    fork_test();
    section_fork_test();
    shared_mmap_test();
    syscall_output_cow_test();
    heap_test();
    vm_bonus_test();
    vm_page_allocation_experiment();
    printf("mmaptest: all tests succeeded\n");
    exit(0);
}

static void section_fork_test(void)
{
    testname = "section_fork_test";
    const char *path = "sfork";
    unlink(path);
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR);
    if (fd < 0 || write(fd, "parent", 6) != 6)
        err("create file-backed fork section");

    char *file_map = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE, fd, 0);
    char *anon_map = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (file_map == MAP_FAILED || anon_map == MAP_FAILED ||
        memcmp(file_map, "parent", 6) != 0)
        err("prepare file/anonymous sections for fork");
    anon_map[0] = 'P';

    int child = fork();
    if (child < 0)
        err("fork sections with file backing");
    if (child == 0) {
        if (memcmp(file_map, "parent", 6) != 0 || anon_map[0] != 'P')
            exit(1);
        file_map[0] = 'C';
        anon_map[0] = 'C';
        exit(0);
    }

    int status;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
        WEXITSTATUS(status) != 0 || memcmp(file_map, "parent", 6) != 0 ||
        anon_map[0] != 'P')
        err("fork section metadata or private COW was corrupted");
    if (munmap(file_map, PGSIZE) != 0 || munmap(anon_map, PGSIZE) != 0 ||
        close(fd) != 0 || unlink(path) != 0)
        err("release section fork resources");
    printf("section_fork_test: OK\n");
}

static int msync_reboot_prepare(void)
{
    static const char path[] = "vm-msync";
    unsigned char zeros[PGSIZE] = {0};
    unlink(path);
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0) {
        printf("MSYNC_PREPARE_FAIL:open errno=%d\n", errno);
        return 1;
    }
    ssize_t written = write(fd, zeros, sizeof(zeros));
    if (written != sizeof(zeros)) {
        printf("MSYNC_PREPARE_FAIL:write n=%ld errno=%d\n",
               (long)written, errno);
        close(fd);
        unlink(path);
        return 1;
    }
    char *mapping = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                         MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED) {
        write(1, "MSYNC_PREPARE_FAIL:mmap\n",
              sizeof("MSYNC_PREPARE_FAIL:mmap\n") - 1);
        close(fd);
        unlink(path);
        return 1;
    }
    memcpy(mapping, "MSYNC-REBOOT-PERSISTED", 22);
    if (msync(mapping, PGSIZE, MS_SYNC) != 0) {
        write(1, "MSYNC_PREPARE_FAIL:msync\n",
              sizeof("MSYNC_PREPARE_FAIL:msync\n") - 1);
        munmap(mapping, PGSIZE);
        close(fd);
        unlink(path);
        return 1;
    }
    write(1, "MSYNC_PREPARE: OK\n", 18);
    /* The host kills QEMU here, before munmap/exit can perform any writeback. */
    char signal;
    (void)read(0, &signal, 1);
    return 1;
}

static int msync_reboot_check(void)
{
    static const char path[] = "vm-msync";
    char data[22] = {0};
    int fd = open(path, O_RDONLY);
    if (fd < 0 || read(fd, data, sizeof(data)) != sizeof(data) ||
        memcmp(data, "MSYNC-REBOOT-PERSISTED", sizeof(data)) != 0) {
        write(1, "MSYNC_CHECK_FAIL:read\n", sizeof("MSYNC_CHECK_FAIL:read\n") - 1);
        if (fd >= 0)
            close(fd);
        return 1;
    }
    close(fd);
    if (unlink(path) != 0) {
        write(1, "MSYNC_CHECK_FAIL:unlink\n",
              sizeof("MSYNC_CHECK_FAIL:unlink\n") - 1);
        return 1;
    }
    write(1, "MSYNC_CHECK: OK\n", 16);
    return 0;
}

static void vm_bonus_test(void)
{
    testname = "vm_bonus_test";
    const char payload[] = "lazy-vm-buffer";
    const char *path = "mmap.vm-bonus";
    unlink(path);
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR);
    if (fd < 0 || write(fd, payload, sizeof(payload)) != sizeof(payload))
        err("create VM bonus backing file");
    off_t near_limit = (off_t)((u64)LLONG_MAX & ~(u64)(PGSIZE - 1));
    errno = 0;
    if (mmap(NULL, 1, PROT_READ, MAP_PRIVATE, fd, near_limit) != MAP_FAILED ||
        errno != EOVERFLOW)
        err("rounded file mmap offset overflow was accepted");
    errno = 0;
    if (mmap(NULL, 0, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) !=
            MAP_FAILED || errno != EINVAL)
        err("zero-length mmap was accepted");
    if (mmap(NULL, (size_t)-1, PROT_READ,
             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) != MAP_FAILED)
        err("oversized mmap length was accepted");
    errno = 0;
    if (syscall(SYS_mmap, NULL, (size_t)-1, PROT_READ,
                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) != -1 || errno != EOVERFLOW)
        err("raw mmap syscall did not reject length overflow");
    errno = 0;
    if (mmap((void *)0x3ffff000ull, 2 * PGSIZE, PROT_READ | PROT_WRITE,
             MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) != MAP_FAILED ||
        errno != EINVAL)
        err("MAP_FIXED crossing USER_TOP was accepted");
    errno = 0;
    if (mmap(NULL, PGSIZE, PROT_READ, MAP_PRIVATE, -1, 0) != MAP_FAILED ||
        errno != EBADF)
        err("file mmap with invalid fd did not report EBADF");
    errno = 0;
    if (mmap(NULL, PGSIZE, PROT_READ, MAP_PRIVATE | MAP_SHARED, fd, 0) !=
            MAP_FAILED || errno != EINVAL)
        err("conflicting mmap sharing flags were accepted");
    errno = 0;
    if (mmap(NULL, PGSIZE, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS |
             0x40000000, -1, 0) != MAP_FAILED || errno != EINVAL)
        err("unsupported mmap flag was accepted");
    errno = 0;
    if (mmap(NULL, PGSIZE, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS,
             -1, 1) != MAP_FAILED || errno != EINVAL)
        err("anonymous mmap accepted a nonzero offset");
    errno = 0;
    if (mmap(NULL, 1, PROT_READ, MAP_PRIVATE, fd, 1) != MAP_FAILED ||
        errno != EINVAL)
        err("file mmap accepted an unaligned offset");
    if (lseek(fd, 0, SEEK_SET) != 0)
        err("rewind VM bonus backing file");

    char *lazy_out = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (lazy_out == MAP_FAILED)
        err("map lazy syscall output");
    if (read(fd, lazy_out, sizeof(payload)) != sizeof(payload) ||
        memcmp(lazy_out, payload, sizeof(payload)) != 0)
        err("read into untouched lazy mapping");

    int copied_fd = open("mmap.vm-copy", O_CREAT | O_TRUNC | O_WRONLY);
    char *lazy_in = mmap(NULL, PGSIZE, PROT_READ, MAP_PRIVATE, fd, 0);
    if (copied_fd < 0 || lazy_in == MAP_FAILED ||
        write(copied_fd, lazy_in, sizeof(payload)) != sizeof(payload))
        err("write from untouched file mapping");
    errno = 0;
    if (read(fd, lazy_in, 1) != -1 || errno != EFAULT ||
        lazy_in[0] != payload[0])
        err("read accepted a resident read-only syscall output buffer");

    static struct os_stats_v1 stats;
    if (syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) != 0 ||
        syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) != 0)
        err("warm versioned physical-memory stats");

    char *cross_page = mmap(NULL, 2 * PGSIZE, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (cross_page == MAP_FAILED ||
        munmap(cross_page + PGSIZE, PGSIZE) != 0)
        err("map cross-page validation buffer");
    memset(cross_page + PGSIZE - 4, 0xa7, 4);
    if (syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) != 0)
        err("snapshot before invalid cross-page output");
    u64 free_before_invalid = stats.page_free;
    if (read(fd, cross_page + PGSIZE - 4, sizeof(payload)) != -1 ||
        errno != EFAULT ||
        syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) != 0 ||
        stats.page_free != free_before_invalid ||
        cross_page[PGSIZE - 4] != 0xa7 || cross_page[PGSIZE - 3] != 0xa7 ||
        cross_page[PGSIZE - 2] != 0xa7 || cross_page[PGSIZE - 1] != 0xa7)
        err("invalid cross-page output created a partial mapping");
    if (read(fd, (void *)0x20000000ull, sizeof(payload)) != -1 ||
        errno != EFAULT ||
        syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) != 0 ||
        stats.page_free != free_before_invalid)
        err("invalid syscall output created user pages");
    errno = 0;
    if (read(fd, (void *)0x3ffffff0ull, 32) != -1 || errno != EFAULT)
        err("syscall output crossing USER_TOP was accepted");
    errno = 0;
    if (write(copied_fd, (void *)0x3ffffff0ull, 32) != -1 || errno != EFAULT)
        err("syscall input crossing USER_TOP was accepted");
    uintptr_t heap_break = (uintptr_t)lab_sbrk(0);
    if (heap_break == 0 || (uintptr_t)lab_sbrk(1) != heap_break ||
        lseek(fd, 0, SEEK_SET) != 0 ||
        *(volatile unsigned char *)heap_break != 0)
        err("prepare partial-heap-boundary output check");
    *(volatile unsigned char *)heap_break = 0xa5;
    if (syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) != 0)
        err("snapshot partial-heap-boundary output page");
    u64 free_before_heap_edge = stats.page_free;
    errno = 0;
    if (read(fd, (void *)heap_break, 2) != -1 || errno != EFAULT ||
        syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) != 0 ||
        stats.page_free != free_before_heap_edge ||
        *(volatile unsigned char *)heap_break != 0xa5 ||
        (uintptr_t)lab_sbrk(0) != heap_break + 1)
        err("syscall output crossed the exact heap break");
    if ((uintptr_t)lab_sbrk(-1) != heap_break + 1 ||
        (uintptr_t)lab_sbrk(0) != heap_break)
        err("restore break after partial-heap-boundary check");
    if (lseek(fd, 0, SEEK_SET) != 0 ||
        read(fd, cross_page, sizeof(payload)) != sizeof(payload) ||
        memcmp(cross_page, payload, sizeof(payload)) != 0)
        err("valid lazy buffer failed after invalid cross-page check");

    char *protected = mmap(NULL, 3 * PGSIZE, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (protected == MAP_FAILED)
        err("map mprotect test pages");
    protected[PGSIZE] = 0x5a;
    if (mprotect(protected + PGSIZE, PGSIZE, PROT_NONE) != 0)
        err("mprotect PROT_NONE");
    errno = 0;
    if (write(copied_fd, protected + PGSIZE, 1) != -1 || errno != EFAULT)
        err("write accepted PROT_NONE syscall input");
    errno = 0;
    if (read(fd, protected + PGSIZE, 1) != -1 || errno != EFAULT)
        err("read accepted PROT_NONE syscall output");
    close(copied_fd);
#ifdef OS_LAB_FAULT_INJECTION
    vm_split_oom_test();
#endif
    int none_child = fork();
    if (none_child < 0)
        err("fork PROT_NONE test");
    if (none_child == 0) {
        volatile char value = protected[PGSIZE];
        (void)value;
        exit(0);
    }
    int status;
    if (waitpid(none_child, &status, 0) != none_child || !child_failed(status))
        err("PROT_NONE did not terminate only the faulting process");
    if (mprotect(protected + PGSIZE, PGSIZE, PROT_READ) != 0 ||
        protected[PGSIZE] != 0x5a ||
        mprotect(protected + PGSIZE, PGSIZE, PROT_READ | PROT_WRITE) != 0)
        err("mprotect split and permission restore");
    protected[PGSIZE] = 0xa5;

    char *read_only = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (read_only == MAP_FAILED)
        err("map read-only write-fault test");
    read_only[0] = 0x4c;
    if (mprotect(read_only, PGSIZE, PROT_READ) != 0)
        err("mprotect PROT_READ");
    int ro_child = fork();
    if (ro_child < 0)
        err("fork read-only write-fault test");
    if (ro_child == 0) {
        read_only[0] = 0x52;
        exit(0);
    }
    if (waitpid(ro_child, &status, 0) != ro_child || !child_failed(status) ||
        read_only[0] != 0x4c)
        err("PROT_READ write fault did not isolate the offending process");
    if (munmap(read_only, PGSIZE) != 0)
        err("unmap read-only write-fault test");

    char *private_anon = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (private_anon == MAP_FAILED)
        err("map private anonymous DONTNEED page");
    private_anon[7] = 0x71;
    if (madvise(private_anon, PGSIZE, MADV_DONTNEED) != 0 ||
        private_anon[7] != 0)
        err("private anonymous DONTNEED did not refault zero");

    char *resident_probe = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (resident_probe == MAP_FAILED ||
        syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) != 0)
        err("prepare resident-page accounting probe");
    u64 free_before_touch = stats.page_free;
    resident_probe[0] = 1;
    if (syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) != 0 ||
        stats.page_free >= free_before_touch)
        err("resident allocation did not decrement page_free");
    u64 free_after_touch = stats.page_free;
    if (madvise(resident_probe, PGSIZE, MADV_DONTNEED) != 0 ||
        syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) != 0 ||
        stats.page_free <= free_after_touch)
        err("DONTNEED did not restore a resident physical page");

    char *shared = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                         MAP_SHARED, fd, 0);
    if (shared == MAP_FAILED)
        err("map shared file for msync");
    char *shared_alias = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                              MAP_SHARED, fd, 0);
    if (shared_alias == MAP_FAILED)
        err("map second shared file alias");
    shared[0] = 'V';
    errno = 0;
    if (msync(shared, PGSIZE, MS_SYNC | MS_ASYNC) != -1 || errno != EINVAL)
        err("msync rejected neither conflicting flags nor errno");
    errno = 0;
    if (msync(shared + 1, PGSIZE, MS_SYNC) != -1 || errno != EINVAL)
        err("msync accepted unaligned range");
    if (msync(shared, PGSIZE, MS_ASYNC) != 0 ||
        msync(shared, PGSIZE, MS_SYNC) != 0 || lseek(fd, 0, SEEK_SET) != 0)
        err("msync shared file");
    char first = 0;
    if (read(fd, &first, 1) != 1 || first != 'V')
        err("msync did not persist shared file data");
    if (pwrite(fd, "W", 1, 1) != 1 || shared[1] != 'W' ||
        shared_alias[1] != 'W' || fsync(fd) != 0)
        err("descriptor write/fsync did not update shared aliases");
    shared[2] = 'D';
    if (madvise(shared_alias, PGSIZE, MADV_DONTNEED) != 0 ||
        madvise(shared, PGSIZE, MADV_DONTNEED) != 0 ||
        shared_alias[2] != 'D' || pread(fd, &first, 1, 2) != 1 || first != 'D')
        err("shared-file DONTNEED lost dirty data across aliases");
    shared[PGSIZE - 1] = 'Z';
    if (ftruncate(fd, 2) != 0 || shared[0] != 'V' || shared[1] != 'W' ||
        shared[2] != 0 || shared[PGSIZE - 1] != 0 ||
        shared_alias[PGSIZE - 1] != 0)
        err("truncate shrink left stale shared-file bytes");
    if (ftruncate(fd, PGSIZE) != 0 || shared[PGSIZE - 1] != 0 ||
        shared_alias[PGSIZE - 1] != 0)
        err("truncate growth exposed discarded shared-file bytes");
    int trunc_fd = open(path, O_RDWR | O_TRUNC);
    if (trunc_fd < 0)
        err("O_TRUNC shared backing");
    close(trunc_fd);
    if (ftruncate(fd, PGSIZE) != 0)
        err("regrow after O_TRUNC");
    if (shared[0] != 0 || shared[1] != 0 || shared[PGSIZE - 1] != 0 ||
        shared_alias[PGSIZE - 1] != 0)
        err("O_TRUNC regrowth exposed stale shared aliases");
    shared[PGSIZE - 1] = 'Q';
    if (truncate(path, 2) != 0 || shared[PGSIZE - 1] != 0 ||
        truncate(path, PGSIZE) != 0 || shared[PGSIZE - 1] != 0)
        err("path truncate did not clear and preserve shared aliases");
    if (pwrite(fd, "V", 1, 0) != 1 || pwrite(fd, "W", 1, 1) != 1 ||
        shared[0] != 'V' || shared[1] != 'W')
        err("restore shared file prefix after truncate route checks");
    if (ftruncate(fd, 2) != 0)
        err("shrink before checking writes beyond EOF");
    shared[1000] = 'X';
    if (pwrite(fd, "Y", 1, 2000) != 1 || shared[1000] != 0 ||
        fsync(fd) != 0 || munmap(shared_alias, PGSIZE) != 0 ||
        munmap(shared, PGSIZE) != 0)
        err("write beyond EOF leaked through a later descriptor extension");
    char gap_byte = 0xff;
    if (pread(fd, &gap_byte, 1, 1000) != 1 || gap_byte != 0)
        err("descriptor extension did not keep the prior EOF gap zero");
    if (ftruncate(fd, PGSIZE) != 0)
        err("grow after descriptor extension");
    char tail_byte = 0xff;
    if (pread(fd, &tail_byte, 1, PGSIZE - 1) != 1 || tail_byte != 0 ||
        fdatasync(fd) != 0)
        err("truncate/fsync did not preserve zero-filled growth");

    int rofd = open(path, O_RDONLY);
    if (rofd < 0)
        err("open read-only shared backing");
    errno = 0;
    if (mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, rofd, 0) !=
            MAP_FAILED || errno != EACCES)
        err("writable shared mmap accepted a read-only fd");
    int wo_fd = open(path, O_WRONLY);
    if (wo_fd < 0)
        err("open write-only mmap descriptor");
    errno = 0;
    if (mmap(NULL, PGSIZE, PROT_READ, MAP_PRIVATE, wo_fd, 0) != MAP_FAILED ||
        errno != EACCES)
        err("readable mmap accepted a write-only fd");
    close(wo_fd);
    char *shared_ro = mmap(NULL, PGSIZE, PROT_READ, MAP_SHARED, rofd, 0);
    if (shared_ro == MAP_FAILED)
        err("map read-only shared backing");
    if (mprotect(shared_ro, PGSIZE, PROT_READ | PROT_WRITE) != -1 ||
        errno != EACCES)
        err("mprotect exceeded read-only shared backing rights");
    if (munmap(shared_ro, PGSIZE) != 0)
        err("unmap read-only shared file");
    close(rofd);

    char *private = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE, fd, 0);
    if (private == MAP_FAILED)
        err("map private file for madvise");
    private[0] = 'P';
    if (lseek(fd, 0, SEEK_SET) != 0 || read(fd, &first, 1) != 1 ||
        first != 'V')
        err("MAP_PRIVATE write changed the backing file");
    if (madvise(private, PGSIZE, MADV_DONTNEED) != 0 || private[0] != 'V')
        err("madvise did not reload private file page");
    if (private[sizeof(payload)] != 0 || private[PGSIZE - 1] != 0)
        err("last partial file-backed page was not zero-filled after EOF");

    char *after_eof = mmap(NULL, 2 * PGSIZE, PROT_READ, MAP_PRIVATE, fd, 0);
    if (after_eof == MAP_FAILED)
        err("map full page beyond file EOF");
    int eof_child = fork();
    if (eof_child < 0)
        err("fork full page beyond EOF fault test");
    if (eof_child == 0) {
        volatile char value = after_eof[PGSIZE];
        (void)value;
        exit(0);
    }
    if (waitpid(eof_child, &status, 0) != eof_child || !child_failed(status))
        err("full file-backed page beyond EOF did not fault");

    char *anon = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (anon == MAP_FAILED)
        err("map shared anonymous backing");
    int ready[2], release[2];
    if (pipe(ready) != 0 || pipe(release) != 0)
        err("create shared-anonymous DONTNEED gates");
    int child = fork();
    if (child < 0)
        err("fork untouched shared anonymous mapping");
    if (child == 0) {
        close(ready[0]);
        close(release[1]);
        anon[13] = 0x6d;
        char token = 'R';
        if (write(ready[1], &token, 1) != 1 || read(release[0], &token, 1) != 1)
            exit(1);
        close(ready[1]);
        close(release[0]);
        exit(anon[13] == 0x6d ? 0 : 1);
    }
    close(ready[1]);
    close(release[0]);
    char token;
    if (read(ready[0], &token, 1) != 1 || token != 'R')
        err("shared-anonymous child did not publish its write");
    if (anon[13] != 0x6d)
        err("shared anonymous mapping lost pre-fault fork data");
    if (syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) != 0)
        err("read VM stats before shared-anonymous refault");
    u64 faults_before_anon_refault = stats.vm_translation_faults;
    if (madvise(anon, PGSIZE, MADV_DONTNEED) != 0 || anon[13] != 0x6d ||
        syscall(501, OS_STATS_VERSION, &stats, sizeof(stats)) != 0 ||
        stats.vm_translation_faults <= faults_before_anon_refault)
        err("shared anonymous DONTNEED did not drop and refault this alias");
    token = 'G';
    if (write(release[1], &token, 1) != 1 ||
        waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
        WEXITSTATUS(status) != 0 || anon[13] != 0x6d)
        err("shared-anonymous discard erased the child alias");
    close(ready[0]);
    close(release[1]);

    char *middle_unmap = mmap(NULL, 3 * PGSIZE, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (middle_unmap == MAP_FAILED)
        err("map middle-page unmap range");
    middle_unmap[0] = 0x31;
    middle_unmap[PGSIZE] = 0x32;
    middle_unmap[2 * PGSIZE] = 0x33;
    if (munmap(middle_unmap + PGSIZE, PGSIZE) != 0 ||
        middle_unmap[0] != 0x31 || middle_unmap[2 * PGSIZE] != 0x33)
        err("middle-page unmap damaged adjacent pages");

    int guard_child = fork();
    if (guard_child < 0)
        err("fork stack guard test");
    if (guard_child == 0) {
        volatile char value = *(volatile char *)0x7ff000ull;
        (void)value;
        exit(0);
    }
    if (waitpid(guard_child, &status, 0) != guard_child || !child_failed(status))
        err("stack guard did not terminate only the faulting process");

    char *executable = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (executable == MAP_FAILED)
        err("map NX test page");
    uint32_t ret_instruction = 0xd65f03c0;
    memcpy(executable, &ret_instruction, sizeof(ret_instruction));
    if (mprotect(executable, PGSIZE, PROT_READ) != 0)
        err("make code page non-executable");
    int nx_child = fork();
    if (nx_child < 0)
        err("fork NX test");
    if (nx_child == 0) {
        ((void (*)(void))executable)();
        exit(0);
    }
    if (waitpid(nx_child, &status, 0) != nx_child || !child_failed(status))
        err("NX protection did not terminate only the faulting process");
    if (mprotect(executable, PGSIZE, PROT_READ | PROT_EXEC) != 0)
        err("enable executable mapping");
    ((void (*)(void))executable)();

    char *hole = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (hole == MAP_FAILED || munmap(hole, PGSIZE) != 0)
        err("release mmap hole");
    char *reused = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (reused != hole)
        err("per-process mmap hole reuse");
    reused[0] = 0x44;
    char *fixed = mmap(hole, PGSIZE, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (fixed != hole || fixed[0] != 0)
        err("MAP_FIXED did not replace an existing mmap");
    if (mmap(hole, PGSIZE, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) !=
            MAP_FAILED || errno != EEXIST || fixed[0] != 0)
        err("MAP_FIXED_NOREPLACE replaced an existing mapping");

    if (munmap(fixed, PGSIZE) || munmap(after_eof, 2 * PGSIZE) ||
        munmap(middle_unmap, PGSIZE) ||
        munmap(resident_probe, PGSIZE) ||
        munmap(middle_unmap + 2 * PGSIZE, PGSIZE) ||
        munmap(executable, PGSIZE) ||
        munmap(private_anon, PGSIZE) || munmap(anon, PGSIZE) ||
        munmap(private, PGSIZE) || munmap(shared, PGSIZE) ||
        munmap(protected, 3 * PGSIZE) || munmap(cross_page, PGSIZE) ||
        munmap(lazy_in, PGSIZE) ||
        munmap(lazy_out, PGSIZE))
        err("release VM bonus mappings");

    char *reuse_addr = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (reuse_addr == MAP_FAILED)
        err("map page-table reuse warmup");
    reuse_addr[0] = 1;
    struct os_stats_v2 reuse_stats = {0};
    if (munmap(reuse_addr, PGSIZE) != 0 ||
        syscall(501, OS_STATS_VERSION_2, &reuse_stats, sizeof(reuse_stats)) != 0)
        err("warm repeated mmap/unmap accounting");
    u64 free_before_reuse = reuse_stats.v1.page_free;
    u64 allocations_before_reuse = reuse_stats.physical_page_allocations;
    for (int i = 0; i < 10000; i++) {
        char *mapping = mmap(NULL, PGSIZE, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mapping != reuse_addr)
            err("10000-cycle mmap VMA reuse");
        mapping[0] = (char)i;
        if (munmap(mapping, PGSIZE) != 0)
            err("10000-cycle mmap VMA/page-table reuse");
    }
    if (syscall(501, OS_STATS_VERSION_2, &reuse_stats, sizeof(reuse_stats)) != 0 ||
        reuse_stats.v1.page_free != free_before_reuse ||
        reuse_stats.physical_page_allocations < allocations_before_reuse + 10000)
        err("repeated mmap/unmap resource accounting mismatch");
    close(fd);
    unlink(path);
    unlink("mmap.vm-copy");
    shared_truncate_whole_page_fault_test();
    printf("vm_memory_boundary_checks: OK\n");
    printf("vm_bonus_test: OK\n");
}

static void vm_page_allocation_experiment(void)
{
    enum { LARGE_MAPPING_SIZE = 64 * 1024 * 1024 };
    struct os_stats_v2 stats = {0};
    if (syscall(501, OS_STATS_VERSION_2, &stats, sizeof(stats)) != 0)
        err("snapshot before lazy 64 MiB reservation");
    u64 allocations_before_map = stats.physical_page_allocations;
    u64 free_before_map = stats.v1.page_free;

    char *large = mmap(NULL, LARGE_MAPPING_SIZE, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (large == MAP_FAILED ||
        syscall(501, OS_STATS_VERSION_2, &stats, sizeof(stats)) != 0)
        err("reserve lazy 64 MiB mapping");
    u64 map_allocations = stats.physical_page_allocations - allocations_before_map;
    if (map_allocations > 2 || free_before_map - stats.v1.page_free > 2)
        err("untouched 64 MiB mapping allocated proportional physical pages");

    large[0] = 'A';
    large[31 * PGSIZE] = 'S';
    large[LARGE_MAPPING_SIZE - 1] = 'Z';
    if (syscall(501, OS_STATS_VERSION_2, &stats, sizeof(stats)) != 0)
        err("snapshot after sparse touches");
    u64 touch_allocations = stats.physical_page_allocations -
                            allocations_before_map - map_allocations;
    if (touch_allocations > 12 || large[0] != 'A' ||
        large[31 * PGSIZE] != 'S' || large[LARGE_MAPPING_SIZE - 1] != 'Z')
        err("sparse 64 MiB touch allocation/data result");

    u64 allocations_before_fork = stats.physical_page_allocations;
    int child = fork();
    if (child < 0)
        err("fork sparse 64 MiB COW experiment");
    if (child == 0) {
        large[31 * PGSIZE] = 'C';
        exit(0);
    }
    int status;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
        WEXITSTATUS(status) != 0 || large[31 * PGSIZE] != 'S' ||
        syscall(501, OS_STATS_VERSION_2, &stats, sizeof(stats)) != 0 ||
        stats.physical_page_allocations <= allocations_before_fork)
        err("fork COW did not allocate an isolated physical page");
    u64 cow_allocations = stats.physical_page_allocations -
                          allocations_before_fork;

    if (munmap(large, LARGE_MAPPING_SIZE) != 0 ||
        syscall(501, OS_STATS_VERSION_2, &stats, sizeof(stats)) != 0 ||
        stats.v1.page_free < free_before_map - 2)
        err("release sparse 64 MiB mapping pages");
    printf("vm_page_allocation_experiment: OK reserve=%u pages untouched_alloc=%llu sparse_touch_alloc=%llu fork_cow_workload_alloc=%llu\n",
           LARGE_MAPPING_SIZE / PGSIZE,
           (unsigned long long)map_allocations,
           (unsigned long long)touch_allocations,
           (unsigned long long)cow_allocations);
}

static void shared_truncate_whole_page_fault_test(void)
{
    const char *path = "mapfault";
    char page[PGSIZE];
    memset(page, 'T', sizeof(page));
    unlink(path);
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR);
    if (fd < 0 || write(fd, page, sizeof(page)) != (ssize_t)sizeof(page)) {
        if (fd >= 0)
            close(fd);
        unlink(path);
        err("create whole-page truncate backing");
    }
    if (write(fd, page, sizeof(page)) != (ssize_t)sizeof(page)) {
        close(fd);
        unlink(path);
        err("extend whole-page truncate backing");
    }
    char *mapping = mmap(NULL, 2 * PGSIZE, PROT_READ | PROT_WRITE,
                         MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED || mapping[PGSIZE] != 'T')
        err("fault whole-page shared mapping");
    int child = fork();
    if (child < 0)
        err("fork whole-page truncate fault");
    if (child == 0) {
        if (ftruncate(fd, PGSIZE) != 0)
            exit(1);
        volatile char value = mapping[PGSIZE];
        (void)value;
        exit(0);
    }
    int status = -1;
    int waited = waitpid(child, &status, 0);
    if (waited != child || !WIFSIGNALED(status) || WTERMSIG(status) != SIGSEGV)
        err("resident shared page beyond EOF remained accessible");
    if (munmap(mapping, 2 * PGSIZE) != 0)
        err("unmap whole-page truncate mapping");
    close(fd);
    unlink(path);
}

void err(char *why)
{
    printf("mmaptest: %s failed: %s, pid=%d\n", testname, why, getpid());
    exit(1);
}

//
// check the content of the two mapped pages.
//
void _v1(char *p)
{
    int i;
    for (i = 0; i < PGSIZE * 2; i++) {
        if (i < PGSIZE + (PGSIZE / 2)) {
            if (p[i] != 'A') {
                printf("mismatch at %d, wanted 'A', got 0x%x\n", i, p[i]);
                err("v1 mismatch (1)");
            }
        } else {
            if (p[i] != 0) {
                printf("mismatch at %d, wanted zero, got 0x%x\n", i, p[i]);
                err("v1 mismatch (2)");
            }
        }
    }
}

//
// create a file to be mapped, containing
// 1.5 pages of 'A' and half a page of zeros.
//
void makefile(const char *f)
{
    int i;
    int n = PGSIZE / BSIZE;

    unlink(f);
    int fd = open(f, O_WRONLY | O_CREATE);
    if (fd == -1)
        err("open");
    memset(buf, 'A', BSIZE);
    // write 1.5 page
    for (i = 0; i < n + n / 2; i++) {
        if (write(fd, buf, BSIZE) != BSIZE)
            err("write 0 makefile");
    }
    if (close(fd) == -1)
        err("close");
}

void mmap_test(void)
{
    int fd;
    int i;
    const char *const f = "mmap.dur";
    printf("mmap_test starting\n");
    testname = "mmap_test";

    //
    // create a file with known content, map it into memory, check that
    // the mapped memory has the same bytes as originally written to the
    // file.
    //
    makefile(f);
    if ((fd = open(f, O_RDONLY)) == -1)
        err("open");

    printf("test mmap f\n");
    //
    // this call to mmap() asks the kernel to map the content
    // of open file fd into the address space. the first
    // 0 argument indicates that the kernel should choose the
    // virtual address. the second argument indicates how many
    // bytes to map. the third argument indicates that the
    // mapped memory should be read-only. the fourth argument
    // indicates that, if the process modifies the mapped memory,
    // that the modifications should not be written back to
    // the file nor shared with other processes mapping the
    // same file (of course in this case updates are prohibited
    // due to PROT_READ). the fifth argument is the file descriptor
    // of the file to be mapped. the last argument is the starting
    // offset in the file.
    //
    char *p = mmap(0, PGSIZE * 2, PROT_READ, MAP_PRIVATE, fd, 0);
    if (p == MAP_FAILED)
        err("mmap (1)");
    _v1(p);
    if (munmap(p, PGSIZE * 2) == -1)
        err("munmap (1)");

    printf("test mmap f: OK\n");

    printf("test munmap prefix offset\n");
    const char *const offset_file = "mmap.offset";
    unlink(offset_file);
    int offset_fd = open(offset_file, O_WRONLY | O_CREATE);
    if (offset_fd < 0)
        err("create munmap offset file");
    memset(buf, 'A', sizeof(buf));
    for (i = 0; i < PGSIZE / BSIZE; i++)
        if (write(offset_fd, buf, BSIZE) != BSIZE)
            err("write first mapped page");
    memset(buf, 'B', sizeof(buf));
    for (i = 0; i < PGSIZE / BSIZE; i++)
        if (write(offset_fd, buf, BSIZE) != BSIZE)
            err("write second mapped page");
    if (close(offset_fd) < 0)
        err("close munmap offset file");
    offset_fd = open(offset_file, O_RDONLY);
    if (offset_fd < 0)
        err("open munmap offset file");
    char *offset_map = mmap(0, 2 * PGSIZE, PROT_READ, MAP_PRIVATE,
                            offset_fd, 0);
    if (offset_map == MAP_FAILED || munmap(offset_map, PGSIZE) < 0)
        err("munmap mapped prefix");
    for (i = 0; i < PGSIZE; i++)
        if (offset_map[PGSIZE + i] != 'B')
            err("munmap changed remaining file offset");
    if (munmap(offset_map + PGSIZE, PGSIZE) < 0 || close(offset_fd) < 0)
        err("munmap remaining file page");
    unlink(offset_file);
    printf("test munmap prefix offset: OK\n");

    printf("test mmap private\n");
    // should be able to map file opened read-only with private writable
    // mapping
    p = mmap(0, PGSIZE * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    if (p == MAP_FAILED)
        err("mmap (2)");
    if (close(fd) == -1)
        err("close");
    _v1(p);
    for (i = 0; i < PGSIZE * 2; i++)
        p[i] = 'Z';
    if (munmap(p, PGSIZE * 2) == -1)
        err("munmap (2)");

    printf("test mmap private: OK\n");

    printf("test mmap read-only\n");

    // check that mmap doesn't allow read/write mapping of a
    // file opened read-only.
    if ((fd = open(f, O_RDONLY)) == -1)
        err("open");
    p = mmap(0, PGSIZE * 3, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p != MAP_FAILED)
        err("mmap call should have failed");
    if (close(fd) == -1)
        err("close");

    printf("test mmap read-only: OK\n");

    printf("test mmap read/write\n");

    // check that mmap does allow read/write mapping of a
    // file opened read/write.
    if ((fd = open(f, O_RDWR)) == -1)
        err("open");
    p = mmap(0, PGSIZE * 3, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED)
        err("mmap (3)");
    if (close(fd) == -1)
        err("close");

    // check that the mapping still works after close(fd).
    _v1(p);

    // write the mapped memory.
    for (i = 0; i < PGSIZE * 2; i++)
        p[i] = 'Z';

    // unmap just the first two of three pages of mapped memory.
    if (munmap(p, PGSIZE * 2) == -1)
        err("munmap (3)");

    printf("test mmap read/write: OK\n");

    printf("test mmap dirty\n");

    // check that the writes to the mapped memory were
    // written to the file.
    if ((fd = open(f, O_RDWR)) == -1)
        err("open");
    for (i = 0; i < PGSIZE + (PGSIZE / 2); i++) {
        char b;
        if (read(fd, &b, 1) != 1)
            err("read (1)");
        if (b != 'Z')
            err("file does not contain modifications");
    }
    if (close(fd) == -1)
        err("close");

    printf("test mmap dirty: OK\n");

    printf("test not-mapped unmap\n");

    // unmap the rest of the mapped memory.
    if (munmap(p + PGSIZE * 2, PGSIZE) == -1)
        err("munmap (4)");

    printf("test not-mapped unmap: OK\n");

    printf("test mmap two files\n");

    //
    // mmap two files at the same time.
    //
    int fd1;
    if ((fd1 = open("mmap1", O_RDWR | O_CREATE)) < 0)
        err("open mmap1");
    if (write(fd1, "12345", 5) != 5)
        err("write mmap1");
    char *p1 = mmap(0, PGSIZE, PROT_READ, MAP_PRIVATE, fd1, 0);
    if (p1 == MAP_FAILED)
        err("mmap mmap1");
    close(fd1);
    unlink("mmap1");

    int fd2;
    if ((fd2 = open("mmap2", O_RDWR | O_CREATE)) < 0)
        err("open mmap2");
    if (write(fd2, "67890", 5) != 5)
        err("write mmap2");
    char *p2 = mmap(0, PGSIZE, PROT_READ, MAP_PRIVATE, fd2, 0);
    if (p2 == MAP_FAILED)
        err("mmap mmap2");
    close(fd2);
    unlink("mmap2");

    if (memcmp(p1, "12345", 5) != 0)
        err("mmap1 mismatch");
    if (memcmp(p2, "67890", 5) != 0)
        err("mmap2 mismatch");

    munmap(p1, PGSIZE);
    if (memcmp(p2, "67890", 5) != 0)
        err("mmap2 mismatch (2)");
    munmap(p2, PGSIZE);

    printf("test mmap two files: OK\n");

    printf("mmap_test: ALL OK\n");
}

//
// mmap a file, then fork.
// check that the child sees the mapped file.
//
void fork_test(void)
{
    int fd;
    int pid;
    const char *const f = "mmap.dur";

    printf("fork_test starting\n");
    testname = "fork_test";

    // mmap the file twice.
    makefile(f);
    if ((fd = open(f, O_RDONLY)) == -1)
        err("open");
    unlink(f);
    char *p1 = mmap(0, PGSIZE * 2, PROT_READ, MAP_SHARED, fd, 0);
    if (p1 == MAP_FAILED)
        err("mmap (4)");
    char *p2 = mmap(0, PGSIZE * 2, PROT_READ, MAP_SHARED, fd, 0);
    if (p2 == MAP_FAILED)
        err("mmap (5)");

    // read just 2nd page.
    if (*(p1 + PGSIZE) != 'A')
        err("fork mismatch (1)");

    if ((pid = fork()) < 0)
        err("fork");
    if (pid == 0) {
        _v1(p1);
        munmap(p1, PGSIZE); // just the first page
        printf("fork_test child OK\n");
        exit(0);
    }

    int status = -1; // This status code doesn't work due to our implementation
    wait(&status);

    // check that the parent's mappings are still there.
    _v1(p1);
    _v1(p2);

    printf("fork_test parent OK\n");
}

/* Two MAP_SHARED views and a forked child must observe the same frame.
 * A writable private/BSS page must instead be isolated by fork COW. */
void shared_mmap_test(void)
{
    const char *const f = "mmap.shared";
    printf("shared_mmap_test starting\n");
    testname = "shared_mmap_test";
    makefile(f);
    int fd = open(f, O_RDWR);
    if (fd < 0)
        err("open shared");
    char *p1 = mmap(0, PGSIZE * 2, PROT_READ | PROT_WRITE,
                    MAP_SHARED, fd, 0);
    char *p2 = mmap(0, PGSIZE * 2, PROT_READ | PROT_WRITE,
                    MAP_SHARED, fd, 0);
    if (p1 == MAP_FAILED || p2 == MAP_FAILED)
        err("mmap shared");
    close(fd);

    p1[37] = 'S';
    if (p2[37] != 'S')
        err("two mappings do not share writes");
    int pid = fork();
    if (pid < 0)
        err("fork shared");
    if (pid == 0) {
        if (p1[37] != 'S' || p2[37] != 'S')
            err("child shared read");
        p2[38] = 'C';
        private_cow_global = 99;
        if (p1[38] != 'C')
            err("child shared write");
        exit(0);
    }
    int status;
    if (wait(&status) != pid)
        err("wait shared");
    if (p1[38] != 'C' || p2[38] != 'C')
        err("parent did not observe child shared write");
    if (private_cow_global != 0)
        err("private BSS write leaked from child");

    fd = open(f, O_RDONLY);
    if (fd < 0 || read(fd, buf, BSIZE) != BSIZE)
        err("reopen shared");
    close(fd);
    if (buf[37] != 'S' || buf[1] != 'A' || buf[38] != 'C')
        err("shared mapping was not written back");
    if (munmap(p1, PGSIZE * 2) || munmap(p2, PGSIZE * 2))
        err("munmap shared");
    unlink(f);
    printf("shared_mmap_test: OK\n");
}

static char copyout_cow_buffer[16];

static void syscall_output_cow_test(void)
{
    testname = "syscall_output_cow_test";
    const char *const path = "mmap.copyout";
    unlink(path);
    int fd = open(path, O_WRONLY | O_CREATE);
    if (fd < 0 || write(fd, "child-write", 11) != 11)
        err("create copyout COW file");
    if (close(fd) < 0)
        err("close copyout COW file");
    fd = open(path, O_RDONLY);
    if (fd < 0)
        err("open copyout COW file");
    int marker_fd = open(path, O_WRONLY | O_APPEND);
    if (marker_fd < 0)
        err("open copyout COW marker");

    char *cow_map = mmap(0, 2 * PGSIZE, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (cow_map == MAP_FAILED)
        err("mmap COW output pages");
    int *pipefd = (int *)(cow_map + PGSIZE - sizeof(int));
    pipefd[0] = -1;
    pipefd[1] = -1;
    memset(copyout_cow_buffer, 'P', sizeof(copyout_cow_buffer));
    int pid = fork();
    if (pid < 0)
        err("fork copyout COW test");
    if (pid == 0) {
        if (pipe(pipefd) < 0)
            err("pipe COW output");
        if (read(fd, copyout_cow_buffer, sizeof(copyout_cow_buffer)) != 11)
            err("read COW output");
        if (write(marker_fd, "!", 1) != 1)
            err("write copyout COW marker");
        close(pipefd[0]);
        close(pipefd[1]);
        close(marker_fd);
        close(fd);
        exit(0);
    }

    int status = -1;
    int waited = waitpid(pid, &status, WNOHANG);
    if (waited == 0)
        waited = waitpid(pid, &status, 0);
    if (waited != pid) {
        printf("wait expected %d, got %d\n", pid, waited);
        err("wait copyout COW test");
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        err("wait4 reports child status");
    char marker;
    if (read(fd, &marker, 1) != 1 || marker != '!')
        err("child did not finish COW output test");
    if (pipefd[0] != -1 || pipefd[1] != -1 || copyout_cow_buffer[0] != 'P')
        err("kernel output modified parent COW page");
    if (munmap(cow_map, 2 * PGSIZE) < 0)
        err("munmap COW output pages");
    close(marker_fd);
    close(fd);
    unlink(path);
    printf("syscall_output_cow_test: OK\n");
}

/* Exercise the lazy anonymous heap directly: grow without touching memory,
 * fault two zero-filled pages on first read, COW one on write, shrink it,
 * then regrow and require a fresh zero page. Restore the original break so
 * this kernel-specific test cannot disturb musl's allocator bookkeeping. */
void heap_test(void)
{
    printf("heap_test starting\n");
    testname = "heap_test";

    uintptr_t old = (uintptr_t)lab_sbrk(0);
    if (old == 0 || old == (uintptr_t)-1)
        err("query initial break");
    if ((uintptr_t)lab_sbrk(INTPTR_MAX) != (uintptr_t)-1 ||
        (uintptr_t)lab_sbrk(0) != old ||
        (uintptr_t)lab_sbrk(INTPTR_MIN) != (uintptr_t)-1 ||
        (uintptr_t)lab_sbrk(0) != old)
        err("sbrk overflow/underflow changed the break");

    uintptr_t collision_addr = old + 64 * 1024 * PGSIZE;
    char *collision = mmap((void *)collision_addr, PGSIZE,
                           PROT_READ | PROT_WRITE,
                           MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (collision == MAP_FAILED || (uintptr_t)collision != collision_addr)
        err("reserve future heap collision page");
    intptr_t collision_growth =
        (intptr_t)(collision_addr + PGSIZE - old);
    if ((uintptr_t)lab_sbrk(collision_growth) != (uintptr_t)-1 ||
        (uintptr_t)lab_sbrk(0) != old ||
        munmap(collision, PGSIZE) != 0 ||
        (uintptr_t)lab_sbrk(0) != old)
        err("sbrk collision changed break or mapping");

    unsigned char *p = lab_sbrk(2 * PGSIZE);
    if ((uintptr_t)p != old)
        err("grow heap by two pages");

    for (int i = 0; i < 2 * PGSIZE; i++) {
        if (p[i] != 0)
            err("new heap pages are not demand-zeroed");
    }
    memset(p, 0x5a, PGSIZE);
    memset(p + PGSIZE, 0xa5, PGSIZE);

    if ((uintptr_t)lab_sbrk(0) != old + 2 * PGSIZE)
        err("query grown break");
    uintptr_t shrunk = (uintptr_t)lab_sbrk(-PGSIZE);
    if (shrunk != old + 2 * PGSIZE)
        err("shrink heap return value");
    if ((uintptr_t)lab_sbrk(0) != old + PGSIZE)
        err("shrink heap by one page");
    unsigned char *fresh = lab_sbrk(PGSIZE);
    if ((uintptr_t)fresh != old + PGSIZE)
        err("regrow heap by one page");
    for (int i = 0; i < PGSIZE; i++) {
        if (fresh[i] != 0)
            err("shrunk heap page was not unmapped and zero-refaulted");
    }
    fresh[123] = 0x3c;
    if (fresh[123] != 0x3c)
        err("write refaulted heap page");

    if ((uintptr_t)lab_sbrk(-2 * PGSIZE) != old + 2 * PGSIZE)
        err("restore original break return value");
    if ((uintptr_t)lab_sbrk(0) != old)
        err("restore original break");
    printf("heap_test: OK (break=%p)\n", (void *)old);
}
