#include <driver/virtio.h>
#include <fs/block_device.h>
#include <common/string.h>

/* LAB 4 TODO 3: filled in by kernel_entry from the MBR (partition entry 2:
 * LBA at 0x1CE+0x8, sector count at 0x1CE+0xC, both little-endian u32).
 * sd_read/sd_write translate FS block numbers into absolute sectors. */
u32 fs_partition_lba = 0;
u32 fs_partition_sectors = 0;

static bool io_failed;

bool block_device_failed(void) {
    return __atomic_load_n(&io_failed, __ATOMIC_ACQUIRE);
}

/**
    @brief a simple implementation of reading a block from SD card.

    @param[in] block_no the block number to read
    @param[out] buffer the buffer to store the data
 */
static void sd_read(usize block_no, u8 *buffer) {
    Buf b;
    b.block_no = (u32)(block_no + fs_partition_lba);
    b.flags = 0;
    if (virtio_blk_rw(&b) != 0) {
        __atomic_store_n(&io_failed, true, __ATOMIC_RELEASE);
        memset(buffer, 0, BLOCK_SIZE);
        return;
    }
    memcpy(buffer, b.data, BLOCK_SIZE);
}

/**
    @brief a simple implementation of writing a block to SD card.

    @param[in] block_no the block number to write
    @param[in] buffer the buffer to write from
 */
static void sd_write(usize block_no, u8 *buffer) {
    /* A failed journal write must not be followed by publication of a bad
     * header, nor a failed checkpoint by clearing the recovery record. */
    if (block_device_failed())
        return;
    Buf b;
    b.block_no = (u32)(block_no + fs_partition_lba);
    b.flags = B_DIRTY | B_VALID;
    memcpy(b.data, buffer, BLOCK_SIZE);
    if (virtio_blk_rw(&b) != 0)
        __atomic_store_n(&io_failed, true, __ATOMIC_RELEASE);
}

/**
    @brief the in-memory copy of the super block.

    We may need to read the super block multiple times, so keep a copy of it in
    memory.

    @note the super block, in our lab, is always read-only, so we don't need to
    write it back.
 */
static u8 sblock_data[BLOCK_SIZE];

BlockDevice block_device;

void init_block_device() {
    block_device.read = sd_read;
    block_device.write = sd_write;
    /* Load the super block (block 1) into our in-memory copy. The rest of
     * the FS layer reads the layout through get_super_block(). */
    sd_read(1, sblock_data);
}

const SuperBlock *get_super_block() { return (const SuperBlock *)sblock_data; }
