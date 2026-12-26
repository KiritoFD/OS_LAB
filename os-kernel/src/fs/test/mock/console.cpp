// The Lab 6 host mock has no terminal; only QEMU supplies a device driver.
extern "C" {
#include <kernel/console.h>
#include <errno.h>

isize console_read(Inode *, char *, isize) { return -ENODEV; }
isize console_write(Inode *, char *, isize) { return -ENODEV; }
}
