/* cobs — screen recorder and RTMP broadcaster (Modern C+ CLI).
 *
 *   cobs record   capture the screen (or a window/region) to an H.264 MP4
 *   cobs stream   capture and publish live over RTMP
 *   cobs list     enumerate displays and capturable windows
 *   cobs inspect  parse and verify an MP4 produced by cobs
 *   cobs gui      open the SDL3 control panel
 *   cobs --selftest
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "cplus/cplus.h"
#include <signal.h>
#include <time.h>
#include <unistd.h>

#include "bridge.h"
#include "mp4.hp"
#include "rtmp.hp"
#include "recorder.hp"

#define COBS_VERSION "1.0.0"

extern int cobs_gui_main(int argc, char **argv);

/* exit codes */
#define EX_OK 0
#define EX_USAGE 1
#define EX_IO 2
#define EX_CAPTURE 3
#define EX_ENCODE 4
#define EX_NET 5
#define EX_SELFTEST 6

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static const char *QUALITY_NAMES[4] = { "low", "medium", "high", "ultra" };
static const double QUALITY_BPP[4] = { 0.015, 0.035, 0.060, 0.100 };

static void print_usage(FILE *out) {
    fprintf(out,
        "cobs %s - screen recorder and RTMP broadcaster, written in C+\n"
        "\n"
        "Usage:\n"
        "  cobs record [options] -o <out.mp4>          record the screen to an MP4\n"
        "  cobs stream [options] --url <rtmp-url>      capture and publish over RTMP\n"
        "  cobs list [displays|windows] [--json]       list capture sources\n"
        "  cobs inspect <file.mp4> [--json]            parse and verify an MP4\n"
        "  cobs gui                                    open the SDL3 control panel\n"
        "  cobs --selftest [--json]                    run internal checks\n"
        "  cobs --version | --help\n"
        "\n"
        "Capture options (record and stream):\n"
        "  -d, --display <id|index>    display to capture (default: main display)\n"
        "      --window <id|text>      capture one window by CGWindowID or title/app text\n"
        "      --region <x,y,w,h>      crop the display, in display points (top-left origin)\n"
        "      --exclude-self          leave cobs' own windows out of display capture\n"
        "      --fps <n>               frames per second, 1..120 (default 30)\n"
        "  -q, --quality <name>        low | medium | high | ultra (default high)\n"
        "  -b, --bitrate <rate>        video bitrate, e.g. 4000k or 6M (overrides quality)\n"
        "      --keyint <frames>       keyframe interval in frames (default 2 seconds)\n"
        "      --max-width <px>        downscale output so width <= px (default 1920)\n"
        "      --profile <name>        main | high (default high)\n"
        "      --no-cursor             hide the mouse pointer\n"
        "  -t, --duration <seconds>    stop after N seconds\n"
        "  -n, --frames <n>            stop after N encoded frames\n"
        "      --json                  print a JSON result summary on stdout\n"
        "      --quiet                 suppress progress output on stderr\n"
        "\n"
        "Record options:\n"
        "  -o, --output <path>         output MP4 file (required)\n"
        "      --faststart             place the moov atom before mdat (progressive)\n"
        "  -f, --overwrite             replace an existing output file\n"
        "\n"
        "Stream options:\n"
        "  -u, --url <rtmp://host[:port]/app>   RTMP application URL (required)\n"
        "  -k, --key <stream-name>              stream key or name (default live)\n"
        "\n"
        "Exit codes: 0 ok, 1 usage, 2 file/mux, 3 capture/permission, 4 encoder,\n"
        "            5 network, 6 selftest failure.\n",
        COBS_VERSION);
}

/* ------------------------------------------------------------------ */
/* small parsing helpers                                               */
/* ------------------------------------------------------------------ */

static int opt_match(const char *arg, const char *name, CPLUS_NULLABLE const char **inline_val) {
    size_t n = strlen(name);
    if (strcmp(arg, name) == 0) {
        *inline_val = NULL;
        return 1;
    }
    if (strncmp(arg, name, n) == 0 && arg[n] == '=') {
        *inline_val = arg + n + 1;
        return 1;
    }
    return 0;
}

static int parse_i64(CPLUS_NULLABLE const char *s, int64_t *out) {
    if (s == NULL || s[0] == '\0') return 0;
    CPLUS_NULLABLE char *end = NULL;
    long long v = strtoll(s, &end, 10);
    if (end == s || *end != '\0') return 0;
    *out = (int64_t)v;
    return 1;
}

static int parse_double(CPLUS_NULLABLE const char *s, double *out) {
    if (s == NULL || s[0] == '\0') return 0;
    CPLUS_NULLABLE char *end = NULL;
    double v = strtod(s, &end);
    if (end == s || *end != '\0') return 0;
    *out = v;
    return 1;
}

/* Accepts bytes, or a k/m/g suffix (decimal, 1000-based). */
static int parse_rate(CPLUS_NULLABLE const char *s, int64_t *out) {
    if (s == NULL || s[0] == '\0') return 0;
    CPLUS_NULLABLE char *end = NULL;
    double v = strtod(s, &end);
    if (end == s) return 0;
    double mult = 1.0;
    if (*end != '\0') {
        char c = *end;
        if (c == 'k' || c == 'K') mult = 1000.0;
        else if (c == 'm' || c == 'M') mult = 1000000.0;
        else if (c == 'g' || c == 'G') mult = 1000000000.0;
        else return 0;
        end++;
        if (*end != '\0') return 0;
    }
    double r = v * mult;
    if (r < 0 || r > 1e12) return 0;
    *out = (int64_t)(r + 0.5);
    return 1;
}

/* ------------------------------------------------------------------ */
/* capture arguments                                                   */
/* ------------------------------------------------------------------ */

typedef struct {
    int fps;
    int quality;
    int64_t bitrate;
    int keyint;
    int max_width;
    int cursor;
    int profile;
    int has_display;
    int64_t display_spec;
    int has_window;
    char window_query[256];
    int has_region;
    int rx;
    int ry;
    int rw;
    int rh;
    double duration;
    int64_t frame_limit;
    char output[1024];
    int faststart;
    int overwrite;
    int quiet;
    int json;
    char url[512];
    char key[256];
    int exclude_self;
} CaptureArgs;

