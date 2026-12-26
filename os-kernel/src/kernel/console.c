#include <kernel/console.h>
#include <kernel/ipc.h>
#include <aarch64/mmu.h>
#include <kernel/pt.h>
#include <kernel/syscall.h>
#include <kernel/sched.h>
#include <driver/uart.h>
#include <common/string.h>
#include <errno.h>

#define CONSOLE_EOF 0x100

struct console cons;
static u64 rx_bytes;

static void console_emit(char c)
{
    uart_put_char(c);
}

void console_init()
{
    ipc_init();
    init_spinlock(&cons.lock);
    init_spinlock(&cons.output_lock);
    init_sleeplock(&cons.read_lock);
    init_sem(&cons.sem, 0);
    cons.read_idx = cons.write_idx = cons.edit_idx = 0;
    cons.full_end = 0;
    cons.full_submit = false;
    cons.eof_pending = false;
    cons.last_was_cr = false;
    memset(cons.buf, 0, sizeof(cons.buf));
}

/** Write n bytes from the user buffer to the UART. */
isize console_write(Inode *ip, char *buf, isize n)
{
    (void)ip;
    if (n <= 0)
        return 0;
    SpinLock *lock = &cons.output_lock;
    acquire_spinlock(lock);
    for (isize i = 0; i < n; i++) {
        char c;
        if (copyin_prepared(&thisproc()->pgdir, &c, buf + i, 1) != 0) {
            release_spinlock(lock);
            return i > 0 ? i : -EFAULT;
        }
        console_emit(c);
    }
    release_spinlock(lock);
    return n;
}

/** Read committed input records. Ctrl-D is consumed once and never sticks. */
isize console_read(Inode *ip, char *dst, isize n)
{
    (void)ip;
    if (n <= 0)
        return 0;
    if (!acquire_sleeplock(&cons.read_lock))
        return -EINTR;

    isize got = 0;
    isize error = 0;
    while (got < n) {
        acquire_spinlock(&cons.lock);
        if (cons.read_idx != cons.write_idx) {
            u16 c = cons.buf[cons.read_idx];
            if (c == CONSOLE_EOF) {
                if (got == 0)
                    cons.read_idx = (cons.read_idx + 1) % IBUF_SIZE;
                release_spinlock(&cons.lock);
                break;
            }
            /* Serialize consumers but do the potentially faulting copy with
             * no terminal spinlock held. Failed copyout leaves the byte queued. */
            release_spinlock(&cons.lock);
            if (copyout(&thisproc()->pgdir, dst + got, &c, 1) != 0) {
                error = -EFAULT;
                break;
            }
            acquire_spinlock(&cons.lock);
            cons.read_idx = (cons.read_idx + 1) % IBUF_SIZE;
            got++;
            bool submitted_full = cons.full_submit &&
                                  cons.read_idx == cons.full_end;
            if (c == '\n' || submitted_full) {
                if (submitted_full)
                    cons.full_submit = false;
                release_spinlock(&cons.lock);
                break;
            }
            release_spinlock(&cons.lock);
            continue;
        }
        if (cons.eof_pending) {
            if (got == 0) {
                cons.eof_pending = false;
                cons.full_submit = false;
            }
            release_spinlock(&cons.lock);
            break;
        }
        if (cons.full_submit) {
            cons.full_submit = false;
            release_spinlock(&cons.lock);
            break;
        }
        if (!wait_sem_unlock(&cons.sem, &cons.lock))
            error = -EINTR;
        if (error)
            break;
    }
    release_sleeplock(&cons.read_lock);
    return got > 0 ? got : error;
}

/** Number of complete records currently available to poll/read. */
isize console_buffered()
{
    acquire_spinlock(&cons.lock);
    isize ready = 0;
    usize i = cons.read_idx;
    while (i != cons.write_idx) {
        u16 c = cons.buf[i];
        i = (i + 1) % IBUF_SIZE;
        if (c == '\n' || c == CONSOLE_EOF)
            ready++;
    }
    if (cons.full_submit || cons.eof_pending)
        ready++;
    release_spinlock(&cons.lock);
    return ready;
}

u64 console_rx_bytes(void)
{
    return __atomic_load_n(&rx_bytes, __ATOMIC_RELAXED);
}

u64 console_tx_bytes(void)
{
    return uart_tx_bytes();
}

static bool console_full_locked(void)
{
    return (cons.edit_idx + 1) % IBUF_SIZE == cons.read_idx;
}

static void console_backspace_locked(void)
{
    if (cons.edit_idx == cons.write_idx)
        return;
    cons.edit_idx = (cons.edit_idx + IBUF_SIZE - 1) % IBUF_SIZE;
    cons.buf[cons.edit_idx] = 0;
    console_emit('\b');
    console_emit(' ');
    console_emit('\b');
}

/** UART input editing and canonical record commit. */
void console_intr(char c)
{
    acquire_spinlock(&cons.lock);
    __atomic_add_fetch(&rx_bytes, 1, __ATOMIC_RELAXED);
    if (cons.eof_pending) {
        release_spinlock(&cons.lock);
        return;
    }

    if (c == '\n' && cons.last_was_cr) {
        cons.last_was_cr = false;
        release_spinlock(&cons.lock);
        return;
    }
    cons.last_was_cr = c == '\r';

    if (c == C('H') || c == 0x7f) {
        console_backspace_locked();
    } else if (c == C('U')) {
        while (cons.edit_idx != cons.write_idx)
            console_backspace_locked();
    } else if (c == C('D')) {
        console_emit('^');
        console_emit('D');
        if (console_full_locked()) {
            cons.write_idx = cons.edit_idx;
            cons.eof_pending = true;
        } else {
            cons.buf[cons.edit_idx] = CONSOLE_EOF;
            cons.edit_idx = (cons.edit_idx + 1) % IBUF_SIZE;
            cons.write_idx = cons.edit_idx;
        }
        post_sem_all_once(&cons.sem);
        ipc_poll_wake();
    } else if (c == '\n' || c == '\r') {
        console_emit('\n');
        if (console_full_locked()) {
            /* Submit the full segment as a short record rather than leaving
             * the reader asleep because no slot remains for a newline. */
            cons.full_end = cons.edit_idx;
            cons.write_idx = cons.edit_idx;
            cons.full_submit = true;
        } else {
            cons.buf[cons.edit_idx] = '\n';
            cons.edit_idx = (cons.edit_idx + 1) % IBUF_SIZE;
            cons.write_idx = cons.edit_idx;
        }
        post_sem_all_once(&cons.sem);
        ipc_poll_wake();
    } else if (c >= ' ' && c < 0x7f && !console_full_locked()) {
        cons.buf[cons.edit_idx] = (u8)c;
        cons.edit_idx = (cons.edit_idx + 1) % IBUF_SIZE;
        console_emit(c);
    }
    release_spinlock(&cons.lock);
}
