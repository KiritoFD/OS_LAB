#include <kernel/console.h>
#include <aarch64/intrinsic.h>
#include <aarch64/mmu.h>
#include <kernel/pt.h>
#include <kernel/sched.h>
#include <kernel/printk.h>
#include <driver/uart.h>
#include <common/string.h>
#include <errno.h>

struct console cons;

void console_init()
{
    init_spinlock(&cons.lock);
    init_sem(&cons.sem, 0);
    cons.read_idx = cons.write_idx = cons.edit_idx = 0;
    cons.eof = false;
    memset(cons.buf, 0, sizeof(cons.buf));
}

/**
 * console_write - write n bytes from buf to the UART.
 */
isize console_write(Inode *ip, char *buf, isize n)
{
    (void)ip;
    for (isize i = 0; i < n; i++) {
        PTEntriesPtr pte = get_pte(&thisproc()->pgdir, (u64)buf + i, false);
        if (pte == NULL || !(*pte & PTE_VALID) || !(*pte & PTE_USER))
            return i > 0 ? i : -EFAULT;
        char c = *(char *)(P2K(PTE_ADDRESS(*pte)) +
                           (((u64)buf + i) & (PAGE_SIZE - 1)));
        uart_put_char(c);
    }
    return n;
}

/**
 * console_read - read up to n bytes from the input ring buffer, blocking
 * through the semaphore when the buffer is empty.
 */
isize console_read(Inode *ip, char *dst, isize n)
{
    (void)ip;
    if (n <= 0)
        return 0;
    isize got = 0;
    while (got < n) {
        acquire_spinlock(&cons.lock);
        if (cons.read_idx != cons.write_idx) {
            char c = cons.buf[cons.read_idx];
            cons.read_idx = (cons.read_idx + 1) % IBUF_SIZE;
            if (c == C('D'))
                cons.eof = true;
            release_spinlock(&cons.lock);
            if (c == C('D')) {
                /* Ctrl-D is an input record, not a byte delivered to stdio.
                 * Return buffered bytes first, then report persistent EOF. */
                return got;
            }
            if (copyout_prepared(&thisproc()->pgdir, dst + got, &c, 1) != 0)
                return got > 0 ? got : -EFAULT;
            got++;
            /* A completed line ends the read: stdio callers (fgets) need
             * the newline back so they can process the line. Blocking
             * until the full request is filled would swallow the command
             * and wait forever for more input. */
            if (c == '\n')
                break;
            continue;
        }
        if (cons.eof) {
            release_spinlock(&cons.lock);
            return got;
        }
        release_spinlock(&cons.lock);
        /* Wait for input. An interrupted wait is reported to the caller
         * instead of being mistaken for a completed line. */
        if (!wait_sem(&cons.sem))
            return got > 0 ? got : -EINTR;
    }
    return got;
}

/**
 * console_buffered - number of whole buffered lines available to readers.
 * Used by the ppoll() emulation to report POLLIN readiness.
 */
isize console_buffered()
{
    acquire_spinlock(&cons.lock);
    isize n = 0;
    usize i = cons.read_idx;
    while (i != cons.write_idx) {
        char c = cons.buf[i];
        i = (i + 1) % IBUF_SIZE;
        if (c == '\n' || c == C('D'))
            n++;
    }
    release_spinlock(&cons.lock);
    return n;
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
    uart_put_char('\b');
    uart_put_char(' ');
    uart_put_char('\b');
}

/**
 * console_intr - called by the UART interrupt for each received character.
 * Handles backspace and line editing; a completed line is made readable by
 * moving write_idx and waking a blocked reader.
 */
void console_intr(char c)
{
    acquire_spinlock(&cons.lock);
    if (c == C('H') || c == 0x7f) {
        console_backspace_locked();
    } else if (c == C('U')) {
        while (cons.edit_idx != cons.write_idx)
            console_backspace_locked();
    } else if (c == C('D')) {
        if (!console_full_locked()) {
            cons.buf[cons.edit_idx] = c;
            cons.edit_idx = (cons.edit_idx + 1) % IBUF_SIZE;
            cons.write_idx = cons.edit_idx;
            uart_put_char('^');
            uart_put_char('D');
            post_sem(&cons.sem);
        }
    } else if (c == '\n' || c == '\r') {
        if (!console_full_locked()) {
            uart_put_char('\n');
            cons.buf[cons.edit_idx] = '\n';
            cons.edit_idx = (cons.edit_idx + 1) % IBUF_SIZE;
            cons.write_idx = cons.edit_idx;
            post_sem(&cons.sem);
        }
    } else if (c >= ' ' && c < 0x7f) {
        if (!console_full_locked()) {
            cons.buf[cons.edit_idx] = c;
            cons.edit_idx = (cons.edit_idx + 1) % IBUF_SIZE;
            uart_put_char(c);
        }
    }
    release_spinlock(&cons.lock);
}