static void capture_args_defaults(CaptureArgs *a) {
    memset(a, 0, sizeof(*a));
    a->fps = 30;
    a->quality = 2;
    a->keyint = 0;
    a->max_width = 1920;
    a->cursor = 1;
    a->profile = 1;
    snprintf(a->key, sizeof(a->key), "live");
}

static int parse_rgb_region(const char *s, CaptureArgs *a) {
    int vals[4];
    int idx = 0;
    const char *p = s;
    while (idx < 4) {
        CPLUS_NULLABLE char *end = NULL;
        long v = strtol(p, &end, 10);
        if (end == p) return 0;
        vals[idx] = (int)v;
        idx++;
        if (idx < 4) {
            if (*end != ',') return 0;
            p = end + 1;
        } else {
            if (*end != '\0') return 0;
        }
    }
    a->has_region = 1;
    a->rx = vals[0];
    a->ry = vals[1];
    a->rw = vals[2];
    a->rh = vals[3];
    return 1;
}

/* Returns 0 on success, 1 on a usage error (message in err). */
static int parse_capture_args(int argc, char **argv, int for_stream, CaptureArgs *a, char *err, size_t errcap) {
    capture_args_defaults(a);
    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i];
        CPLUS_NULLABLE const char *iv = NULL;
        CPLUS_NULLABLE const char *val = NULL;
#define TAKE_VAL()                                                                   \
        do {                                                                         \
            if (iv != NULL) val = iv;                                                \
            else if (i + 1 < argc) val = argv[++i];                                  \
            else {                                                                   \
                snprintf(err, errcap, "option %s needs a value", arg);               \
                return 1;                                                            \
            }                                                                        \
            if (val == NULL) {                                                       \
                snprintf(err, errcap, "option %s needs a value", arg);               \
                return 1;                                                            \
            }                                                                        \
        } while (0)

        if (opt_match(arg, "--fps", &iv)) {
            TAKE_VAL();
            int64_t v = 0;
            if (!parse_i64(val, &v) || v < 1 || v > 120) {
                snprintf(err, errcap, "--fps must be an integer from 1 to 120 (got '%s')", val);
                return 1;
            }
            a->fps = (int)v;
        } else if (opt_match(arg, "--quality", &iv) || opt_match(arg, "-q", &iv)) {
            TAKE_VAL();
            int found = -1;
            for (int k = 0; k < 4; k++) {
                if (strcmp(val, QUALITY_NAMES[k]) == 0) found = k;
            }
            if (found < 0) {
                snprintf(err, errcap, "--quality must be low, medium, high or ultra (got '%s')", val);
                return 1;
            }
            a->quality = found;
        } else if (opt_match(arg, "--bitrate", &iv) || opt_match(arg, "-b", &iv)) {
            TAKE_VAL();
            int64_t v = 0;
            if (!parse_rate(val, &v) || v < 50000 || v > 200000000) {
                snprintf(err, errcap, "--bitrate must be 50k..200M (got '%s')", val);
                return 1;
            }
            a->bitrate = v;
        } else if (opt_match(arg, "--keyint", &iv)) {
            TAKE_VAL();
            int64_t v = 0;
            if (!parse_i64(val, &v) || v < 1 || v > 3600) {
                snprintf(err, errcap, "--keyint must be 1..3600 frames (got '%s')", val);
                return 1;
            }
            a->keyint = (int)v;
        } else if (opt_match(arg, "--max-width", &iv)) {
            TAKE_VAL();
            int64_t v = 0;
            if (!parse_i64(val, &v) || (v != 0 && (v < 64 || v > 8192))) {
                snprintf(err, errcap, "--max-width must be 0 (native) or 64..8192 (got '%s')", val);
                return 1;
            }
            a->max_width = (int)v;
        } else if (opt_match(arg, "--profile", &iv)) {
            TAKE_VAL();
            if (strcmp(val, "main") == 0) a->profile = 0;
            else if (strcmp(val, "high") == 0) a->profile = 1;
            else {
                snprintf(err, errcap, "--profile must be main or high (got '%s')", val);
                return 1;
            }
        } else if (opt_match(arg, "--display", &iv) || opt_match(arg, "-d", &iv)) {
            TAKE_VAL();
            int64_t v = 0;
            if (!parse_i64(val, &v) || v < 0 || v > 1000000) {
                snprintf(err, errcap, "--display must be a display id or index (got '%s')", val);
                return 1;
            }
            a->has_display = 1;
            a->display_spec = v;
        } else if (opt_match(arg, "--window", &iv)) {
            TAKE_VAL();
            if (val[0] == '\0') {
                snprintf(err, errcap, "--window needs an id or title text");
                return 1;
            }
            snprintf(a->window_query, sizeof(a->window_query), "%s", val);
            a->has_window = 1;
        } else if (opt_match(arg, "--region", &iv)) {
            TAKE_VAL();
            if (strcmp(val, "full") == 0) {
                a->has_region = 0;
            } else if (!parse_rgb_region(val, a)) {
                snprintf(err, errcap, "--region must be x,y,w,h in display points (got '%s')", val);
                return 1;
            }
        } else if (opt_match(arg, "--exclude-self", &iv)) {
            a->exclude_self = 1;
        } else if (opt_match(arg, "--no-cursor", &iv)) {
            a->cursor = 0;
        } else if (opt_match(arg, "--cursor", &iv)) {
            a->cursor = 1;
        } else if (opt_match(arg, "--duration", &iv) || opt_match(arg, "-t", &iv)) {
            TAKE_VAL();
            double v = 0;
            if (!parse_double(val, &v) || v <= 0 || v > 86400) {
                snprintf(err, errcap, "--duration must be a positive number of seconds (got '%s')", val);
                return 1;
            }
            a->duration = v;
        } else if (opt_match(arg, "--frames", &iv) || opt_match(arg, "-n", &iv)) {
            TAKE_VAL();
            int64_t v = 0;
            if (!parse_i64(val, &v) || v < 1 || v > 100000000) {
                snprintf(err, errcap, "--frames must be a positive integer (got '%s')", val);
                return 1;
            }
            a->frame_limit = v;
        } else if (opt_match(arg, "--json", &iv)) {
            a->json = 1;
        } else if (opt_match(arg, "--quiet", &iv)) {
            a->quiet = 1;
        } else if (!for_stream && (opt_match(arg, "--output", &iv) || opt_match(arg, "-o", &iv))) {
            TAKE_VAL();
            snprintf(a->output, sizeof(a->output), "%s", val);
        } else if (!for_stream && opt_match(arg, "--faststart", &iv)) {
            a->faststart = 1;
        } else if (!for_stream && (opt_match(arg, "--overwrite", &iv) || opt_match(arg, "-f", &iv))) {
            a->overwrite = 1;
        } else if (for_stream && (opt_match(arg, "--url", &iv) || opt_match(arg, "-u", &iv))) {
            TAKE_VAL();
            snprintf(a->url, sizeof(a->url), "%s", val);
        } else if (for_stream && (opt_match(arg, "--key", &iv) || opt_match(arg, "-k", &iv))) {
            TAKE_VAL();
            snprintf(a->key, sizeof(a->key), "%s", val);
        } else {
            snprintf(err, errcap, "unknown option '%s'", arg);
            return 1;
        }
