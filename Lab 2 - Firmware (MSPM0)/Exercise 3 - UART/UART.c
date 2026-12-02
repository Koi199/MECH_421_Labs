#include "ti_msp_dl_config.h"

/*
 * UART0 from scratch: 9600 baud, 8N1, TX on PA10, RX on PA11.
 * Assumes BUSCLK = 32 MHz (default SYSOSC/MCLK, no SYSCTL init).
 * baud = 32e6 / (16 * (IBRD + FBRD/64)) -> IBRD = 208, FBRD = 21 -> ~9600
 */
volatile uint8_t receivedData;

static void UART0_init(void)
{
    // 1. Reset, then power up the peripheral (must precede any UART0 register access)
    UART0->GPRCM.RSTCTL = UART_RSTCTL_KEY_UNLOCK_W | UART_RSTCTL_RESETSTKYCLR_CLR | UART_RSTCTL_RESETASSERT_ASSERT;
    UART0->GPRCM.PWREN  = UART_PWREN_KEY_UNLOCK_W | UART_PWREN_ENABLE_ENABLE;
    delay_cycles(POWER_STARTUP_DELAY);

    // 2. Clock: choose the source and divider (reset clears these)
    UART0->CLKSEL = UART_CLKSEL_BUSCLK_SEL_ENABLE;
    UART0->CLKDIV = UART_CLKDIV_RATIO_DIV_BY_1;

    // 3. Pins: PA10 = UART0_TX, PA11 = UART0_RX (input buffer enabled)
    IOMUX->SECCFG.PINCM[IOMUX_PINCM21] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM21_PF_UART0_TX;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM22] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM22_PF_UART0_RX | IOMUX_PINCM_INENA_ENABLE;

    // 4. Keep the UART disabled while configuring
    UART0->CTL0 &= ~UART_CTL0_ENABLE_MASK;

    // 5. Baud rate: 16x oversampling, divisor 208 + 21/64
    UART0->CTL0 = UART_CTL0_MODE_UART | UART_CTL0_HSE_OVS16 | UART_CTL0_TXE_ENABLE | UART_CTL0_RXE_ENABLE;
    UART0->IBRD = 17; //115200
    UART0->FBRD = 23;

    // 6. Frame format: 8 data bits, no parity, 1 stop bit
    UART0->LCRH = UART_LCRH_WLEN_DATABIT8;

    // 6.5 Interrupt setup
    UART0->CPU_INT.ICLR = UART_CPU_INT_ICLR_RXINT_CLR;
    UART0->CPU_INT.IMASK = UART_CPU_INT_IMASK_RXINT_SET;
    NVIC->ISER[0] = 1u << UART0_INT_IRQn; // Enable interrupt vector

    // 7. Enable
    UART0->CTL0 |= UART_CTL0_ENABLE_ENABLE;
}

static void UART0_putc(char c)
{
    while (UART0->STAT & UART_STAT_TXFF_MASK);   // wait while TX FIFO is full
    UART0->TXDATA = c;
}

int main(void)
{
    SYSCFG_DL_init();
    UART0_init();

    while (1) {
    }
}

extern void UART0_IRQHandler(void) {
    switch (UART0->CPU_INT.IIDX){
        case DL_UART_MAIN_IIDX_TX:
            break;

        case DL_UART_MAIN_IIDX_RX:
            receivedData = UART0->RXDATA;
            UART0_putc(receivedData);
            receivedData += 1;
            UART0_putc(receivedData);
            break;
    }
}
