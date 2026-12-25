#include <common/buf.h>

// Host tests inject block devices; reaching the live driver is an error.
extern "C" int virtio_blk_rw(Buf *buffer)
{
    (void)buffer;
    return -1;
}
