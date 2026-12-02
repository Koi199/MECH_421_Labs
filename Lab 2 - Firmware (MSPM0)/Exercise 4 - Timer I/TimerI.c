/*
 * Copyright (c) 2021, Texas Instruments Incorporated
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * *  Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *
 * *  Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * *  Neither the name of Texas Instruments Incorporated nor the names of
 *    its contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO,
 * THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS;
 * OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
 * OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE,
 * EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "ti_msp_dl_config.h"

#define FREQUENCY (31999) // 201 Hz

volatile uint32_t receivedData;

int main(void)
{
    SYSCFG_DL_init();

        // 2. Reset and power on the TIMERG0 peripheral.
    TIMG0->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG0->GPRCM.PWREN = GPTIMER_PWREN_KEY_UNLOCK_W | GPTIMER_PWREN_ENABLE_ENABLE;

    UART0->GPRCM.RSTCTL = UART_RSTCTL_KEY_UNLOCK_W | UART_RSTCTL_RESETSTKYCLR_CLR | UART_RSTCTL_RESETASSERT_ASSERT;
    UART0->GPRCM.PWREN  = UART_PWREN_KEY_UNLOCK_W | UART_PWREN_ENABLE_ENABLE;
    delay_cycles(POWER_STARTUP_DELAY);

    // Set up IOMUX to connect output of TimerG0_C0 and TimerG0_C1 to D5...D6 -> PA12/PA13
    IOMUX->SECCFG.PINCM[IOMUX_PINCM34] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM34_PF_TIMG0_CCP0;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM35] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM35_PF_TIMG0_CCP1;

    // Route TimerG0 to clock source
    TIMG0->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE; 
    TIMG0->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_1; 

    //  Set the TimerG0 pre-scaler to divide by 1. 
    TIMG0->COMMONREGS.CPS = 4; // cut down to 8MHz
    // 7.  Configure TimerG0 pre-scaler and the LOAD registers to produce a 500 Hz frequency 
    TIMG0->COUNTERREGS.LOAD = FREQUENCY; // 
    // 8.  Configure the counter control register to count down repeatedly. 
    TIMG0->COUNTERREGS.CTRCTL = GPTIMER_CTRCTL_CM_DOWN | GPTIMER_CTRCTL_REPEAT_REPEAT_1; 

    // ==================== CHANNEL 0 SETUP ====================
    // 9.  Configure the CC0 counter control register in compare mode. 
    TIMG0->COUNTERREGS.CCCTL_01[0] = GPTIMER_CCCTL_01_COC_COMPARE; 
    // 10.  Set up the TIMG0 Compare/Capture register (TimerG0_C0) to obtain a square wave with 50% duty cycle 
    TIMG0->COUNTERREGS.CC_01[0] = (FREQUENCY+1)/2; 
    // 11.  Configure the TimerG0 CC0 output unit (CC Action register) output high at the load event and output low at the detecting the CC0 value when counting down. 
    TIMG0->COUNTERREGS.CCACT_01[0] = GPTIMER_CCACT_01_LACT_CCP_HIGH | GPTIMER_CCACT_01_CDACT_CCP_LOW; 

    // ==================== CHANNEL 1 SETUP ====================
    // 9b. Configure the CC1 counter control register in compare mode.
    TIMG0->COUNTERREGS.CCCTL_01[1] = GPTIMER_CCCTL_01_COC_COMPARE; 
    // 10b. Set up the TIMG0 Compare/Capture register (TimerG0_C1) for the same 50% duty cycle
    TIMG0->COUNTERREGS.CC_01[1] = (FREQUENCY+1)*9/10; 
    // 11b. Configure the TimerG0 CC1 output unit to react exactly like CC0
    TIMG0->COUNTERREGS.CCACT_01[1] = GPTIMER_CCACT_01_LACT_CCP_HIGH | GPTIMER_CCACT_01_CDACT_CCP_LOW; 

    // ==================== OUTPUT DIRECTION & ENABLE ====================
    // 12. Configure both TimerG0 CCP0 and CCP1 as output
    TIMG0->COMMONREGS.CCPD = GPTIMER_CCPD_C0CCP0_OUTPUT | GPTIMER_CCPD_C0CCP1_OUTPUT; 
    
    // =======UART======
    // 1. Reset, then power up the peripheral (must precede any UART0 register access)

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

    // 13. Enable TimerG0 counter and counter clock. 
    TIMG0->COUNTERREGS.CTRCTL |= GPTIMER_CTRCTL_EN_ENABLED; 
    TIMG0->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED; 


    while (1) {
    }

}

extern void UART0_IRQHandler(void) {
    switch (UART0->CPU_INT.IIDX){
        case DL_UART_MAIN_IIDX_TX:
            break;

        case DL_UART_MAIN_IIDX_RX:
            // 1. Convert ASCII character ('0'-'9') to a raw number (0-9)
            receivedData = UART0->RXDATA;
            
            if (receivedData >= '0' && receivedData <= '9') {
                uint32_t brightnessStep = receivedData - '0'; // Now it is 0 to 9
                
                // 2. Square it to match your curve (0 to 81)
                uint32_t squaredFactor = brightnessStep * brightnessStep; 
                
                // 3. Perform the math safely using 32-bit variables to avoid overflow, 
                //    then assign the final calculated value to the 16-bit timer register.
                TIMG0->COUNTERREGS.CC_01[0] = (FREQUENCY + 1) * squaredFactor / 100;
            }
            while(UART0->STAT & UART_STAT_TXFF_MASK);
            UART0->TXDATA = receivedData;
            break;
    }
}
