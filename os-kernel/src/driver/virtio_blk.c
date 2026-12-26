#include <common/spinlock.h>
#include <driver/virtio.h>
#include <driver/interrupt.h>
#include <driver/gicv3.h>
#include <common/buf.h>
#include <common/sem.h>
#include <common/string.h>
#include <common/os_stats.h>
#include <kernel/mem.h>
#include <kernel/printk.h>

#define VIRTIO_MAGIC 0x74726976

struct disk {
    SpinLock lk;
    struct virtq virtq;
    /* One unit per NQUEUE/3 concurrent request; acquired before descriptor
     * allocation, posted by the completion IRQ after freeing. */
    Semaphore free_slots;
    SpinLock buffer_lock;
    Semaphore free_buffers;
    Buf buffers[NQUEUE / 3];
    bool buffer_used[NQUEUE / 3];
} disk;

Buf *virtio_buf_alloc(void)
{
    unalertable_wait_sem(&disk.free_buffers);
    acquire_spinlock(&disk.buffer_lock);
    for (usize i = 0; i < NQUEUE / 3; i++) {
        if (disk.buffer_used[i])
            continue;
        disk.buffer_used[i] = true;
        Buf *buffer = &disk.buffers[i];
        release_spinlock(&disk.buffer_lock);
        return buffer;
    }
    release_spinlock(&disk.buffer_lock);
    PANIC();
}

void virtio_buf_free(Buf *buffer)
{
    acquire_spinlock(&disk.buffer_lock);
    for (usize i = 0; i < NQUEUE / 3; i++) {
        if (&disk.buffers[i] != buffer)
            continue;
        ASSERT(disk.buffer_used[i]);
        disk.buffer_used[i] = false;
        release_spinlock(&disk.buffer_lock);
        post_sem(&disk.free_buffers);
        return;
    }
    release_spinlock(&disk.buffer_lock);
    PANIC();
}

static u64 request_count;
static u64 read_request_count;
static u64 write_request_count;

static void desc_init(struct virtq *virtq)
{
    for (int i = 0; i < NQUEUE; i++) {
        if (i != NQUEUE - 1) {
            virtq->desc[i].flags = VIRTQ_DESC_F_NEXT;
            virtq->desc[i].next = i + 1;
        }
    }
}

static int alloc_desc(struct virtq *virtq)
{
    if (virtq->nfree == 0) {
        PANIC();
    }

    u16 d = virtq->free_head;
    if (virtq->desc[d].flags & VIRTQ_DESC_F_NEXT)
        virtq->free_head = virtq->desc[d].next;

    virtq->nfree--;

    return d;
}

static void free_desc(struct virtq *virtq, u16 n)
{
    u16 head = n;
    int empty = 0;

    if (virtq->nfree == 0)
        empty = 1;

    while (virtq->nfree++, (virtq->desc[n].flags & VIRTQ_DESC_F_NEXT)) {
        n = virtq->desc[n].next;
    }

    virtq->desc[n].flags = VIRTQ_DESC_F_NEXT;
    if (!empty)
        virtq->desc[n].next = virtq->free_head;
    virtq->free_head = head;
}

