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

volatile uint32_t val;

int main(void)
{
    SYSCFG_DL_init();

    /* ========================= PB21 ========================= */

    /* Set GPIOB interrupts for PB21 to trigger on both rising and falling edges */
    GPIOB->POLARITY31_16 |= GPIO_POLARITY31_16_DIO21_RISE_FALL;

    /* Clear the interrupts for PB21 */
    GPIOB->CPU_INT.ICLR = GPIO_CPU_INT_ICLR_DIO21_CLR;
    
    /* Unmask interrupts for PB21 */
    GPIOB->CPU_INT.IMASK |= GPIO_CPU_INT_IMASK_DIO21_MASK;

    /* ========================= PB08 ========================= */

    /* Set GPIOB interrupts for PB08 to trigger on both rising and falling edges */
    GPIOB->POLARITY15_0 |= GPIO_POLARITY15_0_DIO8_RISE_FALL;

    /* Clear the interrupts for PB08 */
    GPIOB->CPU_INT.ICLR = GPIO_CPU_INT_ICLR_DIO8_CLR;

    /* Unmask interrupts for PB08 */
    GPIOB->CPU_INT.IMASK |= GPIO_CPU_INT_IMASK_DIO8_MASK;


    /* ========================= PB15 ========================= */

    /* Set GPIOB interrupts for PB15 to trigger on both rising and falling edges */
    GPIOB->POLARITY15_0 |= GPIO_POLARITY15_0_DIO15_RISE_FALL;

    /* Clear the interrupts for PB15 */
    GPIOB->CPU_INT.ICLR = GPIO_CPU_INT_ICLR_DIO15_CLR;

    /* Unmask interrupts for PB15 */
    GPIOB->CPU_INT.IMASK |= GPIO_CPU_INT_IMASK_DIO15_MASK;


    /* ========================= PB17 ========================= */

    /* Set GPIOB interrupts for PB17 to trigger on both rising and falling edges */
    GPIOB->POLARITY31_16 |= GPIO_POLARITY31_16_DIO17_RISE_FALL;

    /* Clear the interrupts for PB17 */
    GPIOB->CPU_INT.ICLR = GPIO_CPU_INT_ICLR_DIO17_CLR;

    /* Unmask interrupts for PB17 */
    GPIOB->CPU_INT.IMASK |= GPIO_CPU_INT_IMASK_DIO17_MASK;


    /* ========================= PB12 ========================= */

    /* Set GPIOB interrupts for PB12 to trigger on both rising and falling edges */
    GPIOB->POLARITY15_0 |= GPIO_POLARITY15_0_DIO12_RISE_FALL;

    /* Clear the interrupts for PB12 */
    GPIOB->CPU_INT.ICLR = GPIO_CPU_INT_ICLR_DIO12_CLR;

    /* Unmask interrupts for PB12 */
    GPIOB->CPU_INT.IMASK |= GPIO_CPU_INT_IMASK_DIO12_MASK;

    /* Enable interrupt vectors for group 1 interrupts, which include GPIOB */
    NVIC->ISER[0U] = 1UL << GPIOB_INT_IRQn;

    while (1) {
        // if ( GPIOB->DIN31_0 & DL_GPIO_PIN_21 == 0){
        //     GPIOB->DOUT31_0 |= DL_GPIO_PIN_27;
        // }
        // else{
        //     GPIOB->DOUT31_0 &= ~DL_GPIO_PIN_27;
        // }

        val = GPIOB->DIN31_0 & DL_GPIO_PIN_8;


    }
}

void GROUP1_IRQHandler(void) {
    switch (CPUSS->INT_GROUP[1].IIDX) {

    case CPUSS_INT_GROUP_IIDX_STAT_INT1:
        switch (GPIOB->CPU_INT.IIDX) {

        /* ===================== PB21 ===================== */
        case GPIO_CPU_INT_IIDX_STAT_DIO21:
            if (GPIOB->DIN31_0 & DL_GPIO_PIN_21) {
                GPIOB->DOUTCLR31_0 = DL_GPIO_PIN_27;
            } else {
                GPIOB->DOUTSET31_0 = DL_GPIO_PIN_27;
            }
            break;

        /* ===================== PB08 ===================== */
        case GPIO_CPU_INT_IIDX_STAT_DIO8: // SW1
            if (GPIOB->DIN31_0 & DL_GPIO_PIN_8) {
                /* TODO: fill in LED pin */
                GPIOA->DOUTSET31_0 = DL_GPIO_PIN_28;
            } else {
                GPIOA->DOUTCLR31_0 = DL_GPIO_PIN_28;
            }
            break;

        /* ===================== PB15 ===================== */
        case GPIO_CPU_INT_IIDX_STAT_DIO15: // SW2
            if (GPIOB->DIN31_0 & DL_GPIO_PIN_15) {
                GPIOA->DOUTSET31_0 = DL_GPIO_PIN_31;
            } else {
                GPIOA->DOUTCLR31_0 = DL_GPIO_PIN_31;
            }
            break;

        /* ===================== PB17 ===================== */
        case GPIO_CPU_INT_IIDX_STAT_DIO17: // SW3
            if (GPIOB->DIN31_0 & DL_GPIO_PIN_17) {
                /* TODO: fill in LED pin */
                GPIOB->DOUTSET31_0 = DL_GPIO_PIN_7;
            } else {
                GPIOB->DOUTCLR31_0 = DL_GPIO_PIN_7;
            }
            break;

        /* ===================== PB12 ===================== */
        case GPIO_CPU_INT_IIDX_STAT_DIO12: // SW4
            if (GPIOB->DIN31_0 & DL_GPIO_PIN_12) {
                /* TODO: fill in LED pin */
                GPIOB->DOUTSET31_0 = DL_GPIO_PIN_6;
            } else {
                GPIOB->DOUTCLR31_0 = DL_GPIO_PIN_6;
            }
            break;

        default:
            break;
        }
        break;

    default:
        break;
    }
}

