#include "ti_msp_dl_config.h"

/* ==========================================================================
 * Exercise 7, part 2: digital thermometer (MSPM0G3507)
 *
 * HOW THE WHOLE PROGRAM WORKS
 *   - A timer (TIMG0) interrupts every 10 ms (100 Hz).
 *   - Inside that interrupt we: start one ADC conversion on the NTC (PA16),
 *     wait for it, smooth the result, work out how many LEDs to light,
 *     update LEDs D1..D8, and send the 8-bit reading out the UART.
 *   - main() only does the one-time setup, then idles in an empty loop.
 *
 * THE NTC IDEA
 *   NTC = Negative Temperature Coefficient. Hotter -> lower resistance ->
 *   LOWER voltage at PA16 -> LOWER ADC number. So we measure how far the
 *   reading has DROPPED below its room-temperature value:
 *       more drop = hotter = more LEDs lit.
 * ========================================================================== */


/* --------------------------------------------------------------------------
 * 1. TUNING KNOBS
 * -------------------------------------------------------------------------- */

// At startup we average this many samples (10 ms apart) to learn the
// room-temperature ADC value. 32 samples = 0.32 s.
#define CAL_SAMPLES 32

// How many 12-bit ADC counts the reading must drop for each extra LED.
//   - If your finger does not light all 8 LEDs, make STEP smaller.
//   - If LED2 flickers on at room temperature, make STEP larger.
#define STEP        16

// 1 = LED lights when its pin is HIGH, 0 = LED lights when its pin is LOW.
// If your LEDs behave inverted (all on when they should be off), flip this.
#define LED_ACTIVE_HIGH 1


/* --------------------------------------------------------------------------
 * 2. LED TABLE (from your IO mapping)
 *
 *   D1 = PA28   D2 = PA31   D3 = PB7    D4 = PB6
 *   D5 = PA12   D6 = PA13   D7 = PA24   D8 = PA17
 *
 * SYSCFG_DL_GPIO_init() (called by SYSCFG_DL_init()) already routes these
 * pins to GPIO through the IOMUX and turns on their output drivers, so here
 * we only need the port and the pin mask to change each LED's level.
 * -------------------------------------------------------------------------- */
typedef struct {
    GPIO_Regs *port;   // GPIOA or GPIOB
    uint32_t   pin;    // bit mask of the pin within that port
} Led_t;

static const Led_t LEDS[8] = {
    { GPIOA, DL_GPIO_PIN_28 },   // D1
    { GPIOA, DL_GPIO_PIN_31 },   // D2
    { GPIOB, DL_GPIO_PIN_7  },   // D3
    { GPIOB, DL_GPIO_PIN_6  },   // D4
    { GPIOA, DL_GPIO_PIN_12 },   // D5
    { GPIOA, DL_GPIO_PIN_13 },   // D6
    { GPIOA, DL_GPIO_PIN_24 },   // D7
    { GPIOA, DL_GPIO_PIN_17 },   // D8
};


/* --------------------------------------------------------------------------
 * 3. GLOBAL VARIABLES
 * "volatile" because the ISR changes them behind main()'s back, and it makes
 * the compiler keep them in memory so the CCS Expressions window can show
 * them live (turn on continuous refresh).
 * -------------------------------------------------------------------------- */
volatile uint16_t result;     // latest raw 12-bit ADC value (0..4095)
volatile int32_t  baseline;   // room-temperature 12-bit value, learned at startup
volatile int32_t  filtered;   // smoothed 12-bit value used for the LED decision
volatile uint8_t  numLit;     // how many LEDs are currently on (1..8)
volatile uint32_t count;      // number of samples taken so far

// File-private state for the smoothing filter and the startup calibration
static int32_t  filt16;       // filtered value multiplied by 16 (fixed point)
static uint32_t calSum;       // running sum of the calibration samples
static uint16_t calCount;     // how many calibration samples collected


/* --------------------------------------------------------------------------
 * 4. HELPER: show "n" LEDs (D1 .. Dn on, the rest off)
 * -------------------------------------------------------------------------- */
static void leds_show(uint8_t n)
{
    for (uint8_t i = 0; i < 8; i++) {
        bool on = (i < n);                 // LED index i is lit if i < n
        if (!LED_ACTIVE_HIGH) {
            on = !on;                      // invert the level for active-low LEDs
        }
        if (on) {
            LEDS[i].port->DOUTSET31_0 = LEDS[i].pin;   // drive pin HIGH
        } else {
            LEDS[i].port->DOUTCLR31_0 = LEDS[i].pin;   // drive pin LOW
        }
    }
}


