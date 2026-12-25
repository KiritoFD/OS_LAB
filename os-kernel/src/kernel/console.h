#pragma once
#include <common/defines.h>
#include <fs/inode.h>

#define IBUF_SIZE 128
#define C(x) ((x) - '@') // Control-x

struct console {
    SpinLock lock;
    SpinLock output_lock;
    SleepLock read_lock;
    Semaphore sem;
    u16 buf[IBUF_SIZE];
    usize read_idx;
    usize write_idx;
    usize edit_idx;
    usize full_end;
    bool full_submit;
    bool eof_pending;
    bool last_was_cr;
};

void console_init();
void console_intr(char c);
isize console_buffered();
isize console_write(Inode *ip, char *buf, isize n);
isize console_read(Inode *ip, char *dst, isize n);
u64 console_rx_bytes(void);
u64 console_tx_bytes(void);