#undef TAKE_VAL
    }
    if (for_stream) {
        if (a->url[0] == '\0') {
            snprintf(err, errcap, "stream needs --url rtmp://host[:port]/app");
            return 1;
        }
    } else {
        if (a->output[0] == '\0') {
            snprintf(err, errcap, "record needs -o <out.mp4>");
            return 1;
        }
    }
    if (a->has_window && a->has_region) {
        snprintf(err, errcap, "--region cannot be combined with --window (capture the whole window)");
        return 1;
    }
    return 0;
}

static int even_up(int v) {
    return (v + 1) & ~1;
}

static int fail_json(int json, int code, const char *msg) {
    if (json) {
        printf("{\"ok\":false,\"exit\":%d,\"error\":\"%s\"}\n", code, msg);
    }
    fprintf(stderr, "cobs: error: %s\n", msg);
    return code;
}

/* ------------------------------------------------------------------ */
/* tiny JSON field reader (for `list` tables)                          */
/* ------------------------------------------------------------------ */

static int json_find_key(const char *obj, const char *key, CPLUS_NULLABLE const char **val_out) {
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    CPLUS_NULLABLE const char *p = strstr(obj, pat);
    if (p == NULL) return 0;
    p += strlen(pat);
    while (*p == ' ') p++;
    *val_out = p;
    return 1;
}

static int json_str(const char *obj, const char *key, char *out, size_t cap) {
    CPLUS_NULLABLE const char *v = NULL;
    int found = json_find_key(obj, key, &v);
    if (!found) {
        if (cap > 0) out[0] = '\0';
        return 0;
    }
    if (v == NULL) {
        if (cap > 0) out[0] = '\0';
        return 0;
    }
    if (*v != '"') {
        if (cap > 0) out[0] = '\0';
        return 0;
    }
    v++;
    size_t o = 0;
    while (*v != '\0' && *v != '"') {
        char c = *v;
        if (c == '\\' && v[1] != '\0') {
            v++;
            if (*v == 'n') c = '\n';
            else if (*v == 't') c = '\t';
            else c = *v;
        }
        if (o + 1 < cap) out[o++] = c;
        v++;
    }
    if (cap > 0) out[o] = '\0';
    return 1;
}

static int json_num(const char *obj, const char *key, long long *out) {
    CPLUS_NULLABLE const char *v = NULL;
    int found = json_find_key(obj, key, &v);
    if (!found) return 0;
    if (v == NULL) return 0;
    if (*v == '"') v++;
    CPLUS_NULLABLE char *end = NULL;
    long long n = strtoll(v, &end, 10);
    if (end == v) return 0;
    *out = n;
    return 1;
}

static int json_bool(const char *obj, const char *key, int *out) {
    CPLUS_NULLABLE const char *v = NULL;
    int found = json_find_key(obj, key, &v);
    if (!found) return 0;
    if (v == NULL) return 0;
    if (strncmp(v, "true", 4) == 0) { *out = 1; return 1; }
    if (strncmp(v, "false", 5) == 0) { *out = 0; return 1; }
    return 0;
}

/* ------------------------------------------------------------------ */
/* list                                                                */
/* ------------------------------------------------------------------ */