/* --------------------------------------------------------------------------
 * 5. main(): one-time setup
 * -------------------------------------------------------------------------- */
int main(void)
{
    // Sets up GPIO power and the LED pins (IOMUX + output enable).
    SYSCFG_DL_init();

    // ---- 5a. Reset and power the peripherals we use ----
    // Each peripheral needs a reset pulse, then its power-enable bit.
    // The KEY_UNLOCK fields are required by the hardware to allow the write.
    ADC1->ULLMEM.GPRCM.RSTCTL = ADC12_RSTCTL_KEY_UNLOCK_W | ADC12_RSTCTL_RESETSTKYCLR_CLR | ADC12_RSTCTL_RESETASSERT_ASSERT;
    ADC1->ULLMEM.GPRCM.PWREN  = ADC12_PWREN_KEY_UNLOCK_W | ADC12_PWREN_ENABLE_ENABLE;

    TIMG0->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG0->GPRCM.PWREN  = GPTIMER_PWREN_KEY_UNLOCK_W | GPTIMER_PWREN_ENABLE_ENABLE;

    UART0->GPRCM.RSTCTL = UART_RSTCTL_KEY_UNLOCK_W | UART_RSTCTL_RESETSTKYCLR_CLR | UART_RSTCTL_RESETASSERT_ASSERT;
    UART0->GPRCM.PWREN  = UART_PWREN_KEY_UNLOCK_W | UART_PWREN_ENABLE_ENABLE;

    // Wait for the peripherals' power domains to settle before touching them.
    delay_cycles(POWER_STARTUP_DELAY);

    // ---- 5b. Pins ----
    // PA16 is the NTC input: UNCONNECTED disconnects the digital circuitry
    // so the pin is purely analog (this is what the handout means by "clear IOMUX").
    IOMUX->SECCFG.PINCM[IOMUX_PINCM38] = IOMUX_PINCM_PC_UNCONNECTED;
    // PA10 = UART0 TX, PA11 = UART0 RX (RX needs its input buffer enabled).
    IOMUX->SECCFG.PINCM[IOMUX_PINCM21] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM21_PF_UART0_TX;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM22] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM22_PF_UART0_RX | IOMUX_PINCM_INENA_ENABLE;

    // All LEDs off except D1, which is always lit (room temperature).
    leds_show(1);

    // ---- 5c. UART0: 115200 baud, 8N1 ----
    UART0->CLKSEL = UART_CLKSEL_BUSCLK_SEL_ENABLE;     // clock source: BUSCLK (32 MHz)
    UART0->CLKDIV = UART_CLKDIV_RATIO_DIV_BY_1;        // no extra divider
    // 16x oversampling, UART mode, TX and RX enabled (UART itself not enabled yet).
    UART0->CTL0 = UART_CTL0_MODE_UART | UART_CTL0_HSE_OVS16 | UART_CTL0_TXE_ENABLE | UART_CTL0_RXE_ENABLE;
    // baud = 32e6 / (16 * (17 + 23/64)) = ~115,207
    UART0->IBRD = 17;
    UART0->FBRD = 23;
    UART0->LCRH = UART_LCRH_WLEN_DATABIT8;             // 8 data bits, no parity, 1 stop bit
    UART0->CTL0 |= UART_CTL0_ENABLE_ENABLE;            // now turn the UART on

    // ---- 5d. ADC1 ----
    // Tell the ADC what clock rate it is running at. Without this the ADC's
    // internal timing is wrong and it returned 0.
    DL_ADC12_ClockConfig adcClk = {
        .clockSel    = DL_ADC12_CLOCK_ULPCLK,
        .freqRange   = DL_ADC12_CLOCK_FREQ_RANGE_24_TO_32,   // our ADC clock is 32 MHz
        .divideRatio = DL_ADC12_CLOCK_DIVIDE_1,
    };
    DL_ADC12_setClockConfig(ADC1, &adcClk);

    // Sample (acquisition) time of 500 ADC clock cycles. The NTC divider has
    // a fairly high source resistance, so the ADC needs time to charge up.
    ADC1->ULLMEM.SCOMP0 = 500;

    // Memory slot 0: convert channel 1 (PA16), use the SCOMP0 sample time,
    // and the conversion trigger mode is "auto next".
    ADC1->ULLMEM.MEMCTL[0] = ADC12_MEMCTL_CHANSEL_CHAN_1 | ADC12_MEMCTL_STIME_SEL_SCOMP0 | ADC12_MEMCTL_TRIG_AUTO_NEXT;

    // Enable conversions (ENC) and keep the ADC powered between conversions.
    ADC1->ULLMEM.CTL0 = ADC12_CTL0_ENC_ON | ADC12_CTL0_PWRDN_MANUAL;

    // ---- 5e. TIMG0: interrupt every 10 ms ----
    TIMG0->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE;  // clock: BUSCLK (32 MHz)
    TIMG0->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_1;
    TIMG0->COMMONREGS.CPS = 31;                        // prescaler divides by (31+1) = 32 -> 1 MHz
    TIMG0->COUNTERREGS.LOAD = 9999;                    // 10,000 ticks at 1 MHz = 10 ms = 100 Hz
    TIMG0->COUNTERREGS.CTRCTL = GPTIMER_CTRCTL_CM_DOWN | GPTIMER_CTRCTL_REPEAT_REPEAT_1;  // count down, repeat

    TIMG0->CPU_INT.ICLR  = GPTIMER_CPU_INT_ICLR_Z_CLR;     // clear any old "reached zero" flag
    TIMG0->CPU_INT.IMASK = GPTIMER_CPU_INT_IMASK_Z_SET;    // interrupt when the counter reaches zero
    NVIC->ISER[0] = 1u << TIMG0_INT_IRQn;                  // let the CPU accept this interrupt

    TIMG0->COUNTERREGS.CTRCTL |= GPTIMER_CTRCTL_EN_ENABLED;   // start the counter
    TIMG0->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED; // and its clock

    // Nothing left to do here: everything happens in the timer ISR.
    while (1) {
    }
}


