#include "buffer_lib.h"

/*
 * Single-producer / single-consumer ring buffer.
 *   - Only the producer (the UART ISR) writes head.
 *   - Only the consumer (the main loop) writes tail.
 * One slot is always left unused so "full" and "empty" can be told apart
 * from head and tail alone, so a queue of `size` bytes holds size - 1.
 */

void initQueue(Queue *q, unsigned char *buf, unsigned int size)
{
    q->buffer = buf;
    q->size   = size;
    q->head   = 0;
    q->tail   = 0;
}

int isEmpty(Queue *q)
{
    return q->head == q->tail;
}

int isFull(Queue *q)
{
    return ((q->head + 1) % q->size) == q->tail;
}

void enqueue(Queue *q, unsigned char byte)
{
    unsigned int next = (q->head + 1) % q->size;

    if (next == q->tail) {
        // Buffer overrun: queue is full, drop the byte
        // UART_SendPacket((unsigned char*)"ERR: Buffer Overrun\r\n", 21);
        return;
    }

    q->buffer[q->head] = byte;
    q->head = next;   // publish the byte only after it has been written
}

unsigned char dequeue(Queue *q)
{
    if (q->head == q->tail) {
        // Buffer underrun: queue is empty, return a dummy value
        // UART_SendPacket((unsigned char*)"ERR: Buffer Underrun\r\n", 22);
        return 0;
    }

    unsigned char val = q->buffer[q->tail];
    q->tail = (q->tail + 1) % q->size;
    return val;
}