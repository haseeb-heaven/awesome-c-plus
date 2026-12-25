/* Plain C baseline: same accumulate loop through a struct and free functions. */
#include <stdio.h>

typedef struct Accumulator {
    int count;
    int total;
} Accumulator;

static void accumulator_add(Accumulator *self, int value) {
    self->count += 1;
    self->total += value;
}

static int accumulator_sum(const Accumulator *self) {
    return self->total;
}

int main(void) {
    Accumulator acc = {0, 0};
    for (int i = 0; i < 10000000; i++)
        accumulator_add(&acc, i & 255);
    printf("total %d", accumulator_sum(&acc));
    return 0;
}
