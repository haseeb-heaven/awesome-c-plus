/* cb_extract_select.cp — selector-driven extraction from a JSON spec.
 * The extractor methods live in CbExtractor in cb_extract.hp; the regex and
 * number helpers stay here.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <regex.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

void cbx_clean_field(const char *value, const char *pattern, const CbxJson *v, CbBuf *out, int *ok) {
    regex_t re;
    int rc;
    CbxJson *vj = (CbxJson *)v;
    *ok = 1;
    rc = regcomp(&re, pattern, REG_EXTENDED);
    if (rc != 0) {
        *ok = 0;
        return;
    }
    {
        const char *replacement = vj->opt_str("replace");
        if (!replacement) {
            regmatch_t m[16];
            unsigned long group = 0;
            vj->opt_uint("group", &group);
            if (group > 9) group = 0;
            rc = regexec(&re, value, 16, m, 0);
            if (rc != 0 || m[group].rm_so < 0) {
                *ok = 0;
                regfree(&re);
                return;
            }
            out->append(value + m[group].rm_so, (size_t)(m[group].rm_eo - m[group].rm_so));
            regfree(&re);
            return;
        }
        /* replace every match, expanding $1..$9 */
        {
            size_t at = 0, len = strlen(value), start = 0;
            while (start <= len) {
                regmatch_t m[10];
                size_t i;
                if (regexec(&re, value + start, 10, m, 0) != 0) break;
                if (m[0].rm_so < 0) break;
                {
                    size_t lo = start + (size_t)m[0].rm_so;
                    size_t hi = start + (size_t)m[0].rm_eo;
                    out->append(value + at, lo - at);
                    for (i = 0; replacement[i]; i++) {
                        if (replacement[i] == '$' && replacement[i + 1] >= '1' && replacement[i + 1] <= '9') {
                            int g = replacement[i + 1] - '0';
                            if (m[g].rm_so >= 0 && m[g].rm_eo >= m[g].rm_so) {
                                out->append(value + start + m[g].rm_so, (size_t)(m[g].rm_eo - m[g].rm_so));
                            }
                            i++;
                        } else {
                            out->putc(replacement[i]);
                        }
                    }
                    at = hi;
                    if (hi == start + (size_t)m[0].rm_so) {
                        start = hi + 1;
                        while (start < len && ((unsigned char)value[start] & 0xC0) == 0x80) start++;
                    } else {
                        start = hi;
                    }
                }
            }
            if (at < len) out->append(value + at, len - at);
        }
        regfree(&re);
    }
}

int cbx_parse_number(const char *s, double *out, int *is_int, long long *iv) {
    const char *p = s;
    char *end = (char *)s;
    double d;
    int neg = 0, digits = 0, frac = 0;
    while (*p && cbx_is_ws((unsigned char)*p)) p++;
    if (*p == '-' || *p == '+') {
        neg = (*p == '-');
        p++;
    }
    while (*p >= '0' && *p <= '9') {
        digits++;
        p++;
    }
    if (*p == '.') {
        frac = 1;
        p++;
        while (*p >= '0' && *p <= '9') {
            digits++;
            p++;
        }
    }
    while (*p && cbx_is_ws((unsigned char)*p)) p++;
    if (*p != 0 || digits == 0) return 0;
    d = strtod(s, &end);
    if (!end || end == s) return 0;
    *out = d;
    if (!frac) {
        long long v = 0;
        const char *q = s;
        while (*q && cbx_is_ws((unsigned char)*q)) q++;
        if (*q == '-' || *q == '+') q++;
        while (*q >= '0' && *q <= '9') {
            v = v * 10 + (*q - '0');
            q++;
        }
        if (neg) v = -v;
        *iv = v;
        *is_int = 1;
    } else {
        *is_int = 0;
    }
    return 1;
}

/* compatibility wrapper: delegates to the extractor method */
int cb_extract_spec(const CbDom *dom, const CbStyleTable *styles, const char *spec_json, CbBuf *out) {
    CbExtractor ex;
    ex.bind(dom, styles, NULL, out);
    return ex.spec(spec_json);
}