int virtio_blk_rw(Buf *b)
{
    enum diskop op = DREAD;
    if (b->flags & B_DIRTY)
        op = DWRITE;

    init_sem(&b->sem, 0);

    /* Reserve one of the NQUEUE/3 request slots before touching the
     * descriptors: several CPUs may issue block I/O concurrently, and a
     * plain alloc failure here would have to unwind a half-built request.
     * The completion IRQ handler posts one unit per finished request. */
    if (!wait_sem(&disk.free_slots))
        return -1;

    acquire_spinlock(&disk.lk);

    int d0 = alloc_desc(&disk.virtq);
    ASSERT(d0 >= 0);
    /* The request header must survive while we sleep: keep it in the
     * per-descriptor info slot instead of this stack frame. */
    struct virtio_blk_req_hdr *hdr = &disk.virtq.info[d0].hdr;
    hdr->type = (op == DREAD) ? VIRTIO_BLK_T_IN : VIRTIO_BLK_T_OUT;
    hdr->reserved = 0;
    hdr->sector = b->block_no;
    disk.virtq.desc[d0].addr = (u64)V2P(hdr);
    disk.virtq.desc[d0].len = sizeof(*hdr);
    disk.virtq.desc[d0].flags = VIRTQ_DESC_F_NEXT;

    int d1 = alloc_desc(&disk.virtq);
    ASSERT(d1 >= 0);
    disk.virtq.desc[d0].next = d1;
    disk.virtq.desc[d1].addr = (u64)V2P(b->data);
    disk.virtq.desc[d1].len = 512;
    disk.virtq.desc[d1].flags = VIRTQ_DESC_F_NEXT;
    if (op == DREAD)
        disk.virtq.desc[d1].flags |= VIRTQ_DESC_F_WRITE;

    int d2 = alloc_desc(&disk.virtq);
    ASSERT(d2 >= 0);
    disk.virtq.desc[d1].next = d2;
    disk.virtq.desc[d2].addr = (u64)V2P(&disk.virtq.info[d0].status);
    disk.virtq.desc[d2].len = sizeof(disk.virtq.info[d0].status);
    disk.virtq.desc[d2].flags = VIRTQ_DESC_F_WRITE;
    disk.virtq.desc[d2].next = 0;

    disk.virtq.avail->ring[disk.virtq.avail->idx % NQUEUE] = d0;
    disk.virtq.avail->idx++;

    disk.virtq.info[d0].buf = b;
    disk.virtq.info[d0].status = VIRTIO_BLK_S_OK;
    disk.virtq.info[d0].done = 0;
    b->done = 0;
    b->dev_status = VIRTIO_BLK_S_OK;

    arch_fence();
    REG(VIRTIO_REG_QUEUE_NOTIFY) = 0;
    arch_fence();
    __atomic_add_fetch(&request_count, 1, __ATOMIC_RELAXED);
    if (op == DREAD)
        __atomic_add_fetch(&read_request_count, 1, __ATOMIC_RELAXED);
    else
        __atomic_add_fetch(&write_request_count, 1, __ATOMIC_RELAXED);

    /* LAB 4 TODO 1: sleep until the completion interrupt marks the request
     * done. disk.lk is RELEASED above so the handler can take it; the
     * semaphore carries the "request finished" notification, and waiting
     * being interrupted does NOT imply completion, hence the loop on
     * b->done. */
    release_spinlock(&disk.lk);
    /* Once submitted, the device still DMA-reads the request and buffer.
     * Finish this bounded I/O even if kill is pending; returning early could
     * let the caller recycle storage still in flight. */
    while (!b->done)
        unalertable_wait_sem(&b->sem);

    /* Done: the handler copied the device status into the Buf before
     * posting, and the descriptors were freed there as well. */
    if (b->dev_status != VIRTIO_BLK_S_OK) {
        printk("[virtio] blk %d io error status=%d\n", b->block_no,
               b->dev_status);
        return -1;
    }
    b->flags |= B_VALID;
    b->flags &= ~B_DIRTY;
    return 0;
}

void virtio_stats_fill(struct os_stats_v1 *stats)
{
    stats->virtio_requests =
            __atomic_load_n(&request_count, __ATOMIC_RELAXED);
    stats->virtio_read_requests =
            __atomic_load_n(&read_request_count, __ATOMIC_RELAXED);
    stats->virtio_write_requests =
            __atomic_load_n(&write_request_count, __ATOMIC_RELAXED);
}

static void virtio_blk_intr()
{
    u32 intr_status = REG(VIRTIO_REG_INTERRUPT_STATUS);
    /* Acknowledge before reaping. A completion arriving during the handler
     * then remains asserted and is delivered again instead of being cleared
     * by a stale ACK after the used-ring loop has already finished. */
    REG(VIRTIO_REG_INTERRUPT_ACK) = intr_status & 0x3;
    arch_fence();

    acquire_spinlock(&disk.lk);
    /* Reap requests complete at the ACK boundary and any completion that
     * becomes visible before the loop's final used-index read. */
    while (disk.virtq.last_used_idx != disk.virtq.used->idx) {
        struct virtq_used_elem *e =
            &disk.virtq.used->ring[disk.virtq.last_used_idx % NQUEUE];
        u32 id = e->id;
        Buf *b = disk.virtq.info[id].buf;

        /* Publish the result into the caller-owned Buf BEFORE waking it:
         * info[id] may be reused as soon as we post free_slots below. */
        b->dev_status = disk.virtq.info[id].status;
        b->done = 1;
        disk.virtq.info[id].done = 1;

        free_desc(&disk.virtq, (u16)id);
        disk.virtq.last_used_idx++;
        post_sem(&b->sem);
        post_sem(&disk.free_slots);
    }
    release_spinlock(&disk.lk);
}

