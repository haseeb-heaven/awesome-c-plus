/* main.cp - entry point of the hello-cplus sample project (opened by cstudio). */
#include <stdio.h>
#include <string.h>
#include "greeter.cp"

int main(void) {
    char banner[128];
    int n = greeter_banner("cstudio", banner, (int)sizeof banner);
    if (n <= 0) {
        fprintf(stderr, "greeter failed\n");
        return 1;
    }
    printf("%s\n", banner);
    printf("2 * 21 = %d\n", greeter_twice(21));
    return 0;
}
