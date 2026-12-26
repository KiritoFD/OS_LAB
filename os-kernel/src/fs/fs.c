#include <fs/block_device.h>
#include <fs/cache.h>
#include <fs/defines.h>
#include <fs/fs.h>
#include <fs/inode.h>
#include <fs/file.h>
#include <common/defines.h>
#include <kernel/printk.h>

void init_filesystem() {
    printk("[fs] init_block_device\n");
    init_block_device();
    if (block_device_failed())
        PANIC();

    const SuperBlock* sblock = get_super_block();
    printk("[fs] super: num_blocks=%u inode_start=%u num_inodes=%u "
           "log_start=%u bitmap_start=%u\n",
           sblock->num_blocks, sblock->inode_start, sblock->num_inodes,
           sblock->log_start, sblock->bitmap_start);
    init_bcache(sblock, &block_device);
    init_space_accounting();
    printk("[fs] bcache ok\n");
    init_inodes(sblock, &bcache);
    printk("[fs] inodes ok\n");
    init_ftable();
    printk("[fs] ftable ok\n");
}

void fs_stats_fill(struct os_stats_v1 *stats) {
    file_stats_fill(stats);
    inode_stats_fill(stats);
    cache_stats_fill(stats);
}
