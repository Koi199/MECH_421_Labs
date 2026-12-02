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

volatile uint32_t pulsewidth;

int main(void)
{
    SYSCFG_DL_init();

    // 2. Reset and power on the TIMERG0 peripheral.
    TIMG0->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG0->GPRCM.PWREN = GPTIMER_PWREN_KEY_UNLOCK_W | GPTIMER_PWREN_ENABLE_ENABLE;
    TIMG6->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG6->GPRCM.PWREN = GPTIMER_PWREN_KEY_UNLOCK_W | GPTIMER_PWREN_ENABLE_ENABLE;
    
    delay_cycles(POWER_STARTUP_DELAY);

    // Set up IOMUX to connect output
    IOMUX->SECCFG.PINCM[IOMUX_PINCM34] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM34_PF_TIMG0_CCP0;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM35] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM35_PF_TIMG0_CCP1;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM23] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM23_PF_TIMG6_CCP0 | IOMUX_PINCM_INENA_ENABLE;

    // Route TimerG0 to clock source
    TIMG0->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE; 
    TIMG0->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_1; 

    //  Set the TimerG0 pre-scaler to divide by 1. 
    TIMG0->COMMONREGS.CPS = 4; // cut down to 8MHz
    // 7.  Configure TimerG0 pre-scaler and the LOAD registers to produce a 500 Hz frequency 
    TIMG0->COUNTERREGS.LOAD = FREQUENCY; // 
    // 8.  Configure the counter control register to count down repeatedly. 
    TIMG0->COUNTERREGS.CTRCTL = GPTIMER_CTRCTL_CM_DOWN | GPTIMER_CTRCTL_REPEAT_REPEAT_1; 

    // Route TimerG6 to clock source and divide the bus clock by 8
    TIMG6->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE;
    TIMG6->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_8; // Slow down the base clock

    // Set the TIMG6 prescaler to divide by 244 (Value = Divider - 1)
    TIMG6->COMMONREGS.CPS = 243; 
    
    TIMG6->COUNTERREGS.LOAD = 0xFFFF; // Keeps maximum possible counter width

    TIMG6->COUNTERREGS.CTRCTL = GPTIMER_CTRCTL_CM_DOWN | GPTIMER_CTRCTL_REPEAT_REPEAT_1;
    TIMG6->COUNTERREGS.CCCTL_01[0] = GPTIMER_CCCTL_01_COC_CAPTURE | GPTIMER_CCCTL_01_LCOND_CC_TRIG_RISE | GPTIMER_CCCTL_01_CCOND_CC_TRIG_FALL; 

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

    // 13. Enable TimerG0 counter and counter clock. 
    TIMG0->COUNTERREGS.CTRCTL |= GPTIMER_CTRCTL_EN_ENABLED; 
    TIMG0->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED; 

    TIMG6->COUNTERREGS.CTRCTL |= GPTIMER_CTRCTL_EN_ENABLED; 
    TIMG6->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED;


    while (1) {
        pulsewidth = 0xFFFFu - TIMG6->COUNTERREGS.CC_01[0];
    }
}

