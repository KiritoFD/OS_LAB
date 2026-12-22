#pragma once

#include <fs/defines.h>
#include <common/os_stats.h>

void init_filesystem();
void fs_stats_fill(struct os_stats_v1 *stats);
/**
 * this file contains on-disk representations of primitives in our filesystem.
 */
