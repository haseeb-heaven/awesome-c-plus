/* ringbuf.c — a fixed-capacity ring buffer with statistics. */
#include <stdio.h>
#include <string.h>

#define RING_CAPACITY 8

typedef struct Ring {
    int data[RING_CAPACITY];
    int head;
    int count;
} Ring;

static void ring_init(Ring *ring) {
    memset(ring->data, 0, sizeof(ring->data));
    ring->head = 0;
    ring->count = 0;
}

static int ring_is_empty(const Ring *ring) {
    return ring->count == 0;
}

static int ring_is_full(const Ring *ring) {
    return ring->count == RING_CAPACITY;
}

static int ring_push(Ring *ring, int value) {
    int index;
    if (ring_is_full(ring))
        return 0;
    index = (ring->head + ring->count) % RING_CAPACITY;
    ring->data[index] = value;
    ring->count++;
    return 1;
}

static int ring_pop(Ring *ring, int *out) {
    if (ring_is_empty(ring))
        return 0;
    if (out != NULL)
        *out = ring->data[ring->head];
    ring->head = (ring->head + 1) % RING_CAPACITY;
    ring->count--;
    return 1;
}

static int ring_peek(const Ring *ring, int index, int *out) {
    if (index < 0 || index >= ring->count)
        return 0;
    if (out != NULL)
        *out = ring->data[(ring->head + index) % RING_CAPACITY];
    return 1;
}

typedef struct Stats {
    int min;
    int max;
    long sum;
    double mean;
} Stats;

static int ring_stats(const Ring *ring, Stats *stats) {
    int i;
    int value;
    if (ring->count == 0)
        return 0;
    stats->sum = 0;
    for (i = 0; i < ring->count; i++) {
        ring_peek(ring, i, &value);
        if (i == 0 || value < stats->min)
            stats->min = value;
        if (i == 0 || value > stats->max)
            stats->max = value;
        stats->sum += value;
    }
    stats->mean = (double)stats->sum / (double)ring->count;
    return 1;
}

static void print_ring(const char *label, const Ring *ring) {
    int i;
    int value;
    printf("%s [", label);
    for (i = 0; i < ring->count; i++) {
        ring_peek(ring, i, &value);
        printf("%s%d", i == 0 ? "" : ", ", value);
    }
    printf("]\n");
}

int main(void) {
    Ring ring;
    Stats stats;
    int i;
    int value;
    int pushed = 0;
    int popped = 0;
    ring_init(&ring);
    for (i = 0; i < 10; i++) {
        if (ring_push(&ring, i * i))
            pushed++;
    }
    print_ring("after overflow", &ring);
    printf("pushed=%d count=%d full=%d empty=%d\n", pushed, ring.count, ring_is_full(&ring),
           ring_is_empty(&ring));
    for (i = 0; i < 3; i++) {
        if (ring_pop(&ring, &value))
            printf("pop=%d\n", value), popped++;
    }
    for (i = 100; i < 104; i++)
        ring_push(&ring, i);
    print_ring("after refill", &ring);
    if (ring_stats(&ring, &stats))
        printf("min=%d max=%d sum=%ld mean=%.3f\n", stats.min, stats.max, stats.sum, stats.mean);
    while (ring_pop(&ring, &value))
        popped++;
    printf("drained count=%d popped=%d empty=%d\n", ring.count, popped, ring_is_empty(&ring));
    return 0;
}
