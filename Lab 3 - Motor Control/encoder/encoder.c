#include <stdbool.h>
#include <stdint.h>
#include "ti_msp_dl_config.h"

/* =====================================================================================
 *  MSPM0G3507 - motor control over UART + encoder position streamed back over UART
 *  INTERRUPT / EVENT-DRIVEN VERSION: nothing in the firmware waits on the UART.
 *
 *  Architecture
 *    UART0 RX interrupt  : drains received bytes, parses command packets, posts EV_CMD
 *    UART0 TX interrupt  : drains the TX ring buffer into the UART, masks itself when empty
 *    TIMG7 interrupt     : every 1/SAMPLE_HZ s, snapshots the TIMG8 count, posts EV_SAMPLE
 *    main loop           : sleeps (WFI); wakes on an event and runs its handler:
 *                            EV_CMD    -> apply the motor command
 *                            EV_SAMPLE -> queue a position packet into the TX ring buffer
 *
 *  Motor   : PA21 (TIMA0 CC0) and PA24 (TIMG0 CC1) PWM, driver reset on PA14
 *  Encoder : PA1 (PINCM2, TIMG8_C0 = PHA), PA0 (PINCM1, TIMG8_C1 = PHB), TIMG8 in QEI mode
 *  UART0   : PA10 TX / PA11 RX, 115200 8N1 @ 32 MHz
 *
 *  PC -> board (motor command, 5 bytes):
 *      255, direction, duty high, duty low, esc
 *        direction: 1 = clockwise, anything else = counter-clockwise
 *        duty = (high << 8) | low, 0 = stop, clamped to MAX_DUTY (0..65535 = 0..100 %)
 *        esc: bit0 = low byte was 255, bit1 = high byte was 255 (sent as 254 by the PC)
 *
 *  board -> PC (encoder position, 4 bytes, SAMPLE_HZ times per second):
 *      255, position high, position low, esc
 *        esc: bit0 = low byte was 255, bit1 = high byte was 255 (sent as 254)
 * ===================================================================================== */

/* ---------------- Config ---------------- */
#define CPU_CLK_HZ     32000000u
#define UART_BAUD      115200u
#define SAMPLE_HZ      250u                 /* >= 200 Hz */

// PWM: down-counting, pin goes HIGH at load and LOW at compare
// high time ~ (LOAD - CC)  ->  smaller CC = higher duty, CC = LOAD = ~0% duty
// Frequency = 32 MHz / 65535 ~ 488 Hz
#define PWM_PERIOD     0xFFFFu
#define CC_IDLE        (PWM_PERIOD - 1)     // == LOAD -> ~0% duty

#define MAX_DUTY_PCT   80
#define MAX_DUTY       ((uint32_t)PWM_PERIOD * MAX_DUTY_PCT / 100)

#define DRV_RESET      DL_GPIO_PIN_14       // output: low = driver held in reset
#define START_BYTE     0xFF

/* Debug: toggle an LED on every valid motor command, so you can see commands arrive.
 * Set to 0 to disable.  PA28 (PINCM3) is dev-board LED D1; change if that pin is used elsewhere. */
#define CMD_LED_DEBUG  1
#define CMD_LED_PIN    (1u << 28)

/* ---------------- Events (set in ISRs, consumed by main) ---------------- */
#define EV_SAMPLE      0x01u
#define EV_CMD         0x02u

static volatile uint32_t g_events;          // bit mask of pending events
static volatile uint16_t g_count;           // latest encoder snapshot (TIMG7 ISR)
static volatile uint8_t  g_cmdDir;          // latest motor command (RX ISR)
static volatile uint16_t g_cmdDuty;

/* ---------------- Motor ---------------- */
// Sign-magnitude drive: one pin idles low, the other carries the PWM.
//   clockwise:         PA24 (TIMG0 CC1) PWM, PA21 (TIMA0 CC0) idle
//   counter-clockwise: PA21 (TIMA0 CC0) PWM, PA24 (TIMG0 CC1) idle
static void motors_off(void)
{
    TIMA0->COUNTERREGS.CC_01[0] = CC_IDLE;
    TIMG0->COUNTERREGS.CC_01[1] = CC_IDLE;
}

static void motor_apply(uint8_t direction, uint32_t duty)
{
    if (duty == 0) {                                // 0 = stop
        motors_off();
        return;
    }
    if (duty > MAX_DUTY) duty = MAX_DUTY;           // clamp to MAX_DUTY_PCT

    // bigger duty -> smaller CC -> longer high time
    uint16_t cc_duty = (uint16_t)(CC_IDLE - duty);

    if (direction == 1) {                           // clockwise
        TIMA0->COUNTERREGS.CC_01[0] = CC_IDLE;
        TIMG0->COUNTERREGS.CC_01[1] = cc_duty;
    } else {                                        // counter-clockwise
        TIMG0->COUNTERREGS.CC_01[1] = CC_IDLE;
        TIMA0->COUNTERREGS.CC_01[0] = cc_duty;
    }
}

