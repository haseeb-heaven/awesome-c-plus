/* C+ class methods lowered to plain functions: accumulate 10M values. */
#include "cplus/cplus.h"

class Accumulator {
    int count;
    int total;

    void add(int value) {
        self->count += 1;
        self->total += value;
    }

    int sum(void) {
        return self->total;
    }
};

int main(void) {
    auto acc = (Accumulator){0};
    for (int i = 0; i < 10000000; i++)
        acc.add(i & 255);
    print("total", acc.sum());
    return 0;
}
