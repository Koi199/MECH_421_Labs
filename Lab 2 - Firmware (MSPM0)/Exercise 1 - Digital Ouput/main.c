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

#define DELAY (16000000)

typedef struct {
    GPIO_Regs *port;   // GPIOA, GPIOB, etc.
    uint32_t   pinMask;
} LedPin;

LedPin leds[8] = {
        { GPIOA, DL_GPIO_PIN_28 }, // D1 = bit 0
        { GPIOA, DL_GPIO_PIN_31 }, // D2 = bit 1
        { GPIOB, DL_GPIO_PIN_7  }, // D3 = bit 2
        { GPIOB, DL_GPIO_PIN_6  }, // D4 = bit 3
        { GPIOA, DL_GPIO_PIN_12 }, // D5 = bit 4
        { GPIOA, DL_GPIO_PIN_13 }, // D6 = bit 5
        { GPIOA, DL_GPIO_PIN_24 }, // D7 = bit 6
        { GPIOA, DL_GPIO_PIN_17 }  // D8 = bit 7
    };

void setLeds(uint8_t value)
{
    for (int i = 0; i < 8; i++) {
        if (value & (1 << i)) {
            leds[i].port->DOUT31_0 |=  leds[i].pinMask;   // turn ON
        } else {
            leds[i].port->DOUT31_0 &= ~leds[i].pinMask;   // turn OFF
        }
    }
}

int main(void)
{
    SYSCFG_DL_init();

    uint8_t pattern = 0b10010011;

    while (1) {
        setLeds(pattern);
        pattern = (pattern << 1) | (pattern >> 7);
        delay_cycles(DELAY);
    }

}
