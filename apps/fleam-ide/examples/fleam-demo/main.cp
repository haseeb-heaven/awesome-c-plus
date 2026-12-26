/* Fleam IDE demo project: open this folder in fleam-ide, press F7 to
 * check, F5 to run, F9 to set a breakpoint and F6 to debug. */
#include <stdio.h>
#include "mathx.hp"

int main(void) {
    for (int i = 0; i < 6; i++) {
        printf("%d! = %d\n", i, factorial(i));
    }
    printf("max = %d\n", max_int(3, 7));
    return 0;
}
