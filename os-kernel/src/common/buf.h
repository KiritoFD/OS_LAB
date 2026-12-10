#pragma once

#include <common/defines.h>
#include <common/sem.h>

#define BSIZE 512
#define B_VALID 0x2 // Buffer has been read from disk.
#define B_DIRTY 0x4 // Buffer needs to be written to disk.

typedef struct {
    int flags;
    u8 data[BSIZE];
    u32 block_no;

    /* Driver completion protocol (Lab 4): the IRQ handler marks the request
     * done, copies the device status here and posts `sem`; virtio_blk_rw
     * sleeps on `sem` until `done` is observed. */
    volatile bool done;
    volatile u8 dev_status;
    Semaphore sem;
} Buf;
