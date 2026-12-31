/*
 * stillroom-backend — the Stillroom photo scheduler backend in Modern C+.
 *
 *   stillroom <port> [--host=127.0.0.1] [--arena=262144] [--data=DIR]
 *             [--origin=http://127.0.0.1:<port>] [--verbose]
 *
 * Stillroom is goncalossilva's self-hosted photo scheduler for BLOOMIN8
 * Canvas e-ink frames (Rust/axum + SQLite). This is a practical C+ subset of
 * that backend: the Schedule Pull protocol (/eink_pull, /eink_signal,
 * /eink_images), the dashboard API (/api/state, /api/photos, /api/action,
 * ...), calendar next-wake, deterministic photo selection, and a persistent
 * catalog. Subject recognition / theme ML is out of scope (see README).
 *
 * Memory design stays flat: one request arena reset per request, static
 * connection table, fixed catalog tables, and uploaded/derived image bytes
 * are streamed from disk rather than buffered in memory.
 */
#include <cplus/vector.h>
#include <cplus/cplus.h>

#include "stdlib/arena.hp"
#include "stdlib/error.hp"
#include "stdlib/ctl/vector.hp"
#include "stdlib/ctl/string.hp"
#include "stdlib/string.hp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* ------------------------------------------------------------------ */
/* limits                                                              */
/* ------------------------------------------------------------------ */

#define MAX_PHOTOS 512
#define MAX_FRAMES 32
#define MAX_DELIVERIES 2048
#define MAX_RECEIPTS 2048
#define MAX_RULES 64
#define MAX_THEMES 16
#define MAX_CONNS 64
#define INBUF 16384
#define OUTBUF 131072
#define MAX_UPLOAD (256L * 1024 * 1024)
#define MAX_PATH 1024
#define MAX_LIST 64
#define MAX_FILE_SCAN 65536

/* ------------------------------------------------------------------ */
/* catalog records                                                     */
/* ------------------------------------------------------------------ */

class Photo {
    char id[65];
    char filename[128];
    char ext[8];
    char source_path[MAX_PATH];
    int width;
    int height;
    char captured_at[32];
    char date_source[16];
    char date_override[16];
    int excluded;
    int available;

    Photo(void) {
        this->clear();
    }

    void clear(void) {
        this->id[0] = 0;
        this->filename[0] = 0;
        this->ext[0] = 0;
        this->source_path[0] = 0;
        this->width = 0;
        this->height = 0;
        this->captured_at[0] = 0;
        this->date_source[0] = 0;
        this->date_override[0] = 0;
        this->excluded = 0;
        this->available = 0;
    }

    const char *date_key(void) {
        return this->date_override[0] ? this->date_override : this->captured_at;
    }

    int year(void) {
        const char *d = this->date_key();
        if (strlen(d) < 4) return 0;
        if (!isdigit((unsigned char)d[0]) || !isdigit((unsigned char)d[1]) ||
            !isdigit((unsigned char)d[2]) || !isdigit((unsigned char)d[3])) return 0;
        return (d[0] - '0') * 1000 + (d[1] - '0') * 100 + (d[2] - '0') * 10 + (d[3] - '0');
    }
};

class Frame {
    char id[128];
    char name[128];
    char host[128];
    char orientation[16];
    int width;
    int height;
    char token[65];
    char device_id[128];
    char last_seen[32];
    int battery;
    char next_wake[32];
    char version[32];
    int snapshot;
    int smart_enhance;
    int link_id;

    Frame(void) {
        this->clear();
    }

    void clear(void) {
        this->id[0] = 0;
        this->name[0] = 0;
        this->host[0] = 0;
        this->orientation[0] = 0;
        this->width = 0;
        this->height = 0;
        this->token[0] = 0;
        this->device_id[0] = 0;
        this->last_seen[0] = 0;
        this->battery = 0;
        this->next_wake[0] = 0;
        this->version[0] = 0;
        this->snapshot = 0;
        this->smart_enhance = 0;
        this->link_id = 0;
    }
};

class Plan {
    int valid;
    char slot[32];
    char local_day[16];
    char photo_id[65];
    char reason[256];

    Plan(void) {
        this->clear();
    }

    void clear(void) {
        this->valid = 0;
        this->slot[0] = 0;
        this->local_day[0] = 0;
        this->photo_id[0] = 0;
        this->reason[0] = 0;
    }
};

class Delivery {
    char frame_id[128];
    char slot[32];
    char pull_id[128];
    char photo_id[65];
    char offered_at[32];
    char next_wake[32];
    int confirmed;      /* -1 pending, 0 failed, 1 confirmed */
    char filename[64];
    char expires_at[32];
    char reason[256];
    int width;
    int height;
    char orientation[16];
    int immediate;
    int smart_enhance;

    Delivery(void) {
        this->clear();
    }

    void clear(void) {
        this->frame_id[0] = 0;
        this->slot[0] = 0;
        this->pull_id[0] = 0;
        this->photo_id[0] = 0;
        this->offered_at[0] = 0;
        this->next_wake[0] = 0;
        this->confirmed = 0;
        this->filename[0] = 0;
        this->expires_at[0] = 0;
        this->reason[0] = 0;
        this->width = 0;
        this->height = 0;
        this->orientation[0] = 0;
        this->immediate = 0;
        this->smart_enhance = 0;
    }
};

class Receipt {
    char frame_id[128];
    char pull_id[128];
    char slot[32];

    Receipt(void) {
        this->frame_id[0] = 0;
        this->pull_id[0] = 0;
        this->slot[0] = 0;
    }
};

class Rule {
    int id;
    char title[128];
    char kind[16];
    char start[16];
    char end[16];
    char frame_ids[512];
    char names[512];
    char themes[512];
    int cadence;            /* 0 = inherit household */
    char cadence_unit[8];
    char times[256];        /* comma-separated HH:MM, empty = inherit */
    int priority;

    Rule(void) {
        this->clear();
    }

    void clear(void) {
        this->id = 0;
        this->title[0] = 0;
        this->kind[0] = 0;
        this->start[0] = 0;
        this->end[0] = 0;
        this->frame_ids[0] = 0;
        this->names[0] = 0;
        this->themes[0] = 0;
        this->cadence = 0;
        this->cadence_unit[0] = 0;
        this->times[0] = 0;
        this->priority = 0;
    }

    int has_filters(void) {
        return this->names[0] != 0 || this->themes[0] != 0;
    }
};

class Theme {
    int id;
    char name[128];
    char description[1024];

    Theme(void) {
        this->clear();
    }

    void clear(void) {
        this->id = 0;
        this->name[0] = 0;
        this->description[0] = 0;
    }
};

class StrList {
    int count;
    char items[MAX_LIST][160];

    StrList(void) {
        this->count = 0;
    }

    void clear(void) {
        this->count = 0;
    }
};

class PhotoRef {
    char photo_id[65];
    int year;
    double weight;

    PhotoRef(void) {
        this->photo_id[0] = 0;
        this->year = 0;
        this->weight = 0.0;
    }
};

class DayCount {
    char date[16];
    int count;

    DayCount(void) {
        this->date[0] = 0;
        this->count = 0;
    }
};

class LongList {
    int count;
    long items[MAX_LIST];

    LongList(void) {
        this->count = 0;
    }

    void clear(void) {
        this->count = 0;
    }
};






/* ------------------------------------------------------------------ */
/* calendar + clock helpers                                            */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* calendar + clock helpers                                            */
/* ------------------------------------------------------------------ */

class Clock {
    Clock(void) { }

    long now_epoch(void) { return (long)time(nullptr); }

    void stamp_epoch(long t, char *out, int cap) {
        time_t tt = (time_t)t;
        struct tm tm;
        gmtime_r(&tt, &tm);
        snprintf(out, (size_t)cap, "%04d-%02d-%02dT%02d:%02d:%02dZ",
                 tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    }

    /* days since 1970-01-01 (Howard Hinnant's civil-from-days / days-from-civil) */
    long days_from_civil(int y, int m, int d) {
        y -= m <= 2;
        long era = (y >= 0 ? y : y - 399) / 400;
        unsigned yoe = (unsigned)(y - era * 400);
        unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
        unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097L + (long)doe - 719468L;
    }

    void civil_from_days(long z, int *y, int *m, int *d) {
        z += 719468;
        long era = (z >= 0 ? z : z - 146096) / 146097;
        unsigned doe = (unsigned)(z - era * 146097);
        unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        long yy = (long)yoe + era * 400;
        unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        unsigned mp = (5 * doy + 2) / 153;
        unsigned dd = doy - (153 * mp + 2) / 5 + 1;
        unsigned mm = mp + (mp < 10 ? 3 : -9);
        *y = (int)(yy + (mm <= 2));
        *m = (int)mm;
        *d = (int)dd;
    }

    int parse_ymd(const char *s, int *y, int *m, int *d) {
        if (!s) return 0;
        int yy = 0, mm = 0, dd = 0;
        if (sscanf(s, "%4d-%2d-%2d", &yy, &mm, &dd) != 3) return 0;
        if (mm < 1 || mm > 12 || dd < 1 || dd > 31) return 0;
        *y = yy; *m = mm; *d = dd;
        return 1;
    }

    int parse_stamp(const char *s, long *out) {
        if (!s) return 0;
        int y = 0, mo = 0, d = 0, H = 0, M = 0, S = 0;
        if (sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &H, &M, &S) != 6) return 0;
        long days = this->days_from_civil(y, mo, d);
        long t = days * 86400L + H * 3600L + M * 60L + S;
        const char *p = s + 19;
        if (*p == '+' || *p == '-') {
            int oh = 0, om = 0;
            if (sscanf(p + 1, "%2d:%2d", &oh, &om) == 2) {
                long off = oh * 3600L + om * 60L;
                if (*p == '+') t -= off; else t += off;
            } else if (sscanf(p + 1, "%2d%2d", &oh, &om) == 2) {
                long off = oh * 3600L + om * 60L;
                if (*p == '+') t -= off; else t += off;
            }
        }
        *out = t;
        return 1;
    }

    void set_tz(const char *tz) {
        if (!tz || !*tz) tz = "UTC";
        setenv("TZ", tz, 1);
        tzset();
    }

    void local_parts(const char *tz, long t, int *y, int *mo, int *d, int *H, int *M) {
        this->set_tz(tz);
        time_t tt = (time_t)t;
        struct tm tm;
        localtime_r(&tt, &tm);
        *y = tm.tm_year + 1900;
        *mo = tm.tm_mon + 1;
        *d = tm.tm_mday;
        *H = tm.tm_hour;
        *M = tm.tm_min;
    }

    /* Resolve a local wall-clock time to an epoch in tz; skipped DST times shift
       forward by up to 180 minutes like the original. */
    int local_epoch(const char *tz, int y, int mo, int d, int H, int M, long *out) {
        this->set_tz(tz);
        struct tm tm;
        memset(&tm, 0, sizeof(tm));
        tm.tm_year = y - 1900;
        tm.tm_mon = mo - 1;
        tm.tm_mday = d;
        tm.tm_hour = H;
        tm.tm_min = M;
        tm.tm_sec = 0;
        tm.tm_isdst = -1;
        time_t t = mktime(&tm);
        if (t == (time_t)-1) return 0;
        for (int k = 0; k < 180; k++) {
            struct tm lt;
            localtime_r(&t, &lt);
            if (lt.tm_year == y - 1900 && lt.tm_mon == mo - 1 && lt.tm_mday == d &&
                lt.tm_hour == H && lt.tm_min == M) {
                *out = (long)t;
                return 1;
            }
            t += 60;
        }
        *out = (long)t;
        return 1;
    }

    int is_leap(int y) {
        return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
    }