/* ---------------- UART TX ring buffer (producer: main, consumer: pump) ---------------- */
#define TXQ_SIZE       64u                  // power of two
#define TXQ_MASK       (TXQ_SIZE - 1u)

static volatile uint8_t txq[TXQ_SIZE];
static volatile uint8_t txq_head;           // next slot to write (main)
static volatile uint8_t txq_tail;           // next slot to send  (pump)

// Move bytes from the ring into the UART while it has room. Runs from the TX ISR, or from main
// with interrupts disabled. Masks the TX interrupt when the ring is empty, enables it otherwise.
static void tx_pump(void)
{
    while (txq_tail != txq_head && !(UART0->STAT & UART_STAT_TXFF_SET)) {
        UART0->TXDATA = txq[txq_tail];
        txq_tail = (uint8_t)((txq_tail + 1u) & TXQ_MASK);
    }
    if (txq_tail == txq_head)
        UART0->CPU_INT.IMASK &= ~UART_CPU_INT_IMASK_TXINT_SET;
    else
        UART0->CPU_INT.IMASK |= UART_CPU_INT_IMASK_TXINT_SET;
}

// Queue n bytes without ever waiting. Returns false (and drops the packet) if the ring is full.
static bool tx_enqueue(const uint8_t *p, uint8_t n)
{
    uint8_t used = (uint8_t)((txq_head - txq_tail) & TXQ_MASK);
    if ((TXQ_SIZE - 1u - used) < n) return false;

    uint8_t h = txq_head;
    for (uint8_t i = 0; i < n; i++) {
        txq[h] = p[i];
        h = (uint8_t)((h + 1u) & TXQ_MASK);
    }
    txq_head = h;                           // publish after the data is written

    __disable_irq();
    tx_pump();                              // start sending / arm the TX interrupt
    __enable_irq();
    return true;
}

/* ---------------- UART RX: byte-by-byte command parser (called from the RX ISR) ---------------- */
static void rx_byte(uint8_t b)
{
    static uint8_t buf[4];                  // direction, high, low, esc
    static int n = -1;                      // -1 = waiting for start byte

    if (b == START_BYTE) {                  // start byte always resyncs
        n = 0;
        return;
    }
    if (n < 0) return;

    buf[n++] = b;
    if (n == 4) {
        uint8_t hi = buf[1];
        uint8_t lo = buf[2];
        if (buf[3] & 0x02) hi = 255;
        if (buf[3] & 0x01) lo = 255;

        g_cmdDir  = buf[0];
        g_cmdDuty = (uint16_t)(((uint16_t)hi << 8) | lo);
        g_events |= EV_CMD;
        n = -1;
    }
}

void UART0_IRQHandler(void)
{
    switch (UART0->CPU_INT.IIDX) {
        case UART_CPU_INT_IIDX_STAT_RXIFG:
            while (!(UART0->STAT & UART_STAT_RXFE_SET))     // drain everything that has arrived
                rx_byte((uint8_t)UART0->RXDATA);
            break;
        case UART_CPU_INT_IIDX_STAT_TXIFG:
            tx_pump();
            break;
        default:
            break;
    }
}

/* ---------------- Sample timer interrupt ---------------- */
void TIMG7_IRQHandler(void)
{
    if (TIMG7->CPU_INT.IIDX == GPTIMER_CPU_INT_IIDX_STAT_Z) {
        g_count   = (uint16_t)TIMG8->COUNTERREGS.CTR;       // snapshot encoder position
        g_events |= EV_SAMPLE;
    }
}

/* ---------------- Event handlers (run in main) ---------------- */
static void handle_cmd(void)
{
    __disable_irq();
    uint8_t  dir  = g_cmdDir;
    uint16_t duty = g_cmdDuty;
    __enable_irq();

    motor_apply(dir, duty);

#if CMD_LED_DEBUG
    GPIOA->DOUTTGL31_0 = CMD_LED_PIN;
#endif
}

static void handle_sample(void)
{
    __disable_irq();
    uint16_t pos = g_count;
    __enable_irq();

    uint8_t hi  = (pos >> 8) & 0xFF;
    uint8_t lo  =  pos       & 0xFF;
    uint8_t esc = 0;
    if (hi == 255) { hi = 254; esc |= 0x02; }   // bit1: high byte was 255
    if (lo == 255) { lo = 254; esc |= 0x01; }   // bit0: low byte was 255

    uint8_t pkt[4] = { START_BYTE, hi, lo, esc };
    tx_enqueue(pkt, 4);                         // never blocks; drops the packet if the ring is full
}

