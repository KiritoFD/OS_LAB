#include <aarch64/intrinsic.h>
#include <common/bitmap.h>
#include <common/string.h>
#include <fs/cache.h>
#include <kernel/mem.h>
#include <kernel/printk.h>
#include <kernel/proc.h>

/**
    @brief the private reference to the super block.
 */
static const SuperBlock *sblock;

/**
    @brief the reference to the underlying block device.
 */
static const BlockDevice *device;

/**
    @brief global lock for block cache.
 */
static SpinLock lock;

/**
    @brief the list of all allocated in-memory block.
 */
static ListNode head;

/* The LRU list remains the eviction order, while hash chains avoid a linear
 * lookup on every acquire. Both are protected by `lock`, as is the count. */
#define CACHE_BUCKETS 32
static ListNode buckets[CACHE_BUCKETS];
static usize cached_blocks;

/* Advisory starting point for bitmap scans. `num_blocks` is the wrap
 * sentinel; every other value is a concrete block number. The bitmap remains
 * the source of truth, so a stale hint can only cost an extra scan. */
static usize alloc_hint;
static u64 cache_hit_count;
static u64 cache_miss_count;
static u64 block_read_count;
static u64 block_write_count;
static u64 log_commit_count;
static u64 free_blocks_count;

#ifdef OS_LAB_FAULT_INJECTION
static int crash_cut_ordinal = -1;
static int crash_cut_writes;

void cache_crash_cut_arm(int write_ordinal)
{
    __atomic_store_n(&crash_cut_writes, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&crash_cut_ordinal, write_ordinal, __ATOMIC_RELEASE);
}

static void crash_cut_after_write(usize block_no)
{
    int target = __atomic_load_n(&crash_cut_ordinal, __ATOMIC_ACQUIRE);
    if (target < 1)
        return;
    int ordinal = __atomic_add_fetch(&crash_cut_writes, 1, __ATOMIC_RELAXED);
    if (ordinal != target)
        return;
    printk("G06_CRASH_CUT ordinal=%d block=%llu\n", ordinal,
           (unsigned long long)block_no);
    while (1)
        arch_wfi();
}
#else
static INLINE void crash_cut_after_write(usize block_no)
{
    (void)block_no;
}
#endif

