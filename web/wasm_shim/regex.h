#ifndef WASM_SHIM_REGEX_H
#define WASM_SHIM_REGEX_H

#include <stddef.h>

typedef struct wasm_regex {
    int nsub;
    int ncode;
    int flags;
    void *code;
} regex_t;

typedef struct {
    ptrdiff_t rm_so;
    ptrdiff_t rm_eo;
} regmatch_t;

#define REG_EXTENDED 1
#define REG_ICASE 2
#define REG_NOSUB 4
#define REG_NEWLINE 8
#define REG_NOTBOL 16
#define REG_NOTEOL 32

#define REG_NOMATCH 1
#define REG_BADPAT 2
#define REG_ESPACE 12

int regcomp(regex_t *re, const char *pat, int flags);
int regexec(const regex_t *re, const char *s, size_t nmatch, regmatch_t pmatch[], int eflags);
void regfree(regex_t *re);
size_t regerror(int err, const regex_t *re, char *buf, size_t size);

#endif