static int cmd_list(int argc, char **argv) {
    int json = 0;
    int windows = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) json = 1;
        else if (strcmp(argv[i], "windows") == 0) windows = 1;
        else if (strcmp(argv[i], "displays") == 0) windows = 0;
        else {
            fprintf(stderr, "cobs: error: unknown list argument '%s'\n", argv[i]);
            return EX_USAGE;
        }
    }
    size_t cap = 262144;
    char *buf = (char *)malloc(cap);
    if (buf == NULL) return EX_IO;
    int n = 0;
    if (windows) n = cobs_list_windows_json(buf, cap, 1);
    else n = cobs_list_displays_json(buf, cap);
    if (n <= 0) {
        free(buf);
        fprintf(stderr, "cobs: error: cannot enumerate capture sources\n");
        return EX_CAPTURE;
    }
    if (strstr(buf, "\"ok\":false") != NULL) {
        char emsg[256];
        json_str(buf, "error", emsg, sizeof(emsg));
        fprintf(stderr, "cobs: error: %s\n", emsg[0] ? emsg : "cannot enumerate capture sources");
        free(buf);
        return EX_CAPTURE;
    }
    if (json) {
        printf("%s\n", buf);
        free(buf);
        return EX_OK;
    }
    CPLUS_NULLABLE const char *arr = strstr(buf, windows ? "\"windows\":[" : "\"displays\":[");
    if (arr == NULL) {
        free(buf);
        return EX_CAPTURE;
    }
    if (windows) {
        printf("%-7s %-18s %-44s %-11s %s\n", "ID", "App", "Title", "Size", "Onscreen");
        const char *p = arr;
        while ((p = strchr(p, '{')) != (const char *)0) {
            CPLUS_NULLABLE const char *e = strchr(p, '}');
            if (e == NULL) break;
            char obj[4096];
            size_t len = (size_t)(e - p + 1);
            if (len >= sizeof(obj)) len = sizeof(obj) - 1;
            memcpy(obj, p, len);
            obj[len] = '\0';
            long long id = 0, w = 0, h = 0;
            char app[128], title[512];
            app[0] = '\0';
            title[0] = '\0';
            if (json_num(obj, "id", &id) && json_num(obj, "width", &w) && json_num(obj, "height", &h)) {
                json_str(obj, "app", app, sizeof(app));
                json_str(obj, "title", title, sizeof(title));
                int on = 0;
                json_bool(obj, "onscreen", &on);
                char sizestr[32];
                snprintf(sizestr, sizeof(sizestr), "%lldx%lld", w, h);
                printf("%-7lld %-18.18s %-44.44s %-11s %s\n", id, app, title[0] ? title : "(untitled)",
                       sizestr, on ? "yes" : "no");
            }
            p = e + 1;
        }
    } else {
        printf("%-4s %-11s %-13s %-6s %-5s %s\n", "ID", "Size", "Points", "Scale", "Main", "Name");
        const char *p = arr;
        while ((p = strchr(p, '{')) != (const char *)0) {
            CPLUS_NULLABLE const char *e = strchr(p, '}');
            if (e == NULL) break;
            char obj[2048];
            size_t len = (size_t)(e - p + 1);
            if (len >= sizeof(obj)) len = sizeof(obj) - 1;
            memcpy(obj, p, len);
            obj[len] = '\0';
            long long id = 0, w = 0, h = 0, pw = 0, ph = 0;
            int main_flag = 0;
            char name[128];
            name[0] = '\0';
            if (json_num(obj, "id", &id) && json_num(obj, "width", &w)) {
                json_num(obj, "height", &h);
                json_num(obj, "points_w", &pw);
                json_num(obj, "points_h", &ph);
                json_bool(obj, "main", &main_flag);
                json_str(obj, "name", name, sizeof(name));
                CPLUS_NULLABLE const char *sc = NULL;
                double scale = 1.0;
                if (json_find_key(obj, "scale", &sc)) {
                    scale = strtod(sc, NULL);
                }
                char sizestr[32];
                char ptstr[32];
                snprintf(sizestr, sizeof(sizestr), "%lldx%lld", w, h);
                snprintf(ptstr, sizeof(ptstr), "%lldx%lld", pw, ph);
                printf("%-4lld %-11s %-13s %-6.2f %-5s %s\n", id, sizestr, ptstr, scale,
                       main_flag ? "yes" : "no", name);
            }
            p = e + 1;
        }
    }
    free(buf);
    return EX_OK;
}

/* ------------------------------------------------------------------ */
/* inspect                                                             */
/* ------------------------------------------------------------------ */

static int cmd_inspect(int argc, char **argv) {
    CPLUS_NULLABLE const char *path = NULL;
    int json = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) json = 1;
        else if (argv[i][0] == '-') {
            fprintf(stderr, "cobs: error: unknown inspect option '%s'\n", argv[i]);
            return EX_USAGE;
        } else if (path == NULL) path = argv[i];
        else {
            fprintf(stderr, "cobs: error: inspect takes one file\n");
            return EX_USAGE;
        }
    }
    if (path == NULL) {
        fprintf(stderr, "cobs: error: inspect needs an MP4 path\n");
        return EX_USAGE;
    }
    CobsMp4Info info;
    char err[256];
    int rc = mp4_inspect(path, &info, err, sizeof(err));
    if (rc != MP4_OK) {
        if (json) printf("{\"ok\":false,\"error\":\"%s\"}\n", err);
        fprintf(stderr, "cobs: error: %s: %s\n", path, err);
        return EX_IO;
    }
    if (json) {
        printf("{\"ok\":%s,\"path\":\"%s\",\"brand\":\"%s\",\"size\":%llu,\"faststart\":%s,"
               "\"codec\":\"%s\",\"profile\":\"%s\",\"level\":%d,\"width\":%d,\"height\":%d,"
               "\"avcc_len_size\":%d,\"sps_len\":%d,\"pps_len\":%d,\"samples\":%d,\"keyframes\":%d,"
               "\"stts_entries\":%d,\"duration_s\":%.6f,\"fps\":%.4f,\"bitrate_bps\":%.0f,"
               "\"sample_bytes\":%llu,\"max_sample\":%u,\"avg_sample\":%u,"
               "\"first_sample_offset\":%llu,\"mdat_offset\":%llu,\"mdat_size\":%llu,"
               "\"validation_ok\":%s,\"validation\":\"%s\"}\n",
               info.validation_ok ? "true" : "false", path, info.major_brand,
               (unsigned long long)info.file_size, info.faststart ? "true" : "false",
               info.codec, info.profile_name, info.level_idc, info.width, info.height,
               info.avcc_len_size, info.sps_len, info.pps_len, info.sample_count, info.key_count,
               info.stts_count, (double)info.duration_us / 1e6, info.fps, info.bitrate_bps,
               (unsigned long long)info.sample_bytes, info.max_sample, info.avg_sample,
               (unsigned long long)info.first_sample_offset, (unsigned long long)info.mdat_offset,
               (unsigned long long)info.mdat_size,
               info.validation_ok ? "true" : "false", info.validation);
    } else {
        printf("%s\n", path);
        printf("  container  MP4 (%s), %.2f MB, faststart: %s\n", info.major_brand,
               (double)info.file_size / 1048576.0, info.faststart ? "yes" : "no");
        printf("  video      H.264 %s@%d.%d, %dx%d, avcC %d-byte lengths, SPS %d B, PPS %d B\n",
               info.profile_name, info.level_idc / 10, info.level_idc % 10, info.width, info.height,
               info.avcc_len_size, info.sps_len, info.pps_len);
        printf("  timeline   %d samples, %.2f fps, %.3f s, %d keyframes (stss), %d stts entries\n",
               info.sample_count, info.fps, (double)info.duration_us / 1e6, info.key_count,
               info.stts_count);
        printf("  samples    avg %u B, max %u B, %llu B payload\n", info.avg_sample, info.max_sample,
               (unsigned long long)info.sample_bytes);
        printf("  bitrate    %.2f Mbps\n", info.bitrate_bps / 1e6);
        printf("  integrity  %s\n", info.validation_ok ? "ok" : info.validation);
    }
    return info.validation_ok ? EX_OK : EX_IO;
}

/* ------------------------------------------------------------------ */
/* record / stream                                                     */
/* ------------------------------------------------------------------ */