    int days_in_month(int y, int m) {
        static const int md[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
        if (m == 2 && this->is_leap(y)) return 29;
        return md[m - 1];
    }

    /* Gregorian computus: Easter Sunday for the given year, as a day index. */
    long easter_day(int year) {
        int a = year % 19, b = year / 100, c = year % 100;
        int d = (19 * a + b - b / 4 - (b - (b + 8) / 25 + 1) / 3 + 15) % 30;
        int e = (32 + 2 * (b % 4) + 2 * (c / 4) - d - c % 4) % 7;
        int f = d + e - 7 * ((a + 11 * d + 22 * e) / 451) + 114;
        int month = f / 31;
        int day = f % 31 + 1;
        return this->days_from_civil(year, month, day);
    }

    long first_sunday_of_may_day(int year) {
        long base = this->days_from_civil(year, 5, 1);
        /* 1970-01-01 was a Thursday; weekday = (days + 4) % 7, Sunday = 0. */
        int wd = (int)((base + 4) % 7);
        return base + ((7 - wd) % 7);
    }

    void parse_hhmm(const char *s, int *H, int *M) {
        int h = 0, m = 0;
        if (sscanf(s, "%2d:%2d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60) {
            *H = h; *M = m;
        } else {
            *H = 4; *M = 0;
        }
    }

    int valid_hhmm(const char *s) {
        int h = 0, m = 0;
        if (strlen(s) != 5) return 0;
        if (s[2] != ':') return 0;
        if (!isdigit((unsigned char)s[0]) || !isdigit((unsigned char)s[1]) ||
            !isdigit((unsigned char)s[3]) || !isdigit((unsigned char)s[4])) return 0;
        h = (s[0] - '0') * 10 + (s[1] - '0');
        m = (s[3] - '0') * 10 + (s[4] - '0');
        return h >= 0 && h < 24 && m >= 0 && m < 60;
    }

    int valid_timezone(const char *tz) {
        if (!tz || !*tz || strlen(tz) > 63) return 0;
        if (strchr(tz, '/') == nullptr) {
            return strcmp(tz, "UTC") == 0 || strcmp(tz, "GMT") == 0;
        }
        char path[256];
        snprintf(path, sizeof(path), "/usr/share/zoneinfo/%s", tz);
        return access(path, R_OK) == 0;
    }
};

/* ------------------------------------------------------------------ */
/* SHA-256 (photo ids are the original upload's SHA-256, as upstream)  */
/* ------------------------------------------------------------------ */

static const uint32_t sha_k[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

class Sha256 {
    uint32_t h[8];
    uint64_t len;
    unsigned char buf[64];
    size_t n;

    Sha256(void) {
        this->h[0] = 0x6a09e667; this->h[1] = 0xbb67ae85; this->h[2] = 0x3c6ef372; this->h[3] = 0xa54ff53a;
        this->h[4] = 0x510e527f; this->h[5] = 0x9b05688c; this->h[6] = 0x1f83d9ab; this->h[7] = 0x5be0cd19;
        this->len = 0; this->n = 0;
    }

    uint32_t rotr32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    void transform(const unsigned char *p) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++) {
            w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
                   ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
        }
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = this->rotr32(w[i - 15], 7) ^ this->rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = this->rotr32(w[i - 2], 17) ^ this->rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = this->h[0], b = this->h[1], c = this->h[2], d = this->h[3];
        uint32_t e = this->h[4], f = this->h[5], g = this->h[6], h = this->h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = this->rotr32(e, 6) ^ this->rotr32(e, 11) ^ this->rotr32(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t temp1 = h + S1 + ch + sha_k[i] + w[i];
            uint32_t S0 = this->rotr32(a, 2) ^ this->rotr32(a, 13) ^ this->rotr32(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t temp2 = S0 + maj;
            h = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        this->h[0] += a; this->h[1] += b; this->h[2] += c; this->h[3] += d;
        this->h[4] += e; this->h[5] += f; this->h[6] += g; this->h[7] += h;
    }

    void update(const unsigned char *data, size_t len) {
        this->len += (uint64_t)len * 8;
        while (len > 0) {
            size_t take = 64 - this->n;
            if (take > len) take = len;
            memcpy(this->buf + this->n, data, take);
            this->n += take;
            data += take;
            len -= take;
            if (this->n == 64) { this->transform(this->buf); this->n = 0; }
        }
    }

    void final(char *hex) {
        uint64_t bits = this->len;
        unsigned char pad[72];
        size_t pad_len = (this->n < 56) ? (56 - this->n) : (120 - this->n);
        memset(pad, 0, sizeof(pad));
        pad[0] = 0x80;
        for (int i = 0; i < 8; i++) pad[pad_len + i] = (unsigned char)((bits >> (56 - i * 8)) & 0xFFu);
        this->update(pad, pad_len + 8);
        static const char *hx = "0123456789abcdef";
        for (int i = 0; i < 8; i++) {
            for (int j = 0; j < 4; j++) {
                unsigned char b = (unsigned char)((this->h[i] >> (24 - j * 8)) & 0xFFu);
                hex[i * 8 + j * 2] = hx[b >> 4];
                hex[i * 8 + j * 2 + 1] = hx[b & 15];
            }
        }
        hex[64] = 0;
    }
};

/* ------------------------------------------------------------------ */
/* text helpers                                                        */
/* ------------------------------------------------------------------ */

class Text {
    Text(void) { }

    void copy_sanitized(char *dst, int cap, const char *src) {
        int n = 0;
        if (!src) src = "";
        for (; *src && n < cap - 1; src++) {
            unsigned char c = (unsigned char)*src;
            if (c < 0x20 || c == 0x7f) c = ' ';
            dst[n++] = (char)c;
        }
        dst[n] = 0;
    }

    int rand_hex(char *out, int bytes_len) {
        unsigned char buf[64];
        int n = bytes_len > 64 ? 64 : bytes_len;
        int fd = open("/dev/urandom", O_RDONLY);
        int got = 0;
        if (fd >= 0) {
            while (got < n) {
                ssize_t r = read(fd, buf + got, (size_t)(n - got));
                if (r <= 0) break;
                got += (int)r;
            }
            close(fd);
        }
        if (got < n) {
            long t = (long)time(nullptr) * 2654435761L + (long)getpid();
            for (int i = got; i < n; i++) { t = t * 6364136223846793005L + 1442695040888963407L; buf[i] = (unsigned char)((t >> 33) & 0xFFLL); }
        }
        static const char *hx = "0123456789abcdef";
        for (int i = 0; i < n; i++) {
            out[i * 2] = hx[buf[i] >> 4];
            out[i * 2 + 1] = hx[buf[i] & 15];
        }
        out[n * 2] = 0;
        return n * 2;
    }

    void join_list(const StrList *l, char *out, int cap) {
        int n = 0;
        out[0] = 0;
        for (int i = 0; i < l->count; i++) {
            int need = (int)strlen(l->items[i]) + (i ? 1 : 0);
            if (n + need + 1 >= cap) break;
            if (i) out[n++] = ',';
            memcpy(out + n, l->items[i], strlen(l->items[i]));
            n += (int)strlen(l->items[i]);
        }
        out[n] = 0;
    }

    /* split a comma-separated stored list in place; returns count */
    int split_commas(char *s, char *out[], int max) {
        int n = 0;
        if (!s || !*s) return 0;
        char *p = s;
        while (*p && n < max) {
            out[n++] = p;
            char *c = strchr(p, ',');
            if (!c) break;
            *c = 0;
            p = c + 1;
        }
        return n;
    }

    int is_hex(char c) {
        return isdigit((unsigned char)c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    }
};

/* ------------------------------------------------------------------ */
/* JSON input helpers (flat request bodies, like upstream commands)    */
/* ------------------------------------------------------------------ */

class JsonScan {
    JsonScan(void) { }

    int json_find_key(const char *body, int len, const char *key, long *pos_out) {
        char pat[96];
        snprintf(pat, sizeof(pat), "\"%s\"", key);
        const char *found = strstr(body, pat);
        if (!found) return 0;
        long pos = (long)(found - body);
        if (pos < 0) return 0;
        if (pos > 100000000L) return 0;
        pos += (long)strlen(pat);
        if (pos > (long)len) return 0;
        while (pos < (long)len && (body[pos] == ' ' || body[pos] == ':' || body[pos] == '\t' ||
                                   body[pos] == '\n' || body[pos] == '\r')) pos++;
        *pos_out = pos;
        return 1;
    }

    int json_get_str(const char *body, int len, const char *key, char *out, int cap) {
        long pos = 0;
        if (!this->json_find_key(body, len, key, &pos)) return 0;
        if (pos >= (long)len || body[pos] != '"') return 0;
        pos++;
        int n = 0;
        while (pos < (long)len && body[pos] != '"' && n < cap - 1) {
            if (body[pos] == '\\' && pos + 1 < (long)len) {
                pos++;
                char c = body[pos];
                if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; else if (c == 'r') c = '\r';
                out[n++] = c;
                pos++;
            } else out[n++] = body[pos++];
        }
        out[n] = 0;
        return 1;
    }

    int json_get_long(const char *body, int len, const char *key, long *out) {
        long pos = 0;
        if (!this->json_find_key(body, len, key, &pos)) return 0;
        if (pos >= (long)len) return 0;
        int neg = 0;
        if (body[pos] == '-') { neg = 1; pos++; }
        if (pos >= (long)len || !isdigit((unsigned char)body[pos])) return 0;
        long v = 0;
        while (pos < (long)len && isdigit((unsigned char)body[pos])) { v = v * 10 + (body[pos] - '0'); pos++; }
        *out = neg ? -v : v;
        return 1;
    }

    int json_get_bool(const char *body, int len, const char *key, int *out) {
        long pos = 0;
        if (!this->json_find_key(body, len, key, &pos)) return 0;
        if (pos + 4 <= (long)len && strncmp(body + pos, "true", 4) == 0) { *out = 1; return 1; }
        if (pos + 5 <= (long)len && strncmp(body + pos, "false", 5) == 0) { *out = 0; return 1; }
        return 0;
    }

    int json_is_null(const char *body, int len, const char *key) {
        long pos = 0;
        if (!this->json_find_key(body, len, key, &pos)) return 0;
        return pos + 4 <= (long)len && strncmp(body + pos, "null", 4) == 0;
    }

    int json_get_list(const char *body, int len, const char *key, StrList *out) {
        out->clear();
        long pos = 0;
        if (!this->json_find_key(body, len, key, &pos)) return 0;
        if (pos >= (long)len || body[pos] != '[') return 0;
        pos++;
        while (pos < (long)len && body[pos] != ']' && out->count < MAX_LIST) {
            while (pos < (long)len && body[pos] != '"' && body[pos] != ']') pos++;
            if (pos >= (long)len || body[pos] != '"') break;
            pos++;
            int n = 0;
            while (pos < (long)len && body[pos] != '"' && n < 159) {
                if (body[pos] == '\\' && pos + 1 < (long)len) {
                    pos++;
                    char c = body[pos];
                    if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; else if (c == 'r') c = '\r';
                    out->items[out->count][n++] = c;
                    pos++;
                } else out->items[out->count][n++] = body[pos++];
            }
            out->items[out->count][n] = 0;
            out->count++;
            if (pos < (long)len && body[pos] == '"') pos++;
            if (pos < (long)len && body[pos] == ',') pos++;
        }
        return 1;
    }

    int json_get_long_list(const char *body, int len, const char *key, LongList *out) {
        out->clear();
        long pos = 0;
        if (!this->json_find_key(body, len, key, &pos)) return 0;
        if (pos >= (long)len || body[pos] != '[') return 0;
        pos++;
        while (pos < (long)len && body[pos] != ']' && out->count < MAX_LIST) {
            while (pos < (long)len && (body[pos] == ' ' || body[pos] == ',' || body[pos] == '\n' ||
                                      body[pos] == '\r' || body[pos] == '\t')) pos++;
            if (pos >= (long)len || body[pos] == ']') break;
            int neg = 0;
            if (body[pos] == '-') { neg = 1; pos++; }
            if (!isdigit((unsigned char)body[pos])) break;
            long v = 0;
            while (pos < (long)len && isdigit((unsigned char)body[pos])) { v = v * 10 + (body[pos] - '0'); pos++; }
            out->items[out->count++] = neg ? -v : v;
        }
        return 1;
    }
};

/* ------------------------------------------------------------------ */
/* query + header parsing                                              */
/* ------------------------------------------------------------------ */

class NetText {
    NetText(void) { }

    void url_decode(const char *in, char *out, int cap) {
        int n = 0;
        for (const char *p = in; *p && n < cap - 1; p++) {
            if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
                int hi = isdigit((unsigned char)p[1]) ? p[1] - '0' : (tolower((unsigned char)p[1]) - 'a' + 10);
                int lo = isdigit((unsigned char)p[2]) ? p[2] - '0' : (tolower((unsigned char)p[2]) - 'a' + 10);
                out[n++] = (char)((hi << 4) | lo);
                p += 2;
            } else if (*p == '+') {
                out[n++] = ' ';
            } else {
                out[n++] = *p;
            }
        }
        out[n] = 0;
    }

    int query_get(const char *q, const char *key, char *out, int cap) {
        if (!q) return 0;
        int klen = (int)strlen(key);
        const char *p = q;
        while (*p) {
            const char *amp = strchr(p, '&');
            int seglen = amp ? (int)(amp - p) : (int)strlen(p);
            if (seglen > klen && strncmp(p, key, (size_t)klen) == 0 && p[klen] == '=') {
                char raw[512];
                int n = seglen - klen - 1;
                if (n > 511) n = 511;
                memcpy(raw, p + klen + 1, (size_t)n);
                raw[n] = 0;
                this->url_decode(raw, out, cap);
                return 1;
            }
            if (!amp) break;
            p = amp + 1;
        }
        return 0;
    }

    int head_get_header(const char *head, int head_len, const char *name, char *out, int cap) {
        int nlen = (int)strlen(name);
        const char *p = head;
        const char *end = head + head_len;
        const char *eol = (const char *)memchr(p, '\n', (size_t)(end - p));
        if (!eol) return 0;
        p = eol + 1;
        while (p < end) {
            eol = (const char *)memchr(p, '\n', (size_t)(end - p));
            const char *line_end = eol ? eol : end;
            int len = (int)(line_end - p);
            if (len > 0 && p[len - 1] == '\r') len--;
            if (len > nlen && strncasecmp(p, name, (size_t)nlen) == 0 && p[nlen] == ':') {
                const char *v = p + nlen + 1;
                while (v < p + len && (*v == ' ' || *v == '\t')) v++;
                int vlen = (int)(p + len - v);
                if (vlen > cap - 1) vlen = cap - 1;
                memcpy(out, v, (size_t)vlen);
                out[vlen] = 0;
                return 1;
            }
            if (!eol) break;
            p = eol + 1;
        }
        return 0;
    }
};

/* ------------------------------------------------------------------ */
/* file helpers                                                        */
/* ------------------------------------------------------------------ */

class FileOps {
    FileOps(void) { }

    int file_size(const char *path) {
        struct stat st;
        if (stat(path, &st) != 0) return -1;
        return (int)st.st_size;
    }

    int mkdir_if_needed(const char *path) {
        if (mkdir(path, 0755) == 0) return 1;
        return errno == EEXIST;
    }

    int copy_file_raw(const char *src, const char *dst) {
        int in_fd = open(src, O_RDONLY);
        if (in_fd < 0) return 0;
        int out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out_fd < 0) { close(in_fd); return 0; }
        char buf[16384];
        int ok = 1;
        for (;;) {
            ssize_t n = read(in_fd, buf, sizeof(buf));
            if (n <= 0) { if (n < 0) ok = 0; break; }
            ssize_t off = 0;
            while (off < n) {
                ssize_t w = write(out_fd, buf + off, (size_t)(n - off));
                if (w <= 0) { ok = 0; break; }
                off += w;
            }
            if (!ok) break;
        }
        close(in_fd);
        close(out_fd);
        return ok;
    }
};
/* ------------------------------------------------------------------ */
/* JSON output builder (arena-backed CTL string)                       */
/* ------------------------------------------------------------------ */

class Json {
    string<arena> s;

    Json(void) { }

    void raw(const char *p) { this->s.append(p); }

    void chr(char c) {
        char one[2];
        one[0] = c;
        one[1] = 0;
        this->s.append(one);
    }

    void str(const char *p) {
        static const char *hex = "0123456789abcdef";
        if (!p) p = "";
        this->chr('"');
        for (; *p; p++) {
            unsigned char c = (unsigned char)*p;
            if (c == '"') this->raw("\\\"");
            else if (c == '\\') this->raw("\\\\");
            else if (c == '\n') this->raw("\\n");
            else if (c == '\r') this->raw("\\r");
            else if (c == '\t') this->raw("\\t");
            else if (c < 0x20) {
                this->raw("\\u00");
                this->chr(hex[(c >> 4) & 15]);
                this->chr(hex[c & 15]);
            } else this->chr((char)c);
        }
        this->chr('"');
    }

    void num(long v) {
        char tmp[32];
        snprintf(tmp, sizeof(tmp), "%ld", v);
        this->raw(tmp);
    }

    void boolean(int b) { this->raw(b ? "true" : "false"); }
    void nullv(void) { this->raw("null"); }

    void frac(double v) {
        char tmp[32];
        snprintf(tmp, sizeof(tmp), "%.3f", v);
        this->raw(tmp);
    }

    const char *text(void) { return this->s.c_str(); }
    int length(void) { return (int)this->s.length(); }

    void drop(void) { this->s.drop(); }
};

/* request arena: grows nothing, refuses when full, remembers its high water */
class RequestArena {
    stdlib_arena arena;
    size_t capacity;
    size_t high_water;
    long requests;
    long resets;
    long overflows;
    int ready;

    RequestArena(size_t cap) {
        error e = error();
        this->capacity = cap;
        this->high_water = 0;
        this->requests = 0;
        this->resets = 0;
        this->overflows = 0;
        this->ready = 0;
        if (stdlib_arena_init(&this->arena, cap, &e) == STDLIB_OK) {
            this->ready = 1;
        }
    }

    int is_ready(void) { return this->ready; }

    CPLUS_NULLABLE char *alloc(size_t n) {
        error e = error();
        char *p = (char *)stdlib_arena_alloc(&this->arena, n, 8, &e);
        if (p == nullptr) {
            this->overflows++;
            return nullptr;
        }
        size_t used = stdlib_arena_used(&this->arena);
        if (used > this->high_water) this->high_water = used;
        return p;
    }

    CPLUS_NULLABLE char *strndup(const char *s, size_t n) {
        char *p = this->alloc(n + 1);
        if (p == nullptr) return nullptr;
        memcpy(p, s, n);
        p[n] = 0;
        return p;
    }

    void begin_request(void) {
        error e = error();
        stdlib_arena_do_reset(&this->arena, &e);
        this->resets++;
        this->requests++;
    }

    size_t used(void) { return stdlib_arena_used(&this->arena); }
    size_t cap(void) { return this->capacity; }
    size_t high(void) { return this->high_water; }
    long request_count(void) { return this->requests; }
    long reset_count(void) { return this->resets; }
    long overflow_count(void) { return this->overflows; }

    void drop(void) {
        error e = error();
        stdlib_arena_destroy(&this->arena, &e);
    }
};

/* ------------------------------------------------------------------ */
/* persistent catalog: photos, frames, plans, offers, rules, settings   */
/* ------------------------------------------------------------------ */

class Store {
    Clock clock;
    Text text;
    std::vector<Photo> photos;
    std::vector<Frame> frames;
    std::vector<Plan> plans;
    std::vector<Delivery> deliveries;
    std::vector<Receipt> receipts;
    std::vector<Rule> rules;
    std::vector<Theme> themes;
    char timezone[64];
    int cadence;
    char cadence_unit[8];
    char times[128];
    char origin_day[16];
    int library_revision;
    int frame_revision;
    int next_rule_id;

    Store(void) {
        this->clock = Clock();
        this->text = Text();
        this->cadence = 1;
        this->text.copy_sanitized(this->timezone, sizeof(this->timezone), "Europe/Lisbon");
        this->text.copy_sanitized(this->cadence_unit, sizeof(this->cadence_unit), "days");
        this->text.copy_sanitized(this->times, sizeof(this->times), "04:00");
        this->origin_day[0] = 0;
        this->library_revision = 0;
        this->frame_revision = 0;
        this->next_rule_id = 1;
    }
    int photo_count(void) { return (int)this->photos.size(); }
    int frame_count(void) { return (int)this->frames.size(); }
    int delivery_count(void) { return (int)this->deliveries.size(); }
    int receipt_count(void) { return (int)this->receipts.size(); }
    int rule_count(void) { return (int)this->rules.size(); }
    int theme_count(void) { return (int)this->themes.size(); }

    Photo photo_at(int i) { return this->photos[i]; }
    Frame frame_at(int i) { return this->frames[i]; }
    Plan plan_at(int i) { return this->plans[i]; }
    Delivery delivery_at(int i) { return this->deliveries[i]; }
    Receipt receipt_at(int i) { return this->receipts[i]; }
    Rule rule_at(int i) { return this->rules[i]; }
    Theme theme_at(int i) { return this->themes[i]; }

    void set_photo(int i, Photo p) { this->photos.set((size_t)i, p); }
    void set_frame(int i, Frame f) { this->frames.set((size_t)i, f); }
    void set_plan(int i, Plan p) { this->plans.set((size_t)i, p); }
    void set_delivery(int i, Delivery d) { this->deliveries.set((size_t)i, d); }
    void set_rule(int i, Rule r) { this->rules.set((size_t)i, r); }
    void set_theme(int i, Theme t) { this->themes.set((size_t)i, t); }

    void add_photo(Photo p) { this->photos.push_back(p); }
    void add_frame(Frame f) {
        this->frames.push_back(f);
        Plan p = Plan();
        this->plans.push_back(p);
    }
    void add_delivery(Delivery d) { this->deliveries.push_back(d); }
    void add_rule(Rule r) { this->rules.push_back(r); }
    void add_theme(Theme t) { this->themes.push_back(t); }
    void pop_rule_last(void) { this->rules.pop_back(); }


    void today_local(char *out, int cap) {
        int y = 0, mo = 0, d = 0, H = 0, M = 0;
        this->clock.local_parts(this->timezone, this->clock.now_epoch(), &y, &mo, &d, &H, &M);
        snprintf(out, (size_t)cap, "%04d-%02d-%02d", y, mo, d);
    }

    void add_default_themes(void) {
        if (this->themes.size() > 0) return;
        static const char *names[6] = {"Christmas", "Halloween", "Carnival", "Easter", "S\u00e3o Jo\u00e3o do Porto", "New Year's"};
        static const char *descs[6] = {
            "a Christmas celebration with a decorated tree, presents or a nativity scene",
            "Halloween costumes and carved pumpkins at a party",
            "a Carnaval parade with festive costumes, masks and confetti",
            "an Easter celebration with painted eggs, spring flowers or an Easter procession",
            "glowing paper balloons rising into the night sky over Porto, S\u00e3o Jo\u00e3o street parties with colorful plastic martelinhos or lanterns by the Douro",
            "a New Year celebration with a midnight countdown, champagne and fireworks"
        };
        for (int i = 0; i < 6 && (int)this->themes.size() < MAX_THEMES; i++) {
            Theme t = Theme();
            t.id = (int)this->themes.size() + 1;
            this->text.copy_sanitized(t.name, sizeof(t.name), names[i]);
            this->text.copy_sanitized(t.description, sizeof(t.description), descs[i]);
            this->themes.push_back(t);
        }
    }

    int find_photo(const char *id) {
        for (int i = 0; i < (int)this->photos.size(); i++) {
            if (strcmp(this->photos[i].id, id) == 0) return i;
        }
        return -1;
    }

    int find_frame(const char *id) {
        for (int i = 0; i < (int)this->frames.size(); i++) {
            if (strcmp(this->frames[i].id, id) == 0) return i;
        }
        return -1;
    }

    int find_frame_token(const char *token) {
        for (int i = 0; i < (int)this->frames.size(); i++) {
            if (strcmp(this->frames[i].token, token) == 0) return i;
        }
        return -1;
    }

    int find_delivery_slot(const char *frame_id, const char *slot) {
        for (int i = 0; i < (int)this->deliveries.size(); i++) {
            if (strcmp(this->deliveries[i].frame_id, frame_id) == 0 &&
                strcmp(this->deliveries[i].slot, slot) == 0) return i;
        }
        return -1;
    }

    int find_delivery_file(const char *filename) {
        for (int i = 0; i < (int)this->deliveries.size(); i++) {
            if (strcmp(this->deliveries[i].filename, filename) == 0) return i;
        }
        return -1;
    }

    int find_receipt(const char *frame_id, const char *pull_id) {
        for (int i = 0; i < (int)this->receipts.size(); i++) {
            if (strcmp(this->receipts[i].frame_id, frame_id) == 0 &&
                strcmp(this->receipts[i].pull_id, pull_id) == 0) return i;
        }
        return -1;
    }

    void add_receipt(const char *frame_id, const char *pull_id, const char *slot) {
        if (this->find_receipt(frame_id, pull_id) >= 0) return;
        if ((int)this->receipts.size() >= MAX_RECEIPTS) return;
        Receipt r = Receipt();
        this->text.copy_sanitized(r.frame_id, sizeof(r.frame_id), frame_id);
        this->text.copy_sanitized(r.pull_id, sizeof(r.pull_id), pull_id);
        this->text.copy_sanitized(r.slot, sizeof(r.slot), slot);
        this->receipts.push_back(r);
    }

    void invalidate_plans(void) {
        for (int i = 0; i < (int)this->plans.size(); i++) {
            Plan pl = this->plans[i];
            pl.valid = 0;
            this->plans.set((size_t)i, pl);
        }
    }

    int available_photo_count(void) {
        int n = 0;
        for (int i = 0; i < (int)this->photos.size(); i++) {
            if (this->photos[i].available && !this->photos[i].excluded) n++;
        }
        return n;
    }

    int active_rule_index(const char *frame_id, int y, int mo, int d, long *anchor_idx) {
        long day_idx = this->clock.days_from_civil(y, mo, d);
        for (int i = 0; i < (int)this->rules.size(); i++) {
            Rule r = this->rules[i];
            if (r.frame_ids[0]) {
                char copy[512];
                this->text.copy_sanitized(copy, sizeof(copy), r.frame_ids);
                char *items[MAX_LIST];
                int n = this->text.split_commas(copy, items, MAX_LIST);
                int found = 0;
                for (int k = 0; k < n; k++) if (strcmp(items[k], frame_id) == 0) { found = 1; break; }
                if (!found) continue;
            }
            long anchor = 0;
            int match = 0;
            if (strcmp(r.kind, "once") == 0) {
                int sy = 0, sm = 0, sd = 0;
                if (this->clock.parse_ymd(r.start, &sy, &sm, &sd)) {
                    long s = this->clock.days_from_civil(sy, sm, sd);
                    long e = s;
                    int ey = 0, em = 0, ed = 0;
                    if (r.end[0] && this->clock.parse_ymd(r.end, &ey, &em, &ed)) e = this->clock.days_from_civil(ey, em, ed);
                    if (day_idx >= s && day_idx <= e) { match = 1; anchor = s; }
                }
            } else if (strcmp(r.kind, "annual") == 0) {
                int sm = 0, sd = 0, em = 0, ed = 0;
                if (strlen(r.start) >= 5) sscanf(r.start + strlen(r.start) - 5, "%2d-%2d", &sm, &sd);
                int has_end = 0;
                if (r.end[0] && strlen(r.end) >= 5) {
                    sscanf(r.end + strlen(r.end) - 5, "%2d-%2d", &em, &ed);
                    has_end = 1;
                }
                if (sm >= 1 && sm <= 12 && sd >= 1 && sd <= 31) {
                    for (int yy = y; yy >= y - 1; yy--) {
                        if (sd > this->clock.days_in_month(yy, sm)) continue;
                        long a = this->clock.days_from_civil(yy, sm, sd);
                        long b = a;
                        if (has_end && em >= 1 && em <= 12 && ed >= 1 && ed <= 31) {
                            int by = yy + ((em < sm || (em == sm && ed < sd)) ? 1 : 0);
                            if (ed > this->clock.days_in_month(by, em)) continue;
                            b = this->clock.days_from_civil(by, em, ed);
                        }
                        if (day_idx >= a && day_idx <= b) { match = 1; anchor = a; break; }
                    }
                }
            } else if (strcmp(r.kind, "easter") == 0) {
                if (this->clock.easter_day(y) == day_idx) { match = 1; anchor = day_idx; }
            } else if (strcmp(r.kind, "carnival") == 0) {
                if (this->clock.easter_day(y) - 47 == day_idx) { match = 1; anchor = day_idx; }
            } else if (strcmp(r.kind, "first_sunday_of_may") == 0) {
                if (this->clock.first_sunday_of_may_day(y) == day_idx) { match = 1; anchor = day_idx; }
            }
            if (match) {
                if (anchor_idx) *anchor_idx = anchor;
                return i;
            }
        }
        return -1;
    }

    int next_wake_for(const char *frame_id, long after, char *out, int cap) {
        this->clock.set_tz(this->timezone);
        int y = 0, mo = 0, d = 0, H = 0, M = 0;
        this->clock.local_parts(this->timezone, after, &y, &mo, &d, &H, &M);
        long today_idx = this->clock.days_from_civil(y, mo, d);
        long config_origin = today_idx;
        int oy = 0, om = 0, od = 0;
        if (this->origin_day[0] && this->clock.parse_ymd(this->origin_day, &oy, &om, &od)) {
            config_origin = this->clock.days_from_civil(oy, om, od);
        }
        for (int offset = 0; offset <= 730; offset++) {
            long day_idx = today_idx + offset;
            int yy = 0, mm = 0, dd = 0;
            this->clock.civil_from_days(day_idx, &yy, &mm, &dd);
            long anchor = day_idx;
            int ridx = this->active_rule_index(frame_id, yy, mm, dd, &anchor);
            int cad = this->cadence;
            char unit[8];
            this->text.copy_sanitized(unit, sizeof(unit), this->cadence_unit);
            char tlist[256];
            this->text.copy_sanitized(tlist, sizeof(tlist), this->times);
            long origin = config_origin;
            if (ridx >= 0) {
                Rule r = this->rules[ridx];
                if (r.cadence > 0) {
                    cad = r.cadence;
                    if (r.cadence_unit[0]) this->text.copy_sanitized(unit, sizeof(unit), r.cadence_unit);
                    origin = anchor;
                } else if (strcmp(this->cadence_unit, "days") == 0) {
                    cad = this->cadence;
                    this->text.copy_sanitized(unit, sizeof(unit), "days");
                    origin = anchor;
                } else {
                    if (!r.times[0]) {
                        /* a filter alone does not restart an hourly cycle */
                        cad = this->cadence;
                        this->text.copy_sanitized(unit, sizeof(unit), this->cadence_unit);
                        this->text.copy_sanitized(tlist, sizeof(tlist), this->times);
                        origin = config_origin;
                    } else {
                        cad = 1;
                        this->text.copy_sanitized(unit, sizeof(unit), "days");
                        origin = anchor;
                    }
                }
                if (r.times[0]) this->text.copy_sanitized(tlist, sizeof(tlist), r.times);
            }
            long diff = day_idx - origin;
            if (strcmp(unit, "hours") == 0) {
                char first[8];
                this->text.copy_sanitized(first, sizeof(first), tlist);
                char *comma = strchr(first, ',');
                if (comma) *comma = 0;
                int sh = 0, sm = 0;
                this->clock.parse_hhmm(first, &sh, &sm);
                for (int hour = 0; hour < 24; hour++) {
                    long elapsed = diff * 24 + (hour - sh);
                    if (elapsed < 0 || cad <= 0 || elapsed % cad != 0) continue;
                    long slot = 0;
                    if (!this->clock.local_epoch(this->timezone, yy, mm, dd, hour, sm, &slot)) continue;
                    if (slot > after) {
                        this->clock.stamp_epoch(slot, out, cap);
                        return 0;
                    }
                }
            } else {
                if (cad <= 0) cad = 1;
                if (diff < 0 || diff % cad != 0) continue;
                char copy[256];
                this->text.copy_sanitized(copy, sizeof(copy), tlist);
                char *items[MAX_LIST];
                int n = this->text.split_commas(copy, items, MAX_LIST);
                long best = 0;
                int found = 0;
                for (int k = 0; k < n; k++) {
                    int th = 0, tm = 0;
                    this->clock.parse_hhmm(items[k], &th, &tm);
                    long slot = 0;
                    if (!this->clock.local_epoch(this->timezone, yy, mm, dd, th, tm, &slot)) continue;
                    if (slot > after && (!found || slot < best)) { best = slot; found = 1; }
                }
                if (found) {
                    this->clock.stamp_epoch(best, out, cap);
                    return 0;
                }
            }
        }
        return -1;
    }

    /* deterministic pick: variety across years + household rotation, no ML */
    Plan choose_photo(int frame_idx, long at) {
        Plan out = Plan();
        this->clock.set_tz(this->timezone);
        int y = 0, mo = 0, d = 0, H = 0, M = 0;
        this->clock.local_parts(this->timezone, at, &y, &mo, &d, &H, &M);
        long day_idx = this->clock.days_from_civil(y, mo, d);
        char day[16];
        snprintf(day, sizeof(day), "%04d-%02d-%02d", y, mo, d);
        this->text.copy_sanitized(out.local_day, sizeof(out.local_day), day);
        this->text.copy_sanitized(out.slot, sizeof(out.slot), this->frames[frame_idx].next_wake);
        out.valid = 1;
        out.photo_id[0] = 0;

        long anchor = 0;
        int ridx = this->active_rule_index(this->frames[frame_idx].id, y, mo, d, &anchor);
        int has_rule = ridx >= 0;
        Rule rule = Rule();
        if (has_rule) rule = this->rules[ridx];
        if (has_rule && rule.has_filters()) {
            const char *filters = (rule.names[0] && rule.themes[0]) ? "names and themes"
                                : (rule.names[0] ? "names" : "themes");
            snprintf(out.reason, sizeof(out.reason),
                     "%s: no available photo matches the selected %s. Keep the current picture.",
                     rule.title, filters);
            return out;
        }

        PhotoRef refs[192];
        int nrefs = 0;
        int confirmed_ids[64];
        int nconfirmed = 0;

        /* this frame's last 12 qualifying offers, newest first */
        int taken = 0;
        for (int i = (int)this->deliveries.size() - 1; i >= 0 && taken < 12; i--) {
            Delivery dl = this->deliveries[i];
            if (strcmp(dl.frame_id, this->frames[frame_idx].id) != 0 || !dl.photo_id[0] || dl.confirmed == 0) continue;
            if (nrefs < 192) {
                PhotoRef r = PhotoRef();
                this->text.copy_sanitized(r.photo_id, sizeof(r.photo_id), dl.photo_id);
                int pi = this->find_photo(dl.photo_id);
                int py = 0;
                if (pi >= 0) { Photo pr = this->photos[pi]; py = pr.year(); }
                r.year = py;
                double x = (double)taken / 3.0;
                r.weight = 1.0 / (1.0 + x * x);
                refs[nrefs] = r;
                nrefs++;
            }
            taken++;
        }
        /* other frames: latest qualifying offer, and every frame's latest confirmation */
        for (int f = 0; f < (int)this->frames.size(); f++) {
            if (f == frame_idx) continue;
            for (int i = (int)this->deliveries.size() - 1; i >= 0; i--) {
                Delivery dl = this->deliveries[i];
                if (strcmp(dl.frame_id, this->frames[f].id) != 0 || !dl.photo_id[0] || dl.confirmed == 0) continue;
                if (nrefs < 192) {
                    PhotoRef r = PhotoRef();
                    this->text.copy_sanitized(r.photo_id, sizeof(r.photo_id), dl.photo_id);
                    int pi = this->find_photo(dl.photo_id);
                    int py = 0;
                if (pi >= 0) { Photo pr = this->photos[pi]; py = pr.year(); }
                r.year = py;
                    r.weight = 0.9;
                    refs[nrefs] = r;
                nrefs++;
                }
                break;
            }
        }
        for (int f = 0; f < (int)this->frames.size(); f++) {
            for (int i = (int)this->deliveries.size() - 1; i >= 0; i--) {
                Delivery dl = this->deliveries[i];
                if (strcmp(dl.frame_id, this->frames[f].id) != 0 || !dl.photo_id[0] || dl.confirmed != 1) continue;
                if (nconfirmed < 64) confirmed_ids[nconfirmed++] = i;
                if (nrefs < 192) {
                    PhotoRef r = PhotoRef();
                    this->text.copy_sanitized(r.photo_id, sizeof(r.photo_id), dl.photo_id);
                    int pi = this->find_photo(dl.photo_id);
                    int py = 0;
                if (pi >= 0) { Photo pr = this->photos[pi]; py = pr.year(); }
                r.year = py;
                    r.weight = 0.9;
                    refs[nrefs] = r;
                nrefs++;
                }
                break;
            }
        }
        /* other frames' upcoming picks */
        for (int f = 0; f < (int)this->frames.size(); f++) {
            if (f == frame_idx) continue;
            if (!this->plans[f].valid || !this->plans[f].photo_id[0]) continue;
            if (nrefs < 192) {
                PhotoRef r = PhotoRef();
                this->text.copy_sanitized(r.photo_id, sizeof(r.photo_id), this->plans[f].photo_id);
                int pi = this->find_photo(this->plans[f].photo_id);
                int py = 0;
                if (pi >= 0) { Photo pr = this->photos[pi]; py = pr.year(); }
                r.year = py;
                r.weight = 1.0;
                refs[nrefs] = r;
                nrefs++;
            }
        }

        int available = this->available_photo_count();
        int count = 0;
        int best_idx = -1;
        double best_score = 0.0;
        double best_year_variety = 0.0;
        double best_exact = 0.0;
        int best_planned = 0;
        int best_hh_penalty = 0;
        for (int i = 0; i < (int)this->photos.size(); i++) {
            Photo p = this->photos[i];
            if (!p.available || p.excluded) continue;
            count++;
            int cand_year = p.year();
            double year_exposure = 0.0, year_sim = 0.0;
            double exact = 0.0;
            int planned = 0;
            for (int r = 0; r < nrefs; r++) {
                PhotoRef rf = refs[r];
                if (strcmp(rf.photo_id, p.id) == 0) {
                    if (rf.weight > exact) exact = rf.weight;
                    for (int f = 0; f < (int)this->frames.size(); f++) {
                        if (f != frame_idx && this->plans[f].valid &&
                            strcmp(this->plans[f].photo_id, p.id) == 0) planned = 1;
                    }
                }
                if (cand_year > 0 && rf.year > 0) {
                    if (rf.weight > year_exposure) year_exposure = rf.weight;
                    int diff = cand_year - rf.year;
                    if (diff < 0) diff = -diff;
                    double sim = rf.weight / (1.0 + (double)diff / 2.0);
                    if (sim > year_sim) year_sim = sim;
                }
            }
            double year_variety = 0.35 * (year_exposure - year_sim);
            /* household rotation window: last N qualifying offers across all frames */
            int hh_penalty = 0;
            if (available > 0) {
                int seen = 0, occ = 0, last_pos = 0;
                for (int i2 = (int)this->deliveries.size() - 1; i2 >= 0 && seen < available; i2--) {
                    Delivery dl = this->deliveries[i2];
                    if (!dl.photo_id[0] || dl.confirmed == 0) continue;
                    seen++;
                    if (strcmp(dl.photo_id, p.id) == 0) { occ++; if (!last_pos) last_pos = seen; }
                }
                if (occ > 0) {
                    double age = (double)last_pos / (double)available;
                    double f = 2.0 * age - 1.0;
                    if (f < 0.0) f = 0.0;
                    if (f > 1.0) f = 1.0;
                    hh_penalty = (int)((occ > 2 ? 2 : occ) * (1.0 - f) + 0.5);
                }
            }
            double repeat_penalty = 6.0 * exact;
            if ((double)hh_penalty > repeat_penalty) repeat_penalty = (double)hh_penalty;
            double total = year_variety - repeat_penalty;
            int better = 0;
            if (best_idx < 0) better = 1;
            else if (total > best_score + 1e-9) better = 1;
            else if (total >= best_score - 1e-9 && strcmp(p.id, this->photos[best_idx].id) < 0) better = 1;
            if (better) {
                best_idx = i;
                best_score = total;
                best_year_variety = year_variety;
                best_exact = exact;
                best_planned = planned;
                best_hh_penalty = hh_penalty;
            }
        }
        if (best_idx < 0) {
            snprintf(out.reason, sizeof(out.reason),
                     "No available photos. Keep the current picture.");
            return out;
        }
        Photo p = this->photos[best_idx];
        this->text.copy_sanitized(out.photo_id, sizeof(out.photo_id), p.id);
        const char *title = has_rule ? rule.title : "Household rotation";
        char reason[256];
        if (count == 1) {
            snprintf(reason, sizeof(reason), "%s: The only available photo.", title);
        } else {
            snprintf(reason, sizeof(reason), "%s: Picked from %d available photos.", title, count);
        }
        int len = (int)strlen(reason);
        if (best_exact > 0.0 || best_hh_penalty > 0) {
            int was_confirmed = 0;
            for (int k = 0; k < nconfirmed; k++) {
                int cid = confirmed_ids[k];
                Delivery dl = this->deliveries[cid];
                if (strcmp(dl.photo_id, p.id) == 0) was_confirmed = 1;
            }
            if (best_planned) {
                snprintf(reason + len, sizeof(reason) - (size_t)len, " This photo is also planned for another frame.");
            } else if (was_confirmed) {
                snprintf(reason + len, sizeof(reason) - (size_t)len, " A frame previously confirmed displaying this photo.");
            } else {
                snprintf(reason + len, sizeof(reason) - (size_t)len, " This photo was offered before.");
            }
        } else if (best_year_variety > 0.001 && p.year() > 0) {
            snprintf(reason + len, sizeof(reason) - (size_t)len,
                     " Taken in %d, a change from recent or upcoming picks.", p.year());
        } else if (p.captured_at[0]) {
            snprintf(reason + len, sizeof(reason) - (size_t)len, " Taken %s.", p.captured_at);
        }
        this->text.copy_sanitized(out.reason, sizeof(out.reason), reason);
        return out;
    }

    void ensure_plans(long now) {
        int order[MAX_FRAMES];
        long wakes[MAX_FRAMES];
        for (int i = 0; i < (int)this->frames.size(); i++) {
            order[i] = i;
            long w = 0;
            Frame f = this->frames[i];
            if (!this->clock.parse_stamp(f.next_wake, &w)) w = now;
            wakes[i] = w > now ? w : now;
        }
        for (int i = 0; i < (int)this->frames.size(); i++) {
            for (int j = i + 1; j < (int)this->frames.size(); j++) {
                if (wakes[order[j]] < wakes[order[i]] ||
                    (wakes[order[j]] == wakes[order[i]] &&
                     strcmp(this->frames[order[j]].id, this->frames[order[i]].id) < 0)) {
                    int tmp = order[i]; order[i] = order[j]; order[j] = tmp;
                }
            }
        }
        this->clock.set_tz(this->timezone);
        for (int k = 0; k < (int)this->frames.size(); k++) {
            int i = order[k];
            Frame f = this->frames[i];
            long at = wakes[i];
            int y = 0, mo = 0, d = 0, H = 0, M = 0;
            this->clock.local_parts(this->timezone, at, &y, &mo, &d, &H, &M);
            char day[16];
            snprintf(day, sizeof(day), "%04d-%02d-%02d", y, mo, d);
            Plan pl = this->plans[i];
            if (pl.valid && strcmp(pl.slot, f.next_wake) == 0 && strcmp(pl.local_day, day) == 0) continue;
            Plan next = this->choose_photo(i, at);
            this->plans.set((size_t)i, next);
        }
    }

    int find_theme_id(long id) {
        for (int i = 0; i < (int)this->themes.size(); i++) {
            if (this->themes[i].id == id) return i;
        }
        return -1;
    }

    void remove_rule(int idx) {
        for (int i = idx; i + 1 < (int)this->rules.size(); i++) {
            Rule r = this->rules[i + 1];
            this->rules.set((size_t)i, r);
        }
        this->rules.pop_back();
        for (int i = 0; i < (int)this->rules.size(); i++) {
            Rule r = this->rules[i];
            r.priority = i;
            this->rules.set((size_t)i, r);
        }
    }

    /* -------- persistence: tab-separated catalog, rewritten atomically -------- */

    void save(const char *data_dir) {
        char tmp[MAX_PATH];
        snprintf(tmp, sizeof(tmp), "%s/catalog.tmp", data_dir);
        char final_path[MAX_PATH];
        snprintf(final_path, sizeof(final_path), "%s/catalog.tsv", data_dir);
        FILE *f = fopen(tmp, "w");
        if (!f) return;
        fprintf(f, "C\t%s\t%d\t%s\t%s\t%s\t%d\t%d\n",
                this->timezone, this->cadence, this->cadence_unit, this->times,
                this->origin_day, this->library_revision, this->frame_revision);
        for (int i = 0; i < (int)this->photos.size(); i++) {
            Photo p = this->photos[i];
            fprintf(f, "P\t%s\t%s\t%s\t%d\t%d\t%s\t%s\t%s\t%d\t%d\t%s\n",
                    p.id, p.filename, p.ext, p.width, p.height, p.captured_at,
                    p.date_source, p.date_override, p.excluded, p.available, p.source_path);
        }
        for (int i = 0; i < (int)this->frames.size(); i++) {
            Frame fr = this->frames[i];
            fprintf(f, "F\t%s\t%s\t%s\t%s\t%d\t%d\t%s\t%s\t%s\t%d\t%s\t%s\t%d\t%d\t%d\n",
                    fr.id, fr.name, fr.host, fr.orientation, fr.width, fr.height,
                    fr.token, fr.device_id, fr.last_seen, fr.battery, fr.next_wake,
                    fr.version, fr.snapshot, fr.smart_enhance, fr.link_id);
        }
        for (int i = 0; i < (int)this->deliveries.size(); i++) {
            Delivery d = this->deliveries[i];
            fprintf(f, "D\t%s\t%s\t%s\t%s\t%s\t%s\t%d\t%s\t%s\t%s\t%d\t%d\t%s\t%d\t%d\n",
                    d.frame_id, d.slot, d.pull_id, d.photo_id, d.offered_at,
                    d.next_wake, d.confirmed, d.filename, d.expires_at, d.reason,
                    d.width, d.height, d.orientation, d.immediate, d.smart_enhance);
        }
        for (int i = 0; i < (int)this->receipts.size(); i++) {
            Receipt r = this->receipts[i];
            fprintf(f, "R\t%s\t%s\t%s\n", r.frame_id, r.pull_id, r.slot);
        }
        for (int i = 0; i < (int)this->rules.size(); i++) {
            Rule r = this->rules[i];
            fprintf(f, "L\t%d\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%d\t%s\t%s\t%d\n",
                    r.id, r.title, r.kind, r.start, r.end, r.frame_ids, r.names,
                    r.themes, r.cadence, r.cadence_unit, r.times, r.priority);
        }
        for (int i = 0; i < (int)this->themes.size(); i++) {
            Theme t = this->themes[i];
            fprintf(f, "T\t%d\t%s\t%s\n", t.id, t.name, t.description);
        }
        fclose(f);
        rename(tmp, final_path);
    }

    void load(const char *data_dir) {
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s/catalog.tsv", data_dir);
        FILE *f = fopen(path, "r");
        if (f) {
            char line[4096];
            while (fgets(line, sizeof(line), f)) {
                size_t L = strlen(line);
                while (L > 0 && (line[L - 1] == '\n' || line[L - 1] == '\r')) line[--L] = 0;
                if (L < 2) continue;
                char *fields[24];
                int nf = 0;
                char *p = line;
                fields[nf++] = p;
                while (*p && nf < 24) {
                    if (*p == '\t') { *p = 0; fields[nf++] = p + 1; }
                    p++;
                }
                if (line[0] == 'C' && nf >= 8) {
                    this->text.copy_sanitized(this->timezone, sizeof(this->timezone), fields[1]);
                    this->cadence = atoi(fields[2]);
                    this->text.copy_sanitized(this->cadence_unit, sizeof(this->cadence_unit), fields[3]);
                    this->text.copy_sanitized(this->times, sizeof(this->times), fields[4]);
                    this->text.copy_sanitized(this->origin_day, sizeof(this->origin_day), fields[5]);
                    this->library_revision = atoi(fields[6]);
                    this->frame_revision = atoi(fields[7]);
                } else if (line[0] == 'P' && nf >= 12 && (int)this->photos.size() < MAX_PHOTOS) {
                    Photo ph = Photo();
                    this->text.copy_sanitized(ph.id, sizeof(ph.id), fields[1]);
                    this->text.copy_sanitized(ph.filename, sizeof(ph.filename), fields[2]);
                    this->text.copy_sanitized(ph.ext, sizeof(ph.ext), fields[3]);
                    ph.width = atoi(fields[4]);
                    ph.height = atoi(fields[5]);
                    this->text.copy_sanitized(ph.captured_at, sizeof(ph.captured_at), fields[6]);
                    this->text.copy_sanitized(ph.date_source, sizeof(ph.date_source), fields[7]);
                    this->text.copy_sanitized(ph.date_override, sizeof(ph.date_override), fields[8]);
                    ph.excluded = atoi(fields[9]);
                    ph.available = atoi(fields[10]);
                    this->text.copy_sanitized(ph.source_path, sizeof(ph.source_path), fields[11]);
                    this->photos.push_back(ph);
                } else if (line[0] == 'F' && nf >= 16 && (int)this->frames.size() < MAX_FRAMES) {
                    Frame fr = Frame();
                    this->text.copy_sanitized(fr.id, sizeof(fr.id), fields[1]);
                    this->text.copy_sanitized(fr.name, sizeof(fr.name), fields[2]);
                    this->text.copy_sanitized(fr.host, sizeof(fr.host), fields[3]);
                    this->text.copy_sanitized(fr.orientation, sizeof(fr.orientation), fields[4]);
                    fr.width = atoi(fields[5]);
                    fr.height = atoi(fields[6]);
                    this->text.copy_sanitized(fr.token, sizeof(fr.token), fields[7]);
                    this->text.copy_sanitized(fr.device_id, sizeof(fr.device_id), fields[8]);
                    this->text.copy_sanitized(fr.last_seen, sizeof(fr.last_seen), fields[9]);
                    fr.battery = atoi(fields[10]);
                    this->text.copy_sanitized(fr.next_wake, sizeof(fr.next_wake), fields[11]);
                    this->text.copy_sanitized(fr.version, sizeof(fr.version), fields[12]);
                    fr.snapshot = atoi(fields[13]);
                    fr.smart_enhance = atoi(fields[14]);
                    fr.link_id = atoi(fields[15]);
                    this->frames.push_back(fr);
                    Plan plan = Plan();
                    this->plans.push_back(plan);
                } else if (line[0] == 'D' && nf >= 16 && (int)this->deliveries.size() < MAX_DELIVERIES) {
                    Delivery d = Delivery();
                    this->text.copy_sanitized(d.frame_id, sizeof(d.frame_id), fields[1]);
                    this->text.copy_sanitized(d.slot, sizeof(d.slot), fields[2]);
                    this->text.copy_sanitized(d.pull_id, sizeof(d.pull_id), fields[3]);
                    this->text.copy_sanitized(d.photo_id, sizeof(d.photo_id), fields[4]);
                    this->text.copy_sanitized(d.offered_at, sizeof(d.offered_at), fields[5]);
                    this->text.copy_sanitized(d.next_wake, sizeof(d.next_wake), fields[6]);
                    d.confirmed = atoi(fields[7]);
                    this->text.copy_sanitized(d.filename, sizeof(d.filename), fields[8]);
                    this->text.copy_sanitized(d.expires_at, sizeof(d.expires_at), fields[9]);
                    this->text.copy_sanitized(d.reason, sizeof(d.reason), fields[10]);
                    d.width = atoi(fields[11]);
                    d.height = atoi(fields[12]);
                    this->text.copy_sanitized(d.orientation, sizeof(d.orientation), fields[13]);
                    d.immediate = atoi(fields[14]);
                    d.smart_enhance = atoi(fields[15]);
                    this->deliveries.push_back(d);
                } else if (line[0] == 'R' && nf >= 4 && (int)this->receipts.size() < MAX_RECEIPTS) {
                    Receipt r = Receipt();
                    this->text.copy_sanitized(r.frame_id, sizeof(r.frame_id), fields[1]);
                    this->text.copy_sanitized(r.pull_id, sizeof(r.pull_id), fields[2]);
                    this->text.copy_sanitized(r.slot, sizeof(r.slot), fields[3]);
                    this->receipts.push_back(r);
                } else if (line[0] == 'L' && nf >= 13 && (int)this->rules.size() < MAX_RULES) {
                    Rule r = Rule();
                    r.id = atoi(fields[1]);
                    this->text.copy_sanitized(r.title, sizeof(r.title), fields[2]);
                    this->text.copy_sanitized(r.kind, sizeof(r.kind), fields[3]);
                    this->text.copy_sanitized(r.start, sizeof(r.start), fields[4]);
                    this->text.copy_sanitized(r.end, sizeof(r.end), fields[5]);
                    this->text.copy_sanitized(r.frame_ids, sizeof(r.frame_ids), fields[6]);
                    this->text.copy_sanitized(r.names, sizeof(r.names), fields[7]);
                    this->text.copy_sanitized(r.themes, sizeof(r.themes), fields[8]);
                    r.cadence = atoi(fields[9]);
                    this->text.copy_sanitized(r.cadence_unit, sizeof(r.cadence_unit), fields[10]);
                    this->text.copy_sanitized(r.times, sizeof(r.times), fields[11]);
                    r.priority = atoi(fields[12]);
                    if (r.id >= this->next_rule_id) this->next_rule_id = r.id + 1;
                    this->rules.push_back(r);
                } else if (line[0] == 'T' && nf >= 4 && (int)this->themes.size() < MAX_THEMES) {
                    Theme t = Theme();
                    t.id = atoi(fields[1]);
                    this->text.copy_sanitized(t.name, sizeof(t.name), fields[2]);
                    this->text.copy_sanitized(t.description, sizeof(t.description), fields[3]);
                    this->themes.push_back(t);
                }
            }
            fclose(f);
        }
        if (this->themes.size() == 0) this->add_default_themes();
        if (!this->origin_day[0]) this->today_local(this->origin_day, sizeof(this->origin_day));
    }
};

/* ------------------------------------------------------------------ */
/* connection                                                          */
/* ------------------------------------------------------------------ */

class Conn {
    int fd;
    char in[INBUF];
    int inlen;
    char out[OUTBUF];
    int outlen;
    int outpos;
    int keepalive;
    int closing;
    int rev;
    int slot;
    /* streaming upload to a temp file (POST /api/photos) */
    int upload_fd;
    long upload_len;
    long upload_have;
    int upload_ka;
    char upload_tmp[MAX_PATH];
    char upload_name[256];
    /* streaming response body from disk */
    int file_fd;
    long file_len;
    long file_pos;

    Conn(void) {
        this->fd = -1;
        this->inlen = 0;
        this->outlen = 0;
        this->outpos = 0;
        this->keepalive = 0;
        this->closing = 0;
        this->rev = 0;
        this->slot = 0;
        this->upload_fd = -1;
        this->upload_len = 0;
        this->upload_have = 0;
        this->upload_ka = 0;
        this->upload_tmp[0] = 0;
        this->upload_name[0] = 0;
        this->file_fd = -1;
        this->file_len = 0;
        this->file_pos = 0;
    }

    void open(int cfd, int slot) {
        this->fd = cfd;
        this->inlen = 0;
        this->outlen = 0;
        this->outpos = 0;
        this->keepalive = 1;
        this->closing = 0;
        this->rev = 0;
        this->slot = slot;
        this->upload_fd = -1;
        this->upload_len = 0;
        this->upload_have = 0;
        this->upload_ka = 0;
        this->upload_tmp[0] = 0;
        this->upload_name[0] = 0;
        this->file_fd = -1;
        this->file_len = 0;
        this->file_pos = 0;
    }

    void close_files(void) {
        if (this->upload_fd >= 0) { close(this->upload_fd); this->upload_fd = -1; }
        if (this->file_fd >= 0) { close(this->file_fd); this->file_fd = -1; }
    }
};

/* ------------------------------------------------------------------ */
/* server                                                              */
/* ------------------------------------------------------------------ */

class Stillroom {
    Clock clock;
    Text text;
    JsonScan json_scan;
    NetText net_text;
    FileOps file_ops;
    RequestArena arena;
    Store store;
    long start_ms;
    long requests;
    long bytes_out;
    long errors;
    int verbose;
    int port;
    char data_dir[MAX_PATH];
    char origin[320];

    Stillroom(int port, size_t arena_cap, int verbose, const char *data_dir, const char *origin) {
        this->clock = Clock();
        this->text = Text();
        this->json_scan = JsonScan();
        this->net_text = NetText();
        this->file_ops = FileOps();
        this->arena = RequestArena(arena_cap);
        this->store = Store();
        this->start_ms = this->clock.now_epoch();
        this->requests = 0;
        this->bytes_out = 0;
        this->errors = 0;
        this->verbose = verbose;
        this->port = port;
        this->text.copy_sanitized(this->data_dir, sizeof(this->data_dir), data_dir);
        if (origin && origin[0]) {
            this->text.copy_sanitized(this->origin, sizeof(this->origin), origin);
        } else {
            snprintf(this->origin, sizeof(this->origin), "http://127.0.0.1:%d", port);
        }
        this->file_ops.mkdir_if_needed(this->data_dir);
        char sources[MAX_PATH];
        snprintf(sources, sizeof(sources), "%s/sources", this->data_dir);
        this->file_ops.mkdir_if_needed(sources);
        this->store.load(this->data_dir);
        this->store.add_default_themes();
        this->store.save(this->data_dir);
    }

    int arena_ready(void) { return this->arena.is_ready(); }
    long request_count(void) { return this->requests; }

    static const char *status_text(int code) {
        switch (code) {
            case 200: return "OK";
            case 201: return "Created";
            case 204: return "No Content";
            case 400: return "Bad Request";
            case 401: return "Unauthorized";
            case 403: return "Forbidden";
            case 404: return "Not Found";
            case 405: return "Method Not Allowed";
            case 409: return "Conflict";
            case 413: return "Payload Too Large";
            case 422: return "Unprocessable Entity";
            case 500: return "Internal Server Error";
            case 503: return "Service Unavailable";
            default: return "Error";
        }
    }

    void respond(Conn *c, int code, const char *body, int body_len, int keepalive) {
        this->respond_ct(c, code, "application/json", body, body_len, keepalive);
    }

    void respond_ct(Conn *c, int code, const char *ctype, const char *body, int body_len, int keepalive) {
        if (this->verbose) fprintf(stderr, "stillroom: respond code=%d keepalive=%d\n", code, keepalive);
        char head[512];
        int hlen = snprintf(head, sizeof(head),
                            "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
                            "Connection: %s\r\nServer: stillroom\r\n\r\n",
                            code, this->status_text(code), ctype, body_len,
                            keepalive ? "keep-alive" : "close");
        if (c->outlen + hlen <= OUTBUF) {
            memcpy(c->out + c->outlen, head, (size_t)hlen);
            c->outlen += hlen;
        }
        if (body_len > 0 && c->outlen + body_len <= OUTBUF) {
            memcpy(c->out + c->outlen, body, (size_t)body_len);
            c->outlen += body_len;
        }
        if (code != 204) this->bytes_out += body_len;
        if (!keepalive) c->closing = 1;
    }

    void respond_json(Conn *c, int code, Json *j, int keepalive) {
        this->respond(c, code, j->text(), j->length(), keepalive);
    }

    void respond_error(Conn *c, int code, const char *msg, int keepalive) {
        this->errors++;
        Json j = Json();
        j.raw("{\"error\":");
        j.str(msg);
        j.raw("}");
        int len = j.length();
        const char *body = j.text();
        this->respond(c, code, body, len, keepalive);
        j.drop();
    }

    /* stream a file body after a response head without buffering it */
    void respond_file(Conn *c, int code, const char *ctype, const char *path, int keepalive) {
        int fd = open(path, O_RDONLY);
        if (fd < 0) { this->respond_error(c, 404, "Image not available", keepalive); return; }
        struct stat st;
        if (fstat(fd, &st) != 0) { close(fd); this->respond_error(c, 404, "Image not available", keepalive); return; }
        long len = (long)st.st_size;
        char head[512];
        int hlen = snprintf(head, sizeof(head),
                            "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %ld\r\n"
                            "Connection: %s\r\nServer: stillroom\r\n\r\n",
                            code, this->status_text(code), ctype, len,
                            keepalive ? "keep-alive" : "close");
        if (c->outlen + hlen <= OUTBUF) {
            memcpy(c->out + c->outlen, head, (size_t)hlen);
            c->outlen += hlen;
        }
        c->file_fd = fd;
        c->file_len = len;
        c->file_pos = 0;
        this->bytes_out += len;
        if (!keepalive) c->closing = 1;
    }

    void pump_file(Conn *c) {
        char tmp[16384];
        while (c->file_fd >= 0 && c->file_pos < c->file_len) {
            long left = c->file_len - c->file_pos;
            size_t want = left > (long)sizeof(tmp) ? sizeof(tmp) : (size_t)left;
            ssize_t got = pread(c->file_fd, tmp, want, (off_t)c->file_pos);
            if (got <= 0) {
                close(c->file_fd);
                c->file_fd = -1;
                c->closing = 1;
                return;
            }
            ssize_t sent = send(c->fd, tmp, (size_t)got, 0);
            if (sent > 0) {
                c->file_pos += sent;
            } else if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                return;
            } else {
                close(c->file_fd);
                c->file_fd = -1;
                c->closing = 1;
                return;
            }
        }
        if (c->file_fd >= 0 && c->file_pos >= c->file_len) {
            close(c->file_fd);
            c->file_fd = -1;
        }
    }

    /* ------------------------------ serializers ------------------------------ */

    void photo_json(Json *j, Photo p) {
        j->raw("{\"id\":");
        j->str(p.id);
        j->raw(",\"captured_at\":");
        const char *cap = p.date_override[0] ? p.date_override : (p.captured_at[0] ? p.captured_at : nullptr);
        if (cap) j->str(cap); else j->nullv();
        j->raw(",\"date_source\":");
        if (p.date_override[0]) j->str("manual");
        else if (p.captured_at[0]) j->str(p.date_source[0] ? p.date_source : "legacy");
        else j->nullv();
        j->raw(",\"width\":");
        j->num(p.width);
        j->raw(",\"height\":");
        j->num(p.height);
        j->raw(",\"excluded\":");
        j->boolean(p.excluded);
        j->raw(",\"filename\":");
        if (p.filename[0]) j->str(p.filename); else j->nullv();
        j->raw(",\"analyzed\":false,\"regions\":[],\"themes\":[]}");
    }

    void crop_json(Json *j, int src_w, int src_h, int w, int h, const char *orientation) {
        if (w <= 0 || h <= 0 || src_w <= 0 || src_h <= 0) { j->nullv(); return; }
        int short_side = w < h ? w : h;
        int long_side = w < h ? h : w;
        int lw = short_side, lh = long_side;
        if (strcmp(orientation, "landscape") == 0) { lw = long_side; lh = short_side; }
        double ww = (double)lw * (double)src_h;
        double hh = (double)lh * (double)src_w;
        double cw = ww / hh;
        if (cw > 1.0) cw = 1.0;
        double ch = hh / ww;
        if (ch > 1.0) ch = 1.0;
        j->raw("{\"x\":0,\"y\":0,\"w\":");
        j->frac(cw);
        j->raw(",\"h\":");
        j->frac(ch);
        j->raw("}");
    }

    void rule_lists_json(Json *j, const char *csv) {
        j->raw("[");
        char copy[512];
        this->text.copy_sanitized(copy, sizeof(copy), csv);
        char *items[MAX_LIST];
        int n = this->text.split_commas(copy, items, MAX_LIST);
        for (int i = 0; i < n; i++) {
            if (i) j->raw(",");
            j->str(items[i]);
        }
        j->raw("]");
    }

    void rule_json(Json *j, Rule r) {
        j->raw("{\"id\":");
        j->num(r.id);
        j->raw(",\"title\":");
        j->str(r.title);
        j->raw(",\"kind\":");
        j->str(r.kind);
        j->raw(",\"start\":");
        if (r.start[0]) j->str(r.start); else j->nullv();
        j->raw(",\"end\":");
        if (r.end[0]) j->str(r.end); else j->nullv();
        j->raw(",\"frame_ids\":");
        this->rule_lists_json(j, r.frame_ids);
        j->raw(",\"names\":");
        this->rule_lists_json(j, r.names);
        j->raw(",\"themes\":");
        this->rule_lists_json(j, r.themes);
        j->raw(",\"cadence\":");
        if (r.cadence > 0) j->num(r.cadence); else j->nullv();
        j->raw(",\"cadence_unit\":");
        j->str(r.cadence_unit[0] ? r.cadence_unit : "days");
        j->raw(",\"times\":");
        if (r.times[0]) {
            j->raw("[");
            char copy[256];
            this->text.copy_sanitized(copy, sizeof(copy), r.times);
            char *items[MAX_LIST];
            int n = this->text.split_commas(copy, items, MAX_LIST);
            for (int i = 0; i < n; i++) {
                if (i) j->raw(",");
                j->str(items[i]);
            }
            j->raw("]");
        } else j->nullv();
        j->raw("}");
    }

    void settings_times_json(Json *j) {
        j->raw("[");
        char copy[128];
        this->text.copy_sanitized(copy, sizeof(copy), this->store.times);
        char *items[MAX_LIST];
        int n = this->text.split_commas(copy, items, MAX_LIST);
        for (int i = 0; i < n; i++) {
            if (i) j->raw(",");
            j->str(items[i]);
        }
        j->raw("]");
    }

    void history_json(Json *j, int frame_idx) {
        Frame f = this->store.frame_at(frame_idx);
        int latest_confirmed = -1;
        for (int i = this->store.delivery_count() - 1; i >= 0; i--) {
            Delivery d = this->store.delivery_at(i);
            if (strcmp(d.frame_id, f.id) == 0 && d.photo_id[0] && d.confirmed == 1) {
                latest_confirmed = i;
                break;
            }
        }
        j->raw("[");
        int taken = 0, emitted = 0;
        for (int i = this->store.delivery_count() - 1; i >= 0; i--) {
            Delivery d = this->store.delivery_at(i);
            if (strcmp(d.frame_id, f.id) != 0 || !d.photo_id[0]) continue;
            int include = (taken < 8) || (i == latest_confirmed);
            if (include) {
                if (emitted) j->raw(",");
                int pi = this->store.find_photo(d.photo_id);
                int available = pi >= 0 && this->store.photo_at(pi).available;
                j->raw("{\"photo_id\":");
                if (available) j->str(d.photo_id); else j->nullv();
                j->raw(",\"offered_at\":");
                j->str(d.offered_at);
                j->raw(",\"confirmed\":");
                if (d.confirmed == 1) j->boolean(1);
                else if (d.confirmed == 0) j->boolean(0);
                else j->nullv();
                j->raw(",\"crop\":");
                if (pi >= 0) this->crop_json(j, this->store.photo_at(pi).width, this->store.photo_at(pi).height, d.width, d.height, d.orientation);
                else j->nullv();
                j->raw(",\"immediate\":");
                j->boolean(d.immediate);
                j->raw(",\"width\":");
                j->num(d.width);
                j->raw(",\"height\":");
                j->num(d.height);
                j->raw(",\"orientation\":");
                j->str(d.orientation);
                j->raw(",\"smart_enhance\":");
                j->boolean(d.smart_enhance);
                j->raw("}");
                emitted++;
            }
            if (taken < 8) taken++;
        }
        j->raw("]");
    }

    void frame_json(Json *j, int idx, long now) {
        Frame f = this->store.frame_at(idx);
        Plan pl = this->store.plan_at(idx);
        const char *pid = (pl.valid && pl.photo_id[0]) ? pl.photo_id : nullptr;
        j->raw("{\"id\":");
        j->str(f.id);
        j->raw(",\"name\":");
        j->str(f.name);
        j->raw(",\"host\":");
        j->str(f.host);
        j->raw(",\"orientation\":");
        j->str(f.orientation);
        j->raw(",\"width\":");
        j->num(f.width);
        j->raw(",\"height\":");
        j->num(f.height);
        j->raw(",\"battery\":");
        if (f.battery >= 0 && f.battery <= 100) j->num(f.battery); else j->nullv();
        j->raw(",\"last_seen\":");
        if (f.last_seen[0]) j->str(f.last_seen); else j->nullv();
        j->raw(",\"next_wake\":");
        j->str(f.next_wake);
        j->raw(",\"version\":");
        if (f.version[0]) j->str(f.version); else j->nullv();
        j->raw(",\"snapshot\":");
        j->boolean(f.snapshot);
        j->raw(",\"link_id\":");
        j->num(f.link_id);
        j->raw(",\"smart_enhance\":");
        j->boolean(f.smart_enhance);
        j->raw(",\"token\":");
        j->str(f.token);
        j->raw(",\"preview\":{\"photo_id\":");
        if (pid) j->str(pid); else j->nullv();
        j->raw(",\"reason\":");
        j->str(pl.valid ? pl.reason : "");
        j->raw(",\"crop\":");
        if (pid) {
            int pi = this->store.find_photo(pid);
            if (pi >= 0) this->crop_json(j, this->store.photo_at(pi).width, this->store.photo_at(pi).height, f.width, f.height, f.orientation);
            else j->nullv();
        } else j->nullv();
        j->raw(",\"rule_id\":");
        int rule_id = 0;
        if (pl.valid && pl.local_day[0]) {
            int y = 0, mo = 0, d = 0;
            if (this->clock.parse_ymd(pl.local_day, &y, &mo, &d)) {
                long anchor = 0;
                int ridx = this->store.active_rule_index(f.id, y, mo, d, &anchor);
                if (ridx >= 0) rule_id = this->store.rule_at(ridx).id;
            }
        }
        if (rule_id > 0) j->num(rule_id); else j->nullv();
        j->raw("},\"history\":");
        this->history_json(j, idx);
        j->raw("}");
    }

    /* ------------------------------ route handlers ------------------------------ */

    void handle_index(Conn *c, int ka) {
        static const char *body =
            "{\"service\":\"stillroom\",\"version\":\"0.2.0\",\"routes\":["
            "\"GET /health\",\"GET /api/state\",\"GET /api/photos\",\"POST /api/photos\","
            "\"GET /api/photos/<id>\",\"GET /api/photo-ids\",\"GET /api/thumb/<id>\","
            "\"GET /api/themes/<id>\",\"GET /api/subjects\",\"GET /api/subject-matches\","
            "\"GET /api/frames/<id>/snapshot\",\"POST /api/action\","
            "\"GET /eink_pull\",\"GET /eink_signal\",\"GET /eink_images/<filename>\","
            "\"GET /api/bench?n=100000\",\"GET /api/stats\"]}";
        this->respond(c, 200, body, (int)strlen(body), ka);
    }

    void handle_health(Conn *c, int ka) {
        Json j = Json();
        j.raw("{\"status\":\"ok\",\"uptime_ms\":");
        j.num((this->clock.now_epoch() - this->start_ms) * 1000L);
        j.raw("}");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    void handle_bench(Conn *c, const char *query, int ka) {
        long n = 100000;
        const char *q = query ? strstr(query, "n=") : nullptr;
        if (q) {
            long v = atol(q + 2);
            if (v > 0) n = v;
        }
        if (n > 50000000L) n = 50000000L;
        long t0 = this->clock.now_epoch();
        unsigned long h = 2166136261u;
        for (long i = 0; i < n; i++) {
            h ^= (unsigned long)i;
            h *= 16777619u;
            h ^= h >> 13;
        }
        long us = (this->clock.now_epoch() - t0) * 1000000L;
        if (us < 1) us = 1;
        Json j = Json();
        j.raw("{\"n\":");
        j.num(n);
        j.raw(",\"elapsed_us\":");
        j.num(us);
        j.raw(",\"ops_per_sec\":");
        j.num((long)((double)n * 1000000.0 / (double)us));
        j.raw(",\"checksum\":");
        j.num((long)(h & 0x7fffffff));
        j.raw("}");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    void handle_stats(Conn *c, int ka) {
        Json j = Json();
        j.raw("{\"requests\":");
        j.num(this->requests);
        j.raw(",\"errors\":");
        j.num(this->errors);
        j.raw(",\"bytes_out\":");
        j.num(this->bytes_out);
        j.raw(",\"photos\":");
        j.num((long)this->store.photo_count());
        j.raw(",\"frames\":");
        j.num((long)this->store.frame_count());
        j.raw(",\"deliveries\":");
        j.num((long)this->store.delivery_count());
        j.raw(",\"uptime_ms\":");
        j.num((this->clock.now_epoch() - this->start_ms) * 1000L);
        j.raw(",\"arena\":{\"capacity\":");
        j.num((long)this->arena.cap());
        j.raw(",\"high_water\":");
        j.num((long)this->arena.high());
        j.raw(",\"used_now\":");
        j.num((long)this->arena.used());
        j.raw(",\"resets\":");
        j.num(this->arena.reset_count());
        j.raw(",\"overflows\":");
        j.num(this->arena.overflow_count());
        j.raw("},\"pid\":");
        j.num((long)getpid());
        j.raw("}");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    /* sorted photo indices: coalesce(date_override,captured_at) DESC, id */
    int sorted_photos(int *idx) {
        int n = 0;
        for (int i = 0; i < (int)this->store.photo_count(); i++) {
            Photo pp = this->store.photo_at(i);
            if (pp.available) idx[n++] = i;
        }
        for (int i = 1; i < n; i++) {
            int key = idx[i];
            Photo kp = this->store.photo_at(key);
            const char *kd = kp.date_key();
            int j = i - 1;
            while (j >= 0) {
                Photo jp = this->store.photo_at(idx[j]);
                const char *jd = jp.date_key();
                int c = strcmp(jd[0] ? jd : "", kd[0] ? kd : "");
                if (c < 0 || (c == 0 && strcmp(jp.id, kp.id) > 0)) {
                    idx[j + 1] = idx[j];
                    j--;
                } else break;
            }
            idx[j + 1] = key;
        }
        return n;
    }

    void photo_days_json(Json *j) {
        static char days[MAX_PHOTOS][16];
        int counts[MAX_PHOTOS];
        int nd = 0;
        for (int i = 0; i < this->store.photo_count(); i++) {
            Photo p = this->store.photo_at(i);
            if (!p.available) continue;
            const char *d = p.date_key();
            char key[16];
            key[0] = 0;
            if (d[0]) { strncpy(key, d, 10); key[10] = 0; }
            int found = -1;
            for (int k = 0; k < nd; k++) if (strcmp(days[k], key) == 0) { found = k; break; }
            if (found < 0 && nd < MAX_PHOTOS) {
                memset(days[nd], 0, 16);
                memcpy(days[nd], key, strlen(key));
                counts[nd] = 0;
                found = nd++;
            }
            if (found >= 0) counts[found]++;
        }
        /* sort: non-empty dates desc, unknown date last */
        for (int i = 1; i < nd; i++) {
            char key[16];
            memcpy(key, days[i], 16);
            int kc = counts[i];
            int k = i - 1;
            while (k >= 0) {
                int before = 1;
                if (days[k][0] == 0 && key[0] != 0) before = 0;
                else if (days[k][0] != 0 && key[0] == 0) before = 1;
                else before = strcmp(days[k], key) >= 0;
                if (!before) { memcpy(days[k + 1], days[k], 16); counts[k + 1] = counts[k]; k--; }
                else break;
            }
            memcpy(days[k + 1], key, 16);
            counts[k + 1] = kc;
        }
        j->raw("[");
        for (int i = 0; i < nd; i++) {
            if (i) j->raw(",");
            j->raw("{\"date\":");
            if (days[i][0]) j->str(days[i]); else j->nullv();
            j->raw(",\"count\":");
            j->num(counts[i]);
            j->raw("}");
        }
        j->raw("]");
    }

    void handle_photos_get(Conn *c, const char *query, int ka) {
        long offset = 0;
        char tmp[32];
        if (this->net_text.query_get(query, "offset", tmp, sizeof(tmp))) offset = atol(tmp);
        if (offset < 0) offset = 0;
        int idx[MAX_PHOTOS];
        int total = this->sorted_photos(idx);
        Json j = Json();
        j.raw("{\"photos\":[");
        int emitted = 0;
        for (int k = (int)offset; k < total && emitted < 48; k++) {
            if (emitted) j.raw(",");
            int ik = idx[k];
            this->photo_json(&j, this->store.photo_at(ik));
            emitted++;
        }
        j.raw("],\"photo_total\":");
        j.num(total);
        j.raw(",\"analysis_pending\":");
        j.num(total);
        j.raw(",\"library_revision\":");
        j.num(this->store.library_revision);
        j.raw(",\"photo_days\":");
        this->photo_days_json(&j);
        j.raw("}");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    void handle_photo_get(Conn *c, const char *id, int ka) {
        int i = this->store.find_photo(id);
        if (i < 0 || !this->store.photo_at(i).available) {
            this->respond_error(c, 404, "Photo not found", ka);
            return;
        }
        Json j = Json();
        this->photo_json(&j, this->store.photo_at(i));
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    void handle_photo_ids(Conn *c, int ka) {
        int idx[MAX_PHOTOS];
        int total = this->sorted_photos(idx);
        Json j = Json();
        j.raw("[");
        for (int k = 0; k < total; k++) {
            if (k) j.raw(",");
            int ik = idx[k];
            Photo ikp = this->store.photo_at(ik);
            j.str(ikp.id);
        }
        j.raw("]");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    void photo_file_path(Photo p, char *out, int cap) {
        if (p.source_path[0]) snprintf(out, (size_t)cap, "%s/%s", this->data_dir, p.source_path);
        else snprintf(out, (size_t)cap, "%s/sources/%s.%s", this->data_dir, p.id, p.ext[0] ? p.ext : "jpg");
    }

    void photo_content_type(Photo p, char *out, int cap) {
        if (strcmp(p.ext, "png") == 0) this->text.copy_sanitized(out, cap, "image/png");
        else this->text.copy_sanitized(out, cap, "image/jpeg");
    }

    void handle_thumb(Conn *c, const char *id, int ka) {
        int i = this->store.find_photo(id);
        if (i < 0 || !this->store.photo_at(i).available) {
            this->respond_error(c, 404, "Image not available", ka);
            return;
        }
        char path[MAX_PATH];
        this->photo_file_path(this->store.photo_at(i), path, sizeof(path));
        char ctype[32];
        this->photo_content_type(this->store.photo_at(i), ctype, sizeof(ctype));
        this->respond_file(c, 200, ctype, path, ka);
    }

    void handle_snapshot(Conn *c, int ka) {
        this->respond_error(c, 404, "Image not available", ka);
    }

    void handle_state(Conn *c, const char *query, int ka) {
        long offset = 0;
        char tmp[32];
        if (this->net_text.query_get(query, "offset", tmp, sizeof(tmp))) offset = atol(tmp);
        if (offset < 0) offset = 0;
        long now = this->clock.now_epoch();
        this->store.ensure_plans(now);
        int idx[MAX_PHOTOS];
        int total = this->sorted_photos(idx);
        char today[16];
        this->store.today_local(today, sizeof(today));
        int ty = 0, tmo = 0, td = 0;
        this->clock.parse_ymd(today, &ty, &tmo, &td);
        Json j = Json();
        j.raw("{\"photos\":[");
        int emitted = 0;
        for (int k = (int)offset; k < total && emitted < 48; k++) {
            if (emitted) j.raw(",");
            int ik = idx[k];
            this->photo_json(&j, this->store.photo_at(ik));
            emitted++;
        }
        j.raw("],\"photo_total\":");
        j.num(total);
        j.raw(",\"analysis_pending\":");
        j.num(total);
        j.raw(",\"library_revision\":");
        j.num(this->store.library_revision);
        j.raw(",\"photo_days\":");
        this->photo_days_json(&j);
        j.raw(",\"names\":[],\"examples\":[],\"themes\":[");
        for (int i = 0; i < this->store.theme_count(); i++) {
            Theme t = this->store.theme_at(i);
            if (i) j.raw(",");
            j.raw("{\"id\":");
            j.num(t.id);
            j.raw(",\"name\":");
            j.str(t.name);
            j.raw(",\"description\":");
            j.str(t.description);
            j.raw(",\"cover_id\":null,\"confirmed\":0,\"suggested\":0}");
        }
        j.raw("],\"rules\":[");
        for (int i = 0; i < this->store.rule_count(); i++) {
            if (i) j.raw(",");
            this->rule_json(&j, this->store.rule_at(i));
        }
        j.raw("],\"settings\":{\"timezone\":");
        j.str(this->store.timezone);
        j.raw(",\"cadence\":");
        j.num(this->store.cadence);
        j.raw(",\"cadence_unit\":");
        j.str(this->store.cadence_unit);
        j.raw(",\"times\":");
        this->settings_times_json(&j);
        j.raw("},\"frame_revision\":");
        j.num(this->store.frame_revision);
        j.raw(",\"today\":");
        j.str(today);
        j.raw(",\"calculated\":{\"easter\":[");
        for (int k = 0; k < 3; k++) {
            if (k) j.raw(",");
            int yy = 0, mm = 0, dd = 0;
            this->clock.civil_from_days(this->clock.easter_day(ty + k), &yy, &mm, &dd);
            char ds[16];
            snprintf(ds, sizeof(ds), "%04d-%02d-%02d", yy, mm, dd);
            j.str(ds);
        }
        j.raw("],\"carnival\":[");
        for (int k = 0; k < 3; k++) {
            if (k) j.raw(",");
            int yy = 0, mm = 0, dd = 0;
            this->clock.civil_from_days(this->clock.easter_day(ty + k) - 47, &yy, &mm, &dd);
            char ds[16];
            snprintf(ds, sizeof(ds), "%04d-%02d-%02d", yy, mm, dd);
            j.str(ds);
        }
        j.raw("],\"first_sunday_of_may\":[");
        for (int k = 0; k < 3; k++) {
            if (k) j.raw(",");
            int yy = 0, mm = 0, dd = 0;
            this->clock.civil_from_days(this->clock.first_sunday_of_may_day(ty + k), &yy, &mm, &dd);
            char ds[16];
            snprintf(ds, sizeof(ds), "%04d-%02d-%02d", yy, mm, dd);
            j.str(ds);
        }
        j.raw("]},\"frames\":[");
        for (int i = 0; i < this->store.frame_count(); i++) {
            if (i) j.raw(",");
            this->frame_json(&j, i, now);
        }
        j.raw("]}");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    void handle_updates(Conn *c, int ka) {
        char today[16];
        this->store.today_local(today, sizeof(today));
        Json j = Json();
        j.raw("{\"library\":");
        j.num(this->store.library_revision);
        j.raw(",\"frames\":");
        j.num(this->store.frame_revision);
        j.raw(",\"pending\":null,\"today\":");
        j.str(today);
        j.raw("}");
        char body[512];
        snprintf(body, sizeof(body), "event: update\ndata: %s\n\n", j.text());
        j.drop();
        this->respond_ct(c, 200, "text/event-stream", body, (int)strlen(body), 0);
    }

    void handle_subjects(Conn *c, int ka) {
        this->respond(c, 200, "[]", 2, ka);
    }

    void handle_subject_matches(Conn *c, int ka) {
        this->respond(c, 200, "[]", 2, ka);
    }

    void handle_theme_get(Conn *c, long id, int ka) {
        int i = this->store.find_theme_id(id);
        if (i < 0) { this->respond_error(c, 404, "Theme not found", ka); return; }
        Theme t = this->store.theme_at(i);
        Json j = Json();
        j.raw("{\"id\":");
        j.num(t.id);
        j.raw(",\"name\":");
        j.str(t.name);
        j.raw(",\"description\":");
        j.str(t.description);
        j.raw(",\"confirmed\":[],\"suggested\":[],\"possible\":[],\"rejected\":[]}");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    /* ------------------------------ upload ------------------------------ */

    void handle_upload(Conn *c, const char *tmp_path, const char *name_hdr, int ka) {
        int fd = open(tmp_path, O_RDONLY);
        if (fd < 0) { this->respond_error(c, 500, "Could not import photo", ka); return; }
        struct stat st;
        if (fstat(fd, &st) != 0 || st.st_size <= 0) {
            close(fd);
            remove(tmp_path);
            this->respond_error(c, 422, "Use JPEG, PNG, HEIC or HEIF up to 64 MP.", ka);
            return;
        }
        long total = (long)st.st_size;
        unsigned char *head = (unsigned char *)this->arena.alloc(MAX_FILE_SCAN + 1);
        if (head == nullptr) { close(fd); remove(tmp_path); this->respond_error(c, 500, "request too large for the arena", ka); return; }
        long head_len = total > MAX_FILE_SCAN ? MAX_FILE_SCAN : total;
        long got = 0;
        while (got < head_len) {
            ssize_t r = read(fd, head + got, (size_t)(head_len - got));
            if (r <= 0) break;
            got += r;
        }
        int is_jpeg = got >= 3 && head[0] == 0xFF && head[1] == 0xD8 && head[2] == 0xFF;
        int is_png = got >= 8 && head[0] == 0x89 && head[1] == 0x50 && head[2] == 0x4E && head[3] == 0x47 &&
                     head[4] == 0x0D && head[5] == 0x0A && head[6] == 0x1A && head[7] == 0x0A;
        if (!is_jpeg && !is_png) {
            close(fd);
            remove(tmp_path);
            this->respond_error(c, 422, "Use JPEG, PNG, HEIC or HEIF up to 64 MP.", ka);
            return;
        }
        int width = 0, height = 0;
        if (is_png) {
            if (got >= 24) {
                width = ((int)head[16] << 24) | ((int)head[17] << 16) | ((int)head[18] << 8) | head[19];
                height = ((int)head[20] << 24) | ((int)head[21] << 16) | ((int)head[22] << 8) | head[23];
            }
        } else {
            long off = 2;
            while (off + 9 < got) {
                if (head[off] != 0xFF) { off++; continue; }
                while (off < got && head[off] == 0xFF) off++;
                if (off >= got) break;
                int marker = head[off++];
                if (marker == 0xD8 || marker == 0xD9 || (marker >= 0xD0 && marker <= 0xD7)) continue;
                if (off + 1 >= got) break;
                int seg_len = ((int)head[off] << 8) | head[off + 1];
                if (seg_len < 2) break;
                if ((marker >= 0xC0 && marker <= 0xC3) || (marker >= 0xC5 && marker <= 0xC7) ||
                    (marker >= 0xC9 && marker <= 0xCB) || (marker >= 0xCD && marker <= 0xCF)) {
                    if (off + 6 < got) {
                        height = ((int)head[off + 3] << 8) | head[off + 4];
                        width = ((int)head[off + 5] << 8) | head[off + 6];
                    }
                    break;
                }
                off += seg_len;
            }
        }
        if (width <= 0 || height <= 0 || (long)width * height > 64000000L) {
            close(fd);
            remove(tmp_path);
            this->respond_error(c, 422, "Use JPEG, PNG, HEIC or HEIF up to 64 MP.", ka);
            return;
        }
        /* sha256 of the whole upload */
        Sha256 sha = Sha256();
        lseek(fd, 0, SEEK_SET);
        unsigned char chunk[16384];
        for (;;) {
            ssize_t r = read(fd, chunk, sizeof(chunk));
            if (r <= 0) break;
            sha.update(chunk, (size_t)r);
        }
        close(fd);
        char id[65];
        sha.final(id);
        const char *ext = is_png ? "png" : "jpg";

        int existing = this->store.find_photo(id);
        int duplicate = existing >= 0 && this->store.photo_at(existing).available;
        char final_path[MAX_PATH];
        snprintf(final_path, sizeof(final_path), "%s/sources/%s.%s", this->data_dir, id, ext);
        if (duplicate && this->file_ops.file_size(final_path) > 0) {
            remove(tmp_path);
        } else {
            if (rename(tmp_path, final_path) != 0) {
                /* cross-device or existing: fall back to copy */
                if (!this->file_ops.copy_file_raw(tmp_path, final_path)) {
                    remove(tmp_path);
                    this->respond_error(c, 500, "Could not import photo", ka);
                    return;
                }
                remove(tmp_path);
            }
        }
        if (!duplicate) {
            if (existing < 0 && this->store.photo_count() >= MAX_PHOTOS) {
                this->respond_error(c, 500, "Photo library is full", ka);
                return;
            }
            Photo p = Photo();
            if (existing >= 0) p = this->store.photo_at(existing);
            this->text.copy_sanitized(p.id, sizeof(p.id), id);
            char decoded[256];
            this->net_text.url_decode(name_hdr ? name_hdr : "", decoded, sizeof(decoded));
            const char *base = strrchr(decoded, '/');
            if (base) base++; else base = decoded;
            if (!base[0]) base = is_png ? "photo.png" : "photo.jpg";
            this->text.copy_sanitized(p.filename, sizeof(p.filename), base);
            this->text.copy_sanitized(p.ext, sizeof(p.ext), ext);
            p.width = width;
            p.height = height;
            this->text.copy_sanitized(p.source_path, sizeof(p.source_path), "sources/");
            strncat(p.source_path, id, sizeof(p.source_path) - strlen(p.source_path) - 1);
            strncat(p.source_path, ".", sizeof(p.source_path) - strlen(p.source_path) - 1);
            strncat(p.source_path, ext, sizeof(p.source_path) - strlen(p.source_path) - 1);
            p.excluded = 0;
            p.available = 1;
            p.date_override[0] = 0;
            p.captured_at[0] = 0;
            p.date_source[0] = 0;
            /* derive a capture date from a camera-style filename when present */
            const char *d = base;
            while (*d) {
                int y = 0, mo = 0, dd = 0;
                if (isdigit((unsigned char)d[0]) && isdigit((unsigned char)d[1]) &&
                    isdigit((unsigned char)d[2]) && isdigit((unsigned char)d[3])) {
                    if (d[4] == '-' && isdigit((unsigned char)d[5]) && isdigit((unsigned char)d[6]) &&
                        d[7] == '-' && isdigit((unsigned char)d[8]) && isdigit((unsigned char)d[9])) {
                        y = (d[0]-'0')*1000 + (d[1]-'0')*100 + (d[2]-'0')*10 + (d[3]-'0');
                        mo = (d[5]-'0')*10 + (d[6]-'0');
                        dd = (d[8]-'0')*10 + (d[9]-'0');
                        if (mo >= 1 && mo <= 12 && dd >= 1 && dd <= this->clock.days_in_month(y, mo)) {
                            snprintf(p.captured_at, sizeof(p.captured_at), "%04d-%02d-%02dT12:00:00", y, mo, dd);
                            this->text.copy_sanitized(p.date_source, sizeof(p.date_source), "filename");
                            break;
                        }
                    } else if (d[4] != '-' && isdigit((unsigned char)d[4]) && isdigit((unsigned char)d[5]) &&
                               isdigit((unsigned char)d[6]) && isdigit((unsigned char)d[7])) {
                        y = (d[0]-'0')*1000 + (d[1]-'0')*100 + (d[2]-'0')*10 + (d[3]-'0');
                        mo = (d[4]-'0')*10 + (d[5]-'0');
                        dd = (d[6]-'0')*10 + (d[7]-'0');
                        if (mo >= 1 && mo <= 12 && dd >= 1 && dd <= this->clock.days_in_month(y, mo)) {
                            snprintf(p.captured_at, sizeof(p.captured_at), "%04d-%02d-%02dT12:00:00", y, mo, dd);
                            this->text.copy_sanitized(p.date_source, sizeof(p.date_source), "filename");
                            break;
                        }
                    }
                }
                d++;
            }
            if (existing >= 0) this->store.set_photo(existing, p);
            else this->store.add_photo(p);
            this->store.invalidate_plans();
            this->store.library_revision++;
            this->store.save(this->data_dir);
        }
        Json j = Json();
        j.raw("{\"status\":");
        j.str(duplicate ? "duplicate" : "added");
        j.raw(",\"id\":");
        j.str(id);
        j.raw("}");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    void finish_upload(Conn *c) {
        int ka = c->upload_ka;
        char tmp[MAX_PATH];
        this->text.copy_sanitized(tmp, sizeof(tmp), c->upload_tmp);
        char name[256];
        this->text.copy_sanitized(name, sizeof(name), c->upload_name);
        if (c->upload_fd >= 0) close(c->upload_fd);
        c->upload_fd = -1;
        c->upload_len = 0;
        c->upload_have = 0;
        this->arena.begin_request();
        this->requests++;
        this->handle_upload(c, tmp, name, ka);
    }

    void continue_upload(Conn *c) {
        long left = c->upload_len - c->upload_have;
        int take = c->inlen;
        if ((long)take > left) take = (int)left;
        if (take > 0) {
            ssize_t w = write(c->upload_fd, c->in, (size_t)take);
            if (w > 0) c->upload_have += w;
            memmove(c->in, c->in + take, (size_t)(c->inlen - take));
            c->inlen -= take;
        }
        if (c->upload_have >= c->upload_len) this->finish_upload(c);
    }

    /* ------------------------------ dashboard actions ------------------------------ */

    void action_result(Conn *c, int ok, const char *msg, int ka) {
        if (ok) {
            this->respond(c, 200, "{\"ok\":true}", 11, ka);
        } else {
            this->respond_error(c, 422, msg, ka);
        }
    }

    void handle_action(Conn *c, const char *body, int blen, int ka) {
        char op[48];
        if (!this->json_scan.json_get_str(body, blen, "op", op, sizeof(op))) {
            this->respond_error(c, 422, "Unknown catalog operation", ka);
            return;
        }
        if (strcmp(op, "frame_add") == 0) {
            char host[128], name[128], orientation[16];
            if (!this->json_scan.json_get_str(body, blen, "host", host, sizeof(host)) || !host[0]) {
                this->respond_error(c, 422, "Enter the frame address", ka);
                return;
            }
            if (!this->json_scan.json_get_str(body, blen, "name", name, sizeof(name)) || !name[0]) {
                this->text.copy_sanitized(name, sizeof(name), "BLOOMIN8 Canvas");
            }
            if (!this->json_scan.json_get_str(body, blen, "orientation", orientation, sizeof(orientation)) ||
                (strcmp(orientation, "portrait") != 0 && strcmp(orientation, "landscape") != 0)) {
                this->respond_error(c, 422, "Orientation must be portrait or landscape", ka);
                return;
            }
            char id[128];
            if (!this->json_scan.json_get_str(body, blen, "id", id, sizeof(id)) || !id[0]) {
                this->text.copy_sanitized(id, sizeof(id), host);
            }
            int smart = 0;
            this->json_scan.json_get_bool(body, blen, "smart_enhance", &smart);
            long fw = 1200, fh = 1600;
            this->json_scan.json_get_long(body, blen, "width", &fw);
            this->json_scan.json_get_long(body, blen, "height", &fh);
            if (fw <= 0 || fh <= 0) { fw = 1200; fh = 1600; }
            int idx = this->store.find_frame(id);
            if (idx < 0) {
                if (this->store.frame_count() >= MAX_FRAMES) {
                    this->respond_error(c, 422, "Frame limit reached", ka);
                    return;
                }
                idx = this->store.frame_count();
                Frame nf = Frame();
                this->text.copy_sanitized(nf.id, sizeof(nf.id), id);
                this->text.copy_sanitized(nf.token, sizeof(nf.token), "");
                this->text.rand_hex(nf.token, 16);
                nf.battery = -1;
                nf.link_id = idx + 1;
                this->store.add_frame(nf);
            }
            Frame f = this->store.frame_at(idx);
            this->text.copy_sanitized(f.name, sizeof(f.name), name);
            this->text.copy_sanitized(f.host, sizeof(f.host), host);
            this->text.copy_sanitized(f.orientation, sizeof(f.orientation), orientation);
            f.width = (int)fw;
            f.height = (int)fh;
            f.smart_enhance = smart;
            char wake[32];
            this->clock.stamp_epoch(this->clock.now_epoch() + 60, wake, sizeof(wake));
            this->text.copy_sanitized(f.next_wake, sizeof(f.next_wake), wake);
            this->store.set_frame(idx, f);
            this->store.invalidate_plans();
            this->store.frame_revision++;
            this->store.save(this->data_dir);
            Json j = Json();
            j.raw("{\"ok\":true,\"id\":");
            j.str(f.id);
            j.raw(",\"token\":");
            j.str(f.token);
            j.raw(",\"next_wake\":");
            j.str(f.next_wake);
            j.raw("}");
            this->respond_json(c, 200, &j, ka);
            j.drop();
            return;
        }
        if (strcmp(op, "frame_update") == 0) {
            char id[128], name[128], orientation[16];
            if (!this->json_scan.json_get_str(body, blen, "id", id, sizeof(id))) {
                this->respond_error(c, 422, "Frame not found", ka);
                return;
            }
            int idx = this->store.find_frame(id);
            if (idx < 0) { this->respond_error(c, 422, "Frame not found", ka); return; }
            Frame f = this->store.frame_at(idx);
            if (this->json_scan.json_get_str(body, blen, "name", name, sizeof(name))) this->text.copy_sanitized(f.name, sizeof(f.name), name);
            if (this->json_scan.json_get_str(body, blen, "orientation", orientation, sizeof(orientation))) {
                if (strcmp(orientation, "portrait") != 0 && strcmp(orientation, "landscape") != 0) {
                    this->respond_error(c, 422, "Orientation must be portrait or landscape", ka);
                    return;
                }
                if (strcmp(f.orientation, orientation) != 0) this->store.invalidate_plans();
                this->text.copy_sanitized(f.orientation, sizeof(f.orientation), orientation);
            }
            char host[128];
            if (this->json_scan.json_get_str(body, blen, "host", host, sizeof(host)) && host[0]) this->text.copy_sanitized(f.host, sizeof(f.host), host);
            int smart = 0;
            if (this->json_scan.json_get_bool(body, blen, "smart_enhance", &smart)) f.smart_enhance = smart;
            this->store.set_frame(idx, f);
            this->store.frame_revision++;
            this->store.save(this->data_dir);
            this->action_result(c, 1, "", ka);
            return;
        }
        if (strcmp(op, "frame_sync") == 0 || strcmp(op, "frame_show") == 0) {
            this->respond_error(c, 422, "The frame could not be reached", ka);
            return;
        }
        if (strcmp(op, "discover") == 0) {
            this->respond(c, 200, "{\"candidates\":[]}", 17, ka);
            return;
        }
        if (strcmp(op, "settings") == 0) {
            char tz[64], unit[8], times_csv[128];
            if (!this->json_scan.json_get_str(body, blen, "timezone", tz, sizeof(tz)) || !this->clock.valid_timezone(tz)) {
                this->respond_error(c, 422, "Choose a valid IANA timezone, e.g. Europe/Lisbon", ka);
                return;
            }
            if (!this->json_scan.json_get_str(body, blen, "cadence_unit", unit, sizeof(unit))) this->text.copy_sanitized(unit, sizeof(unit), "days");
            long cad = 0;
            this->json_scan.json_get_long(body, blen, "cadence", &cad);
            StrList tl;
            int has_times = this->json_scan.json_get_list(body, blen, "times", &tl);
            if (!has_times || tl.count == 0) {
                this->respond_error(c, 422, "Enter at least one refresh time", ka);
                return;
            }
            for (int i = 0; i < tl.count; i++) {
                if (!this->clock.valid_hhmm(tl.items[i])) {
                    this->respond_error(c, 422, "Refresh times must be valid 24-hour times in HH:MM format", ka);
                    return;
                }
            }
            /* sort + dedup times */
            for (int i = 1; i < tl.count; i++) {
                char key[160];
                this->text.copy_sanitized(key, sizeof(key), tl.items[i]);
                int k = i - 1;
                while (k >= 0 && strcmp(tl.items[k], key) > 0) { this->text.copy_sanitized(tl.items[k + 1], 160, tl.items[k]); k--; }
                this->text.copy_sanitized(tl.items[k + 1], 160, key);
            }
            int outn = 0;
            for (int i = 0; i < tl.count; i++) {
                if (i > 0 && strcmp(tl.items[i], tl.items[i - 1]) == 0) continue;
                this->text.copy_sanitized(tl.items[outn++], 160, tl.items[i]);
            }
            tl.count = outn;
            if (strcmp(unit, "hours") == 0) {
                if (cad < 1 || cad > 24 || tl.count != 1) {
                    this->respond_error(c, 422, "Refresh every 1 to 24 hours with one start time", ka);
                    return;
                }
            } else if (strcmp(unit, "days") == 0) {
                if (cad < 1 || cad > 365) {
                    this->respond_error(c, 422, "Refresh every 1 to 365 days", ka);
                    return;
                }
            } else {
                this->respond_error(c, 422, "Choose days or hours for the refresh interval", ka);
                return;
            }
            this->text.join_list(&tl, times_csv, sizeof(times_csv));
            this->text.copy_sanitized(this->store.timezone, sizeof(this->store.timezone), tz);
            this->store.cadence = (int)cad;
            this->text.copy_sanitized(this->store.cadence_unit, sizeof(this->store.cadence_unit), unit);
            this->text.copy_sanitized(this->store.times, sizeof(this->store.times), times_csv);
            this->store.today_local(this->store.origin_day, sizeof(this->store.origin_day));
            this->store.invalidate_plans();
            this->store.save(this->data_dir);
            this->action_result(c, 1, "", ka);
            return;
        }
        if (strcmp(op, "rule_save") == 0) {
            char title[128], kind[24], start[16], end[16];
            start[0] = 0; end[0] = 0;
            long rid = 0;
            int has_id = this->json_scan.json_get_long(body, blen, "id", &rid);
            if (!this->json_scan.json_get_str(body, blen, "title", title, sizeof(title)) || !title[0]) {
                this->respond_error(c, 422, "Enter a title", ka);
                return;
            }
            if (!this->json_scan.json_get_str(body, blen, "kind", kind, sizeof(kind))) {
                this->respond_error(c, 422, "Choose a valid date type", ka);
                return;
            }
            int known_kind = strcmp(kind, "once") == 0 || strcmp(kind, "annual") == 0 ||
                             strcmp(kind, "easter") == 0 || strcmp(kind, "carnival") == 0 ||
                             strcmp(kind, "first_sunday_of_may") == 0;
            if (!known_kind) {
                this->respond_error(c, 422, "Choose a valid date type", ka);
                return;
            }
            int has_start = this->json_scan.json_get_str(body, blen, "start", start, sizeof(start)) && start[0];
            int has_end = this->json_scan.json_get_str(body, blen, "end", end, sizeof(end)) && end[0];
            if (strcmp(kind, "easter") == 0 || strcmp(kind, "carnival") == 0 || strcmp(kind, "first_sunday_of_may") == 0) {
                if (has_start || has_end) {
                    this->respond_error(c, 422, "This date is calculated automatically", ka);
                    return;
                }
                start[0] = 0; end[0] = 0;
            } else {
                if (!has_start) {
                    this->respond_error(c, 422, "Enter a start date", ka);
                    return;
                }
                int sy = 0, sm = 0, sd = 0;
                if (strcmp(kind, "once") == 0) {
                    if (!this->clock.parse_ymd(start, &sy, &sm, &sd)) {
                        this->respond_error(c, 422, "Enter a valid start date (YYYY-MM-DD)", ka);
                        return;
                    }
                    if (has_end) {
                        int ey = 0, em = 0, ed = 0;
                        if (!this->clock.parse_ymd(end, &ey, &em, &ed)) {
                            this->respond_error(c, 422, "Enter a valid end date (YYYY-MM-DD)", ka);
                            return;
                        }
                        if (this->clock.days_from_civil(ey, em, ed) < this->clock.days_from_civil(sy, sm, sd)) {
                            this->respond_error(c, 422, "End date must be on or after the start date", ka);
                            return;
                        }
                    }
                } else {
                    int y0 = 2000, m0 = 0, d0 = 0;
                    if (strlen(start) == 5) {
                        char full[16];
                        snprintf(full, sizeof(full), "2000-%s", start);
                        if (!this->clock.parse_ymd(full, &y0, &m0, &d0)) {
                            this->respond_error(c, 422, "Enter a valid start date (MM-DD or YYYY-MM-DD)", ka);
                            return;
                        }
                        if (has_end && this->clock.valid_hhmm(end)) { /* not a date */ }
                        snprintf(start, sizeof(start), "%02d-%02d", m0, d0);
                    } else if (this->clock.parse_ymd(start, &y0, &m0, &d0)) {
                        snprintf(start, sizeof(start), "%02d-%02d", m0, d0);
                    } else {
                        this->respond_error(c, 422, "Enter a valid start date (MM-DD or YYYY-MM-DD)", ka);
                        return;
                    }
                    if (has_end) {
                        int y1 = 2000, m1 = 0, d1 = 0;
                        if (strlen(end) == 5) {
                            char full[16];
                            snprintf(full, sizeof(full), "2000-%s", end);
                            if (!this->clock.parse_ymd(full, &y1, &m1, &d1)) {
                                this->respond_error(c, 422, "Enter a valid end date (MM-DD or YYYY-MM-DD)", ka);
                                return;
                            }
                            snprintf(end, sizeof(end), "%02d-%02d", m1, d1);
                        } else if (this->clock.parse_ymd(end, &y1, &m1, &d1)) {
                            snprintf(end, sizeof(end), "%02d-%02d", m1, d1);
                        } else {
                            this->respond_error(c, 422, "Enter a valid end date (MM-DD or YYYY-MM-DD)", ka);
                            return;
                        }
                    }
                }
            }
            StrList fids, names, themes, tl;
            this->json_scan.json_get_list(body, blen, "frame_ids", &fids);
            this->json_scan.json_get_list(body, blen, "names", &names);
            this->json_scan.json_get_list(body, blen, "themes", &themes);
            int has_times = this->json_scan.json_get_list(body, blen, "times", &tl);
            long cad = 0;
            this->json_scan.json_get_long(body, blen, "cadence", &cad);
            char unit[8] = "days";
            char unit_in[8];
            if (this->json_scan.json_get_str(body, blen, "cadence_unit", unit_in, sizeof(unit_in))) this->text.copy_sanitized(unit, sizeof(unit), unit_in);
            if (has_times) {
                for (int i = 0; i < tl.count; i++) {
                    if (!this->clock.valid_hhmm(tl.items[i])) {
                        this->respond_error(c, 422, "Refresh times must be valid 24-hour times in HH:MM format", ka);
                        return;
                    }
                }
            }
            if (cad > 0) {
                if (strcmp(unit, "hours") == 0) {
                    if (cad < 1 || cad > 24 || tl.count != 1) {
                        this->respond_error(c, 422, "Refresh every 1 to 24 hours with one start time", ka);
                        return;
                    }
                } else if (strcmp(unit, "days") == 0) {
                    if (cad < 1 || cad > 365) {
                        this->respond_error(c, 422, "Refresh every 1 to 365 days", ka);
                        return;
                    }
                } else {
                    this->respond_error(c, 422, "Choose days or hours for the refresh interval", ka);
                    return;
                }
            }
            char fid_csv[512], name_csv[512], theme_csv[512], times_csv[256];
            this->text.join_list(&fids, fid_csv, sizeof(fid_csv));
            this->text.join_list(&names, name_csv, sizeof(name_csv));
            this->text.join_list(&themes, theme_csv, sizeof(theme_csv));
            this->text.join_list(&tl, times_csv, sizeof(times_csv));
            int idx = -1;
            if (has_id) {
                for (int i = 0; i < this->store.rule_count(); i++) if (this->store.rule_at(i).id == (int)rid) { idx = i; break; }
            }
            Rule r = Rule();
            int is_new = idx < 0;
            if (is_new) {
                if (this->store.rule_count() >= MAX_RULES) {
                    this->respond_error(c, 422, "Special date limit reached", ka);
                    return;
                }
                idx = this->store.rule_count();
                r.id = this->store.next_rule_id++;
                r.priority = idx;
            } else {
                r = this->store.rule_at(idx);
            }
            this->text.copy_sanitized(r.title, sizeof(r.title), title);
            this->text.copy_sanitized(r.kind, sizeof(r.kind), kind);
            this->text.copy_sanitized(r.start, sizeof(r.start), start);
            this->text.copy_sanitized(r.end, sizeof(r.end), end);
            this->text.copy_sanitized(r.frame_ids, sizeof(r.frame_ids), fid_csv);
            this->text.copy_sanitized(r.names, sizeof(r.names), name_csv);
            this->text.copy_sanitized(r.themes, sizeof(r.themes), theme_csv);
            r.cadence = (int)cad;
            this->text.copy_sanitized(r.cadence_unit, sizeof(r.cadence_unit), unit);
            this->text.copy_sanitized(r.times, sizeof(r.times), times_csv);
            if (is_new) this->store.add_rule(r);
            else this->store.set_rule(idx, r);
            this->store.invalidate_plans();
            this->store.library_revision++;
            this->store.save(this->data_dir);
            this->action_result(c, 1, "", ka);
            return;
        }
        if (strcmp(op, "rule_order") == 0) {
            LongList ids = LongList();
            if (!this->json_scan.json_get_long_list(body, blen, "ids", &ids)) {
                this->respond_error(c, 422, "Unknown catalog operation", ka);
                return;
            }
            Rule reordered[MAX_RULES];
            int n = 0;
            for (int k = 0; k < ids.count; k++) {
                for (int i = 0; i < this->store.rule_count(); i++) {
                    if (this->store.rule_at(i).id == (int)ids.items[k]) {
                        Rule rr = this->store.rule_at(i);
                        rr.priority = n;
                        reordered[n] = rr;
                        n++;
                        break;
                    }
                }
            }
            for (int i = 0; i < this->store.rule_count(); i++) {
                int present = 0;
                for (int k = 0; k < n; k++) {
                    Rule rk = reordered[k];
                    if (rk.id == this->store.rule_at(i).id) present = 1;
                }
                if (!present && n < MAX_RULES) {
                    Rule rr = this->store.rule_at(i);
                    rr.priority = n;
                    reordered[n] = rr;
                    n++;
                }
            }
            for (int i = 0; i < n; i++) {
                Rule rr = reordered[i];
                this->store.set_rule(i, rr);
            }
            while (this->store.rule_count() > n) this->store.pop_rule_last();
            this->store.invalidate_plans();
            this->store.save(this->data_dir);
            this->action_result(c, 1, "", ka);
            return;
        }
        if (strcmp(op, "rule_delete") == 0) {
            long rid = 0;
            if (!this->json_scan.json_get_long(body, blen, "id", &rid)) {
                this->respond_error(c, 422, "Unknown catalog operation", ka);
                return;
            }
            for (int i = 0; i < this->store.rule_count(); i++) {
                if (this->store.rule_at(i).id == (int)rid) {
                    this->store.remove_rule(i);
                    this->store.invalidate_plans();
                    this->store.library_revision++;
                    this->store.save(this->data_dir);
                    this->action_result(c, 1, "", ka);
                    return;
                }
            }
            this->respond_error(c, 422, "Special date not found", ka);
            return;
        }
        if (strcmp(op, "exclude") == 0) {
            char pid[80];
            int excluded = 0;
            if (!this->json_scan.json_get_str(body, blen, "photo_id", pid, sizeof(pid)) || !this->json_scan.json_get_bool(body, blen, "excluded", &excluded)) {
                this->respond_error(c, 422, "Photo not found", ka);
                return;
            }
            int i = this->store.find_photo(pid);
            if (i < 0 || !this->store.photo_at(i).available) {
                this->respond_error(c, 422, "Photo not found", ka);
                return;
            }
            Photo ph = this->store.photo_at(i);
            ph.excluded = excluded;
            this->store.set_photo(i, ph);
            this->store.invalidate_plans();
            this->store.library_revision++;
            this->store.save(this->data_dir);
            this->action_result(c, 1, "", ka);
            return;
        }
        if (strcmp(op, "photo_date") == 0) {
            char pid[80];
            if (!this->json_scan.json_get_str(body, blen, "photo_id", pid, sizeof(pid))) {
                this->respond_error(c, 422, "Photo not found", ka);
                return;
            }
            int i = this->store.find_photo(pid);
            if (i < 0 || !this->store.photo_at(i).available) {
                this->respond_error(c, 422, "Photo not found", ka);
                return;
            }
            Photo ph = this->store.photo_at(i);
            if (this->json_scan.json_is_null(body, blen, "date")) {
                ph.date_override[0] = 0;
            } else {
                char date[16];
                if (!this->json_scan.json_get_str(body, blen, "date", date, sizeof(date))) {
                    this->respond_error(c, 422, "Choose a photo date", ka);
                    return;
                }
                int y = 0, mo = 0, d = 0;
                if (!this->clock.parse_ymd(date, &y, &mo, &d) || d > this->clock.days_in_month(y, mo)) {
                    this->respond_error(c, 422, "Choose a photo date", ka);
                    return;
                }
                this->text.copy_sanitized(ph.date_override, sizeof(ph.date_override), date);
            }
            this->store.set_photo(i, ph);
            this->store.invalidate_plans();
            this->store.library_revision++;
            this->store.save(this->data_dir);
            this->action_result(c, 1, "", ka);
            return;
        }
        if (strcmp(op, "photo_delete") == 0) {
            StrList ids;
            if (!this->json_scan.json_get_list(body, blen, "ids", &ids) || ids.count < 1 || ids.count > 800) {
                this->respond_error(c, 422, "Select between 1 and 800 photos", ka);
                return;
            }
            int found = 0;
            for (int k = 0; k < ids.count; k++) {
                int i = this->store.find_photo(ids.items[k]);
                if (i >= 0 && this->store.photo_at(i).available) found++;
            }
            if (found != ids.count) {
                this->respond_error(c, 422, "The selection changed. Select the photos again.", ka);
                return;
            }
            for (int k = 0; k < ids.count; k++) {
                int i = this->store.find_photo(ids.items[k]);
                Photo p = this->store.photo_at(i);
                char path[MAX_PATH];
                this->photo_file_path(p, path, sizeof(path));
                remove(path);
                p.available = 0;
                p.excluded = 0;
                p.source_path[0] = 0;
                this->store.set_photo(i, p);
            }
            this->store.invalidate_plans();
            this->store.library_revision++;
            this->store.save(this->data_dir);
            this->action_result(c, 1, "", ka);
            return;
        }
        if (strcmp(op, "theme_save") == 0) {
            char name[128], desc[1024];
            if (!this->json_scan.json_get_str(body, blen, "name", name, sizeof(name)) || !name[0] ||
                !this->json_scan.json_get_str(body, blen, "description", desc, sizeof(desc)) || !desc[0]) {
                this->respond_error(c, 422, "Enter a description for the theme", ka);
                return;
            }
            long id = 0;
            int has_id = this->json_scan.json_get_long(body, blen, "id", &id);
            for (int i = 0; i < this->store.theme_count(); i++) {
                if (strcasecmp(this->store.theme_at(i).name, name) == 0 &&
                    (!has_id || this->store.theme_at(i).id != (int)id)) {
                    this->respond_error(c, 422, "A theme with that name already exists", ka);
                    return;
                }
            }
            int idx = -1;
            if (has_id) idx = this->store.find_theme_id(id);
            int is_new = idx < 0;
            Theme t = Theme();
            if (is_new) {
                if (this->store.theme_count() >= MAX_THEMES) {
                    this->respond_error(c, 422, "Theme limit reached", ka);
                    return;
                }
                idx = this->store.theme_count();
                t.id = idx + 1;
            } else {
                t = this->store.theme_at(idx);
            }
            this->text.copy_sanitized(t.name, sizeof(t.name), name);
            this->text.copy_sanitized(t.description, sizeof(t.description), desc);
            if (is_new) this->store.add_theme(t);
            else this->store.set_theme(idx, t);
            this->store.library_revision++;
            this->store.save(this->data_dir);
            this->action_result(c, 1, "", ka);
            return;
        }
        if (strcmp(op, "label") == 0 || strcmp(op, "unlabel") == 0 ||
            strcmp(op, "confirm") == 0 || strcmp(op, "reject") == 0 ||
            strcmp(op, "region_add") == 0) {
            this->respond_error(c, 422, "Subject recognition is not available in this build", ka);
            return;
        }
        if (strcmp(op, "theme_review") == 0 || strcmp(op, "photo_theme") == 0) {
            this->action_result(c, 1, "", ka);
            return;
        }
        this->respond_error(c, 422, "Unknown catalog operation", ka);
    }

    /* ------------------------------ Schedule Pull protocol ------------------------------ */

    void no_frame(Conn *c, int ka) {
        this->respond_error(c, 401, "Frame request not accepted", ka);
    }

    void handle_pull(Conn *c, const char *query, const char *token, int ka) {
        if (!token || !token[0] || strlen(token) > 512) { this->no_frame(c, ka); return; }
        char device_id[256], pull_id[256], cron_time[64], bat[16];
        device_id[0] = 0; pull_id[0] = 0; cron_time[0] = 0; bat[0] = 0;
        this->net_text.query_get(query, "device_id", device_id, sizeof(device_id));
        this->net_text.query_get(query, "pull_id", pull_id, sizeof(pull_id));
        if (!device_id[0] || strlen(device_id) > 255 || !pull_id[0] || strlen(pull_id) > 255) {
            this->respond_error(c, 400, "Invalid device request", ka);
            return;
        }
        int has_cron = this->net_text.query_get(query, "cron_time", cron_time, sizeof(cron_time));
        int battery = -1;
        if (this->net_text.query_get(query, "battery", bat, sizeof(bat))) {
            battery = atoi(bat);
            if (battery < 0 || battery > 100) battery = -1;
        }
        int fidx = this->store.find_frame_token(token);
        if (fidx < 0) { this->no_frame(c, ka); return; }
        Frame f = this->store.frame_at(fidx);
        if (f.device_id[0] && strcmp(f.device_id, device_id) != 0) { this->no_frame(c, ka); return; }
        long now = this->clock.now_epoch();
        char now_str[32];
        this->clock.stamp_epoch(now, now_str, sizeof(now_str));
        this->text.copy_sanitized(f.device_id, sizeof(f.device_id), device_id);
        this->text.copy_sanitized(f.last_seen, sizeof(f.last_seen), now_str);
        if (battery >= 0) f.battery = battery;
        this->store.set_frame(fidx, f);

        char slot[32];
        int rec = this->store.find_receipt(f.id, pull_id);
        if (rec >= 0) {
            this->text.copy_sanitized(slot, sizeof(slot), this->store.receipt_at(rec).slot);
        } else if (has_cron) {
            long ct = 0;
            if (!this->clock.parse_stamp(cron_time, &ct)) {
                this->respond_error(c, 400, "Invalid device request", ka);
                return;
            }
            this->clock.stamp_epoch(ct, slot, sizeof(slot));
        } else {
            this->text.copy_sanitized(slot, sizeof(slot), f.next_wake);
        }
        int didx = this->store.find_delivery_slot(f.id, slot);
        if (didx < 0) {
            long planned = 0;
            if (!this->clock.parse_stamp(f.next_wake, &planned)) planned = now;
            long at = planned > now ? planned : now;
            this->store.ensure_plans(now);
            Plan pl = this->store.plan_at(fidx);
            /* if the cached plan is for another slot, compute one for this wake */
            if (!pl.valid || strcmp(pl.slot, f.next_wake) != 0) {
                Plan next_plan = this->store.choose_photo(fidx, at);
                pl = next_plan;
                this->store.set_plan(fidx, pl);
            }
            char next_wake[32];
            if (this->store.next_wake_for(f.id, at, next_wake, sizeof(next_wake)) != 0) {
                this->clock.stamp_epoch(at + 86400, next_wake, sizeof(next_wake));
            }
            if (this->store.delivery_count() >= MAX_DELIVERIES) {
                this->respond_error(c, 503, "Frame service temporarily unavailable", ka);
                return;
            }
            Delivery d = Delivery();
            this->text.copy_sanitized(d.frame_id, sizeof(d.frame_id), f.id);
            this->text.copy_sanitized(d.slot, sizeof(d.slot), slot);
            this->text.copy_sanitized(d.pull_id, sizeof(d.pull_id), pull_id);
            if (pl.photo_id[0]) this->text.copy_sanitized(d.photo_id, sizeof(d.photo_id), pl.photo_id);
            this->text.copy_sanitized(d.offered_at, sizeof(d.offered_at), now_str);
            this->text.copy_sanitized(d.next_wake, sizeof(d.next_wake), next_wake);
            d.confirmed = -1;
            if (pl.photo_id[0]) {
                this->text.rand_hex(d.filename, 16);
                size_t l = strlen(d.filename);
                snprintf(d.filename + l, sizeof(d.filename) - l, "_%c.jpg",
                         strcmp(f.orientation, "landscape") == 0 ? 'L' : 'P');
            }
            char exp_str[32];
            this->clock.stamp_epoch(now + 24 * 3600, exp_str, sizeof(exp_str));
            this->text.copy_sanitized(d.expires_at, sizeof(d.expires_at), pl.photo_id[0] ? exp_str : "");
            this->text.copy_sanitized(d.reason, sizeof(d.reason), pl.reason);
            d.width = f.width;
            d.height = f.height;
            this->text.copy_sanitized(d.orientation, sizeof(d.orientation), f.orientation);
            d.immediate = 0;
            d.smart_enhance = f.smart_enhance;
            pl.valid = 0;
            this->store.set_plan(fidx, pl);
            this->text.copy_sanitized(f.next_wake, sizeof(f.next_wake), next_wake);
            this->store.set_frame(fidx, f);
            this->store.add_delivery(d);
            didx = this->store.delivery_count() - 1;
        }
        this->store.add_receipt(f.id, pull_id, slot);
        Delivery d = this->store.delivery_at(didx);
        /* A retry can outlive the original next wake. */
        long nw = 0;
        if (!this->clock.parse_stamp(f.next_wake, &nw) || nw <= now) {
            char next_wake[32];
            if (this->store.next_wake_for(f.id, now, next_wake, sizeof(next_wake)) == 0) {
                this->text.copy_sanitized(f.next_wake, sizeof(f.next_wake), next_wake);
                this->store.set_frame(fidx, f);
            }
            d.next_wake[0] = 0;
            this->text.copy_sanitized(d.next_wake, sizeof(d.next_wake), f.next_wake);
        }
        this->store.set_delivery(didx, d);
        int pi = d.photo_id[0] ? this->store.find_photo(d.photo_id) : -1;
        long exp = 0;
        this->clock.parse_stamp(d.expires_at, &exp);
        int show = d.photo_id[0] && pi >= 0 && this->store.photo_at(pi).available &&
                   !this->store.photo_at(pi).excluded && exp > now && d.filename[0];
        Json j = Json();
        if (show) {
            j.raw("{\"status\":200,\"type\":\"SHOW\",\"message\":\"Household selection\",\"data\":{\"next_cron_time\":");
            j.str(f.next_wake);
            j.raw(",\"image_url\":");
            char url[512];
            snprintf(url, sizeof(url), "%s/eink_images/%s", this->origin, d.filename);
            j.str(url);
            j.raw("}}");
        } else {
            j.raw("{\"status\":204,\"message\":\"Keep the current picture\",\"data\":{\"next_cron_time\":");
            j.str(f.next_wake);
            j.raw("}}");
        }
        this->store.save(this->data_dir);
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    void handle_signal(Conn *c, const char *query, const char *token, int ka) {
        if (!token || !token[0] || strlen(token) > 512) { this->no_frame(c, ka); return; }
        char pull_id[256], suc[16];
        pull_id[0] = 0; suc[0] = 0;
        this->net_text.query_get(query, "pull_id", pull_id, sizeof(pull_id));
        int has_success = this->net_text.query_get(query, "success", suc, sizeof(suc));
        if (!pull_id[0] || !has_success) {
            this->respond_error(c, 400, "Invalid device request", ka);
            return;
        }
        long success = atol(suc);
        if (success > 1 || success < 0) {
            this->respond_error(c, 400, "success must be 0 or 1", ka);
            return;
        }
        int fidx = this->store.find_frame_token(token);
        if (fidx < 0) { this->no_frame(c, ka); return; }
        Frame f = this->store.frame_at(fidx);
        int rec = this->store.find_receipt(f.id, pull_id);
        if (rec < 0) { this->no_frame(c, ka); return; }
        int didx = this->store.find_delivery_slot(f.id, this->store.receipt_at(rec).slot);
        if (didx < 0) { this->no_frame(c, ka); return; }
        Delivery d = this->store.delivery_at(didx);
        if (d.confirmed != 1) d.confirmed = (int)success;
        this->store.set_delivery(didx, d);
        long now = this->clock.now_epoch();
        char now_str[32];
        this->clock.stamp_epoch(now, now_str, sizeof(now_str));
        this->text.copy_sanitized(f.last_seen, sizeof(f.last_seen), now_str);
        this->store.set_frame(fidx, f);
        this->store.invalidate_plans();
        this->store.save(this->data_dir);
        static const char *body = "{\"status\":200,\"message\":\"Feedback recorded\"}";
        this->respond(c, 200, body, (int)strlen(body), ka);
    }

    void handle_eink_image(Conn *c, const char *filename, int ka) {
        if (strlen(filename) != 38 || !(strstr(filename, "_P.jpg") || strstr(filename, "_L.jpg")) ||
            strcmp(filename + 34, ".jpg") != 0 && strcmp(filename + 34, "_P.jpg") != 0) {
            this->respond_error(c, 404, "Image not available", ka);
            return;
        }
        for (int i = 0; i < 32; i++) if (!this->text.is_hex(filename[i])) { this->respond_error(c, 404, "Image not available", ka); return; }
        if (!(strcmp(filename + 32, "_P.jpg") == 0 || strcmp(filename + 32, "_L.jpg") == 0)) {
            this->respond_error(c, 404, "Image not available", ka);
            return;
        }
        int di = this->store.find_delivery_file(filename);
        if (di < 0) { this->respond_error(c, 404, "Image not available", ka); return; }
        Delivery d = this->store.delivery_at(di);
        long exp = 0;
        this->clock.parse_stamp(d.expires_at, &exp);
        int pi = d.photo_id[0] ? this->store.find_photo(d.photo_id) : -1;
        if (!d.photo_id[0] || pi < 0 || !this->store.photo_at(pi).available ||
            this->store.photo_at(pi).excluded || exp <= this->clock.now_epoch()) {
            this->respond_error(c, 404, "Image not available", ka);
            return;
        }
        char path[MAX_PATH];
        this->photo_file_path(this->store.photo_at(pi), path, sizeof(path));
        char ctype[32];
        this->photo_content_type(this->store.photo_at(pi), ctype, sizeof(ctype));
        this->respond_file(c, 200, ctype, path, ka);
    }

    /* ------------------------------ HTTP plumbing ------------------------------ */

    int is_keepalive(const char *req, int reqlen) {
        char hdr[1024];
        int n = reqlen < 1023 ? reqlen : 1023;
        memcpy(hdr, req, (size_t)n);
        hdr[n] = 0;
        const char *eol = strstr(hdr, "\r\n");
        int http10 = 0;
        if (eol) {
            const char *v = strstr(hdr, "HTTP/1.0");
            if (v && v < eol) http10 = 1;
        }
        const char *conn = strstr(hdr, "\r\nConnection:");
        if (conn) {
            if (strncasecmp(conn + 13, " close", 6) == 0) return 0;
            if (strncasecmp(conn + 13, " keep-alive", 11) == 0) return 1;
        }
        return http10 ? 0 : 1;
    }

    int parse_id(const char *p) {
        if (!*p) return -1;
        long v = 0;
        for (; *p; p++) {
            if (!isdigit((unsigned char)*p)) return -1;
            v = v * 10 + (*p - '0');
            if (v > 1000000000L) return -1;
        }
        return (int)v;
    }

    int dispatch(Conn *c, const char *method, int mlen, const char *target, int tlen,
                 int ka, const char *token, const char *body, int blen) {
        char *path = this->arena.strndup(target, (size_t)tlen);
        if (path == nullptr) {
            this->respond_error(c, 500, "request too large for the arena", ka);
            return 1;
        }
        char *query = strchr(path, '?');
        if (query) { *query = 0; query++; }

        int is_get = mlen == 3 && strncmp(method, "GET", 3) == 0;
        int is_post = mlen == 4 && strncmp(method, "POST", 4) == 0;

        /* /eink_* only accept GET (HEAD would consume an offer) */
        if (strncmp(path, "/eink_", 6) == 0 && !is_get) {
            this->respond_error(c, 405, "Canvas requests require GET", ka);
            return 0;
        }
        if (strcmp(path, "/") == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_index(c, ka);
            return 0;
        }
        if (strcmp(path, "/health") == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_health(c, ka);
            return 0;
        }
        if (strcmp(path, "/api/stats") == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_stats(c, ka);
            return 0;
        }
        if (strcmp(path, "/api/bench") == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_bench(c, query, ka);
            return 0;
        }
        if (strcmp(path, "/eink_pull") == 0) {
            this->handle_pull(c, query, token, ka);
            return 0;
        }
        if (strcmp(path, "/eink_signal") == 0) {
            this->handle_signal(c, query, token, ka);
            return 0;
        }
        if (strncmp(path, "/eink_images/", 13) == 0) {
            this->handle_eink_image(c, path + 13, ka);
            return 0;
        }
        if (strcmp(path, "/api/state") == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_state(c, query, ka);
            return 0;
        }
        if (strcmp(path, "/api/updates") == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_updates(c, ka);
            return 0;
        }
        if (strcmp(path, "/api/photos") == 0) {
            if (is_get) { this->handle_photos_get(c, query, ka); return 0; }
            if (is_post) {
                /* uploads are streamed to a temp file before reaching dispatch */
                this->respond_error(c, 400, "Upload body expected", ka);
                return 0;
            }
            this->respond_error(c, 405, "method not allowed", ka);
            return 0;
        }
        if (strncmp(path, "/api/photos/", 12) == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_photo_get(c, path + 12, ka);
            return 0;
        }
        if (strcmp(path, "/api/photo-ids") == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_photo_ids(c, ka);
            return 0;
        }
        if (strncmp(path, "/api/thumb/", 11) == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_thumb(c, path + 11, ka);
            return 0;
        }
        if (strncmp(path, "/api/themes/", 12) == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            int id = this->parse_id(path + 12);
            if (id < 0) { this->respond_error(c, 404, "Theme not found", ka); return 0; }
            this->handle_theme_get(c, id, ka);
            return 0;
        }
        if (strcmp(path, "/api/subjects") == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_subjects(c, ka);
            return 0;
        }
        if (strncmp(path, "/api/subjects/", 14) == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->respond_error(c, 404, "Subject not found", ka);
            return 0;
        }
        if (strcmp(path, "/api/unnamed-subjects") == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_subjects(c, ka);
            return 0;
        }
        if (strcmp(path, "/api/subject-matches") == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_subject_matches(c, ka);
            return 0;
        }
        if (strncmp(path, "/api/frames/", 12) == 0) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            const char *p = path + 12;
            const char *slash = strchr(p, '/');
            if (slash && strcmp(slash, "/snapshot") == 0) {
                this->handle_snapshot(c, ka);
                return 0;
            }
            this->respond_error(c, 404, "not found", ka);
            return 0;
        }
        if (strcmp(path, "/api/action") == 0) {
            if (!is_post) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_action(c, body, blen, ka);
            return 0;
        }
        this->respond_error(c, 404, "not found", ka);
        return 0;
    }

    /* try to process one request; returns 1 if a full request was handled */
    int handle_conn(Conn *c) {
        if (c->upload_fd >= 0) {
            this->continue_upload(c);
            return 1;
        }
        char *hdr_end = nullptr;
        for (int i = 0; i + 3 < c->inlen; i++) {
            if (c->in[i] == '\r' && c->in[i + 1] == '\n' && c->in[i + 2] == '\r' && c->in[i + 3] == '\n') {
                hdr_end = c->in + i;
                break;
            }
        }
        if (hdr_end == nullptr) {
            if (c->inlen >= INBUF - 1) {
                this->respond_error(c, 413, "request headers too large", 0);
                c->closing = 1;
                return 1;
            }
            return 0;
        }
        int head_len = (int)(hdr_end - c->in) + 4;
        int ka = this->is_keepalive(c->in, head_len);
        char head[INBUF];
        memcpy(head, c->in, (size_t)head_len);
        head[head_len] = 0;
        /* carry raw pointer for header extraction before parsing */
        char *line_end = strstr(head, "\r\n");
        if (!line_end) { this->respond_error(c, 400, "malformed request line", 0); c->closing = 1; return 1; }
        *line_end = 0;
        char *sp1 = strchr(head, ' ');
        char *sp2 = sp1 ? strchr(sp1 + 1, ' ') : nullptr;
        if (!sp1 || !sp2) {
            this->respond_error(c, 400, "malformed request line", 0);
            c->closing = 1;
            return 1;
        }
        *sp1 = 0;
        *sp2 = 0;
        char method[16];
        char target[1024];
        this->text.copy_sanitized(method, sizeof(method), head);
        this->text.copy_sanitized(target, sizeof(target), sp1 + 1);
        *line_end = '\r'; /* restore so header lookup scans from the original bytes */
        char token[512];
        token[0] = 0;
        this->net_text.head_get_header(head, head_len, "x-access-token", token, sizeof(token));
        char photo_name[256];
        photo_name[0] = 0;
        this->net_text.head_get_header(head, head_len, "x-photo-name", photo_name, sizeof(photo_name));
        /* content length (case-insensitive) */
        long content_len = 0;
        {
            char clbuf[32];
            if (this->net_text.head_get_header(head, head_len, "content-length", clbuf, sizeof(clbuf))) content_len = atol(clbuf);
        }
        if (content_len < 0) content_len = 0;
        if (content_len > MAX_UPLOAD) {
            this->respond_error(c, 413, "Couldn't read file (256 MiB max).", 0);
            c->closing = 1;
            return 1;
        }
        int is_photo_upload = strcmp(method, "POST") == 0 && strcmp(target, "/api/photos") == 0;
        if (is_photo_upload) {
            char tmp[MAX_PATH];
            snprintf(tmp, sizeof(tmp), "%s/upload.tmp.%d.%d", this->data_dir, (int)getpid(), c->slot);
            int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd < 0) {
                this->respond_error(c, 500, "Could not import photo", ka);
                c->closing = 1;
                return 1;
            }
            long have = 0;
            long avail = c->inlen - head_len;
            long take = avail < content_len ? avail : content_len;
            if (take > 0) {
                ssize_t w = write(fd, c->in + head_len, (size_t)take);
                if (w > 0) have = w;
            }
            int consumed = head_len + (int)take;
            memmove(c->in, c->in + consumed, (size_t)(c->inlen - consumed));
            c->inlen -= consumed;
            if (have >= content_len) {
                close(fd);
                this->arena.begin_request();
                this->requests++;
                this->handle_upload(c, tmp, photo_name, ka);
            } else {
                c->upload_fd = fd;
                c->upload_len = content_len;
                c->upload_have = have;
                c->upload_ka = ka;
                this->text.copy_sanitized(c->upload_tmp, sizeof(c->upload_tmp), tmp);
                this->text.copy_sanitized(c->upload_name, sizeof(c->upload_name), photo_name);
            }
            return 1;
        }
        if (content_len > INBUF - head_len - 1) {
            this->respond_error(c, 413, "request body too large", 0);
            c->closing = 1;
            return 1;
        }
        if (c->inlen < head_len + content_len) return 0; /* wait for the body */
        this->arena.begin_request();
        this->requests++;
        this->dispatch(c, method, (int)strlen(method), target, (int)strlen(target), ka,
                       token, c->in + head_len, (int)content_len);
        int consumed = head_len + (int)content_len;
        memmove(c->in, c->in + consumed, (size_t)(c->inlen - consumed));
        c->inlen -= consumed;
        if (c->closing) c->inlen = 0;
        return 1;
    }

    void drop(void) {
        this->arena.drop();
    }
};

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

class Options {
    int port;
    char host[256];
    size_t arena_cap;
    int verbose;
    char data_dir[MAX_PATH];
    char origin[320];

    Options(void) {
        this->port = 0;
        snprintf(this->host, sizeof(this->host), "%s", "127.0.0.1");
        this->arena_cap = 262144;
        this->verbose = 0;
        snprintf(this->data_dir, sizeof(this->data_dir), "%s", "stillroom-data");
        this->origin[0] = 0;
    }

    void print_usage(void) {
        printf(
            "stillroom — Stillroom photo scheduler backend (C+)\n"
            "\n"
            "usage: stillroom <port> [--host=127.0.0.1] [--arena=262144] [--data=DIR]\n"
            "                 [--origin=http://127.0.0.1:<port>] [--verbose]\n"
            "\n"
            "routes:\n"
            "  GET  /                          route index\n"
            "  GET  /health                    {\"status\":\"ok\"}\n"
            "  GET  /api/state                 dashboard state (photos, frames, previews)\n"
            "  GET  /api/photos                photo page; POST /api/photos uploads\n"
            "  POST /api/action                frame_add, frame_update, settings, rules...\n"
            "  GET  /eink_pull                 Schedule Pull (x-access-token header)\n"
            "  GET  /eink_signal               display success/failure\n"
            "  GET  /eink_images/<filename>    offered JPEG\n"
            "  GET  /api/bench?n=100000        integer benchmark\n"
            "  GET  /api/stats                 counters + request-arena usage\n");
    }

    /* returns -1 to keep running, or an exit code */
    int parse(int argc, char **argv) {
        int seen = 0;
        char **ap = argv;
        while (*ap) {
            const char *a = *ap;
            if (seen > 0) {
                if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) { this->print_usage(); return 0; }
                else if (strcmp(a, "--version") == 0) { printf("stillroom 0.2.0\n"); return 0; }
                else if (strncmp(a, "--host=", 7) == 0) snprintf(this->host, sizeof(this->host), "%s", a + 7);
                else if (strncmp(a, "--arena=", 8) == 0) this->arena_cap = (size_t)atol(a + 8);
                else if (strncmp(a, "--data=", 7) == 0) snprintf(this->data_dir, sizeof(this->data_dir), "%s", a + 7);
                else if (strncmp(a, "--origin=", 9) == 0) snprintf(this->origin, sizeof(this->origin), "%s", a + 9);
                else if (strcmp(a, "--verbose") == 0) this->verbose = 1;
                else if (a[0] == '-') { fprintf(stderr, "stillroom: unknown option '%s'\n", a); return 2; }
                else if (!this->port) this->port = atoi(a);
                else { fprintf(stderr, "stillroom: unexpected argument '%s'\n", a); return 2; }
            }
            seen++;
            ap++;
        }
        (void)argc;
        if (this->port <= 0 || this->port > 65535) { this->print_usage(); return 2; }
        if (this->arena_cap < 4096) this->arena_cap = 4096;
        return -1;
    }
};

class Server {
    Conn conns[MAX_CONNS];
    int nconns;
    int lfd;
    int verbose;

    void init(void) {
        this->nconns = 0;
        this->lfd = -1;
        this->verbose = 0;
    }

    int listen_on(const char *host, int port, int verbose) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) { perror("socket"); return 1; }
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)port);
        if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) { fprintf(stderr, "stillroom: bad host %s\n", host); close(fd); return 1; }
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            fprintf(stderr, "stillroom: cannot bind %s:%d: %s\n", host, port, strerror(errno));
            close(fd);
            return 1;
        }
        if (listen(fd, 64) != 0) { perror("listen"); close(fd); return 1; }
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        this->lfd = fd;
        this->verbose = verbose;
        return 0;
    }

    void accept_clients(void) {
        for (;;) {
            int cfd = accept(this->lfd, nullptr, nullptr);
            if (cfd < 0) break;
            if (this->nconns >= MAX_CONNS) { close(cfd); continue; }
            int slot = this->nconns;
            Conn *c = &this->conns[this->nconns++];
            c->open(cfd, slot);
            if (this->verbose) fprintf(stderr, "stillroom: accept fd=%d slot=%d\n", cfd, this->nconns - 1);
            fcntl(cfd, F_SETFL, fcntl(cfd, F_GETFL, 0) | O_NONBLOCK);
        }
    }

    void serve(Stillroom *srv) {
        struct pollfd fds[MAX_CONNS + 1];
        while (!g_stop) {
            int nfds = 1;
            fds[0].fd = this->lfd;
            fds[0].events = POLLIN;
            fds[0].revents = 0;
            for (int i = 0; i < this->nconns; i++) {
                this->conns[i].rev = 0;
                fds[i + 1].fd = this->conns[i].fd;
                short ev = POLLIN;
                if (this->conns[i].outpos < this->conns[i].outlen || this->conns[i].file_fd >= 0) ev |= POLLOUT;
                fds[i + 1].events = ev;
                fds[i + 1].revents = 0;
                nfds++;
            }
            int pr = poll(fds, (nfds_t)nfds, 1000);
            if (pr < 0 && errno != EINTR) break;
            for (int i = 0; i < this->nconns; i++) this->conns[i].rev = fds[i + 1].revents;

            if (fds[0].revents & POLLIN) this->accept_clients();
            for (int i = 0; i < this->nconns; i++) {
                Conn *c = &this->conns[i];
                int rev = c->rev;
                if (rev == 0) continue;
                if (rev & POLLOUT) {
                    while (c->outpos < c->outlen) {
                        int n = (int)send(c->fd, c->out + c->outpos, (size_t)(c->outlen - c->outpos), 0);
                        if (n > 0) c->outpos += n;
                        else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
                        else { c->closing = 1; break; }
                    }
                    if (c->file_fd >= 0 && c->outpos >= c->outlen) srv->pump_file(c);
                    if (c->file_fd < 0 && c->outpos >= c->outlen) { c->outpos = 0; c->outlen = 0; }
                }
                if (rev & (POLLIN | POLLHUP | POLLERR)) {
                    for (;;) {
                        if (c->inlen >= INBUF - 1) break;
                        ssize_t got = recv(c->fd, c->in + c->inlen, (size_t)(INBUF - 1 - c->inlen), 0);
                        if (got <= 0) {
                            if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
                            c->closing = 1;
                            break;
                        }
                        c->inlen += (int)got;
                        c->in[c->inlen] = 0;
                        while (c->inlen > 0 && !c->closing && c->file_fd < 0) {
                            int before = c->inlen;
                            int handled = srv->handle_conn(c);
                            if (!handled) break;
                            if (c->inlen == before && !c->closing) break;
                            if (this->verbose) fprintf(stderr, "stillroom: request served, %d bytes buffered\n", c->inlen);
                        }
                        if (c->closing) break;
                    }
                    while (c->outpos < c->outlen) {
                        int n = (int)send(c->fd, c->out + c->outpos, (size_t)(c->outlen - c->outpos), 0);
                        if (n > 0) c->outpos += n;
                        else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
                        else { c->closing = 1; break; }
                    }
                    if (c->file_fd < 0 && c->outpos >= c->outlen) { c->outpos = 0; c->outlen = 0; }
                }
                if ((c->closing && c->outpos >= c->outlen && c->file_fd < 0) || (rev & (POLLHUP | POLLERR))) {
                    c->close_files();
                    if (this->verbose) fprintf(stderr, "stillroom: close fd=%d slot=%d nconns=%d\n", c->fd, i, this->nconns);
                    shutdown(c->fd, SHUT_RDWR);
                    close(c->fd);
                    if (this->nconns > 1) {
                        this->conns[i] = this->conns[this->nconns - 1];
                        this->nconns--;
                        i--;
                    } else {
                        this->nconns = 0;
                    }
                }
            }
        }
    }

    void finish(void) {
        for (int i = 0; i < this->nconns; i++) close(this->conns[i].fd);
        if (this->lfd >= 0) close(this->lfd);
        this->lfd = -1;
    }
};

static Server g_server;

int main(int argc, char **argv) {
    Options opts = Options();
    int rc = opts.parse(argc, argv);
    if (rc >= 0) return rc;

    Stillroom srv = Stillroom(opts.port, opts.arena_cap, opts.verbose, opts.data_dir, opts.origin);
    if (!srv.arena_ready()) {
        fprintf(stderr, "stillroom: cannot allocate arena\n");
        return 2;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    g_server.init();
    int lrc = g_server.listen_on(opts.host, opts.port, opts.verbose);
    if (lrc != 0) return lrc;

    printf("stillroom listening on http://%s:%d  arena=%zu bytes\n", opts.host, opts.port, opts.arena_cap);
    fflush(stdout);

    g_server.serve(&srv);
    g_server.finish();
    printf("stillroom stopped (%ld requests served)\n", srv.request_count());
    srv.drop();
    return 0;
}
