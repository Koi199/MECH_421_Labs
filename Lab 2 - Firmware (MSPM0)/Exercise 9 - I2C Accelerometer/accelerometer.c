#include "ti_msp_dl_config.h"

/* ==========================================================================
 * I2C accelerometer -> UART packets at 100 Hz (MSPM0G3507)
 *
 * HOW THE PROGRAM WORKS
 *   - Setup: UART (115200 8N1), I2C1 (400 kHz) and the accelerometer
 *     (104 Hz, +/-2 g), then a 10 ms timer (TIMG0).
 *   - Every 10 ms the timer ISR only sets a flag (sampleFlag).
 *   - main() sees the flag, reads 6 bytes from the accelerometer over I2C,
 *     converts each axis to 0..254, and sends a 4-byte packet over the UART:
 *         255, Ax, Ay, Az
 *     255 is the "start of packet" marker, which is why real data never uses
 *     255 (any value of 255 is changed to 254).
 *   - The I2C work is done in main(), not in the ISR, because a transfer takes
 *     a few hundred microseconds and is easier to debug outside an interrupt.
 * ========================================================================== */


/* --------------------------------------------------------------------------
 * 1. ACCELEROMETER CONSTANTS
 * -------------------------------------------------------------------------- */
#define I2C_ERRATA_DELAY  3        // short delay (cycles) the handout routines need
#define ACC_ADDR          0x6A     // 7-bit I2C address of the accelerometer

#define REG_CTRL1_XL      0x10     // control register: output rate and full scale
#define CTRL1_XL_VALUE    0x40     // 104 Hz output data rate, +/-2 g
#define REG_OUTX_L_XL     0x28     // first of 6 output bytes: Ax_L Ax_H Ay_L Ay_H Az_L Az_H


/* --------------------------------------------------------------------------
 * 2. I2C ROUTINES (from the handout, unchanged)
 * -------------------------------------------------------------------------- */

// Write n bytes to the device at addr7. Returns 0 on success, -1 if it NACKed.
int i2c_write(uint8_t addr7, const uint8_t *buf, uint16_t n)
{
    while (!(DL_I2C_getControllerStatus(I2C1) & DL_I2C_CONTROLLER_STATUS_IDLE));   // wait until the bus is idle
    DL_I2C_fillControllerTXFIFO(I2C1, buf, n);                                      // load bytes into the TX FIFO
    DL_I2C_startControllerTransfer(I2C1, addr7, DL_I2C_CONTROLLER_DIRECTION_TX, n); // START + address + data
    delay_cycles(I2C_ERRATA_DELAY);
    while (DL_I2C_getControllerStatus(I2C1) & DL_I2C_CONTROLLER_STATUS_BUSY);      // wait for the transfer to finish
    if (DL_I2C_getControllerStatus(I2C1) & DL_I2C_CONTROLLER_STATUS_DATA_ACK)
    {
        DL_I2C_flushControllerTXFIFO(I2C1);   // drop the unsent bytes
        return -1;                            // device NACKed: return an error code
    }
    return 0;
}

// Read n bytes from the device at addr7 into buf.
// NOTE: if the sensor never answers, the FIFO wait loop below never ends.
// If your program freezes here, check the wiring, pull-ups and address.
int i2c_read(uint8_t addr7, uint8_t *buf, uint16_t n)
{
    while (!(DL_I2C_getControllerStatus(I2C1) & DL_I2C_CONTROLLER_STATUS_IDLE));
    DL_I2C_startControllerTransfer(I2C1, addr7, DL_I2C_CONTROLLER_DIRECTION_RX, n);
    delay_cycles(I2C_ERRATA_DELAY);
    for (uint16_t i = 0; i < n; i++)
    {
        while (DL_I2C_isControllerRXFIFOEmpty(I2C1));   // wait for a byte to arrive
        buf[i] = DL_I2C_receiveControllerData(I2C1);    // take it from the RX FIFO
    }
    return 0;
}


/* --------------------------------------------------------------------------
 * 3. GLOBALS (visible in the CCS Expressions window)
 * -------------------------------------------------------------------------- */
