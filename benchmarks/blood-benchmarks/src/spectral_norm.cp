/* CLBG spectral-norm — strict 1:1 port of benches/clbg-kernels/spectral-norm.
 * Power iteration on the infinite matrix A(i, j) = 1 / ((i+j)(i+j+1)/2 + i + 1).
 * Fixed-size arrays hold N <= 16384 (the benchmark default is N = 2500). */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "cplus/cplus.h"

#define MAX_N 16384ULL

static inline double eval_a(uint64_t i, uint64_t j) {
    uint64_t s = i + j;
    uint64_t denom = ((s * (s + 1)) >> 1) + i + 1;
    return 1.0 / (double)denom;
}

static void eval_a_times_u(uint64_t n, const double *u, double *au) {
    for (uint64_t i = 0; i < n; i++) {
        double sum = 0.0;
        for (uint64_t j = 0; j < n; j++) {
            sum += eval_a(i, j) * u[j];
        }
        au[i] = sum;
    }
}

static void eval_at_times_u(uint64_t n, const double *u, double *atu) {
    for (uint64_t i = 0; i < n; i++) {
        double sum = 0.0;
        for (uint64_t j = 0; j < n; j++) {
            sum += eval_a(j, i) * u[j];
        }
        atu[i] = sum;
    }
}

static void eval_ata_times_u(uint64_t n, const double *u, double *atau, double *tmp) {
    eval_a_times_u(n, u, tmp);
    eval_at_times_u(n, tmp, atau);
}

int main(int argc, char **argv) {
    uint64_t n = (argc > 1) ? strtoull(argv[1], NULL, 10) : 2500ULL;
    if (n == 0 || n > MAX_N) {
        fprintf(stderr, "error: N out of range (max %llu): %llu\n", (unsigned long long)MAX_N, (unsigned long long)n);
        return 2;
    }
    double u[MAX_N], v[MAX_N], tmp[MAX_N];
    for (uint64_t i = 0; i < n; i++) {
        u[i] = 1.0;
        v[i] = 0.0;
        tmp[i] = 0.0;
    }
    for (int iter = 0; iter < 10; iter++) {
        eval_ata_times_u(n, u, v, tmp);
        eval_ata_times_u(n, v, u, tmp);
    }
    double vbv = 0.0, vv = 0.0;
    for (uint64_t i = 0; i < n; i++) {
        double vi = v[i];
        vbv += u[i] * vi;
        vv += vi * vi;
    }
    printf("%.9f\n", sqrt(vbv / vv));
    return 0;
}