/* ---------------- Init ---------------- */
static void power_init(void)
{
    UART0->GPRCM.RSTCTL = UART_RSTCTL_KEY_UNLOCK_W | UART_RSTCTL_RESETSTKYCLR_CLR | UART_RSTCTL_RESETASSERT_ASSERT;
    UART0->GPRCM.PWREN  = UART_PWREN_KEY_UNLOCK_W  | UART_PWREN_ENABLE_ENABLE;
    GPIOA->GPRCM.RSTCTL = GPIO_RSTCTL_KEY_UNLOCK_W | GPIO_RSTCTL_RESETSTKYCLR_CLR | GPIO_RSTCTL_RESETASSERT_ASSERT;
    GPIOA->GPRCM.PWREN  = GPIO_PWREN_KEY_UNLOCK_W  | GPIO_PWREN_ENABLE_ENABLE;
    TIMA0->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMA0->GPRCM.PWREN  = GPTIMER_PWREN_KEY_UNLOCK_W  | GPTIMER_PWREN_ENABLE_ENABLE;
    TIMG0->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG0->GPRCM.PWREN  = GPTIMER_PWREN_KEY_UNLOCK_W  | GPTIMER_PWREN_ENABLE_ENABLE;
    TIMG7->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG7->GPRCM.PWREN  = GPTIMER_PWREN_KEY_UNLOCK_W  | GPTIMER_PWREN_ENABLE_ENABLE;
    TIMG8->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG8->GPRCM.PWREN  = GPTIMER_PWREN_KEY_UNLOCK_W  | GPTIMER_PWREN_ENABLE_ENABLE;
    delay_cycles(POWER_STARTUP_DELAY);
}

// Common setup for one PWM timer: BUSCLK, no divide, down-count
static void pwm_timer_init(GPTIMER_Regs *tim, uint32_t ccpOutputs)
{
    tim->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE;
    tim->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_1;
    tim->COMMONREGS.CPS = 0;
    tim->COUNTERREGS.LOAD = PWM_PERIOD - 1;

    // high on load, low on compare, start at ~0%
    tim->COUNTERREGS.CCACT_01[0] = GPTIMER_CCACT_01_LACT_CCP_HIGH | GPTIMER_CCACT_01_CDACT_CCP_LOW;
    tim->COUNTERREGS.CCACT_01[1] = GPTIMER_CCACT_01_LACT_CCP_HIGH | GPTIMER_CCACT_01_CDACT_CCP_LOW;
    tim->COUNTERREGS.CC_01[0] = CC_IDLE;
    tim->COUNTERREGS.CC_01[1] = CC_IDLE;

    tim->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED;
    tim->COMMONREGS.CCPD    = ccpOutputs;
    tim->COUNTERREGS.CTRCTL = GPTIMER_CTRCTL_CM_DOWN | GPTIMER_CTRCTL_REPEAT_REPEAT_1 | GPTIMER_CTRCTL_EN_ENABLED;
}

static void pwm_init(void)
{
    IOMUX->SECCFG.PINCM[IOMUX_PINCM46] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM46_PF_TIMA0_CCP0; // PA21
    IOMUX->SECCFG.PINCM[IOMUX_PINCM54] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM54_PF_TIMG0_CCP1; // PA24

    pwm_timer_init(TIMA0, GPTIMER_CCPD_C0CCP0_OUTPUT);
    pwm_timer_init(TIMG0, GPTIMER_CCPD_C0CCP1_OUTPUT);
}

static void driver_init(void)
{
    IOMUX->SECCFG.PINCM[IOMUX_PINCM36] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM36_PF_GPIOA_DIO14; // driver reset

    // Hold driver in reset, then release and wait ~10 ms
    GPIOA->DOUTCLR31_0 = DRV_RESET;
    GPIOA->DOESET31_0  = DRV_RESET;
    GPIOA->DOUTSET31_0 = DRV_RESET;
    delay_cycles(CPU_CLK_HZ / 100);
}

#if CMD_LED_DEBUG
static void led_init(void)
{
    IOMUX->SECCFG.PINCM[IOMUX_PINCM3] = IOMUX_PINCM_PC_CONNECTED | 1;   // PA28 as GPIO
    GPIOA->DOUTCLR31_0 = CMD_LED_PIN;
    GPIOA->DOESET31_0  = CMD_LED_PIN;
}
#endif

