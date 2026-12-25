/* C+ managed array with runtime bounds checks: dynamic index sum. */
#include "cplus/cplus.h"

int main(void) {
    const size_t n = 4 * 1024 * 1024;
    managed int *a = cplus_new_array(int, n);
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
    return 0;
}
