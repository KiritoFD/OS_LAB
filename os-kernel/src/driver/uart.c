#include <aarch64/intrinsic.h>
#include <kernel/cpu.h>
#include <driver/aux_device.h>
#include <driver/gpio.h>
#include <driver/uart.h>
#include <driver/interrupt.h>
#include <kernel/console.h>

static u64 tx_bytes;

void uart_poll()
{
    while (!(device_get_u32(UART_FR) & FR_RXFE)) {
        char c = (char)device_get_u32(UART_DR);
        console_intr(c);
    }
}

void uart_init()
{
    device_put_u32(UART_CR, 0);
    device_put_u32(UART_LCRH, LCRH_FEN | LCRH_WLEN_8BIT);
    device_put_u32(UART_CR, 0x301);
    device_put_u32(UART_ICR, UART_RXIC | UART_TXIC);
    /* Console input is drained by the 10 ms clock tick. QEMU's PL011 keeps
     * TXINTR asserted while its transmit FIFO has room, so enabling UART
     * interrupts without a transmit queue causes an interrupt storm. */
    device_put_u32(UART_IMSC, 0);
    delay_us(5);
}

char uart_get_char()
{
    if (device_get_u32(UART_FR) & FR_RXFE)
        return -1;
    return device_get_u32(UART_DR);
}

void uart_put_char(char c)
{
    /* Bounded spin: if the host stops draining the pty, QEMU keeps the
     * TX FIFO full and an unbounded wait here would wedge the CPU with
     * (possibly) the console lock held, silencing the whole machine.
     * Dropping the character is far better than a system-wide stall. */
    int spins = 0;
    while ((device_get_u32(UART_FR) & FR_TXFF) && ++spins < 1000000)
        ;
    if (spins >= 1000000)
        return;
    device_put_u32(UART_DR, c);
    __atomic_add_fetch(&tx_bytes, 1, __ATOMIC_RELAXED);
}

u64 uart_tx_bytes(void)
{
    return __atomic_load_n(&tx_bytes, __ATOMIC_RELAXED);
}

__attribute__((weak, alias("uart_put_char"))) void putch(char);