static void allocation_hint_lower(usize block_no) {
    usize hint = __atomic_load_n(&alloc_hint, __ATOMIC_RELAXED);
    while (block_no < hint) {
        if (__atomic_compare_exchange_n(&alloc_hint, &hint, block_no, false,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            break;
    }
}

static void allocation_hint_advance(usize expected, usize next) {
    /* Do not overwrite a concurrent allocator's newer position or a free that
     * lowered the hint during this scan. A failed CAS changes nothing. */
    usize hint = expected;
    (void)__atomic_compare_exchange_n(&alloc_hint, &hint, next, false,
                                     __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}

static usize cache_bucket(usize block_no) {
    /* Multiplicative hashing spreads both sequential and power-of-two block
     * numbers across buckets without depending on the filesystem layout. */
    return (block_no * (usize)2654435761U) % CACHE_BUCKETS;
}

static void cache_hash_insert(Block *block) {
    ListNode *bucket = &buckets[cache_bucket(block->block_no)];
    _insert_into_list(bucket, &block->hash_node);
}

static void cache_hash_remove(Block *block) {
    _detach_from_list(&block->hash_node);
}

static Block *cache_hash_find(usize block_no) {
    _for_in_list(node, &buckets[cache_bucket(block_no)]) {
        if (node == &buckets[cache_bucket(block_no)])
            continue;
        Block *block = container_of(node, Block, hash_node);
        if (block->block_no == block_no)
            return block;
    }
    return NULL;
}

/* A transaction owns a private snapshot of every distinct block it syncs.
 * Repeated syncs replace that snapshot, providing absorption without exposing
 * partially written transactions to the on-disk log. */
typedef struct LogRecord {
    usize block_no;
    u64 version;
    bool obsolete;
    struct LogRecord *next_free;
    u8 data[BLOCK_SIZE];
} LogRecord;

/* Transaction state outlives the caller's OpContext. In particular, a mocked
 * power failure throws out of end_op(); other workers may still traverse the
 * queue before the test process exits, so linking a stack context would leave
 * dangling pointers. Abandoned operations are reclaimed with the process. */
typedef struct CacheOp {
    ListNode node;
    LogRecord *logs[OP_MAX_NUM_BLOCKS];
    usize nsynced;
    bool committed;
    bool finished;
    struct CacheOp *next_free;
} CacheOp;

struct {
    usize outstanding;
    usize next_ts;
    u64 next_version;
    bool committing;
    Semaphore done;
    ListNode ops;
} log;

/* Only fully retired objects enter these bounded free lists. The cache lock
 * protects both pools, so reuse adds no allocator lock or new lock order. Pool
 * limits retain memory for common workloads without making it unbounded. */
#define CACHE_OP_POOL_MAX 32
#define CACHE_LOG_POOL_MAX 128
static CacheOp *free_ops;
static usize num_free_ops;
static LogRecord *free_logs;
static usize num_free_logs;

/* acquire/sync cannot return ENOMEM after an inode mutation. Keep enough
 * independent storage for a cold miss and a complete WAL operation per
 * cache-op pool slot. All accesses, including eviction, hold the cache lock. */
typedef union {
    CacheOp op;
    LogRecord record;
    Block block;
} CacheReserve;

#define RESERVE_SLOTS (CACHE_OP_POOL_MAX * (OP_MAX_NUM_BLOCKS + 2))
static CacheReserve reserve[RESERVE_SLOTS];
static bool reserve_used[RESERVE_SLOTS];

static void *reserve_take_locked(void) {
    for (usize i = 0; i < RESERVE_SLOTS; ++i) {
        if (!reserve_used[i]) {
            reserve_used[i] = true;
            return &reserve[i];
        }
    }
    return NULL;
}

static bool reserve_return_locked(void *obj) {
    usize addr = (usize)obj;
    if (addr < (usize)reserve || addr >= (usize)(reserve + RESERVE_SLOTS))
        return false;
    usize slot = (addr - (usize)reserve) / sizeof(CacheReserve);
    ASSERT(obj == &reserve[slot] && reserve_used[slot]);
    reserve_used[slot] = false;
    return true;
}

static CacheOp *cache_op_alloc_locked(void) {
    CacheOp *op;
    if (free_ops != NULL) {
        op = free_ops;
        free_ops = op->next_free;
        num_free_ops--;
    } else {
        op = kalloc(sizeof(*op));
        if (op == NULL)
            op = reserve_take_locked();
    }
    return op;
}

static void cache_op_recycle_locked(CacheOp *op) {
    if (reserve_return_locked(op))
        return;
    if (num_free_ops < CACHE_OP_POOL_MAX) {
        op->next_free = free_ops;
        free_ops = op;
        num_free_ops++;
    } else {
        kfree(op);
    }
}

static LogRecord *cache_log_alloc_locked(void) {
    LogRecord *record;
    if (free_logs != NULL) {
        record = free_logs;
        free_logs = record->next_free;
        num_free_logs--;
    } else {
        record = kalloc(sizeof(*record));
        if (record == NULL)
            record = reserve_take_locked();
    }
    return record;
}

static void cache_log_recycle_locked(LogRecord *record) {
    if (reserve_return_locked(record))
        return;
    if (num_free_logs < CACHE_LOG_POOL_MAX) {
        record->next_free = free_logs;
        free_logs = record;
        num_free_logs++;
    } else {
        kfree(record);
    }
}

static void cache_pool_reset(void) {
    while (free_ops != NULL) {
        CacheOp *op = free_ops;
        free_ops = op->next_free;
        kfree(op);
    }
    while (free_logs != NULL) {
        LogRecord *record = free_logs;
        free_logs = record->next_free;
        kfree(record);
    }
    num_free_ops = 0;
    num_free_logs = 0;
}

// read the content from disk.
static INLINE void device_read(Block *block) {
    device->read(block->block_no, block->data);
    __atomic_add_fetch(&block_read_count, 1, __ATOMIC_RELAXED);
}

// write the content back to disk.
static INLINE void device_write(Block *block) {
    device->write(block->block_no, block->data);
    __atomic_add_fetch(&block_write_count, 1, __ATOMIC_RELAXED);
#ifdef OS_LAB_FAULT_INJECTION
    crash_cut_after_write(block->block_no);
#endif
}

static usize log_capacity(void) {
    usize capacity = sblock->num_log_blocks - 1;
    return MIN(capacity, LOG_MAX_SIZE);
}

// initialize a block struct.
static void init_block(Block *block) {
    block->block_no = 0;
    init_list_node(&block->node);
    init_list_node(&block->hash_node);
    __atomic_store_n(&block->acquired, false, __ATOMIC_RELAXED);
    __atomic_store_n(&block->users, 0, __ATOMIC_RELAXED);
    block->pinned = false;

    init_sleeplock(&block->lock);
    block->valid = false;
    memset(block->data, 0, sizeof(block->data));
}

/**
 * @brief count how many blocks are in the cache (under `lock`).
 */
static usize count_cached_blocks() {
    return cached_blocks;
}

/**
 * @brief try to evict one clean, unacquired block from the cache (LRU).
 *
 * New blocks are inserted at the front of the list, so the least recently
 * used block is near the tail. Must be called with `lock` held.
 * Returns true if a block was evicted.
 */
static bool try_evict_one() {
    /* New entries are at the front, so search backwards from the LRU end and
     * stop at the first eligible block instead of scanning the whole cache. */
    ListNode *node = head.prev;
    while (node != &head) {
        Block *block = container_of(node, Block, node);
        if (!__atomic_load_n(&block->acquired, __ATOMIC_RELAXED) &&
            __atomic_load_n(&block->users, __ATOMIC_RELAXED) == 0 &&
            !block->pinned) {
            cache_hash_remove(block);
            _detach_from_list(node);
            if (!reserve_return_locked(block))
                kfree(block);
            ASSERT(cached_blocks > 0);
            cached_blocks--;
            return true;
        }
        node = node->prev;
    }
    return false;
}

// see `cache.h`.
static usize get_num_cached_blocks() {
    usize ret;
    acquire_spinlock(&lock);
    ret = count_cached_blocks();
    release_spinlock(&lock);
    return ret;
}

// see `cache.h`.
static Block *cache_acquire(usize block_no) {
    ASSERT(block_no < sblock->num_blocks);
    acquire_spinlock(&lock);

    Block *block = cache_hash_find(block_no);

    if (block != NULL) {
        __atomic_add_fetch(&cache_hit_count, 1, __ATOMIC_RELAXED);
        // Move to front (MRU) by detaching and re-inserting.
        _detach_from_list(&block->node);
        _insert_into_list(&head, &block->node);
    } else {
        __atomic_add_fetch(&cache_miss_count, 1, __ATOMIC_RELAXED);
        while (count_cached_blocks() >= EVICTION_THRESHOLD &&
               try_evict_one()) {
        }
        block = kalloc(sizeof(Block));
        while (block == NULL && try_evict_one())
            block = kalloc(sizeof(Block));
        if (block == NULL)
            block = reserve_take_locked();
        if (block == NULL)
            PANIC();
        init_block(block);
        block->block_no = block_no;
        _insert_into_list(&head, &block->node);
        cache_hash_insert(block);
        cached_blocks++;
    }
    /* `users` includes waiters before the global lock is dropped. Its atomic
     * increment therefore prevents eviction until after the sleep lock is
     * released, without taking the global lock again on the ownership path. */
    __atomic_add_fetch(&block->users, 1, __ATOMIC_RELAXED);
    release_spinlock(&lock);

    /* The user count keeps the allocation alive while we wait. Unlike a busy
     * spin, this also works when the owner runs on another CPU. */
    unalertable_acquire_sleeplock(&block->lock);
    __atomic_store_n(&block->acquired, true, __ATOMIC_RELAXED);

    if (!block->valid) {
        device_read(block);
        block->valid = true;
    }

    return block;
}

// see `cache.h`.
static void cache_release(Block *block) {
    ASSERT(__atomic_load_n(&block->acquired, __ATOMIC_RELAXED));
    __atomic_store_n(&block->acquired, false, __ATOMIC_RELAXED);

    /* Keep the user reference until the block is actually unlocked.  Otherwise
     * an evictor could observe users == 0 and free the block while
     * release_sleeplock() still accesses its embedded semaphore. */
    release_sleeplock(&block->lock);

    /* The decrement is the final ownership handoff. A concurrent evictor may
     * safely observe either the old nonzero count (and skip) or this zero. */
    ASSERT(__atomic_load_n(&block->users, __ATOMIC_RELAXED) > 0);
    __atomic_sub_fetch(&block->users, 1, __ATOMIC_RELAXED);
}

void init_bcache(const SuperBlock *_sblock, const BlockDevice *_device) {
    sblock = _sblock;
    device = _device;
    ASSERT(sblock->num_log_blocks >= 2);
    cache_pool_reset();
    memset(reserve_used, 0, sizeof(reserve_used));

    init_spinlock(&lock);
    init_list_node(&head);
    for (usize i = 0; i < CACHE_BUCKETS; i++)
        init_list_node(&buckets[i]);
    cached_blocks = 0;
    alloc_hint = sblock->num_blocks;
    cache_hit_count = cache_miss_count = 0;
    block_read_count = block_write_count = log_commit_count = 0;
    free_blocks_count = 0;
    init_list_node(&log.ops);
    log.outstanding = 0;
    log.next_ts = 1;
    log.next_version = 1;
    log.committing = false;
    init_sem(&log.done, 0);

    LogHeader header;
    device->read(sblock->log_start, (u8 *)&header);
    if (header.num_blocks > log_capacity())
        PANIC();
    for (usize i = 0; i < header.num_blocks; i++) {
        usize block_no = header.block_no[i];
        ASSERT(block_no < sblock->num_blocks);
        u8 buf[BLOCK_SIZE];
        device->read(sblock->log_start + 1 + i, buf);
        device->write(block_no, buf);
    }
    if (header.num_blocks != 0) {
        memset(&header, 0, sizeof(header));
        device->write(sblock->log_start, (u8 *)&header);
    }

    /* The bitmap is authoritative. Take the initial gauge after replay so the
     * count includes every recovered allocation/free transaction. */
    u8 bitmap_data[BLOCK_SIZE];
    for (usize base = 0; base < sblock->num_blocks; base += BIT_PER_BLOCK) {
        usize bitmap_block = sblock->bitmap_start + base / BIT_PER_BLOCK;
        device->read(bitmap_block, bitmap_data);
        __atomic_add_fetch(&block_read_count, 1, __ATOMIC_RELAXED);
        BitmapCell *bitmap = (BitmapCell *)bitmap_data;
        usize end = MIN(base + BIT_PER_BLOCK, sblock->num_blocks);
        for (usize block_no = base; block_no < end; block_no++)
            if (!bitmap_get(bitmap, block_no % BIT_PER_BLOCK))
                free_blocks_count++;
    }
}

/* Wake current sleepers and leave one permit per possible caller which has
 * checked a predicate but has not entered the semaphore yet. Positive stale
 * permits are discarded on the next notification; callers always recheck. */
static void signal_done(void) {
    acquire_spinlock(&log.done.lock);
    int pending = _query_sem(&log.done);
    int sleepers = 0;
    if (pending > 0)
        for (int i = 0; i < pending; i++)
            (void)_get_sem(&log.done);
    else if (pending < 0)
        sleepers = -pending;
    int permits = sleepers + (int)log.outstanding + 1;
    for (int i = 0; i < permits; i++)
        _post_sem(&log.done);
    release_spinlock(&log.done.lock);
}

// see `cache.h`.
static void cache_begin_op(OpContext *ctx) {
    if (ctx == NULL)
        PANIC();

    acquire_spinlock(&lock);
    if (block_device_failed()) {
        release_spinlock(&lock);
        memset(ctx, 0, sizeof(*ctx));
        return;
    }
    ctx->rm = OP_MAX_NUM_BLOCKS;
    ctx->ts = log.next_ts++;
    ctx->nsynced = 0;
    ctx->committed = false;
    ctx->finished = false;
    /* Keep begin order for deterministic selection among committed work. */
    ctx->op = cache_op_alloc_locked();
    if (ctx->op == NULL) {
        release_spinlock(&lock);
        PANIC();
    }
    memset(ctx->op, 0, sizeof(*ctx->op));
    init_list_node(&ctx->op->node);
    _merge_list(log.ops.prev, &ctx->op->node);
    log.outstanding++;
    release_spinlock(&lock);
}

static LogRecord *find_record(const OpContext *ctx, usize block_no) {
    for (usize i = 0; i < ctx->op->nsynced; i++)
        if (ctx->op->logs[i]->block_no == block_no)
            return ctx->op->logs[i];
    return NULL;
}

// see `cache.h`.
static void cache_sync(OpContext *ctx, Block *block) {
    ASSERT(__atomic_load_n(&block->acquired, __ATOMIC_RELAXED));
    if (block_device_failed())
        return;
    if (ctx == NULL) {
        device_write(block);
        if (block_device_failed())
            cache_abort_device_error();
        return;
    }

    acquire_spinlock(&lock);
    if (block_device_failed()) {
        release_spinlock(&lock);
        return;
    }
    LogRecord *record = find_record(ctx, block->block_no);
    if (record == NULL) {
        if (ctx->op->nsynced >= OP_MAX_NUM_BLOCKS || ctx->rm == 0 ||
            ctx->op->nsynced >= log_capacity()) {
            release_spinlock(&lock);
            PANIC();
        }
        record = cache_log_alloc_locked();
        if (record == NULL) {
            release_spinlock(&lock);
            PANIC();
        }
        record->block_no = block->block_no;
        record->version = ++log.next_version;
        record->obsolete = false;
        ctx->op->logs[ctx->op->nsynced++] = record;
        ctx->rm--;
    } else {
        record->version = ++log.next_version;
    }
    memcpy(record->data, block->data, BLOCK_SIZE);
    release_spinlock(&lock);
}

static usize pending_count(const CacheOp *ctx) {
    usize n = 0;
    for (usize i = 0; i < ctx->nsynced; i++)
        if (!ctx->logs[i]->obsolete)
            n++;
    return n;
}

/* Retire a committed transaction whose remaining snapshots are either
 * persisted or superseded by newer snapshots already on disk. */
static void finish_context_locked(CacheOp *ctx) {
    ASSERT(ctx->committed && !ctx->finished);
    ASSERT(pending_count(ctx) == 0);
    _detach_from_list(&ctx->node);
    for (usize i = 0; i < ctx->nsynced; i++)
        cache_log_recycle_locked(ctx->logs[i]);
    ctx->nsynced = 0;
    ctx->finished = true;
    ASSERT(log.outstanding > 0);
    log.outstanding--;
    signal_done();
}

static bool has_older_overlap_locked(const CacheOp *ctx) {
    _for_in_list(node, &log.ops) {
        if (node == &log.ops)
            continue;
        CacheOp *other = container_of(node, CacheOp, node);
        if (other == ctx || other->finished)
            continue;
        for (usize i = 0; i < other->nsynced; i++) {
            for (usize j = 0; j < ctx->nsynced; j++) {
                if (other->logs[i]->block_no == ctx->logs[j]->block_no &&
                    other->logs[i]->version < ctx->logs[j]->version)
                    return true;
            }
        }
    }
    return false;
}

static CacheOp *next_committed_locked(void) {
    _for_in_list(node, &log.ops) {
        if (node == &log.ops)
            continue;
        CacheOp *ctx = container_of(node, CacheOp, node);
        if (ctx->committed && !has_older_overlap_locked(ctx))
            return ctx;
    }
    return NULL;
}

/* A failed device write makes the current committed log authoritative for
 * reboot recovery. Retire in-memory transaction bookkeeping without clearing
 * its on-disk header; the process continues with EIO and must be remounted. */
void cache_abort_device_error(void)
{
    acquire_spinlock(&lock);
    while (!_empty_list(&log.ops)) {
        CacheOp *ctx = container_of(log.ops.next, CacheOp, node);
        for (usize i = 0; i < ctx->nsynced; i++)
            cache_log_recycle_locked(ctx->logs[i]);
        ctx->nsynced = 0;
        _detach_from_list(&ctx->node);
        ctx->finished = true;
        cache_op_recycle_locked(ctx);
    }
    log.outstanding = 0;
    log.committing = false;
    signal_done();
    release_spinlock(&lock);
}

/**
    @brief persist the non-superseded part of one committed transaction.
 */
static void cache_checkpoint(CacheOp *ctx) {
    LogRecord *records[OP_MAX_NUM_BLOCKS];
    usize n = 0;

    acquire_spinlock(&lock);
    ASSERT(log.committing && ctx->committed && !ctx->finished);
    for (usize i = 0; i < ctx->nsynced; i++)
        if (!ctx->logs[i]->obsolete)
            records[n++] = ctx->logs[i];
    ASSERT(n > 0 && n <= log_capacity());
    release_spinlock(&lock);

    /* Redo data must reach stable storage before the header publishes it. */
    for (usize i = 0; i < n; i++) {
        device->write(sblock->log_start + 1 + i, records[i]->data);
        if (block_device_failed())
            goto device_error;
        crash_cut_after_write(sblock->log_start + 1 + i);
    }

    LogHeader committed;
    memset(&committed, 0, sizeof(committed));
    committed.num_blocks = n;
    for (usize i = 0; i < n; i++)
        committed.block_no[i] = records[i]->block_no;
    device->write(sblock->log_start, (u8 *)&committed);
    if (block_device_failed())
        goto device_error;
    crash_cut_after_write(sblock->log_start);

    /* Home writes may be torn by a crash; the published header repairs them.
     * The block device contract guarantees that a completed write remains
     * readable after a simulated crash. The snapshot is immutable while this
     * transaction is committing, so writing it directly preserves the redo
     * protocol without a redundant log read for every block. */
    for (usize i = 0; i < n; i++) {
        device->write(records[i]->block_no, records[i]->data);
        if (block_device_failed())
            goto device_error;
        crash_cut_after_write(records[i]->block_no);
    }
    __atomic_add_fetch(&block_write_count, 2 * n + 2, __ATOMIC_RELAXED);

    memset(&committed, 0, sizeof(committed));
    device->write(sblock->log_start, (u8 *)&committed);
    if (block_device_failed())
        goto device_error;
    crash_cut_after_write(sblock->log_start);

    acquire_spinlock(&lock);
    __atomic_add_fetch(&log_commit_count, 1, __ATOMIC_RELAXED);
    for (usize i = 0; i < n; i++)
        records[i]->obsolete = true;
    /* Older snapshots of these blocks are now redundant: the newer values are
     * known to be at their home locations. Later syncs receive larger version
     * numbers and are deliberately not marked obsolete. */
    _for_in_list(node, &log.ops) {
        if (node == &log.ops)
            continue;
        CacheOp *other = container_of(node, CacheOp, node);
        if (other == ctx)
            continue;
        for (usize i = 0; i < other->nsynced; i++) {
            LogRecord *old = other->logs[i];
            for (usize j = 0; j < n; j++) {
                if (old->block_no == records[j]->block_no &&
                    old->version < records[j]->version)
                    old->obsolete = true;
            }
        }
    }
    finish_context_locked(ctx);
    log.committing = false;
    signal_done();
    release_spinlock(&lock);
    return;

device_error:
    cache_abort_device_error();
}

// see `cache.h`.
static void cache_end_op(OpContext *ctx) {
    if (ctx == NULL)
        PANIC();
    if (block_device_failed()) {
        cache_abort_device_error();
        return;
    }
    if (ctx->op == NULL)
        return;

    acquire_spinlock(&lock);
    CacheOp *op = ctx->op;
    ASSERT(!op->committed && !op->finished);
    op->committed = true;

    for (;;) {
        if (op->finished) {
            cache_op_recycle_locked(op);
            release_spinlock(&lock);
            /* The retired operation is detached and no other CPU can reach
             * it. The pool now owns its storage. */
            return;
        }
        if (log.committing) {
            release_spinlock(&lock);
            unalertable_wait_sem(&log.done);
            acquire_spinlock(&lock);
            if (block_device_failed()) {
                release_spinlock(&lock);
                cache_abort_device_error();
                return;
            }
            continue;
        }

        CacheOp *candidate = next_committed_locked();
        if (candidate == NULL) {
            release_spinlock(&lock);
            unalertable_wait_sem(&log.done);
            acquire_spinlock(&lock);
            if (block_device_failed()) {
                release_spinlock(&lock);
                cache_abort_device_error();
                return;
            }
            continue;
        }

        if (pending_count(candidate) == 0) {
            finish_context_locked(candidate);
            continue;
        }

        log.committing = true;
        release_spinlock(&lock);
        cache_checkpoint(candidate);
        acquire_spinlock(&lock);
        if (block_device_failed()) {
            release_spinlock(&lock);
            return;
        }
        if (op->finished) {
            cache_op_recycle_locked(op);
            release_spinlock(&lock);
            return;
        }
    }
}

static INLINE usize cache_claim_bitmap_block(OpContext *ctx, Block *b,
                                               BitmapCell *bitmap, usize bno) {
    bitmap_set(bitmap, bno % BIT_PER_BLOCK);
    cache_sync(ctx, b);
    cache_release(b);
    __atomic_sub_fetch(&free_blocks_count, 1, __ATOMIC_RELAXED);

    // Zero-initialize the newly allocated block.
    Block *nb = cache_acquire(bno);
    memset(nb->data, 0, BLOCK_SIZE);
    cache_sync(ctx, nb);
    cache_release(nb);
    return bno;
}

// see `cache.h`.
static usize cache_try_alloc(OpContext *ctx) {
    if (ctx == NULL)
        PANIC();

    usize hint = __atomic_load_n(&alloc_hint, __ATOMIC_RELAXED);
    usize start = hint;
    if (start >= sblock->num_blocks)
        start = 0;
    usize scanned = 0;
    while (scanned < sblock->num_blocks) {
        usize block_base = start - start % BIT_PER_BLOCK;
        usize block_end = MIN(block_base + BIT_PER_BLOCK, sblock->num_blocks);
        usize bitmap_block = sblock->bitmap_start + block_base / BIT_PER_BLOCK;
        Block *b = cache_acquire(bitmap_block);
        BitmapCell *bitmap = (BitmapCell *)b->data;

        /* The hint is right for the common sequential-allocation and immediate
         * reuse paths. Keep that case on the original single-bit operation so
         * the grouped scan adds no word-scan overhead to O(1) allocations. */
        if (!bitmap_get(bitmap, start % BIT_PER_BLOCK)) {
            usize bno = cache_claim_bitmap_block(ctx, b, bitmap, start);
            allocation_hint_advance(hint, bno + 1);
            return bno;
        }

        /* Keep one bitmap block locked while inspecting all of its remaining
         * cells. Each 64-bit cell is tested at once; ctz selects the first free
         * bit without changing the original circular allocation order. */
        usize index = start + 1;
        scanned++;
        while (index < block_end) {
            usize cell = (index % BIT_PER_BLOCK) / BITMAP_BITS_PER_CELL;
            usize cell_base = block_base + cell * BITMAP_BITS_PER_CELL;
            usize offset = index - cell_base;
            usize count = MIN(BITMAP_BITS_PER_CELL - offset, block_end - index);
            BitmapCell free_bits = ~bitmap[cell];
            free_bits &= ~(BitmapCell)0 << offset;
            if (offset + count < BITMAP_BITS_PER_CELL)
                free_bits &= ((BitmapCell)1 << (offset + count)) - 1;

            if (free_bits != 0) {
                usize bit = (usize)__builtin_ctzll(free_bits);
                usize bno = cell_base + bit;
                cache_claim_bitmap_block(ctx, b, bitmap, bno);

                /* Advance past this block, or use the wrap sentinel at the end.
                 * The CAS only succeeds if no concurrent free lowered the hint
                 * and no other allocator published a newer starting point. */
                allocation_hint_advance(hint, bno + 1);
                return bno;
            }
            index += count;
            scanned += count;
        }
        cache_release(b);
        start = block_end;
        if (start >= sblock->num_blocks)
            start = 0;
    }
    return 0;
}

static usize cache_alloc(OpContext *ctx) {
    usize block_no = cache_try_alloc(ctx);
    if (block_no == 0)
        PANIC();
    return block_no;
}

// see `cache.h`.
static void cache_free(OpContext *ctx, usize block_no) {
    if (block_no >= sblock->num_blocks)
        return;

    usize bitmap_block = sblock->bitmap_start + block_no / BIT_PER_BLOCK;
    Block *b = cache_acquire(bitmap_block);
    BitmapCell *bitmap = (BitmapCell *)b->data;
    if (bitmap_get(bitmap, block_no % BIT_PER_BLOCK)) {
        bitmap_clear(bitmap, block_no % BIT_PER_BLOCK);
        cache_sync(ctx, b);
        __atomic_add_fetch(&free_blocks_count, 1, __ATOMIC_RELAXED);
    }
    cache_release(b);
    /* If the bit was already clear this is still a valid candidate. Lowering
     * is race-safe: another allocator may consume it first, leaving only a
     * stale hint that the next scan will skip. */
    allocation_hint_lower(block_no);
}

// see `cache.h`.
static void cache_free_many(OpContext *ctx, const u32 *block_nos, usize count) {
    if (count == 0)
        return;

    /* Visit each bitmap block once. Within that block all requested bits are
     * cleared under one cache ownership and published with one snapshot. The
     * nested scan is bounded by INODE_MAX_BLOCKS + 1 for inode cleanup and
     * avoids allocating a temporary sorting buffer in the kernel. */
    for (usize i = 0; i < count; i++) {
        usize block_no = block_nos[i];
        if (block_no >= sblock->num_blocks)
            continue;
        usize bitmap_block = sblock->bitmap_start + block_no / BIT_PER_BLOCK;

        bool seen = false;
        for (usize j = 0; j < i; j++) {
            usize previous = block_nos[j];
            if (previous < sblock->num_blocks &&
                sblock->bitmap_start + previous / BIT_PER_BLOCK == bitmap_block) {
                seen = true;
                break;
            }
        }
        if (seen)
            continue;

        Block *b = cache_acquire(bitmap_block);
        BitmapCell *bitmap = (BitmapCell *)b->data;
        bool changed = false;
        usize freed = 0;
        for (usize j = 0; j < count; j++) {
            usize candidate = block_nos[j];
            if (candidate >= sblock->num_blocks ||
                sblock->bitmap_start + candidate / BIT_PER_BLOCK != bitmap_block)
                continue;
            if (bitmap_get(bitmap, candidate % BIT_PER_BLOCK)) {
                bitmap_clear(bitmap, candidate % BIT_PER_BLOCK);
                changed = true;
                freed++;
            }
        }
        if (changed)
            cache_sync(ctx, b);
        cache_release(b);
        __atomic_add_fetch(&free_blocks_count, freed, __ATOMIC_RELAXED);
    }

    /* Match free(): even an already-clear or duplicate valid block is a valid
     * lower hint. The hint is advisory, so delaying these atomic updates until
     * all bitmap locks are released cannot affect correctness. */
    for (usize i = 0; i < count; i++) {
        if (block_nos[i] < sblock->num_blocks)
            allocation_hint_lower(block_nos[i]);
    }
}

BlockCache bcache = {
    .get_num_cached_blocks = get_num_cached_blocks,
    .acquire = cache_acquire,
    .release = cache_release,
    .begin_op = cache_begin_op,
    .sync = cache_sync,
    .end_op = cache_end_op,
    .alloc = cache_alloc,
    .try_alloc = cache_try_alloc,
    .free = cache_free,
    .free_many = cache_free_many,
};

void cache_stats_fill(struct os_stats_v1 *stats) {
    stats->blocks_total = sblock->num_blocks;
    stats->blocks_free = __atomic_load_n(&free_blocks_count, __ATOMIC_RELAXED);
    stats->cache_hits = __atomic_load_n(&cache_hit_count, __ATOMIC_RELAXED);
    stats->cache_misses = __atomic_load_n(&cache_miss_count, __ATOMIC_RELAXED);
    stats->block_reads = __atomic_load_n(&block_read_count, __ATOMIC_RELAXED);
    stats->block_writes = __atomic_load_n(&block_write_count, __ATOMIC_RELAXED);
    stats->log_commits = __atomic_load_n(&log_commit_count, __ATOMIC_RELAXED);
}
