/* Float parsing workload — C+ port of benches/float-url (anomalyco/blood-benchmarks).
 * Reads the deterministic 2,000,000-line floats.txt corpus once, parses every
 * line to IEEE-754 f64 (bit-exact), and prints the XOR/sum digest of the raw
 * 64-bit patterns:  count=N xor=HEX sum=HEX
 * Fast path: <= 15 significant digits with |exp10| <= 22 (Clinger's exact
 * path); everything else falls back to the C library strtod. */
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cplus/cplus.h"

static const double POW10[23] = {
    1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
    1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22,
};

static int parse_f64_cp(const char *p, const char *end, double *out) {
    const char *q = p;
    int neg = 0;
    if (q < end && (*q == '-' || *q == '+')) {
        neg = (*q == '-');
        q++;
    }
    uint64_t mant = 0;
    int digits = 0;
    int any = 0;
    int trunc = 0;
    while (q < end && *q >= '0' && *q <= '9') {
        any = 1;
        if (digits < 19) {
            mant = mant * 10 + (uint64_t)(*q - '0');
            if (mant != 0) digits++;
        } else if (*q != '0') {
            trunc = 1;
        }
        q++;
    }
    int exp10 = 0;
    if (q < end && *q == '.') {
        q++;
        while (q < end && *q >= '0' && *q <= '9') {
            any = 1;
            if (digits < 19) {
                mant = mant * 10 + (uint64_t)(*q - '0');
                if (mant != 0) digits++;
                exp10--;
            } else if (*q != '0') {
                trunc = 1;
            }
            q++;
        }
    }
    if (!any) return 0;
    if (q < end && (*q == 'e' || *q == 'E')) {
        q++;
        int eneg = 0;
        if (q < end && (*q == '-' || *q == '+')) {
            eneg = (*q == '-');
            q++;
        }
        int e = 0;
        int edig = 0;
        while (q < end && *q >= '0' && *q <= '9') {
            if (e < 100000) e = e * 10 + (int)(*q - '0');
            edig++;
            q++;
        }
        if (edig == 0) return 0;
        exp10 += eneg ? -e : e;
    }
    if (q != end) return 0;

    if (!trunc && digits == 0) {
        *out = neg ? -0.0 : 0.0;
        return 1;
    }
    if (!trunc && digits <= 15 && exp10 >= -22 && exp10 <= 22) {
        double d = (double)mant;
        if (exp10 > 0) d *= POW10[exp10];
        else if (exp10 < 0) d /= POW10[-exp10];
        *out = neg ? -d : d;
        return 1;
    }
    char tmp[128];
    size_t len = (size_t)(end - p);
    if (len >= sizeof(tmp)) return 0;
    memcpy(tmp, p, len);
    tmp[len] = '\0';
    char *ep = tmp;
    errno = 0;
    double d = strtod(tmp, &ep);
    if (ep != tmp + len) return 0;
    *out = d;
    return 1;
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? *(argv + 1) : "";
    if (argc < 2) {
        fprintf(stderr, "usage: float_parse <floats.txt>\n");
        return 2;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "error: cannot open %s\n", path);
        return 1;
    }
    long sz = -1;
    if (fseek(f, 0, SEEK_END) == 0) {
        sz = ftell(f);
        if (fseek(f, 0, SEEK_SET) != 0) sz = -1;
    }
    int size_ok = sz >= 0;
    size_t n = size_ok ? (size_t)sz : 0;
    managed char *buf = cplus_new_array(char, n + 1);
    size_t got = 0;
    if (size_ok) got = fread(buf, 1, n, f);
    fclose(f);
    if (!size_ok || got != n) {
        fprintf(stderr, "error: cannot read %s\n", path);
        return 1;
    }
    buf[n] = '\0';

    uint64_t count = 0, xr = 0, sum = 0;
    int ok = 1;
    const char *p = buf;
    const char *end = buf + n;
    while (p < end) {
        const char *nl = (const char *)memchr(p, '\n', (size_t)(end - p));
        if (nl == NULL) break;
        double d = 0.0;
        if (!parse_f64_cp(p, nl, &d)) {
            fprintf(stderr, "error: malformed line at offset %zu\n", (size_t)(p - buf));
            ok = 0;
            break;
        }
        uint64_t bits = 0;
        memcpy(&bits, &d, sizeof(bits));
        xr ^= bits;
        sum += bits;
        count++;
        p = nl + 1;
    }
    if (ok) {
        printf("count=%llu xor=%016llx sum=%016llx\n",
               (unsigned long long)count, (unsigned long long)xr, (unsigned long long)sum);
    }
    return ok ? 0 : 1;
}
