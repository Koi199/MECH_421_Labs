#include <stdbool.h>
#include <stdint.h>
#include "ti_msp_dl_config.h"


/* Config */
#define CPU_CLK_HZ        32000000u
#define UART_BAUD         115200u


#define HALF_STEPS_PER_MM 10        // 20 teeth x 2 mm = 40 mm/rev, 400 half-steps/rev
#define MAX_RATE_HZ       300u      // half-steps/s at 100% (below loaded max)


#define X_INVERT          1         // motor on DRV1 runs backwards
#define Y_INVERT          0         // motor on DRV2


// PWM: 32 MHz / 1600 = 20 kHz, down-counting
// output goes high at load, low at compare -> duty = (1600 - CC) / 1600
#define PWM_PERIOD        1600u
#define CC_ON             1200u     // 25% duty
#define CC_OFF            1599u     // ~0% duty


#define DRV_RESET         DL_GPIO_PIN_14   // output: low = drivers held in reset


/* ------------------------------------------------------------------ */
/* Steppers (half-step)                                                */
/*   X (DRV1): A1 PA21 TIMA0 CC0   A2 PA24 TIMG0 CC1                   */
/*             B1 PA3  TIMA0 CC2   B2 PA4  TIMA0 CC3                   */
/*   Y (DRV2): A1 PA17 TIMG7 CC0   A2 PA18 TIMG7 CC1                   */
/*             B1 PA5  TIMG6 CC0   B2 PA6  TIMG6 CC1                   */
/* ------------------------------------------------------------------ */
#define A1  0x01
#define A2  0x02
#define B1  0x04
#define B2  0x08


// A1_xx, A1_B1, xx_B1, A2_B1, A2_xx, A2_B2, xx_B2, A1_B2
static const uint8_t PHASE[8] = {
    A1,
    A1 | B1,
    B1,
    A2 | B1,
    A2,
    A2 | B2,
    B2,
    A1 | B2,
};


static uint8_t phaseX = 0;
static uint8_t phaseY = 0;


// Same interface for both motors: fwd = true moves in the + direction
static void stepX(bool fwd)
{
    if (X_INVERT) fwd = !fwd;
    phaseX = (uint8_t)((fwd ? phaseX + 1 : phaseX - 1) & 7);


    uint8_t p = PHASE[phaseX];
    TIMA0->COUNTERREGS.CC_01[0] = (p & A1) ? CC_ON : CC_OFF;
    TIMG0->COUNTERREGS.CC_01[1] = (p & A2) ? CC_ON : CC_OFF;
    TIMA0->COUNTERREGS.CC_23[0] = (p & B1) ? CC_ON : CC_OFF;
    TIMA0->COUNTERREGS.CC_23[1] = (p & B2) ? CC_ON : CC_OFF;
}


static void stepY(bool fwd)
{
    if (Y_INVERT) fwd = !fwd;
    phaseY = (uint8_t)((fwd ? phaseY + 1 : phaseY - 1) & 7);


    uint8_t p = PHASE[phaseY];
    TIMG7->COUNTERREGS.CC_01[0] = (p & A1) ? CC_ON : CC_OFF;
    TIMG7->COUNTERREGS.CC_01[1] = (p & A2) ? CC_ON : CC_OFF;
    TIMG6->COUNTERREGS.CC_01[0] = (p & B1) ? CC_ON : CC_OFF;
    TIMG6->COUNTERREGS.CC_01[1] = (p & B2) ? CC_ON : CC_OFF;
}


// Straight-line move (Bresenham)
// Stop: halt stepping and de-energize all 8 coil inputs
static void motors_off(void)
{
    SysTick->CTRL = 0;
    TIMA0->COUNTERREGS.CC_01[0] = CC_OFF;   // X A1
    TIMG0->COUNTERREGS.CC_01[1] = CC_OFF;   // X A2
    TIMA0->COUNTERREGS.CC_23[0] = CC_OFF;   // X B1
    TIMA0->COUNTERREGS.CC_23[1] = CC_OFF;   // X B2
    TIMG7->COUNTERREGS.CC_01[0] = CC_OFF;   // Y A1
    TIMG7->COUNTERREGS.CC_01[1] = CC_OFF;   // Y A2
    TIMG6->COUNTERREGS.CC_01[0] = CC_OFF;   // Y B1
    TIMG6->COUNTERREGS.CC_01[1] = CC_OFF;   // Y B2
}


