/*
 * cplus_anything.h — shared data model and API of the cplus-anything porting
 * checker: rule table, findings, report buffers and the scanner entry points.
 */
#ifndef CPLUS_ANYTHING_H
#define CPLUS_ANYTHING_H
#include "cplus/cplus.h"
#include <stddef.h>

#define CA_VERSION "0.1.0"

enum { SEV_LOW = 0, SEV_MED = 1, SEV_HIGH = 2 };
enum { LF_PY = 1, LF_JS = 2, LF_TS = 4, LF_RB = 8, LF_GO = 16, LF_RS = 32, LF_C = 64 };
enum { FMT_MARKDOWN = 0, FMT_JSON = 1, FMT_TEXT = 2 };
enum { LANG_UNKNOWN = 0, LANG_PYTHON, LANG_JS, LANG_TS, LANG_RUBY, LANG_GO, LANG_RUST, LANG_C };

struct Rule {
    const char *id;
    int langs;
    int severity;
    const char *pattern;
    const char *message;
    const char *cplus;
};

#define RULE_COUNT 44

struct Finding {
    int rule;
    int line;
    char *text;
};

struct Report {
    const char *path;
    int lang;
    long lines;
    struct Finding *findings;
    int count;
    int cap;
    int counts[3];
    int triggered[RULE_COUNT];
    int read_error;
};

int rule_severity(int rule);
int detect_lang(const char *path);
int parse_lang(const char *s);
int parse_severity(const char *s);
int parse_format(const char *s);
void scan_file(struct Report *r, int lang_override, int min_sev);
void emit_rules(int format);

#endif
