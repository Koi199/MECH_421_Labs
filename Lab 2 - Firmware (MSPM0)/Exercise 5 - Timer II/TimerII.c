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

#define FREQUENCY (15999) // 201 Hz

volatile uint32_t receivedData;

int main(void)
{
    SYSCFG_DL_init();

    // 2. Reset and power on the TIMERG0 peripheral.
    TIMG0->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG0->GPRCM.PWREN = GPTIMER_PWREN_KEY_UNLOCK_W | GPTIMER_PWREN_ENABLE_ENABLE;
    delay_cycles(POWER_STARTUP_DELAY);

    // Set up IOMUX to connect output of TimerG0_C0 and TimerG0_C1 to D5...D6 -> PA12/PA13
    IOMUX->SECCFG.PINCM[IOMUX_PINCM3] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM3_PF_GPIOA_DIO28;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM34] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM34_PF_TIMG0_CCP0;
    GPIOA->DOESET31_0 = DL_GPIO_PIN_28; // D1
    GPIOA->DOUT31_0 |= DL_GPIO_PIN_28;

    // Route TimerG0 to clock source
    TIMG0->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE; 
    TIMG0->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_8;

    //  Set the TimerG0 pre-scaler to divide by 1. 
    TIMG0->COMMONREGS.CPS = 250; // cut down to 8MHz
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

    // ==================== OUTPUT DIRECTION & ENABLE ====================
    // 12. Configure both TimerG0 CCP0 and CCP1 as output
    TIMG0->COMMONREGS.CCPD = GPTIMER_CCPD_C0CCP0_OUTPUT; 

    // a.  Clear the TIMG0 zero interrupt 
    TIMG0->CPU_INT.ICLR = GPTIMER_CPU_INT_ICLR_Z_CLR; 
    // b.  Unmask the TIMG0 zero interrupt 
    TIMG0->CPU_INT.IMASK  = GPTIMER_CPU_INT_IMASK_Z_SET; 
    // c.  Enable the TIMG0 interrupt vector 
    NVIC->ISER[0] = 1u << TIMG0_INT_IRQn; 

    // 13. Enable TimerG0 counter and counter clock. 
    TIMG0->COUNTERREGS.CTRCTL |= GPTIMER_CTRCTL_EN_ENABLED; 
    TIMG0->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED; 

    while (1) {
    }

}

extern void TIMG0_IRQHandler(void){
    switch (TIMG0->CPU_INT.IIDX){
        case DL_TIMER_IIDX_ZERO:
                GPIOA->DOUT31_0 ^= DL_GPIO_PIN_28;
            break;

        default:
            break;
    }
}