typedef struct {
    int exit_code;
    int json;
    uint32_t display_id;
    uint32_t window_id;
    int out_w;
    int out_h;
    int64_t bitrate;
    int keyint;
    int fps;
    int profile;
    int quality;
} CapturePlan;

static int build_capture_plan(CaptureArgs *a, CapturePlan *p, char *err, size_t errcap) {
    memset(p, 0, sizeof(*p));
    p->fps = a->fps;
    p->profile = a->profile;
    p->quality = a->quality;
    int out_w = 0, out_h = 0;

    if (a->has_window) {
        uint32_t wid = 0;
        if (cobs_resolve_window(a->window_query, &wid, err, errcap) != COBS_OK) return 1;
        int pw = 0, ph = 0;
        double scale = 1.0;
        if (cobs_window_info(wid, &pw, &ph, &scale, err, errcap) != COBS_OK) return 1;
        if (pw < 16 || ph < 16) {
            snprintf(err, errcap, "window %u is too small to capture", wid);
            return 1;
        }
        p->window_id = wid;
        out_w = even_up((int)((double)pw * scale));
        out_h = even_up((int)((double)ph * scale));
    } else {
        uint32_t did = 0;
        if (a->has_display) {
            int pw = 0, ph = 0, ptw = 0, pth = 0;
            double scale = 1.0;
            int rc = cobs_display_info((uint32_t)a->display_spec, &pw, &ph, &ptw, &pth, &scale);
            if (rc != COBS_OK) {
                /* fall back to treating the number as a 0-based index */
                if (a->display_spec >= 0 && a->display_spec < 64 &&
                    cobs_list_displays_resolve((int)a->display_spec, &did) == COBS_OK &&
                    cobs_display_info(did, &pw, &ph, &ptw, &pth, &scale) == COBS_OK) {
                    rc = COBS_OK;
                }
            } else {
                did = (uint32_t)a->display_spec;
            }
            if (rc != COBS_OK) {
                snprintf(err, errcap, "display %lld not found (run: cobs list displays)", (long long)a->display_spec);
                return 1;
            }
        } else {
            if (cobs_list_displays_resolve(-1, &did) != COBS_OK) {
                snprintf(err, errcap, "no display available for capture");
                return 1;
            }
        }
        int pw = 0, ph = 0, ptw = 0, pth = 0;
        double scale = 1.0;
        if (cobs_display_info(did, &pw, &ph, &ptw, &pth, &scale) != COBS_OK) {
            snprintf(err, errcap, "cannot query display %u", did);
            return 1;
        }
        p->display_id = did;
        if (a->has_region) {
            if (a->rw < 1 || a->rh < 1) {
                snprintf(err, errcap, "region width and height must be positive");
                return 1;
            }
            if (a->rx < 0 || a->ry < 0 || a->rx + a->rw > ptw + 1 || a->ry + a->rh > pth + 1) {
                snprintf(err, errcap, "region %d,%d,%d,%d is outside the display (%dx%d points)",
                         a->rx, a->ry, a->rw, a->rh, ptw, pth);
                return 1;
            }
            out_w = even_up((int)((double)a->rw * scale));
            out_h = even_up((int)((double)a->rh * scale));
        } else {
            out_w = pw;
            out_h = ph;
        }
    }
    if (a->max_width > 0 && out_w > a->max_width) {
        double factor = (double)a->max_width / (double)out_w;
        out_w = even_up((int)((double)out_w * factor));
        out_h = even_up((int)((double)out_h * factor));
    }
    if (out_w < 16 || out_h < 16) {
        snprintf(err, errcap, "output would be %dx%d, below the 16x16 minimum", out_w, out_h);
        return 1;
    }
    if (out_w > 8192 || out_h > 8192) {
        snprintf(err, errcap, "output would be %dx%d, above the 8192x8192 maximum", out_w, out_h);
        return 1;
    }
    p->out_w = out_w;
    p->out_h = out_h;
    p->keyint = a->keyint > 0 ? a->keyint : a->fps * 2;
    if (a->bitrate > 0) {
        p->bitrate = a->bitrate;
    } else {
        double bpp = QUALITY_BPP[a->quality];
        double b = (double)out_w * (double)out_h * (double)a->fps * bpp;
        if (b < 150000.0) b = 150000.0;
        if (b > 80000000.0) b = 80000000.0;
        p->bitrate = (int64_t)(b / 1000.0 + 0.5) * 1000;
    }
    return 0;
}