static bool longIsX, longFwd, shortFwd;
static uint32_t longN, shortN, acc, ticksLeft;


static void move_start(int32_t dx, int32_t dy, uint32_t vel)
{
    SysTick->CTRL = 0;  // cancel any move in progress


    uint32_t ax = (uint32_t)(dx < 0 ? -dx : dx);
    uint32_t ay = (uint32_t)(dy < 0 ? -dy : dy);


    if (ax == 0 && ay == 0) {
        UART0->TXDATA = 'D';
        return;
    }
    if (vel < 1)   vel = 1;
    if (vel > 100) vel = 100;


    longIsX = (ax >= ay);
    if (longIsX) { longN = ax; longFwd = dx > 0; shortN = ay; shortFwd = dy > 0; }
    else         { longN = ay; longFwd = dy > 0; shortN = ax; shortFwd = dx > 0; }


    uint32_t rate = MAX_RATE_HZ * vel / 100;
    if (rate == 0) rate = 1;


    acc = longN / 2;
    ticksLeft = longN;


    SysTick->LOAD = CPU_CLK_HZ / rate - 1;
    SysTick->VAL  = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk |
                    SysTick_CTRL_TICKINT_Msk   |
                    SysTick_CTRL_ENABLE_Msk;
}


void SysTick_Handler(void)
{
    if (longIsX) stepX(longFwd); else stepY(longFwd);
    acc += shortN;
    if (acc >= longN) {
        acc -= longN;
        if (longIsX) stepY(shortFwd); else stepX(shortFwd);
    }
    if (--ticksLeft == 0) {
        SysTick->CTRL = 0;
        UART0->TXDATA = 'D'; // move done
    }
}


// UART
/* Packet: 255, dx, dy, vel                                     */
/*   dx, dy: relative move in mm, sent as (mm + 127) -> 0-254   */
/*   vel:    1-100 (% of max speed), 0 = STOP (motors off)      */
/* Reply:  'D' when the move is finished                        */


#define START_BYTE   0xFF


void UART0_IRQHandler(void)
{
    static uint8_t buf[3];
    static int n = -1;                  // -1 = waiting for start byte




    switch (UART0->CPU_INT.IIDX) {
        case UART_CPU_INT_IIDX_STAT_RXIFG: {
            uint8_t b = (uint8_t)UART0->RXDATA;




            if (b == START_BYTE) {      // start byte always resyncs
                n = 0;
                break;
            }
            if (n < 0) break;


            buf[n++] = b;
            if (n == 3) {
                int32_t dx = ((int32_t)buf[0] - 127) * HALF_STEPS_PER_MM;
                int32_t dy = ((int32_t)buf[1] - 127) * HALF_STEPS_PER_MM;
                if (buf[2] == 0) {          // vel 0 = stop
                    motors_off();
                    UART0->TXDATA = 'D';
                } else {
                    move_start(dx, dy, buf[2]);
                }
                n = -1;
            }
            break;
        }
        default:
            break;
    }
}


/* Init */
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
    TIMG6->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG6->GPRCM.PWREN  = GPTIMER_PWREN_KEY_UNLOCK_W  | GPTIMER_PWREN_ENABLE_ENABLE;
    TIMG7->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG7->GPRCM.PWREN  = GPTIMER_PWREN_KEY_UNLOCK_W  | GPTIMER_PWREN_ENABLE_ENABLE;
    delay_cycles(POWER_STARTUP_DELAY);
}


