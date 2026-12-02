#include "ti_msp_dl_config.h"
#include "buffer_lib.h"
#include <string.h>
#include <stdbool.h>

// Constants
#define HP_SHIFT          3     // corner ~210 Hz at 10 kHz (2 -> ~460 Hz, 4 -> ~100 Hz)
#define FRAME_SAMPLES     200   // 20 ms per envelope value
#define SPEECH_THRESHOLD  30    // placeholder in 12-bit counts, tune from real data
#define MIN_FRAMES        3     // ~120 ms of continuous energy
#define Q_SIZE            50    // RX queue size
#define EVT_DETECTED  0x10
#define EVT_TIMEOUT   0x11
#define EVT_INSPEECH  0x12
#define BLINK_FRAMES    25    // diagnostic LED toggles every 500 ms
#define TIMEOUT_FRAMES  250   // max LED-on time, 5 s (placeholder)
#define BLANK_FRAMES    3     // ignore ~60 ms after the LED switches on
#define RELEASE_THRESHOLD  (SPEECH_THRESHOLD / 2)  // hysteresis: lower level to stay "in speech"
#define ONSET_FRAMES       3     // ~60 ms above threshold = speech has started
#define HANGOVER_FRAMES    20    // ~400 ms of silence = line has ended
#define MIN_LINE_FRAMES    15    // ~300 ms: shorter bursts (coughs, clicks) aren't a line
#define MAX_LINE_FRAMES    500   // ~10 s: a line can never keep the LED on forever

// working variables
volatile uint16_t raw;
volatile bool ADCsampleFlag;
volatile bool RXSampleFlag;
volatile uint16_t envelope;       // mean |high-passed sample| per frame
volatile bool speechDetected;
volatile unsigned char receivedData;
static Queue RX_queue;
volatile unsigned char poppedByte;
volatile unsigned char waitingForSpeech = false;

// Loop variables
static int32_t  dcAcc = 2048 << HP_SHIFT;  // low-pass state, starts at mid-rail
static uint32_t frameSum;
static uint16_t frameCount;
static uint8_t  framesAbove;
static unsigned char queue_mem[Q_SIZE];
static uint16_t timeoutFrames;
static uint8_t  blankFrames;
static bool     inSpeech;
static bool     lineConfirmed;
static uint16_t speechFrames;    // frames since onset, including trailing silence
static uint8_t  silenceFrames;   // consecutive frames below RELEASE_THRESHOLD

enum bytesequence { IDLE, CMD };
volatile enum bytesequence CurrentByte = IDLE;


static void sendEvent(unsigned char evt)
{
    while (UART0->STAT & UART_STAT_TXFF_MASK);
    UART0->TXDATA = 0xFF;
    while (UART0->STAT & UART_STAT_TXFF_MASK);
    UART0->TXDATA = evt;
}

static void endCue(unsigned char evt)
{
    GPIOB->DOUT31_0 &= ~(DL_GPIO_PIN_22 | DL_GPIO_PIN_26 | DL_GPIO_PIN_27);
    waitingForSpeech = false;
    sendEvent(evt);
}

void processMessagePacket(unsigned char byte)
{
    if (waitingForSpeech) return;   // a cue is already active

    switch (byte) {
        case 0x01: GPIOB->DOUT31_0 |= DL_GPIO_PIN_22; break;  // blue
        case 0x02: GPIOB->DOUT31_0 |= DL_GPIO_PIN_26; break;  // red
        case 0x03: GPIOB->DOUT31_0 |= DL_GPIO_PIN_27; break;  // green
        default:   return;                                    // unknown: don't arm
    }

    framesAbove   = 0;
    blankFrames   = BLANK_FRAMES;
    timeoutFrames = TIMEOUT_FRAMES;
    inSpeech = false;
    lineConfirmed = false;
    speechFrames = 0;
    silenceFrames = 0;
    waitingForSpeech = true;
}


