#pragma once

#include <common/defines.h>

#define OS_STATS_VERSION 1
#define OS_STATS_VERSION_2 2

/* Versioned, fixed-width guest/kernel snapshot. All counters are cumulative
 * since boot unless their name is a *_live gauge. Byte counters count bytes;
 * page counters count 4 KiB pages; device counters count requests. */
struct os_stats_v1 {
    u32 version;
    u32 size;

    u64 page_total;
    u64 page_free;
    u64 vm_translation_faults;
    u64 vm_permission_faults;
    u64 vm_cow_faults;
    u64 vm_zero_page_faults;
    u64 vm_file_faults;
    u64 vm_mappings_live;
    u64 vm_shared_pages_live;

    u64 processes_live;
    u64 processes_zombie;
    u64 process_forks;
    u64 process_exits;
    u64 context_switches;

    u64 fds_open_live;
    u64 inodes_cached_live;
    u64 inodes_total;
    u64 inodes_free;
    u64 blocks_total;
    u64 blocks_free;
    u64 cache_hits;
    u64 cache_misses;
    u64 block_reads;
    u64 block_writes;
    u64 log_commits;

    u64 pipes_live;
    u64 pipe_bytes_read;
    u64 pipe_bytes_written;
    u64 pipe_waits;
    u64 console_rx_bytes;
    u64 console_tx_bytes;
    u64 virtio_requests;
    u64 virtio_read_requests;
    u64 virtio_write_requests;
};

/* V2 preserves the exact V1 prefix and appends the cumulative physical-frame
 * allocation count. The count includes recycled frames and slab backing pages
 * and excludes allocation failures. */
struct os_stats_v2 {
    struct os_stats_v1 v1;
    u64 physical_page_allocations;
};

#define OS_PROC_INFO_VERSION 1

enum os_proc_state_v1 {
    OS_PROC_UNUSED = 0,
    OS_PROC_RUNNABLE = 1,
    OS_PROC_RUNNING = 2,
    OS_PROC_SLEEPING = 3,
    OS_PROC_DEEPSLEEPING = 4,
    OS_PROC_ZOMBIE = 5,
};

struct os_proc_info_v1 {
    u32 version;
    u32 size;
    i32 pid;
    i32 ppid;
    u32 state;
    u32 flags;
    u64 run_ticks;
};

/* Subsystem fill hooks only modify their own fields in a zeroed v1 snapshot. */
void vm_stats_fill(struct os_stats_v1 *stats);
void vm_stats_fill_v2(struct os_stats_v2 *stats);
void proc_stats_fill(struct os_stats_v1 *stats);
void fs_stats_fill(struct os_stats_v1 *stats);
void ipc_stats_fill(struct os_stats_v1 *stats);
void virtio_stats_fill(struct os_stats_v1 *stats);