/* --------------------------------------------------------------------------
 * 6. TIMER INTERRUPT: runs every 10 ms
 * -------------------------------------------------------------------------- */
void TIMG0_IRQHandler(void)
{
    // Reading IIDX tells us which event fired (and acknowledges it).
    switch (TIMG0->CPU_INT.IIDX) {
        case GPTIMER_CPU_INT_IIDX_STAT_Z:   // the counter reached zero
        {
            // ---- 6a. One ADC conversion ----
            // In single-conversion mode the hardware CLEARS the ENC bit when a
            // conversion finishes, so every sample we must:
            //   1) clear the old "result ready" flag (otherwise the wait loop
            //      below would exit instantly with stale data),
            //   2) set ENC again,
            //   3) start the conversion.
            ADC1->ULLMEM.CPU_INT.ICLR = ADC12_CPU_INT_ICLR_MEMRESIFG0_CLR;
            ADC1->ULLMEM.CTL0 |= ADC12_CTL0_ENC_ON;
            ADC1->ULLMEM.CTL1 |= ADC12_CTL1_SC_START;

            // Wait for the "result ready" flag (takes a few microseconds).
            while (!(ADC1->ULLMEM.CPU_INT.RIS & ADC12_CPU_INT_RIS_MEMRESIFG0_MASK));

            // Read the 12-bit result from memory slot 0 (0..4095).
            result = ADC1->ULLMEM.MEMRES[0] & 0x0FFF;
            count++;

            if (calCount < CAL_SAMPLES) {
                // ---- 6b. Startup calibration ----
                // Average the first CAL_SAMPLES readings to learn "room temperature".
                // Keep your finger off the NTC while the board starts up!
                calSum += result;
                calCount++;
                if (calCount == CAL_SAMPLES) {
                    baseline = (int32_t)(calSum / CAL_SAMPLES);
                    filt16 = baseline << 4;       // start the filter at the baseline
                }
                numLit = 1;
            } else {
                // ---- 6c. Smooth the reading ----
                // Exponential moving average: move 1/8 of the way toward each
                // new sample. filt16 stores the value x16 so we keep fractions.
                filt16 += (((int32_t)result << 4) - filt16) / 8;
                filtered = filt16 >> 4;           // back to a normal 12-bit number

                // ---- 6d. Decide how many LEDs to light ----
                // drop = how far below room temperature the reading has fallen.
                // D1 is always on; each STEP counts of drop adds one more LED.
                int32_t drop = baseline - filtered;
                int32_t n = (drop > 0) ? (1 + drop / STEP) : 1;
                if (n > 8) {
                    n = 8;                        // only 8 LEDs exist
                }
                numLit = (uint8_t)n;
            }

            // ---- 6e. Update the LEDs ----
            leds_show(numLit);

            // ---- 6f. Send the 8-bit value over the UART (for debugging) ----
            // 12-bit >> 4 = 8-bit, as the handout asks.
            while (UART0->STAT & UART_STAT_TXFF_MASK);   // wait until the TX FIFO has room
            UART0->TXDATA = (uint8_t)(result >> 4);
            break;
        }

        default:
            break;
    }
}