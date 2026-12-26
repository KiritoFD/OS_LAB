#include <aarch64/intrinsic.h>
#include <kernel/cpu.h>
#include <driver/aux_device.h>
#include <driver/gpio.h>
#include <driver/uart.h>
#include <driver/interrupt.h>
#include <kernel/console.h>

static u64 tx_bytes;

static void uartintr(void)
{
    /* Drain the FIFO in one interrupt; RTIM also delivers short input lines. */
    while (!(device_get_u32(UART_FR) & FR_RXFE))
        console_intr((char)device_get_u32(UART_DR));
    device_put_u32(UART_ICR, UART_RXIC | UART_RTIC);
}

/* Drain at the scheduler tick as a fallback for hosts that batch serial input
 * while the PL011 receive IRQ is being acknowledged. Both paths execute on
 * CPU 0, so the destructive DR register still has exactly one consumer. */
void uart_poll(void)
{
    while (!(device_get_u32(UART_FR) & FR_RXFE))
        console_intr((char)device_get_u32(UART_DR));
}

void uart_init()
{
    device_put_u32(UART_CR, 0);
    device_put_u32(UART_LCRH, LCRH_FEN | LCRH_WLEN_8BIT);
    device_put_u32(UART_CR, 0x301);
    device_put_u32(UART_ICR, UART_RXIC | UART_RTIC | UART_TXIC);
    set_interrupt_handler(UART_IRQ, uartintr);
    /* RX/timeout only. TXIM is level-triggered whenever the FIFO has room. */
    device_put_u32(UART_IMSC, UART_RXIC | UART_RTIC);
    delay_us(5);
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