/* TIMG8: QEI 2-signal mode, 16-bit position (LOAD = 0xFFFF) */
static void qei_init(void)
{
    // Encoder pins -> TIMG8 CCP0 (PHA) / CCP1 (PHB), input buffer on, pull-up on
    IOMUX->SECCFG.PINCM[IOMUX_PINCM2] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM_INENA_ENABLE |
                                        IOMUX_PINCM_PIPU_ENABLE | IOMUX_PINCM2_PF_TIMG8_CCP0;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM1] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM_INENA_ENABLE |
                                        IOMUX_PINCM_PIPU_ENABLE | IOMUX_PINCM1_PF_TIMG8_CCP1;

    // a. clock: 32 MHz, no division
    TIMG8->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE;
    TIMG8->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_1;
    TIMG8->COMMONREGS.CPS = 0;
    TIMG8->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED;

    // b. both channels capture mode
    TIMG8->COUNTERREGS.CCCTL_01[0] = GPTIMER_CCCTL_01_COC_CAPTURE;
    TIMG8->COUNTERREGS.CCCTL_01[1] = GPTIMER_CCCTL_01_COC_CAPTURE;

    // c. both channels input
    TIMG8->COMMONREGS.CCPD |= GPTIMER_CCPD_C0CCP0_INPUT | GPTIMER_CCPD_C0CCP1_INPUT;

    // d. LOAD = encoder resolution (the counter wraps through 0 and 0xFFFF by itself)
    TIMG8->COUNTERREGS.LOAD = 0xFFFF;

    // e. QEI 2-input mode (CAC = CZC = CLC = 4h), up/down, auto-repeat, start at LOAD.
    //    Must be '=' not '|=': these fields reset to 7h, and 7h | 4h is still 7h.
    TIMG8->COUNTERREGS.CTRCTL = GPTIMER_CTRCTL_CAC_QEI_2INP |
                                GPTIMER_CTRCTL_CZC_QEI_2INP |
                                GPTIMER_CTRCTL_CLC_QEI_2INP |
                                GPTIMER_CTRCTL_CVAE_LDVAL   |
                                GPTIMER_CTRCTL_CM_UP_DOWN   |
                                GPTIMER_CTRCTL_REPEAT_REPEAT_1;

    // f. enable the counter
    TIMG8->COUNTERREGS.CTRCTL |= GPTIMER_CTRCTL_EN_ENABLED;
}

/* TIMG7: periodic sample tick (separate from the encoder timer) */
static void sample_timer_init(void)
{
    TIMG7->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE;
    TIMG7->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_8;               // 32 MHz / 8 = 4 MHz
    TIMG7->COMMONREGS.CPS = 0;
    TIMG7->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED;
    TIMG7->COUNTERREGS.LOAD = (4000000u / SAMPLE_HZ) - 1;        // 15999 -> 250 Hz

    TIMG7->CPU_INT.IMASK = GPTIMER_CPU_INT_IMASK_Z_SET;          // interrupt on zero
    NVIC_EnableIRQ(TIMG7_INT_IRQn);

    TIMG7->COUNTERREGS.CTRCTL = GPTIMER_CTRCTL_CVAE_LDVAL |
                                GPTIMER_CTRCTL_CM_DOWN    |
                                GPTIMER_CTRCTL_REPEAT_REPEAT_1 |
                                GPTIMER_CTRCTL_EN_ENABLED;
}

static void uart_init(void)
{
    IOMUX->SECCFG.PINCM[IOMUX_PINCM21] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM21_PF_UART0_TX;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM22] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM22_PF_UART0_RX | IOMUX_PINCM_INENA_ENABLE;

    uint32_t div = 16u * UART_BAUD;
    UART0->CLKSEL = UART_CLKSEL_BUSCLK_SEL_ENABLE;
    UART0->IBRD   = CPU_CLK_HZ / div;
    UART0->FBRD   = ((CPU_CLK_HZ % div) * 64 + div / 2) / div;
    UART0->LCRH   = UART_LCRH_WLEN_DATABIT8;
    UART0->CTL0   = UART_CTL0_ENABLE_ENABLE | UART_CTL0_MODE_UART |
                    UART_CTL0_RXE_ENABLE | UART_CTL0_TXE_ENABLE | UART_CTL0_HSE_OVS16;

    UART0->CPU_INT.ICLR  = UART_CPU_INT_ICLR_RXINT_CLR;
    UART0->CPU_INT.IMASK = UART_CPU_INT_IMASK_RXINT_SET;         // TX interrupt is enabled only while data is queued
    NVIC->ISER[0] = 1u << UART0_INT_IRQn;
}

/* ---------------- main: sleep until an event, then run its handler ---------------- */
int main(void)
{
    power_init();
    pwm_init();
    driver_init();
#if CMD_LED_DEBUG
    led_init();
#endif
    qei_init();
    uart_init();
    sample_timer_init();
    __enable_irq();

    while (1) {
        __disable_irq();
        uint32_t ev = g_events;
        g_events = 0;
        if (ev == 0) {
            __WFI();                 // wakes on any pending interrupt, even with interrupts masked
            __enable_irq();          // ... then the ISR runs here, and the loop picks up its event
            continue;
        }
        __enable_irq();

        if (ev & EV_CMD)    handle_cmd();
        if (ev & EV_SAMPLE) handle_sample();
    }
}