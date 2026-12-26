#include <common/buf.h>

static Buf host_buffer;

// Host tests inject block devices; reaching the live driver is an error.
extern "C" __attribute__((weak)) int virtio_blk_rw(Buf *buffer)
{
    (void)buffer;
    return -1;
}

extern "C" Buf *virtio_buf_alloc(void)
{
    return &host_buffer;
}

extern "C" void virtio_buf_free(Buf *buffer)
{
    (void)buffer;
}