volatile bool     sampleFlag;   // set by the timer ISR every 10 ms, cleared by main()
volatile uint8_t  ax, ay, az;   // latest converted values (0..254, ~128 = 0 g)
volatile uint32_t i2cErrors;    // number of times the accelerometer NACKed
volatile bool starttransmit;
volatile uint32_t receivedData;

/* --------------------------------------------------------------------------
 * 4. HELPERS
 * -------------------------------------------------------------------------- */

// Send one byte over the UART (waits for room in the TX FIFO first).
static void uart_send(uint8_t b)
{
    while (UART0->STAT & UART_STAT_TXFF_MASK);
    UART0->TXDATA = b;
}

// Convert one axis from two raw bytes to a number 0..254.
//   raw is a signed 16-bit value; at +/-2 g full scale, -32768 = -2 g and +32767 = +2 g.
//   Keep the top 8 bits (raw >> 8, range -128..127) and add 128 to get 0..255:
//       -2 g -> 0,   0 g -> 128,   +2 g -> 255
//   255 is the packet start marker, so a value of 255 is changed to 254.
static uint8_t axis_to_byte(uint8_t lo, uint8_t hi)
{
    int16_t raw = (int16_t)(((uint16_t)hi << 8) | lo);   // combine little-endian bytes
    uint8_t b = (uint8_t)((raw >> 8) + 128);
    if (b == 255) {
        b = 254;
    }
    return b;
}

// Read one acceleration sample and send the packet 255, Ax, Ay, Az.
static void sample_and_send(void)
{
    uint8_t reg = REG_OUTX_L_XL;
    uint8_t raw[6];

    // Step 1: tell the accelerometer which register we want (0x28 = start of the output data)
    if (i2c_write(ACC_ADDR, &reg, 1) != 0) {
        i2cErrors++;
        return;                    // no answer: skip this sample
    }
    // Step 2: read 6 bytes: Ax_L, Ax_H, Ay_L, Ay_H, Az_L, Az_H
    i2c_read(ACC_ADDR, raw, 6);

    ax = axis_to_byte(raw[0], raw[1]);
    ay = axis_to_byte(raw[2], raw[3]);
    az = axis_to_byte(raw[4], raw[5]);

    // Step 3: transmit the packet
    uart_send(255);
    uart_send(ax);
    uart_send(ay);
    uart_send(az);
}


/* --------------------------------------------------------------------------
 * 5. main(): setup, then wait for the 10 ms flag
 * -------------------------------------------------------------------------- */
