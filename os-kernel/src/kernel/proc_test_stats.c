#include <common/os_stats.h>

/* Explicitly opt-in support for the isolated A2 owner build only. Release
 * builds leave these symbols unresolved until the FS and IPC owners provide
 * their production stats hooks. */
void fs_stats_fill(struct os_stats_v1 *stats)
{
    (void)stats;
}

void ipc_stats_fill(struct os_stats_v1 *stats)
{
    (void)stats;
}
