/* Plain C baseline: same loop over malloc'd array, no C+ safety checks. */
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    const size_t n = 4 * 1024 * 1024;
    int *a = (int *)malloc(n * sizeof(int));
    for (size_t i = 0; i < n; i++)
        a[i] = (int)(i % 97);

    long long total = 0;
    for (int rep = 0; rep < 4; rep++) {
        for (size_t i = 0; i < n; i++) {
            size_t j = (i * 31 + 7) % n;
            total += a[j];
        }
    }
    printf("%lld\n", total);
    free(a);
    return 0;
}
