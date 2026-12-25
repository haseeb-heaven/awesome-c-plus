/* C+ managed allocation churn: alloc, write, and automatic release per loop. */
#include "cplus/cplus.h"

int main(void) {
    long long sum = 0;
    for (int i = 0; i < 500000; i++) {
        managed int *buf = cplus_new_array(int, 16);
        for (int j = 0; j < 16; j++)
            buf[j] = i + j;
        sum += buf[7];
    }
    printf("%lld\n", sum);
    return 0;
}
