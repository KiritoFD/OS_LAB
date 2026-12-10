#pragma once

#include <common/defines.h>

typedef struct {
    /* Updated by atomic RMW operations and polled directly by kernel tests and
     * inode reference paths. Keep loads observable so optimized spin loops do
     * not cache the pre-increment value forever. */
    volatile isize count;
} RefCount;

void init_rc(RefCount *);
void increment_rc(RefCount *);
bool decrement_rc(RefCount *);
