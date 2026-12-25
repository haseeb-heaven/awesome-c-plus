/* Plain C baseline: malloc/free the same 16-int block each iteration. */
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    long long sum = 0;
    for (int i = 0; i < 500000; i++) {
        int *buf = (int *)malloc(16 * sizeof(int));
        for (int j = 0; j < 16; j++)
            buf[j] = i + j;
        sum += buf[7];
        free(buf);
    }
    printf("%lld\n", sum);
    return 0;
}
