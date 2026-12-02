/*
 * Copyright (c) 2023, Texas Instruments Incorporated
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

/*
 *  ============ ti_msp_dl_config.c =============
 *  Configured MSPM0 DriverLib module definitions
 *
 *  DO NOT EDIT - This file is generated for the LP_MSPM0G3507
 *  by the SysConfig tool.
 */

#include "ti_msp_dl_config.h"

/*
 *  ======== SYSCFG_DL_init ========
 *  Perform any initialization needed before using any board APIs
 */
SYSCONFIG_WEAK void SYSCFG_DL_init(void)
{
    SYSCFG_DL_initPower();
    SYSCFG_DL_GPIO_init();
    /* Module-Specific Initializations*/
    // SYSCFG_DL_SYSCTL_init();
}

SYSCONFIG_WEAK void SYSCFG_DL_initPower(void)
{
    DL_GPIO_reset(GPIOA);
    DL_GPIO_reset(GPIOB);

    DL_GPIO_enablePower(GPIOA);
    DL_GPIO_enablePower(GPIOB);
    delay_cycles(POWER_STARTUP_DELAY);
}

SYSCONFIG_WEAK void SYSCFG_DL_GPIO_init(void)
{
    /* Configure IOMUX to provide digital output on pins */
    IOMUX->SECCFG.PINCM[IOMUX_PINCM58] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM58_PF_GPIOB_DIO27; // Green
    IOMUX->SECCFG.PINCM[IOMUX_PINCM49] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM_INENA_ENABLE | IOMUX_PINCM_PIPU_ENABLE | IOMUX_PINCM_PIPD_DISABLE | IOMUX_PINCM49_PF_GPIOB_DIO21; // S2 as input
    /* Daughter Board LEDS */
    IOMUX->SECCFG.PINCM[IOMUX_PINCM3] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM3_PF_GPIOA_DIO28; // D1
    IOMUX->SECCFG.PINCM[IOMUX_PINCM6] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM6_PF_GPIOA_DIO31; // D2
    IOMUX->SECCFG.PINCM[IOMUX_PINCM24] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM24_PF_GPIOB_DIO07; // D3
    IOMUX->SECCFG.PINCM[IOMUX_PINCM23] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM23_PF_GPIOB_DIO06; // D4
    /*Daughter Board Switches */
    IOMUX->SECCFG.PINCM[IOMUX_PINCM25] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM_INENA_ENABLE | IOMUX_PINCM_PIPU_ENABLE | IOMUX_PINCM_PIPD_DISABLE | IOMUX_PINCM25_PF_GPIOB_DIO08;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM32] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM_INENA_ENABLE | IOMUX_PINCM_PIPU_ENABLE | IOMUX_PINCM_PIPD_DISABLE | IOMUX_PINCM32_PF_GPIOB_DIO15;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM43] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM_INENA_ENABLE | IOMUX_PINCM_PIPU_ENABLE | IOMUX_PINCM_PIPD_DISABLE | IOMUX_PINCM43_PF_GPIOB_DIO17;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM29] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM_INENA_ENABLE | IOMUX_PINCM_PIPU_ENABLE | IOMUX_PINCM_PIPD_DISABLE | IOMUX_PINCM29_PF_GPIOB_DIO12;

    /* Configure GPIOB to enable digital output on pins*/
    GPIOB->DOESET31_0 = DL_GPIO_PIN_27; // Green

    GPIOA->DOESET31_0 = DL_GPIO_PIN_28; // D1
    GPIOA->DOESET31_0 = DL_GPIO_PIN_31; // D2
    GPIOB->DOESET31_0 = DL_GPIO_PIN_7; // D3
    GPIOB->DOESET31_0 = DL_GPIO_PIN_6; // D4

    /* Configure GPIOB to enable digital input on pin */
    GPIOB->DOECLR31_0 = DL_GPIO_PIN_21;

    GPIOB->DOECLR31_0 = DL_GPIO_PIN_8; // SW1
    GPIOB->DOECLR31_0 = DL_GPIO_PIN_15; // SW2
    GPIOB->DOECLR31_0 = DL_GPIO_PIN_17; // SW3
    GPIOB->DOECLR31_0 = DL_GPIO_PIN_12; // SW4

}

SYSCONFIG_WEAK void SYSCFG_DL_SYSCTL_init(void)
{
    DL_SYSCTL_setSYSOSCFreq(DL_SYSCTL_SYSOSC_FREQ_BASE);
    /* Set default configuration */
    DL_SYSCTL_disableHFXT();
    DL_SYSCTL_disableSYSPLL();
    DL_SYSCTL_setMCLKDivider(DL_SYSCTL_MCLK_DIVIDER_DISABLE);
    DL_SYSCTL_setULPCLKDivider(DL_SYSCTL_ULPCLK_DIV_1);

    //Low Power Mode is configured to be SLEEP0
    DL_SYSCTL_setBORThreshold(DL_SYSCTL_BOR_THRESHOLD_LEVEL_0);
}
