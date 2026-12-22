// Link-only stubs for file-table tests. These paths are never exercised:
// allocated slots remain FD_NONE, so no device, pipe, or page-table I/O occurs.
extern "C" {
#include <fs/file.h>
#include <fs/pipe.h>
#include <kernel/console.h>
#include <kernel/pt.h>

int copyin(struct pgdir *, void *dst, void *src, usize len)
{
    __builtin_memcpy(dst, src, len);
    return 0;
}

int copyout(struct pgdir *, void *dst, void *src, usize len)
{
    __builtin_memcpy(dst, src, len);
    return 0;
}

int copyin_prepared(struct pgdir *pd, void *dst, void *src, usize len)
{
    return copyin(pd, dst, src, len);
}

int copyout_prepared(struct pgdir *pd, void *dst, const void *src, usize len)
{
    return copyout(pd, dst, const_cast<void *>(src), len);
}

void shared_page_read(Inode *, u64, void *, usize) {}
void shared_page_write(Inode *, u64, const void *, usize) {}
isize console_read(Inode *, char *, isize) { return -1; }
isize console_write(Inode *, char *, isize) { return -1; }
void pipe_close(Pipe *, int) {}
int pipe_write(Pipe *, u64, int, bool) { return -1; }
int pipe_read(Pipe *, u64, int, bool) { return -1; }
}
