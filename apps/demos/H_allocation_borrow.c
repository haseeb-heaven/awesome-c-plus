/* Demo H: managed allocation with a tracked length and a borrowed view.
 *
 * The allocation is released automatically at scope exit.  Pass the managed
 * pointer itself to the helper so C+ can prove the index is in bounds; the
 * raw borrow is kept alive alongside the owner for the lifetime check. */
#include <stdio.h>
#include "cplus/cplus.h"

static int sum(int *p, size_t n) {
    int total = 0;
    size_t i;
    for (i = 0; i < n; i++)
        total += p[i];
    return total;
}

int main(void) {
    managed int *values = cplus_new_array(int, 4);
    int *borrow = values;
    int i;

    for (i = 0; i < 4; i++)
        values[i] = (i + 1) * 10;

    (void)borrow;
    printf("len=%zu total=%d\n", (size_t)values.len,
           sum(values, (size_t)values.len));
    return 0;
}