// Common setup for one timer: BUSCLK, no divide, down-count, 20 kHz
static void pwm_timer_init(GPTIMER_Regs *tim, uint32_t ccpOutputs)
{
    tim->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE;
    tim->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_1;
    tim->COMMONREGS.CPS = 0;
    tim->COUNTERREGS.LOAD = PWM_PERIOD - 1;


    // all channels: high on load, low on compare, start at ~0%
    tim->COUNTERREGS.CCACT_01[0] = GPTIMER_CCACT_01_LACT_CCP_HIGH | GPTIMER_CCACT_01_CDACT_CCP_LOW;
    tim->COUNTERREGS.CCACT_01[1] = GPTIMER_CCACT_01_LACT_CCP_HIGH | GPTIMER_CCACT_01_CDACT_CCP_LOW;
    tim->COUNTERREGS.CC_01[0] = CC_OFF;
    tim->COUNTERREGS.CC_01[1] = CC_OFF;


    tim->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED;
    tim->COMMONREGS.CCPD    = ccpOutputs;
    tim->COUNTERREGS.CTRCTL = GPTIMER_CTRCTL_CM_DOWN | GPTIMER_CTRCTL_REPEAT_REPEAT_1 | GPTIMER_CTRCTL_EN_ENABLED;
}


static void pwm_init(void)
{
    // Coil pins -> timer outputs
    IOMUX->SECCFG.PINCM[IOMUX_PINCM46] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM46_PF_TIMA0_CCP0; // X A1 PA21
    IOMUX->SECCFG.PINCM[IOMUX_PINCM54] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM54_PF_TIMG0_CCP1; // X A2 PA24
    IOMUX->SECCFG.PINCM[IOMUX_PINCM8]  = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM8_PF_TIMA0_CCP2;  // X B1 PA3
    IOMUX->SECCFG.PINCM[IOMUX_PINCM9]  = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM9_PF_TIMA0_CCP3;  // X B2 PA4
    IOMUX->SECCFG.PINCM[IOMUX_PINCM39] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM39_PF_TIMG7_CCP0; // Y A1 PA17
    IOMUX->SECCFG.PINCM[IOMUX_PINCM40] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM40_PF_TIMG7_CCP1; // Y A2 PA18
    IOMUX->SECCFG.PINCM[IOMUX_PINCM10] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM10_PF_TIMG6_CCP0; // Y B1 PA5
    IOMUX->SECCFG.PINCM[IOMUX_PINCM11] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM11_PF_TIMG6_CCP1; // Y B2 PA6


    // TIMA0 also uses CC2 and CC3
    TIMA0->COUNTERREGS.CCACT_23[0] = GPTIMER_CCACT_23_LACT_CCP_HIGH | GPTIMER_CCACT_23_CDACT_CCP_LOW;
    TIMA0->COUNTERREGS.CCACT_23[1] = GPTIMER_CCACT_23_LACT_CCP_HIGH | GPTIMER_CCACT_23_CDACT_CCP_LOW;
    TIMA0->COUNTERREGS.CC_23[0] = CC_OFF;
    TIMA0->COUNTERREGS.CC_23[1] = CC_OFF;


    pwm_timer_init(TIMA0, GPTIMER_CCPD_C0CCP0_OUTPUT | GPTIMER_CCPD_C0CCP2_OUTPUT | GPTIMER_CCPD_C0CCP3_OUTPUT);
    pwm_timer_init(TIMG0, GPTIMER_CCPD_C0CCP1_OUTPUT);
    pwm_timer_init(TIMG7, GPTIMER_CCPD_C0CCP0_OUTPUT | GPTIMER_CCPD_C0CCP1_OUTPUT);
    pwm_timer_init(TIMG6, GPTIMER_CCPD_C0CCP0_OUTPUT | GPTIMER_CCPD_C0CCP1_OUTPUT);
}


static void driver_init(void)
{
    IOMUX->SECCFG.PINCM[IOMUX_PINCM36] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM36_PF_GPIOA_DIO14; // driver reset


    // Hold both drivers in reset, then release and wait ~10 ms
    GPIOA->DOUTCLR31_0 = DRV_RESET;
    GPIOA->DOESET31_0  = DRV_RESET;
    GPIOA->DOUTSET31_0 = DRV_RESET;
    delay_cycles(CPU_CLK_HZ / 100);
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
    UART0->CPU_INT.IMASK = UART_CPU_INT_IMASK_RXINT_SET;
    NVIC->ISER[0] = 1u << UART0_INT_IRQn;
}


int main(void)
{
    power_init();
    pwm_init();
    driver_init();
    uart_init();
    __enable_irq();




    while (1) {
    }
}
