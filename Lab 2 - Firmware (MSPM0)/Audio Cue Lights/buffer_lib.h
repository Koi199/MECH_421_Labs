#ifndef BUFFER_LIB_H
#define BUFFER_LIB_H

typedef struct {
    volatile unsigned char *buffer;  // volatile keeps buffer accesses ordered with head/tail
    unsigned int size;
    volatile unsigned int head;      // written only by the producer (ISR)
    volatile unsigned int tail;      // written only by the consumer (main loop)
} Queue;

void initQueue(Queue *q, unsigned char *buffer, unsigned int size);
void enqueue(Queue *q, unsigned char value);
unsigned char dequeue(Queue *q);
int isEmpty(Queue *q);
int isFull(Queue *q);

#endif