static int run_capture(CaptureArgs *a, int for_stream) {
    char err[512];
    err[0] = '\0';
    if (for_stream) {
        char uhost[256], uapp[256], uerr[160];
        int uport = 0;
        if (rtmp_parse_url(a->url, uhost, sizeof(uhost), &uport, uapp, sizeof(uapp), uerr, sizeof(uerr)) != RTMP_OK) {
            return fail_json(a->json, EX_USAGE, uerr);
        }
    }
    CapturePlan plan;
    if (build_capture_plan(a, &plan, err, sizeof(err))) {
        return fail_json(a->json, EX_USAGE, err);
    }

    cobs_capture_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.display_id = plan.display_id;
    opts.window_id = plan.window_id;
    opts.has_region = a->has_region ? 1 : 0;
    opts.rx = a->rx;
    opts.ry = a->ry;
    opts.rw = a->rw;
    opts.rh = a->rh;
    opts.fps = plan.fps;
    opts.bitrate_bps = (int32_t)plan.bitrate;
    opts.keyint = plan.keyint;
    opts.max_width = a->max_width;
    opts.cursor = a->cursor;
    opts.profile = plan.profile;
    opts.exclude_window = 0;

    if (!a->quiet) {
        if (plan.window_id != 0) {
            fprintf(stderr, "cobs: window %u -> %dx%d @ %d fps, H.264 %s, %.2f Mbps, keyint %d\n",
                    plan.window_id, plan.out_w, plan.out_h, plan.fps,
                    plan.profile ? "High" : "Main", (double)plan.bitrate / 1e6, plan.keyint);
        } else {
            fprintf(stderr, "cobs: display %u%s -> %dx%d @ %d fps, H.264 %s, %.2f Mbps, keyint %d\n",
                    plan.display_id, a->has_region ? " (region)" : "", plan.out_w, plan.out_h, plan.fps,
                    plan.profile ? "High" : "Main", (double)plan.bitrate / 1e6, plan.keyint);
        }
    }

    if (getenv("COBS_FORCE_NO_PERMISSION") != NULL || !cobs_platform_preflight()) {
        return fail_json(a->json, EX_CAPTURE,
            "Screen Recording permission is not granted (System Settings > Privacy & Security > Screen Recording)");
    }

    CobsRecorder rec;
    memset(&rec, 0, sizeof(rec));
    int rrc = 0;
    if (for_stream) {
        rrc = rec_open_stream(&rec, a->url, a->key, plan.out_w, plan.out_h, plan.fps, err, sizeof(err));
        if (rrc != RTMP_OK) {
            return fail_json(a->json, EX_NET, err[0] ? err : "cannot publish to the RTMP server");
        }
    } else {
        rrc = rec_open_file(&rec, a->output, a->faststart, a->overwrite, plan.out_w, plan.out_h,
                            plan.fps, err, sizeof(err));
        if (rrc != MP4_OK) {
            return fail_json(a->json, rrc == MP4_ERR_EXISTS ? EX_IO : EX_IO,
                             err[0] ? err : "cannot open the output file");
        }
    }

    /* If cobs is running as the GUI itself, exclude its own window. */
    if (a->exclude_self) {
        opts.exclude_window = 0;
    }

    int crc = cobs_capture_start(&opts, rec_on_sample, &rec, err, sizeof(err));
    if (crc != COBS_OK) {
        rec_close(&rec, err, sizeof(err));
        if (crc == COBS_ERR_PERMISSION) {
            return fail_json(a->json, EX_CAPTURE,
                "Screen Recording permission is not granted (System Settings > Privacy & Security > Screen Recording)");
        }
        if (crc == COBS_ERR_USAGE) return fail_json(a->json, EX_USAGE, err);
        if (crc == COBS_ERR_ENCODE) return fail_json(a->json, EX_ENCODE, err);
        return fail_json(a->json, EX_CAPTURE, err[0] ? err : "capture failed to start");
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    double t0 = now_s();
    double max_wall = 0.0;
    if (a->duration > 0) max_wall = a->duration + 12.0;
    if (a->frame_limit > 0) {
        double est = (double)a->frame_limit / (double)plan.fps + 12.0;
        if (max_wall == 0.0 || est < max_wall) max_wall = est;
    }
    double last_progress = 0.0;
    int timed_out = 0;
    for (;;) {
        cobs_capture_stats st;
        cobs_capture_get_stats(&st);
        double wall = now_s() - t0;
        if (g_stop) break;
        if (a->duration > 0 && wall >= a->duration) break;
        if (a->frame_limit > 0 && st.frames_encoded >= a->frame_limit) break;
        if (rec.failed) break;
        if (max_wall > 0.0 && wall > max_wall) {
            timed_out = 1;
            break;
        }
        if (!a->quiet && wall - last_progress >= 0.5) {
            last_progress = wall;
            double mbps = wall > 0.05 ? (double)st.bytes_encoded * 8.0 / wall / 1e6 : 0.0;
            fprintf(stderr, "\r\033[K[cobs] %5.1fs  %4lld frames  %6.2f MB  %5.2f Mbps  %d dropped",
                    wall, (long long)st.frames_encoded, (double)st.bytes_encoded / 1e6, mbps,
                    (int)st.frames_dropped);
            fflush(stderr);
        }
        usleep(10000);
    }
    cobs_capture_stats st;
    cobs_capture_get_stats(&st);
    cobs_capture_stop();
    double wall_total = now_s() - t0;
    if (!a->quiet && !a->json) {
        fprintf(stderr, "\r\033[K");
        fflush(stderr);
    }

    char close_err[256];
    close_err[0] = '\0';
    int frc = rec_close(&rec, close_err, sizeof(close_err));
    if (rec.failed) {
        return fail_json(a->json, for_stream ? EX_NET : EX_ENCODE,
                         rec.last_err[0] ? rec.last_err : "recording failed");
    }
    if (timed_out && st.frames_encoded == 0) {
        return fail_json(a->json, EX_CAPTURE, "timed out waiting for captured frames");
    }
    if (!for_stream && frc != MP4_OK) {
        return fail_json(a->json, EX_IO, close_err[0] ? close_err : "failed to finalize the MP4");
    }

    int64_t frames = rec.frames;
    int64_t keys = rec.keyframes;
    int64_t media_bytes = rec.bytes;
    double media_s = rec_elapsed_s(&rec);
    if (frames > 0 && media_s <= 0.0) media_s = (double)frames / (double)plan.fps;
    double bitrate = media_s > 0 ? (double)media_bytes * 8.0 / media_s : 0.0;

    if (a->json) {
        if (for_stream) {
            printf("{\"ok\":true,\"mode\":\"stream\",\"url\":\"%s\",\"key\":\"%s\",\"width\":%d,"
                   "\"height\":%d,\"fps\":%d,\"frames\":%lld,\"keyframes\":%lld,\"bytes\":%lld,"
                   "\"duration_s\":%.3f,\"bitrate_bps\":%.0f,\"target_bitrate_bps\":%lld,\"elapsed_s\":%.3f,"
                   "\"captured\":%lld,\"dropped\":%lld,\"timed_out\":%s}\n",
                   a->url, a->key, plan.out_w, plan.out_h, plan.fps, (long long)frames,
                   (long long)keys, (long long)media_bytes, media_s, bitrate, (long long)plan.bitrate,
                   wall_total, (long long)st.frames_captured, (long long)st.frames_dropped,
                   timed_out ? "true" : "false");
        } else {
            printf("{\"ok\":true,\"mode\":\"record\",\"output\":\"%s\",\"width\":%d,\"height\":%d,"
                   "\"fps\":%d,\"frames\":%lld,\"keyframes\":%lld,\"bytes\":%lld,\"duration_s\":%.3f,"
                   "\"bitrate_bps\":%.0f,\"target_bitrate_bps\":%lld,\"captured\":%lld,\"dropped\":%lld,"
                   "\"elapsed_s\":%.3f,\"faststart\":%s,\"quality\":\"%s\",\"profile\":\"%s\","
                   "\"timed_out\":%s}\n",
                   a->output, plan.out_w, plan.out_h, plan.fps, (long long)frames, (long long)keys,
                   (long long)media_bytes, media_s, bitrate, (long long)plan.bitrate,
                   (long long)st.frames_captured, (long long)st.frames_dropped, wall_total,
                   a->faststart ? "true" : "false", QUALITY_NAMES[a->quality],
                   plan.profile ? "high" : "main", timed_out ? "true" : "false");
        }
    } else if (for_stream) {
        printf("published %d frames to %s (key '%s')\n  video  H.264 %s, %dx%d @ %d fps\n"
               "  sent   %.2f MB of video in %.2f s (%.2f Mbps), %d dropped\n",
               (int)frames, a->url, a->key, plan.profile ? "High" : "Main", plan.out_w, plan.out_h,
               plan.fps, (double)media_bytes / 1e6, media_s, bitrate / 1e6, (int)st.frames_dropped);
    } else {
        printf("saved %s\n  video     H.264 %s, %dx%d @ %d fps\n  frames    %d (%d keyframes)\n"
               "  size      %.2f MB (%.2f Mbps)\n  duration  %.3f s of media in %.2f s wall (%d dropped)\n",
               a->output, plan.profile ? "High" : "Main", plan.out_w, plan.out_h, plan.fps,
               (int)frames, (int)keys, (double)media_bytes / 1e6, bitrate / 1e6, media_s,
               wall_total, (int)st.frames_dropped);
    }
    if (timed_out) {
        fprintf(stderr, "cobs: warning: stopped on the safety timeout with %lld frames\n", (long long)frames);
    }
    return EX_OK;
}

/* ------------------------------------------------------------------ */
/* selftest                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    int passed;
    int total;
    char names[16][64];
    int ok[16];
    char detail[16][160];
} SelfTest;

static void st_check(SelfTest *t, int cond, const char *name, const char *detail) {
    if (t->total >= 16) return;
    int i = t->total;
    snprintf(t->names[i], sizeof(t->names[i]), "%s", name);
    snprintf(t->detail[i], sizeof(t->detail[i]), "%s", detail != NULL ? detail : "");
    t->ok[i] = cond ? 1 : 0;
    t->total++;
    if (cond) t->passed++;
}

static void fill_avcc(uint8_t *dst, int size, int frame) {
    /* 4-byte length prefix + plausible NAL bytes */
    uint32_t nal = (uint32_t)(size - 4);
    dst[0] = (uint8_t)((nal >> 24) & 0xFF);
    dst[1] = (uint8_t)((nal >> 16) & 0xFF);
    dst[2] = (uint8_t)((nal >> 8) & 0xFF);
    dst[3] = (uint8_t)(nal & 0xFF);
    for (int i = 4; i < size; i++) dst[i] = (uint8_t)((i + frame * 7) & 0xFF);
    if (size > 5) dst[4] = (frame == 0) ? 0x65 : 0x41;
}

