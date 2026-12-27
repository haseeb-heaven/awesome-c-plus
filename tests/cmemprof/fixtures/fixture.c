/* Test fixture for cmemprof: selects a behaviour by its first argument.
 *
 *   clean        allocate / free normally (no leaks, no violations)
 *   leaks        leak three blocks (100 B and 1,024 B from leak_a, 64 B from leak_b)
 *   double_free  free a block twice
 *   uaf          write to a block after freeing it
 *   realloc      malloc -> realloc -> free (no leak)
 *   exit3        exit with status 3
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static volatile char *g_sink;

__attribute__((noinline)) char *leak_a(size_t n) {
    char *p = (char *)malloc(n);
    if (p)
        memset(p, 'A', n);
    return p;
}

__attribute__((noinline)) char *leak_b(size_t n) {
    char *p = (char *)calloc(n, 1);
    return p;
}

__attribute__((noinline)) void double_free_case(void) {
    char *p = (char *)malloc(64);
    p[0] = 'x';
    free(p);
    free(p);
}

__attribute__((noinline)) void use_after_free_case(void) {
    char *p = (char *)malloc(48);
    p[0] = 'u';
    free(p);
    p[0] = 'V';
}

__attribute__((noinline)) void realloc_case(void) {
    char *p = (char *)malloc(16);
    p[0] = 'r';
    p = (char *)realloc(p, 128);
    p[127] = 'R';
    free(p);
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "clean";
    if (strcmp(mode, "clean") == 0) {
        char *p = (char *)malloc(256);
        p[0] = 'c';
        free(p);
        {
            void *q = calloc(8, 8);
            free(q);
        }
        {
            char *r = (char *)malloc(32);
            r = (char *)realloc(r, 64);
            free(r);
        }
        printf("clean ok\n");
        return 0;
    }
    if (strcmp(mode, "leaks") == 0) {
        g_sink = leak_a(100);
        g_sink = leak_b(64);
        g_sink = leak_a(1024);
        printf("leaks done\n");
        return 0;
    }
    if (strcmp(mode, "double_free") == 0) {
        double_free_case();
        printf("double_free done\n");
        return 0;
    }
    if (strcmp(mode, "uaf") == 0) {
        use_after_free_case();
        printf("uaf done\n");
        return 0;
    }
    if (strcmp(mode, "realloc") == 0) {
        realloc_case();
        printf("realloc done\n");
        return 0;
    }
    if (strcmp(mode, "exit3") == 0)
        return 3;
    fprintf(stderr, "unknown fixture mode: %s\n", mode);
    return 2;
}
