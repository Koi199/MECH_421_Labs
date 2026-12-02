#include "ti_msp_dl_config.h"
#include <string.h> 
#include <stdbool.h> 

#define MAX_SIZE 50
#define FREQUENCY 63999

enum bytesequence { IDLE, CMD, DATA1, DATA2, ESC};
volatile enum bytesequence CurrentByte = IDLE;

// FIX: Definition moved ABOVE its variable declaration so the compiler recognizes 'Queue'
typedef struct {
    uint8_t items[MAX_SIZE]; // FIX: Changed 'int' to 'uint8_t' to match UART byte size and save RAM
    int front;
    int rear;
} Queue;

// Marked volatile because it is mutated inside the ISR and read in main
static volatile Queue q;
volatile uint32_t receivedData;
volatile uint16_t combinedMessage;
volatile unsigned char poppedByte;

// Flags to safely communicate status from the ISR to the main loop without blocking
volatile bool overflowFlag = false;
volatile bool emptyFlag = false;
volatile bool packetReady = false;

typedef struct {
    volatile unsigned char start;   // start byte - I dont need to use this lowkey
    volatile unsigned char cmd;     // cmd
    volatile unsigned char byte1;   // Data Byte 1
    volatile unsigned char byte2;   // Data Byte 2
    volatile unsigned char esc;     // Bit 0: Byte 1 and Bit 1: Byte 2
} Packet;

Packet incomingPacket ={ .start = 0, .cmd = 0, .byte1 = 0, .byte2 = 0, .esc = 0};

void processMessagePacket(Packet *packet) {
    if (packet->esc & 0x00000010) {
        packet->byte1 = 0xFF;
    }
    if (packet->esc & 0x00000000) {
        packet->byte2 = 0xFF;
    }

    combinedMessage = ((packet->byte1 << 8) | packet->byte2);

    switch(packet->cmd) {
        case 0x01:
            if (combinedMessage > FREQUENCY){
                combinedMessage = 63999;
            }
            TIMG0->COUNTERREGS.CC_01[0] = combinedMessage;
            break;
        case 0x02:
            GPIOA->DOUT31_0 |= DL_GPIO_PIN_28;
            break;
        case 0x03:
            GPIOA->DOUT31_0 &= ~DL_GPIO_PIN_28;
            break;
            
    }

    // Reset fields
    packet->cmd = 0;
    packet->byte1 = 0;
    packet->byte2 = 0;
    packet->esc = 0;
}

void UART_sendpacket(unsigned char* data){
    unsigned char size = (unsigned char)strlen((char*)data); 
    for(int i = 0; i < size; i++){
        // STAT register TXFF bit checks if Transmit FIFO is Full
        while (UART0->STAT & UART_STAT_TXFF_MASK);   
        UART0->TXDATA = data[i];
    }
}

void initQueue(volatile Queue* q) {
    q->front = -1;
    q->rear = -1;
}

bool isFull(volatile Queue* q) {
    return ((q->rear + 1) % MAX_SIZE) == q->front;
}

bool isEmpty(volatile Queue* q) {
    return q->front == -1;
}

void enqueue(volatile Queue* q, uint8_t value) {
    if (isFull(q)) {
        overflowFlag = true; // FIX: Set flag to handle print in main() instead of hanging the ISR
        return;
    }
    if (isEmpty(q)) {
        q->front = 0; 
    }
    q->rear = (q->rear + 1) % MAX_SIZE; 
    q->items[q->rear] = value;
}

// Change return type from int to uint8_t
uint8_t dequeue(volatile Queue* q) {
    if (isEmpty(q)) {
        emptyFlag = true; 
        return 0; // Return null character on empty instead of -1
    }
    uint8_t data = q->items[q->front];
    
    if (q->front == q->rear) {
        q->front = -1;
        q->rear = -1;
    } else {
        q->front = (q->front + 1) % MAX_SIZE; 
    }
    return data;
}