static int g_st_frames = 0;
static int g_st_keys = 0;
static int g_st_bad = 0;
static int64_t g_st_bytes = 0;

static void selftest_vt_sink(void *user, const uint8_t *avcc, size_t len, int64_t pts_us,
                             int64_t dur_us, int is_key, const uint8_t *sps, int sps_len,
                             const uint8_t *pps, int pps_len) {
    (void)user;
    (void)pts_us;
    (void)dur_us;
    (void)sps;
    (void)sps_len;
    (void)pps;
    (void)pps_len;
    g_st_frames++;
    if (is_key) g_st_keys++;
    g_st_bytes += (int64_t)len;
    if (len < 8) {
        g_st_bad = 1;
        return;
    }
    uint32_t nlen = ((uint32_t)avcc[0] << 24) | ((uint32_t)avcc[1] << 16) |
                    ((uint32_t)avcc[2] << 8) | (uint32_t)avcc[3];
    if (nlen == 0 || (uint64_t)nlen + 4 > (uint64_t)len) g_st_bad = 1;
}

static int cmd_selftest(int argc, char **argv) {
    int json = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) json = 1;
        else {
            fprintf(stderr, "cobs: error: unknown selftest option '%s'\n", argv[i]);
            return EX_USAGE;
        }
    }
    SelfTest t;
    memset(&t, 0, sizeof(t));

    char dir[] = "/tmp/cobs-selftest-XXXXXX";
    if (mkdtemp(dir) == NULL) {
        fprintf(stderr, "cobs: error: cannot create a temp directory\n");
        return EX_SELFTEST;
    }
    char path_a[512], path_b[512], path_c[512];
    snprintf(path_a, sizeof(path_a), "%s/plain.mp4", dir);
    snprintf(path_b, sizeof(path_b), "%s/fast.mp4", dir);
    snprintf(path_c, sizeof(path_c), "%s/garbage.mp4", dir);

    const uint8_t sps[8] = { 0x67, 0x4D, 0x40, 0x1F, 0xAA, 0xBB, 0xCC, 0xDD };
    const uint8_t pps[4] = { 0x68, 0xEE, 0x3C, 0x80 };
    uint8_t sample[4096];
    char err[256];
    int rc = 0;
    int samples = 30;

    /* 1. synthetic mux + inspect round trip */
    CobsMp4 m;
    rc = mp4_open(&m, path_a, 0, 0, 640, 360, 30, err, sizeof(err));
    int write_fail = 0;
    if (rc == MP4_OK) {
        for (int i = 0; i < samples; i++) {
            int size = 120 + (i % 7) * 33;
            fill_avcc(sample, size, i);
            if (mp4_write_sample(&m, sample, (size_t)size, (int64_t)i * 33333, 33333, (i % 15) == 0,
                                 sps, 8, pps, 4, err, sizeof(err)) != MP4_OK) {
                write_fail = 1;
                break;
            }
        }
        if (!write_fail) {
            if (mp4_finalize(&m, err, sizeof(err)) != MP4_OK) rc = -1;
        } else {
            mp4_abort(&m);
            rc = -1;
        }
    }
    CobsMp4Info info;
    int inspect_ok = 0;
    if (rc == MP4_OK && mp4_inspect(path_a, &info, err, sizeof(err)) == MP4_OK) {
        inspect_ok = info.sample_count == samples && info.key_count == 2 && info.width == 640 &&
                     info.height == 360 && info.validation_ok && !info.faststart &&
                     info.profile_idc == 0x4D && info.sps_len == 8 && info.pps_len == 4 &&
                     info.duration_us >= 990000 && info.duration_us <= 1005000 &&
                     info.sample_bytes > 0 && info.fps > 29.5 && info.fps < 30.5;
    }
    {
        char d[160];
        snprintf(d, sizeof(d), "samples=%d keys=%d duration=%.3fs valid=%d", info.sample_count,
                 info.key_count, (double)info.duration_us / 1e6, info.validation_ok);
        st_check(&t, inspect_ok, "mp4 synthetic mux + inspect round-trip", d);
    }

    /* 2. faststart layout */
    rc = mp4_open(&m, path_b, 1, 0, 640, 360, 30, err, sizeof(err));
    int fs_ok = 0;
    if (rc == MP4_OK) {
        for (int i = 0; i < samples; i++) {
            int size = 150;
            fill_avcc(sample, size, i);
            mp4_write_sample(&m, sample, (size_t)size, (int64_t)i * 33333, 33333, i == 0,
                             sps, 8, pps, 4, err, sizeof(err));
        }
        if (mp4_finalize(&m, err, sizeof(err)) == MP4_OK && mp4_inspect(path_b, &info, err, sizeof(err)) == MP4_OK) {
            fs_ok = info.faststart && info.validation_ok && info.sample_count == samples;
        }
    }
    st_check(&t, fs_ok, "mp4 --faststart places moov before mdat", fs_ok ? "moov first, offsets verified" : "layout wrong");

    /* 3. negative: overwrite protection + garbage input */
    int exists_rc = mp4_open(&m, path_a, 0, 0, 640, 360, 30, err, sizeof(err));
    if (exists_rc == MP4_ERR_EXISTS) mp4_abort(&m);
    FILE *g = fopen(path_c, "wb");
    int garbage_ok = 0;
    if (g != NULL) {
        fputs("this is not an mp4 file at all, just text\n", g);
        fclose(g);
        CobsMp4Info gi;
        garbage_ok = mp4_inspect(path_c, &gi, err, sizeof(err)) != MP4_OK;
    }
    st_check(&t, exists_rc == MP4_ERR_EXISTS && garbage_ok,
             "mp4 rejects overwrite without --overwrite and non-MP4 input",
             exists_rc == MP4_ERR_EXISTS ? "overwrite guard + parser rejection" : "overwrite guard failed");

    /* 4. rtmp offline checks */
    char rreport[256];
    int rrc = rtmp_selftest(rreport, sizeof(rreport));
    st_check(&t, rrc == 0, "rtmp AMF0 + URL parser", rreport);

    /* 5. VideoToolbox encode of synthetic frames */
    g_st_frames = 0;
    g_st_keys = 0;
    g_st_bad = 0;
    g_st_bytes = 0;
    double t_enc0 = now_s();
    rc = cobs_encode_selftest(640, 360, 30, 30, 1500000, 1, selftest_vt_sink, NULL, err, sizeof(err));
    double enc_ms = (now_s() - t_enc0) * 1000.0;
    int vt_ok = rc == COBS_OK && g_st_frames == 30 && g_st_keys >= 1 && !g_st_bad;
    char vdetail[160];
    snprintf(vdetail, sizeof(vdetail), "rc=%d frames=%d keys=%d bytes=%lld %.0f ms", rc, g_st_frames,
             g_st_keys, (long long)g_st_bytes, enc_ms);
    st_check(&t, vt_ok, "VideoToolbox H.264 encode of synthetic frames", vdetail);

    (void)json;
    int exit = t.passed == t.total ? EX_OK : EX_SELFTEST;
    if (json) {
        printf("{\"ok\":%s,\"passed\":%d,\"total\":%d,\"encode_ms\":%.1f,\"checks\":[",
               exit == EX_OK ? "true" : "false", t.passed, t.total, enc_ms);
        for (int i = 0; i < t.total; i++) {
            printf("%s{\"name\":\"%s\",\"ok\":%s,\"detail\":\"%s\"}", i > 0 ? "," : "", t.names[i],
                   t.ok[i] ? "true" : "false", t.detail[i]);
        }
        printf("]}\n");
    } else {
        printf("cobs %s selftest\n", COBS_VERSION);
        for (int i = 0; i < t.total; i++) {
            printf("  [%s] %s\n        %s\n", t.ok[i] ? "ok" : "FAIL", t.names[i], t.detail[i]);
        }
        printf("selftest: %d/%d passed\n", t.passed, t.total);
    }
    remove(path_a);
    remove(path_b);
    remove(path_c);
    rmdir(dir);
    return exit;
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage(stderr);
        return EX_USAGE;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        print_usage(stdout);
        return EX_OK;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0 || strcmp(cmd, "version") == 0) {
        printf("cobs %s\n", COBS_VERSION);
        return EX_OK;
    }
    if (strcmp(cmd, "--selftest") == 0 || strcmp(cmd, "selftest") == 0) {
        return cmd_selftest(argc - 2, argv + 2);
    }
    if (strcmp(cmd, "list") == 0) {
        return cmd_list(argc - 2, argv + 2);
    }
    if (strcmp(cmd, "inspect") == 0) {
        return cmd_inspect(argc - 2, argv + 2);
    }
    if (strcmp(cmd, "record") == 0 || strcmp(cmd, "stream") == 0) {
        int for_stream = strcmp(cmd, "stream") == 0;
        CaptureArgs a;
        char err[256];
        err[0] = '\0';
        int parsed = parse_capture_args(argc - 2, argv + 2, for_stream, &a, err, sizeof(err));
        if (parsed != 0) {
            int json_flag = 0;
            for (int i = 2; i < argc; i++) {
                if (strcmp(argv[i], "--json") == 0) json_flag = 1;
            }
            return fail_json(json_flag, EX_USAGE, err);
        }
        return run_capture(&a, for_stream);
    }
    if (strcmp(cmd, "gui") == 0) {
        return cobs_gui_main(argc - 2, argv + 2);
    }
    fprintf(stderr, "cobs: error: unknown command '%s' (run cobs --help)\n", cmd);
    return EX_USAGE;
}
