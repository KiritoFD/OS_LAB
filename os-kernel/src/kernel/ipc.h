#pragma once

#include <common/defines.h>
#include <common/os_stats.h>

void ipc_init(void);
void ipc_poll_wake(void);
void ipc_poll_tick(void);
bool ipc_poll_wait(bool timed);
void ipc_stats_fill(struct os_stats_v1 *stats);