int main(void)
{
    SYSCFG_DL_init();

    initQueue(&RX_queue, queue_mem, Q_SIZE);

    /* ---- ADC1 power ---- */
    ADC1->ULLMEM.GPRCM.RSTCTL = ADC12_RSTCTL_KEY_UNLOCK_W | ADC12_RSTCTL_RESETSTKYCLR_CLR | ADC12_RSTCTL_RESETASSERT_ASSERT;
    ADC1->ULLMEM.GPRCM.PWREN = ADC12_PWREN_KEY_UNLOCK_W | ADC12_PWREN_ENABLE_ENABLE;

    // Timer power
    TIMG0->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG0->GPRCM.PWREN = GPTIMER_PWREN_KEY_UNLOCK_W | GPTIMER_PWREN_ENABLE_ENABLE;
    
    // UART power
    UART0->GPRCM.RSTCTL = UART_RSTCTL_KEY_UNLOCK_W | UART_RSTCTL_RESETSTKYCLR_CLR | UART_RSTCTL_RESETASSERT_ASSERT;
    UART0->GPRCM.PWREN  = UART_PWREN_KEY_UNLOCK_W | UART_PWREN_ENABLE_ENABLE;
    delay_cycles(POWER_STARTUP_DELAY);

    // LED Setup
    IOMUX->SECCFG.PINCM[IOMUX_PINCM50] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM50_PF_GPIOB_DIO22; // Blue
    IOMUX->SECCFG.PINCM[IOMUX_PINCM57] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM57_PF_GPIOB_DIO26; // Red
    IOMUX->SECCFG.PINCM[IOMUX_PINCM58] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM58_PF_GPIOB_DIO27; // Green
    IOMUX->SECCFG.PINCM[IOMUX_PINCM3] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM3_PF_GPIOA_DIO28; // D1
    /* Configure GPIOB to enable digital output on pins*/
    GPIOB->DOESET31_0 = DL_GPIO_PIN_22; // Blue
    GPIOB->DOESET31_0 = DL_GPIO_PIN_26; // Red
    GPIOB->DOESET31_0 = DL_GPIO_PIN_27; // Green
    GPIOA->DOESET31_0 = DL_GPIO_PIN_28; // D1

    /* ---- PA15 analog input (ADC1_0) ---- */
    IOMUX->SECCFG.PINCM[IOMUX_PINCM37] = IOMUX_PINCM_PC_UNCONNECTED;

    /* ---- ADC clock config ---- */
    DL_ADC12_ClockConfig adcClk = {
        .clockSel    = DL_ADC12_CLOCK_ULPCLK,
        .freqRange   = DL_ADC12_CLOCK_FREQ_RANGE_24_TO_32,
        .divideRatio = DL_ADC12_CLOCK_DIVIDE_1,
    };
    DL_ADC12_setClockConfig(ADC1, &adcClk);

    /* ---- ADC sample time ---- */
    ADC1->ULLMEM.SCOMP0 = 32;   // microphone source impedance is low

    /* ---- ADC memory control ---- */
    ADC1->ULLMEM.MEMCTL[0] = ADC12_MEMCTL_CHANSEL_CHAN_0 | ADC12_MEMCTL_STIME_SEL_SCOMP0 | ADC12_MEMCTL_TRIG_AUTO_NEXT;

    /* ---- ADC repeated single conversion ---- */
    ADC1->ULLMEM.CTL0 = ADC12_CTL0_ENC_ON | ADC12_CTL0_PWRDN_MANUAL;

    ADC1->ULLMEM.CTL1 = ADC12_CTL1_CONSEQ_REPEATSINGLE;              // start at MEMCTL[0]

    /* ---- UART0 @ 115200 baud ---- */
    UART0->CLKSEL = UART_CLKSEL_BUSCLK_SEL_ENABLE;
    UART0->CLKDIV = UART_CLKDIV_RATIO_DIV_BY_1;

    // Set up pin for TX and RX
    IOMUX->SECCFG.PINCM[IOMUX_PINCM21] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM21_PF_UART0_TX;
    IOMUX->SECCFG.PINCM[IOMUX_PINCM22] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM22_PF_UART0_RX | IOMUX_PINCM_INENA_ENABLE;

    // UART0: 115200 baud, 8N1 
    UART0->CLKSEL = UART_CLKSEL_BUSCLK_SEL_ENABLE;     // clock source: BUSCLK (32 MHz)
    UART0->CLKDIV = UART_CLKDIV_RATIO_DIV_BY_1;        // no extra divider

    UART0->CTL0 = UART_CTL0_MODE_UART | UART_CTL0_HSE_OVS16 | UART_CTL0_TXE_ENABLE | UART_CTL0_RXE_ENABLE;

    UART0->IBRD = 17;   // 115200 baud @ 32 MHz
    UART0->FBRD = 23;
    UART0->LCRH = UART_LCRH_WLEN_DATABIT8;

    UART0->CPU_INT.ICLR = UART_CPU_INT_ICLR_RXINT_CLR;
    UART0->CPU_INT.IMASK = UART_CPU_INT_IMASK_RXINT_SET;

    UART0->CTL0 |= UART_CTL0_ENABLE_ENABLE;

    /* ---- TIMG0 @ 10 kHz ---- */
    TIMG0->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE;
    TIMG0->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_1;

    TIMG0->COMMONREGS.CPS = 31;       // 32 MHz / 32 = 1 MHz
    TIMG0->COUNTERREGS.LOAD = 99;     // 100 ticks → 10 kHz

    TIMG0->COUNTERREGS.CTRCTL = GPTIMER_CTRCTL_CM_DOWN | GPTIMER_CTRCTL_REPEAT_REPEAT_1;

    TIMG0->CPU_INT.ICLR  = GPTIMER_CPU_INT_ICLR_Z_CLR;
    TIMG0->CPU_INT.IMASK = GPTIMER_CPU_INT_IMASK_Z_SET;

    NVIC->ISER[0] = 1u << TIMG0_INT_IRQn;
    NVIC->ISER[0] = 1u << UART0_INT_IRQn;

    TIMG0->COUNTERREGS.CTRCTL |= GPTIMER_CTRCTL_EN_ENABLED;
    TIMG0->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED;

    /* ---- Main loop ---- */
    while (1) {
        // Everything happens in the ISR
        if(ADCsampleFlag){
             ADCsampleFlag = false;  // clear first so a tick during processing isn't lost

            ADC1->ULLMEM.CPU_INT.ICLR = ADC12_CPU_INT_ICLR_MEMRESIFG0_CLR;
            ADC1->ULLMEM.CTL0 |= ADC12_CTL0_ENC_ON;
            ADC1->ULLMEM.CTL1 |= ADC12_CTL1_SC_START;
            raw = ADC1->ULLMEM.MEMRES[0] & 0x0FFF;

            // High-pass = sample minus its slow moving average
            dcAcc += (int32_t)raw - (dcAcc >> HP_SHIFT);
            int32_t hp = (int32_t)raw - (dcAcc >> HP_SHIFT);

            // rectifier: convert all negative signals to positive
            frameSum += (hp < 0) ? -hp : hp;

            // accumlate 200 samples which is 20ms at 10KHz interrupt frequency
            if (++frameCount == FRAME_SAMPLES) {
                envelope = frameSum / FRAME_SAMPLES;
                frameSum = 0;
                frameCount = 0;

                if (waitingForSpeech) {               // a cue is active
                    if (blankFrames) {
                        blankFrames--;
                    } else if (!inSpeech) {
                        // --- waiting for the line to start ---
                        if (envelope > SPEECH_THRESHOLD) {
                            if (++framesAbove >= ONSET_FRAMES) {
                                inSpeech = true;
                                speechFrames = framesAbove;
                                silenceFrames = 0;
                            }
                        } else {
                            framesAbove = 0;
                        }
                    } else {
                        // --- line in progress: wait for it to finish ---
                        // sendEvent(EVT_INSPEECH); // tells ui someone is speaking
                        speechFrames++;
                        if (envelope > RELEASE_THRESHOLD) silenceFrames = 0;
                        else silenceFrames++;

                        if (speechFrames - silenceFrames >= MIN_LINE_FRAMES) lineConfirmed = true;

                        if (silenceFrames >= HANGOVER_FRAMES) {
                            if (lineConfirmed) {
                                endCue(EVT_DETECTED);          // line completed
                            } else {
                                inSpeech = false;              // too short: false alarm, keep waiting
                                framesAbove = 0;
                            }
                        } else if (speechFrames >= MAX_LINE_FRAMES) {
                            endCue(EVT_DETECTED);              // safety cut-off
                        }
                    }

                    // Cue timeout: ticks every frame until a real line is confirmed
                    if (waitingForSpeech && !lineConfirmed && --timeoutFrames == 0) {
                        endCue(EVT_TIMEOUT);
                    }
                }
            }
        }

        // process UART Packet
        if(!isEmpty(&RX_queue)){
            poppedByte = dequeue(&RX_queue);
            
            switch(CurrentByte){
                case IDLE:
                    if(poppedByte == 0xFF){
                        CurrentByte = CMD;
                    }
                    break;
                case CMD:
                    processMessagePacket(poppedByte);
                    CurrentByte = IDLE;
                    break;
            }
        }
    }
}

void TIMG0_IRQHandler(void)
{
    switch (TIMG0->CPU_INT.IIDX) {
    case GPTIMER_CPU_INT_IIDX_STAT_Z:
        ADCsampleFlag = true;
        break;
    }
}

void UART0_IRQHandler(void){
    switch (UART0->CPU_INT.IIDX){
        case DL_UART_MAIN_IIDX_RX:
            receivedData = UART0->RXDATA;
            enqueue(&RX_queue, receivedData); // Keep storing incoming characters
            break;
        default:
            break;
    }
}
