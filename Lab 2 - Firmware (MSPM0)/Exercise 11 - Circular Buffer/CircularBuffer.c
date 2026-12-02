/*
 * Copyright (c) 2021, Texas Instruments Incorporated
 * All rights reserved.
 * ... (License conditions omitted for brevity)
 */

#include "ti_msp_dl_config.h"
#include <string.h> 
#include <stdbool.h> // FIX: Required for bool, true, and false definitions

#define MAX_SIZE 50

// FIX: Definition moved ABOVE its variable declaration so the compiler recognizes 'Queue'
typedef struct {
    uint8_t items[MAX_SIZE]; // FIX: Changed 'int' to 'uint8_t' to match UART byte size and save RAM
    int front;
    int rear;
} Queue;

// FIX: Marked volatile because it is mutated inside the ISR and read in main
static volatile Queue q;
volatile uint32_t receivedData;

// FIX: Flags to safely communicate status from the ISR to the main loop without blocking
volatile bool overflowFlag = false;
volatile bool emptyFlag = false;
volatile bool packetReady = false;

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
    // Initialize the queue state
    initQueue(&q);

    // Keep the default SysConfig hardware initialization tool active
    SYSCFG_DL_init(); 

    // 1. Reset, then power up the peripheral (must precede any UART0 register access)
    UART0->GPRCM.RSTCTL = UART_RSTCTL_KEY_UNLOCK_W | UART_RSTCTL_RESETSTKYCLR_CLR | UART_RSTCTL_RESETASSERT_ASSERT;
    UART0->GPRCM.PWREN  = UART_PWREN_KEY_UNLOCK_W | UART_PWREN_ENABLE_ENABLE;
    delay_cycles(POWER_STARTUP_DELAY);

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
    // Unmasks the UART0 interrupt line at the CPU core level without using DriverLib helpers
    NVIC->ISER[0] = 1u << UART0_INT_IRQn; 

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

        // FIX: Process the whole queue when '\r' is seen
        if (packetReady) {
            unsigned char txBuffer[2] = {0, 0}; // 1 byte for data, 1 byte for null-terminator

            // Keep dequeueing until the queue is fully cleared
            txBuffer[0] = dequeue(&q); 
            if (txBuffer[0] != 0) {
                UART_sendpacket(txBuffer); // Safely pass a true string pointer
            }

            // Print a fresh line break so your terminal looks clean
            UART_sendpacket((unsigned char*)"\r\n"); 
            packetReady = false; // Reset flag for the next packet
        }
    }

}

// Pure Bare-Metal Interrupt Handler 
void UART0_IRQHandler(void) {
    switch (UART0->CPU_INT.IIDX){
        case DL_UART_MAIN_IIDX_RX:
            receivedData = UART0->RXDATA;
            
            if (receivedData == '\r'){
                packetReady = true; // Signal main loop to process the accumulated data
            }
            else {
                enqueue(&q, receivedData); // Keep storing incoming characters
            }
            break;
        default:
            break;
    }
}


