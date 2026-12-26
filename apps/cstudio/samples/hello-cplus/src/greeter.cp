/* greeter.cp - greeting helpers for the cstudio sample project. */
#include <stdio.h>
#include <string.h>

struct Greeting {
    char text[96];
    int length;
};

static int greeter_len(const char *s) {
    if (s == NULL) return 0;
    return (int)strlen(s);
}

int greeter_banner(const char *name, char *out, int cap) {
    if (name == NULL || out == NULL) return 0;
    int n = snprintf(out, (size_t)cap, "Hello, %s! Welcome to C+.", name);
    if (n < 0) return 0;
    return greeter_len(out);
}

int greeter_twice(int value) {
    return value * 2;
}
