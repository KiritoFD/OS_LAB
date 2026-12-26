#include <aarch64/intrinsic.h>
#include <kernel/cpu.h>
#include <driver/aux_device.h>
#include <driver/gpio.h>
#include <driver/uart.h>
#include <driver/interrupt.h>
#include <kernel/console.h>

static void uartintr(void)
{
    /* CPU 0 is the sole reader of the destructive PL011 data register.
     * Acknowledge before draining so a later arrival stays pending. */
    device_put_u32(UART_ICR, UART_RXIC | UART_RTIC);
    while (!(device_get_u32(UART_FR) & FR_RXFE)) {
        char c = (char)device_get_u32(UART_DR);
        console_intr(c);
    }
}

void uart_init()
{
    device_put_u32(UART_CR, 0);
    /* A one-byte receive threshold also delivers individual editing keys. */
    device_put_u32(UART_LCRH, LCRH_WLEN_8BIT);
    device_put_u32(UART_CR, 0x301);
    device_put_u32(UART_ICR, UART_RXIC | UART_RTIC | UART_TXIC);
    set_interrupt_handler(UART_IRQ, uartintr);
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
}

__attribute__((weak, alias("uart_put_char"))) void putch(char);