static int virtq_init(struct virtq *vq)
{
    memset(vq, 0, sizeof(*vq));

    vq->desc = kalloc_page();
    vq->avail = kalloc_page();
    vq->used = kalloc_page();

    memset(vq->desc, 0, 4096);
    memset(vq->avail, 0, 4096);
    memset(vq->used, 0, 4096);

    if (!vq->desc || !vq->avail || !vq->used) {
        PANIC();
    }
    vq->nfree = NQUEUE;
    desc_init(vq);

    return 0;
}

void virtio_init()
{
    if (REG(VIRTIO_REG_MAGICVALUE) != VIRTIO_MAGIC ||
        REG(VIRTIO_REG_VERSION) != 2 || REG(VIRTIO_REG_DEVICE_ID) != 2) {
        printk("[Virtio]: Device not found.");
        PANIC();
    }

    /* Reset the device. */
    REG(VIRTIO_REG_STATUS) = 0;

    u32 status = 0;

    /* Set the ACKNOWLEDGE status bit: the guest OS has noticed the device. */
    status |= DEV_STATUS_ACKNOWLEDGE;
    REG(VIRTIO_REG_STATUS) = status;

    /* Set the DRIVER status bit: the guest OS knows how to drive the device. */
    status |= DEV_STATUS_DRIVER;
    REG(VIRTIO_REG_STATUS) = status;

    /* Read device feature bits, and write the subset of feature bits understood by the OS and driver to the device. */
    REG(VIRTIO_REG_DEVICE_FEATURES_SEL) = 0;
    REG(VIRTIO_REG_DRIVER_FEATURES_SEL) = 0;

    u32 features = REG(VIRTIO_REG_DEVICE_FEATURES);
    features &= ~(1 << VIRTIO_BLK_F_SEG_MAX);
    features &= ~(1 << VIRTIO_BLK_F_GEOMETRY);
    features &= ~(1 << VIRTIO_BLK_F_RO);
    features &= ~(1 << VIRTIO_BLK_F_BLK_SIZE);
    features &= ~(1 << VIRTIO_BLK_F_FLUSH);
    features &= ~(1 << VIRTIO_BLK_F_TOPOLOGY);
    features &= ~(1 << VIRTIO_BLK_F_CONFIG_WCE);
    features &= ~(1 << VIRTIO_F_ANY_LAYOUT);
    features &= ~(1 << VIRTIO_RING_F_INDIRECT_DESC);
    features &= ~(1 << VIRTIO_RING_F_EVENT_IDX);
    REG(VIRTIO_REG_DRIVER_FEATURES) = features;

    status |= DEV_STATUS_FEATURES_OK;
    REG(VIRTIO_REG_STATUS) = status;

    arch_fence();
    status = REG(VIRTIO_REG_STATUS);
    arch_fence();
    if (!(status & DEV_STATUS_FEATURES_OK)) {
        PANIC();
    }

    virtq_init(&disk.virtq);

    int qmax = REG(VIRTIO_REG_QUEUE_NUM_MAX);
    if (qmax < NQUEUE) {
        printk("[Virtio]: Too many queues.");
        PANIC();
    }

    REG(VIRTIO_REG_QUEUE_SEL) = 0;
    REG(VIRTIO_REG_QUEUE_NUM) = NQUEUE;

    u64 phy_desc = V2P(disk.virtq.desc);
    REG(VIRTIO_REG_QUEUE_DESC_LOW) = LO(phy_desc);
    REG(VIRTIO_REG_QUEUE_DESC_HIGH) = HI(phy_desc);

    u64 phy_avail = V2P(disk.virtq.avail);
    REG(VIRTIO_REG_QUEUE_DRIVER_LOW) = LO(phy_avail);
    REG(VIRTIO_REG_QUEUE_DRIVER_HIGH) = HI(phy_avail);
    u64 phy_used = V2P(disk.virtq.used);

    REG(VIRTIO_REG_QUEUE_DEVICE_LOW) = LO(phy_used);
    REG(VIRTIO_REG_QUEUE_DEVICE_HIGH) = HI(phy_used);

    arch_fence();

    REG(VIRTIO_REG_QUEUE_READY) = 1;
    status |= DEV_STATUS_DRIVER_OK;
    REG(VIRTIO_REG_STATUS) = status;

    arch_fence();

    set_interrupt_handler(VIRTIO_BLK_IRQ, virtio_blk_intr);
    gic_route_spi_any(VIRTIO_BLK_IRQ);
    init_spinlock(&disk.lk);
    init_sem(&disk.free_slots, NQUEUE / 3);
    init_spinlock(&disk.buffer_lock);
    init_sem(&disk.free_buffers, NQUEUE / 3);
    memset(disk.buffer_used, 0, sizeof(disk.buffer_used));
}
