#include <kernel/ipc.h>
#include <common/sem.h>
#include <common/os_stats.h>
#include <kernel/console.h>

void pipe_stats_fill(struct os_stats_v1 *stats);

static Semaphore poll_events;
static Semaphore poll_timeouts;

void ipc_init(void)
{
    init_sem(&poll_events, 0);
    init_sem(&poll_timeouts, 0);
}

void ipc_poll_wake(void)
{
    post_sem_all_once(&poll_events);
    post_sem_all_once(&poll_timeouts);
}

void ipc_poll_tick(void)
{
    post_sem_all_once(&poll_timeouts);
}

bool ipc_poll_wait(bool timed)
{
    return wait_sem(timed ? &poll_timeouts : &poll_events);
}

void ipc_stats_fill(struct os_stats_v1 *stats)
{
    pipe_stats_fill(stats);
    stats->console_rx_bytes = console_rx_bytes();
    stats->console_tx_bytes = console_tx_bytes();
}