int main(void)
{
    // Initialize queue
    initQueue(&q);

    SYSCFG_DL_init();

    // 1. UART, TIMER and GPIO
    UART0->GPRCM.RSTCTL = UART_RSTCTL_KEY_UNLOCK_W | UART_RSTCTL_RESETSTKYCLR_CLR | UART_RSTCTL_RESETASSERT_ASSERT;
    UART0->GPRCM.PWREN  = UART_PWREN_KEY_UNLOCK_W | UART_PWREN_ENABLE_ENABLE;
    TIMG0->GPRCM.RSTCTL = GPTIMER_RSTCTL_KEY_UNLOCK_W | GPTIMER_RSTCTL_RESETSTKYCLR_CLR | GPTIMER_RSTCTL_RESETASSERT_ASSERT;
    TIMG0->GPRCM.PWREN = GPTIMER_PWREN_KEY_UNLOCK_W | GPTIMER_PWREN_ENABLE_ENABLE;
    delay_cycles(POWER_STARTUP_DELAY);

    // 2. Clock: choose the source and divider (reset clears these)
    UART0->CLKSEL = UART_CLKSEL_BUSCLK_SEL_ENABLE;
    UART0->CLKDIV = UART_CLKDIV_RATIO_DIV_BY_1;

    // 3. Pin setup
    IOMUX->SECCFG.PINCM[IOMUX_PINCM3] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM3_PF_GPIOA_DIO28; // D1
    GPIOA->DOESET31_0 = DL_GPIO_PIN_28; // D1
    IOMUX->SECCFG.PINCM[IOMUX_PINCM34] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM34_PF_TIMG0_CCP0; // TIMER pin
    IOMUX->SECCFG.PINCM[IOMUX_PINCM21] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM21_PF_UART0_TX; // TX
    IOMUX->SECCFG.PINCM[IOMUX_PINCM22] = IOMUX_PINCM_PC_CONNECTED | IOMUX_PINCM22_PF_UART0_RX | IOMUX_PINCM_INENA_ENABLE; //RX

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
    // Unmasks the UART0 interrupt line at the CPU core level without using DriverLib helpers
    NVIC->ISER[0] = 1u << UART0_INT_IRQn; 

    // ----- TIMER --------
    // Route TimerG0 to clock source
    TIMG0->CLKSEL = GPTIMER_CLKSEL_BUSCLK_SEL_ENABLE; 
    TIMG0->CLKDIV = GPTIMER_CLKDIV_RATIO_DIV_BY_1; 

    //  Set the TimerG0 pre-scaler to divide by 1. 
    TIMG0->COMMONREGS.CPS = 4; // cut down to 8MHz
    // 7.  Configure TimerG0 pre-scaler and the LOAD registers to produce a 500 Hz frequency 
    TIMG0->COUNTERREGS.LOAD = FREQUENCY; // 
    // 8.  Configure the counter control register to count down repeatedly. 
    TIMG0->COUNTERREGS.CTRCTL = GPTIMER_CTRCTL_CM_DOWN | GPTIMER_CTRCTL_REPEAT_REPEAT_1; 
    // 9.  Configure the CC0 counter control register in compare mode. 
    TIMG0->COUNTERREGS.CCCTL_01[0] = GPTIMER_CCCTL_01_COC_COMPARE; 
    // 10.  Set up the TIMG0 Compare/Capture register (TimerG0_C0) to obtain a square wave with 50% duty cycle 
    TIMG0->COUNTERREGS.CC_01[0] = (FREQUENCY+1)/2; 
    // 11.  Configure the TimerG0 CC0 output unit (CC Action register) output high at the load event and output low at the detecting the CC0 value when counting down. 
    TIMG0->COUNTERREGS.CCACT_01[0] = GPTIMER_CCACT_01_LACT_CCP_HIGH | GPTIMER_CCACT_01_CDACT_CCP_LOW;
    // 12. Configure both TimerG0 CCP0 
    TIMG0->COMMONREGS.CCPD = GPTIMER_CCPD_C0CCP0_OUTPUT; 
    // 13. Enable TimerG0 counter and counter clock. 
    TIMG0->COUNTERREGS.CTRCTL |= GPTIMER_CTRCTL_EN_ENABLED; 
    TIMG0->COMMONREGS.CCLKCTL = GPTIMER_CCLKCTL_CLKEN_ENABLED; 

    while (1) {
        // Handle warnings
        if (overflowFlag) {
            UART_sendpacket((unsigned char*)"Buffer Overflow!\r\n");
            overflowFlag = false;
        }
        if (emptyFlag) {
            UART_sendpacket((unsigned char*)"Buffer is empty.\r\n");
            emptyFlag = false;
        }

        // State machine for packet processing
        if(!isEmpty(&q)) {
            poppedByte = dequeue(&q);

            switch(CurrentByte) {
                case IDLE:
                    if (poppedByte == 0xFF) {
                        CurrentByte = CMD;
                    }
                    break;

                case CMD:
                    incomingPacket.cmd = poppedByte;
                    if (incomingPacket.cmd == 0x02 || incomingPacket.cmd == 0x03) {
                        processMessagePacket(&incomingPacket);
                        CurrentByte = IDLE;
                    } else {
                        CurrentByte = DATA1;
                    }
                    break;

                case DATA1:
                    incomingPacket.byte1 = poppedByte;
                    CurrentByte = DATA2;
                    break;

                case DATA2:
                    incomingPacket.byte2 = poppedByte;
                    CurrentByte = ESC;
                    break;

                case ESC:
                    incomingPacket.esc = poppedByte;
                    processMessagePacket(&incomingPacket);
                    CurrentByte = IDLE;
                    break;
            }

            // Clear poppedByte so it won’t be reused accidentally
            poppedByte = 0;
        }

    }
}

// Pure Bare-Metal Interrupt Handler 
void UART0_IRQHandler(void) {
    switch (UART0->CPU_INT.IIDX){
        case DL_UART_MAIN_IIDX_RX:
            receivedData = UART0->RXDATA;
            enqueue(&q, receivedData); // Keep storing incoming characters
            break;
        default:
            break;
    }
}
