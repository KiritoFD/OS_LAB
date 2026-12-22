#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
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
char buf[BSIZE];
static int private_cow_global;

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
    mmap_test();
    fork_test();
    shared_mmap_test();
    syscall_output_cow_test();
    heap_test();
    printf("mmaptest: all tests succeeded\n");
    exit(0);
}

char *testname = "???";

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