int main(void)
{
    SYSCFG_DL_init();

    // ---- 5a. Reset and power the UART and the timer ----
    UART0->GPRCM.RSTCTL = UART_RSTCTL_KEY_UNLOCK_W | UART_RSTCTL_RESETSTKYCLR_CLR | UART_RSTCTL_RESETASSERT_ASSERT;
    UART0->GPRCM.PWREN  = UART_PWREN_KEY_UNLOCK_W | UART_PWREN_ENABLE_ENABLE;
    TIMG0->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG0->GPRCM.PWREN  = GPTIMER_PWREN_KEY_UNLOCK_W | GPTIMER_PWREN_ENABLE_ENABLE;
    delay_cycles(POWER_STARTUP_DELAY);

    // ---- 5b. UART0 on PA10 (TX) / PA11 (RX), 115200 baud, 8N1 ----
    IOMUX->SECCFG.PINCM[IOMUX_PINCM21] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM21_PF_UART0_TX;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM22] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM22_PF_UART0_RX | IOMUX_PINCM_INENA_ENABLE;
    UART0->CLKSEL = UART_CLKSEL_BUSCLK_SEL_ENABLE;      // BUSCLK = 32 MHz
    UART0->CLKDIV = UART_CLKDIV_RATIO_DIV_BY_1;
    UART0->CTL0 = UART_CTL0_MODE_UART | UART_CTL0_HSE_OVS16 | UART_CTL0_TXE_ENABLE | UART_CTL0_RXE_ENABLE;
    UART0->IBRD = 17;                                    // 32e6 / (16 * (17 + 23/64)) = ~115,207 baud
    UART0->FBRD = 23;
    UART0->LCRH = UART_LCRH_WLEN_DATABIT8;
    UART0->CTL0 |= UART_CTL0_ENABLE_ENABLE;

    // ---- 5c. I2C1 as a controller (your setup) ----
    // 1. Reset and power-on I2C1
    DL_I2C_reset(I2C1);
    DL_I2C_enablePower(I2C1);
    delay_cycles(POWER_STARTUP_DELAY);
    // 2. PB3 = SDA, PB2 = SCL. I2C needs both pins open-drain (High-Z) with the input enabled.
    IOMUX->SECCFG.PINCM[IOMUX_PINCM16] = IOMUX_PINCM16_PF_I2C1_SDA | IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM_INENA_ENABLE | IOMUX_PINCM_HIZ1_ENABLE;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM15] = IOMUX_PINCM15_PF_I2C1_SCL | IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM_INENA_ENABLE | IOMUX_PINCM_HIZ1_ENABLE;
    // 3. Clock for I2C1: BUSCLK, no divider
    I2C1->CLKSEL = I2C_CLKSEL_BUSCLK_SEL_ENABLE;
    I2C1->CLKDIV = I2C_CLKDIV_RATIO_DIV_BY_1;
    // 4. Standard settings
    DL_I2C_disableAnalogGlitchFilter(I2C1);
    DL_I2C_resetControllerTransfer(I2C1);
    DL_I2C_setTimerPeriod(I2C1, 7);                  // SCL = 32 MHz / (10 * (7+1)) = 400 kHz
    DL_I2C_enableControllerClockStretching(I2C1);
    DL_I2C_enableController(I2C1);

    // ---- 5d. Configure the accelerometer ----
    delay_cycles(3200000);                           // ~100 ms for the sensor to power up
    uint8_t cfg[2] = { REG_CTRL1_XL, CTRL1_XL_VALUE };   // register address, then its new value
    if (i2c_write(ACC_ADDR, cfg, 2) != 0) {
        i2cErrors++;                                 // sensor did not answer
    }

    // ---- 5e. TIMG0: interrupt every 10 ms (100 Hz) ----
    TIMG0->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE;
    TIMG0->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_1;
    TIMG0->COMMONREGS.CPS = 31;                      // divide by 32 -> 1 MHz tick
    TIMG0->COUNTERREGS.LOAD = 9999;                  // 10,000 ticks = 10 ms
    TIMG0->COUNTERREGS.CTRCTL = GPTIMER_CTRCTL_CM_DOWN | GPTIMER_CTRCTL_REPEAT_REPEAT_1;
    TIMG0->CPU_INT.ICLR  = GPTIMER_CPU_INT_ICLR_Z_CLR;
    TIMG0->CPU_INT.IMASK = GPTIMER_CPU_INT_IMASK_Z_SET;
    NVIC->ISER[0] = 1u << TIMG0_INT_IRQn;
    TIMG0->COUNTERREGS.CTRCTL |= GPTIMER_CTRCTL_EN_ENABLED;
    TIMG0->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED;

    // ---- Interrupr on UART receive -----
    UART0->CPU_INT.ICLR = UART_CPU_INT_ICLR_RXINT_CLR;
    UART0->CPU_INT.IMASK = UART_CPU_INT_IMASK_RXINT_SET;
    NVIC->ISER[0] = 1u << UART0_INT_IRQn; // Enable interrupt vector

    // ---- 5f. Main loop: wait for the 10 ms flag, then sample and transmit ----
    while (1) {
        if (sampleFlag && starttransmit) {
            sampleFlag = false;
            sample_and_send();
        }
    }
}


/* --------------------------------------------------------------------------
 * 6. TIMER INTERRUPT: every 10 ms, just raise the flag
 * -------------------------------------------------------------------------- */
void TIMG0_IRQHandler(void)
{
    switch (TIMG0->CPU_INT.IIDX) {      // reading IIDX identifies and acknowledges the event
        case GPTIMER_CPU_INT_IIDX_STAT_Z:
            sampleFlag = true;
            break;
        default:
            break;
    }
}

extern void UART0_IRQHandler(void) {
    switch (UART0->CPU_INT.IIDX){
        case DL_UART_MAIN_IIDX_TX:
            break;

        case DL_UART_MAIN_IIDX_RX:
            receivedData = UART0->RXDATA;
            if (receivedData == 0x28){
                starttransmit = true;
            }
            if (receivedData == 0x29){
                starttransmit = false;
            }
            break;
    }
}