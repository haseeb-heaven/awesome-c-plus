/* macos-launcher - fuzzy hotkey launcher
 * Prefix-indexed fuzzy matcher over a contiguous pool of app names.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <strings.h>
#include <dirent.h>
#include <ctype.h>
#include <sys/stat.h>
#include <pwd.h>
#include <time.h>
#include "cplus/cplus.h"
#include "stdlib/gfx_sdl3.hp"
#include "stdlib/input.hp"

#include "launcher_core.h"
#include "mac_shim.h"

static LchIndex g_index;
static int g_index_ready = 0;

static int lch_bucket_of(char c) {
    c = (char)tolower((unsigned char)c);
    if (c >= 'a' && c <= 'z') return c - 'a';
    return 26;
}

static CPLUS_NULLABLE char *lch_pool_dup(LchIndex *idx, const char *s) {
    size_t n = strlen(s) + 1;
    if (idx->pool_used + n > idx->pool_cap) return NULL;
    char *dst = idx->pool + idx->pool_used;
    memcpy(dst, s, n);
    idx->pool_used += (uint32_t)n;
    return dst;
}

static const char *lch_name(const LchIndex *idx, int i) {
    return idx->pool + idx->apps[i].name_off;
}

static const char *lch_path(const LchIndex *idx, int i) {
    return idx->pool + idx->apps[i].path_off;
}

static int lch_name_exists(const LchIndex *idx, const char *name) {
    for (int i = 0; i < idx->napps; i++) {
        if (strcasecmp(lch_name(idx, i), name) == 0) return 1;
    }
    return 0;
}

static int lch_add(LchIndex *idx, const char *name, const char *path) {
    if (idx->napps >= LCH_MAX_APPS) return 0;
    if (lch_name_exists(idx, name)) return 0;
    char *n = lch_pool_dup(idx, name);
    if (n == NULL) return 0;
    char *p = lch_pool_dup(idx, path);
    if (p == NULL) return 0;
    int i = idx->napps;
    idx->apps[i].name_off = (uint32_t)(n - idx->pool);
    idx->apps[i].path_off = (uint32_t)(p - idx->pool);
    idx->napps++;
    return 1;
}

static int lch_cmp_names(const LchIndex *idx, int a, int b) {
    const char *na = lch_name(idx, a);
    const char *nb = lch_name(idx, b);
    int c = lch_bucket_of(na[0]) - lch_bucket_of(nb[0]);
    if (c != 0) return c;
    return strcasecmp(na, nb);
}

/* Build the prefix index. Every app is sorted by name, then registered in
 * each first-character bucket of every word in its name ("Google Chrome"
 * lands in both the G and C buckets), so a query starting with any word
 * prefix finds it without scanning the whole pool. */
static int lch_has_word_initial(const char *name, int bucket) {
    const char *s = name;
    for (size_t i = 0; s[i] != '\0'; i++) {
        int at_word = (i == 0 || s[i - 1] == ' ' || s[i - 1] == '-' || s[i - 1] == '_');
        if (!at_word) continue;
        if (lch_bucket_of(s[i]) == bucket) return 1;
    }
    return 0;
}

static void lch_build_index(LchIndex *idx) {
    for (int i = 0; i < idx->napps; i++) idx->sorted[i] = (uint16_t)i;
    for (int si = 1; si < idx->napps; si++) {
        uint16_t key = idx->sorted[si];
        int j = si - 1;
        while (j >= 0 && lch_cmp_names(idx, (int)idx->sorted[j], (int)key) > 0) {
            idx->sorted[j + 1] = idx->sorted[j];
            j--;
        }
        idx->sorted[j + 1] = key;
    }
    int pos = 0;
    for (int bb = 0; bb < 27; bb++) {
        idx->bucket_start[bb] = pos;
        for (int k = 0; k < idx->napps; k++) {
            int ai = (int)idx->sorted[k];
            if (lch_has_word_initial(lch_name(idx, ai), bb)) {
                if (pos < LCH_MAX_APPS * 6) idx->order[pos++] = (uint16_t)ai;
            }
        }
        idx->bucket_end[bb] = pos;
    }
}

static int lch_index_dir(LchIndex *idx, const char *dir, const char *suffix) {
    DIR *d = opendir(dir);
    if (d == NULL) return 0;
    struct dirent *e;
    int added = 0;
    while ((e = readdir(d)) != NULL) {
        const char *n = e->d_name;
        if (n[0] == '.') continue;
        size_t nl = strlen(n);
        size_t sl = strlen(suffix);
        if (nl <= sl) continue;
        if (strcasecmp(n + nl - sl, suffix) != 0) continue;
        char full[1024];
        if (snprintf(full, sizeof(full), "%s/%s", dir, n) >= (int)sizeof(full)) continue;
        char name[512];
        size_t take = nl - sl;
        if (take >= sizeof(name)) take = sizeof(name) - 1;
        memcpy(name, n, take);
        name[take] = '\0';
        if (lch_add(idx, name, full)) added++;
    }
    closedir(d);
    return added;
}

static void launcher_init(void) {
    if (g_index_ready) return;
    memset(&g_index, 0, sizeof(g_index));
    g_index.pool = (char *)malloc(LCH_POOL_BYTES);
    g_index.pool_cap = LCH_POOL_BYTES;
    if (g_index.pool == NULL) {
        g_index.pool_cap = 0;
        g_index_ready = 1;
        return;
    }
    lch_index_dir(&g_index, "/Applications", ".app");
    lch_index_dir(&g_index, "/Applications/Utilities", ".app");
    lch_index_dir(&g_index, "/System/Applications", ".app");
    lch_index_dir(&g_index, "/System/Applications/Utilities", ".app");
    const char *home = getenv("HOME");
    if (home != NULL) {
        char userapps[1024];
        snprintf(userapps, sizeof(userapps), "%s/Applications", home);
        lch_index_dir(&g_index, userapps, ".app");
    }
    lch_build_index(&g_index);
    g_index_ready = 1;
}

/* ---------------------------------------------------------- commands */

typedef struct {
    const char *id;
    const char *name;
    const char *alias1;
    const char *alias2;
    const char *alias3;
} LchCmd;

static const LchCmd g_cmds[] = {
    {"window-left", "Window: Left half", "Left half", "window left half", "tile left"},
    {"window-right", "Window: Right half", "Right half", "window right half", "tile right"},
    {"window-center", "Window: Center", "Center", "window center", "centre"},
    {"window-maximize", "Window: Maximize", "Maximize", "window maximize", "full screen"},
    {"toggle-appearance", "Toggle System Appearance", "Toggle Dark Mode", "Toggle Light Mode", "Toggle Theme"},
    {"screensaver", "Screen saver", "Start screen saver", "screensaver", "saver"},
    {"sleep", "Sleep", "Sleep computer", "Sleep Mac", "sleep display"},
};
static const int g_ncmds = (int)(sizeof(g_cmds) / sizeof(g_cmds[0]));

static int lch_run_command(int ci) {
    if (ci < 0 || ci >= g_ncmds) return -1;
    const char *id = g_cmds[ci].id;
    if (strcmp(id, "window-left") == 0) return lch_layout_window(0);
    if (strcmp(id, "window-right") == 0) return lch_layout_window(1);
    if (strcmp(id, "window-center") == 0) return lch_layout_window(2);
    if (strcmp(id, "window-maximize") == 0) return lch_layout_window(3);
    if (strcmp(id, "toggle-appearance") == 0) return lch_toggle_appearance();
    if (strcmp(id, "screensaver") == 0) return lch_screensaver();
    if (strcmp(id, "sleep") == 0) return lch_sleep();
    return -1;
}

/* ----------------------------------------------------- learned history */

#define LCH_HISTORY_MAX 512
static char g_hist_keys[LCH_HISTORY_MAX][128];
static int g_hist_counts[LCH_HISTORY_MAX];
static int g_hist_n = 0;
static int g_hist_loaded = 0;

static void lch_history_path(char *out, size_t cap) {
    const char *home = getenv("HOME");
    if (home == NULL) home = "/tmp";
    snprintf(out, cap, "%s/Library/Application Support/macos-launcher/history.tsv", home);
}

static void lch_history_load(void) {
    if (g_hist_loaded) return;
    g_hist_loaded = 1;
    char path[1024];
    lch_history_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (f == NULL) return;
    char line[256];
    while (fgets(line, sizeof(line), f) != NULL && g_hist_n < LCH_HISTORY_MAX) {
        char *tab = strchr(line, '\t');
        if (tab == NULL) continue;
        *tab = '\0';
        int count = atoi(tab + 1);
        if (count <= 0) continue;
        size_t len = strlen(line);
        if (len >= 128) len = 127;
        memcpy(g_hist_keys[g_hist_n], line, len);
        g_hist_keys[g_hist_n][len] = '\0';
        g_hist_counts[g_hist_n] = count;
        g_hist_n++;
    }
    fclose(f);
}

static int lch_history_count(const char *key) {
    lch_history_load();
    for (int i = 0; i < g_hist_n; i++) {
        if (strcmp(g_hist_keys[i], key) == 0) return g_hist_counts[i];
    }
    return 0;
}

static int lch_history_bump(const char *key, int delta) {
    lch_history_load();
    if (lch_history_count(key) == 0 && g_hist_n < LCH_HISTORY_MAX) {
        snprintf(g_hist_keys[g_hist_n], 128, "%s", key);
        g_hist_counts[g_hist_n] = 0;
        g_hist_n++;
    }
    for (int i = 0; i < g_hist_n; i++) {
        if (strcmp(g_hist_keys[i], key) == 0) {
            g_hist_counts[i] += delta;
            if (g_hist_counts[i] < 0) g_hist_counts[i] = 0;
            char path[1024];
            lch_history_path(path, sizeof(path));
            /* make sure the folder exists */
            char dir[1024];
            snprintf(dir, sizeof(dir), "%s", path);
            char *slash = strrchr(dir, '/');
            if (slash != NULL) {
                *slash = '\0';
                char mkdir_cmd[1100];
                snprintf(mkdir_cmd, sizeof(mkdir_cmd), "mkdir -p \"%s\"", dir);
                if (system(mkdir_cmd) != 0) { /* best effort */ }
            }
            FILE *f = fopen(path, "w");
            if (f != NULL) {
                for (int k = 0; k < g_hist_n; k++) {
                    if (g_hist_counts[k] > 0) fprintf(f, "%s\t%d\n", g_hist_keys[k], g_hist_counts[k]);
                }
                fclose(f);
            }
            return 1;
        }
    }
    return 0;
}

static void lch_history_clear(void) {
    g_hist_n = 0;
    char path[1024];
    lch_history_path(path, sizeof(path));
    FILE *f = fopen(path, "w");
    if (f != NULL) fclose(f);
}

/* Fuzzy score of a query against an app name. Higher is better, -1 = no match. */
static int lch_score(const char *name, const char *query) {
    const char *n = name;
    const char *q = query;
    if (q == NULL || q[0] == '\0') return 0;
    size_t ql = strlen(q);
    size_t nl = strlen(n);
    if (ql > nl) return -1;
    if (strcasecmp(n, q) == 0) return 1000;
    if (strncasecmp(n, q, ql) == 0) {
        int score = 800 - (int)(nl - ql);
        if (ql == nl || n[ql] == ' ' || n[ql] == '-' || n[ql] == '_') score += 50;
        return score;
    }
    /* word-boundary prefix match */
    for (size_t wsi = 1; wsi < nl; wsi++) {
        if ((n[wsi - 1] == ' ' || n[wsi - 1] == '-' || n[wsi - 1] == '_') &&
            strncasecmp(n + wsi, q, ql) == 0) {
            int score = 650 - (int)wsi * 2 - (int)(nl - ql);
            if (score < 1) score = 1;
            return score;
        }
    }
    /* substring match */
    for (size_t ssi = 0; ssi + ql <= nl; ssi++) {
        if (strncasecmp(n + ssi, q, ql) == 0) {
            int score = 500 - (int)ssi * 3 - (int)(nl - ql);
            if (score < 1) score = 1;
            return score;
        }
    }
    /* subsequence match with boundary bonus and gap penalty */
    size_t qi = 0;
    int score = 300;
    size_t prev = 0;
    int matched_first = -1;
    for (size_t i = 0; i < nl && qi < ql; i++) {
        if (tolower((unsigned char)n[i]) == tolower((unsigned char)q[qi])) {
            int boundary = (i == 0 || n[i - 1] == ' ' || n[i - 1] == '-' || n[i - 1] == '_');
            if (boundary) score += 12;
            else if (qi > 0 && i == prev + 1) score += 6;
            if (qi > 0 && i > prev + 1) score -= (int)(i - prev - 1) * 3;
            if (matched_first < 0) {
                matched_first = (int)i;
                score -= (int)i * 2;
            }
            prev = i;
            qi++;
        }
    }
    if (qi < ql) return -1;
    score -= (int)(nl - ql);
    if (score < 1) score = 1;
    return score;
}

typedef struct {
    int score;
    int app_index;   /* >= 0 for an app, -1 for a command */
    int cmd_index;
    int exact;
    int learned;
    int prefix;
} LchCandidate;

static const char *lch_candidate_key(const LchIndex *idx, const LchCandidate *c) {
    if (c->app_index >= 0) return lch_name(idx, c->app_index);
    return g_cmds[c->cmd_index].name;
}

static const char *lch_candidate_path(const LchIndex *idx, const LchCandidate *c, char *buf, size_t cap) {
    if (c->app_index >= 0) return lch_path(idx, c->app_index);
    snprintf(buf, cap, "cmd:%s", g_cmds[c->cmd_index].id);
    return buf;
}

static int lch_cmp_candidate(const LchIndex *idx, const LchCandidate *a, const LchCandidate *b) {
    if (a->exact != b->exact) return a->exact ? -1 : 1;
    if (a->learned != b->learned) return a->learned ? -1 : 1;
    if (a->prefix != b->prefix) return a->prefix ? -1 : 1;
    if (a->score != b->score) return b->score - a->score;
    const char *na = lch_candidate_key(idx, a);
    const char *nb = lch_candidate_key(idx, b);
    int cmp = strcasecmp(na, nb);
    if (cmp != 0) return cmp;
    return a->app_index - b->app_index;
}

static int lch_score_any(const char *names[], int nnames, const char *q, int *prefix_flag) {
    int best = -1;
    *prefix_flag = 0;
    size_t ql = strlen(q);
    for (int i = 0; i < nnames; i++) {
        if (names[i] == NULL) continue;
        int sc = lch_score(names[i], q);
        if (sc < 0) continue;
        if (sc > best) {
            best = sc;
            *prefix_flag = (strncasecmp(names[i], q, ql) == 0) ? 1 : 0;
        }
    }
    return best;
}

/* Query the prefix-indexed matcher (apps + built-in commands). Fills out[] and
 * returns the number of hits. Command hits carry a "cmd:<id>" path. */
static int lch_query(const LchIndex *idx, CPLUS_NULLABLE const char *query, int limit, LchHit *out) {
    if (limit <= 0 || out == NULL) return 0;
    const char *q = query;
    if (q == NULL) q = "";
    LchHit *dst = out;
    static LchCandidate cands[LCH_MAX_APPS + 32];
    int nc = 0;
    if (q[0] == '\0') {
        for (int k = 0; k < idx->napps; k++) {
            int ai = (int)idx->sorted[k];
            cands[nc].score = 0;
            cands[nc].app_index = ai;
            cands[nc].cmd_index = -1;
            cands[nc].exact = 0;
            cands[nc].learned = 0;
            cands[nc].prefix = 0;
            nc++;
        }
    } else {
        int b = lch_bucket_of(q[0]);
        int b0 = idx->bucket_start[b];
        int b1 = idx->bucket_end[b];
        size_t ql = strlen(q);
        for (int k = b0; k < b1; k++) {
            int ai = (int)idx->order[k];
            const char *nm = lch_name(idx, ai);
            int sc = lch_score(nm, q);
            if (sc < 0) continue;
            cands[nc].score = sc;
            cands[nc].app_index = ai;
            cands[nc].cmd_index = -1;
            cands[nc].exact = strcasecmp(nm, q) == 0 ? 1 : 0;
            cands[nc].learned = lch_history_count(nm) > 0 ? 1 : 0;
            cands[nc].prefix = strncasecmp(nm, q, ql) == 0 ? 1 : 0;
            nc++;
        }
        for (int ci = 0; ci < g_ncmds; ci++) {
            const char *names[4];
            names[0] = g_cmds[ci].name;
            names[1] = g_cmds[ci].alias1;
            names[2] = g_cmds[ci].alias2;
            names[3] = g_cmds[ci].alias3;
            int prefix_flag = 0;
            int sc = lch_score_any(names, 4, q, &prefix_flag);
            if (sc < 0) continue;
            cands[nc].score = sc;
            cands[nc].app_index = -1;
            cands[nc].cmd_index = ci;
            cands[nc].exact = strcasecmp(g_cmds[ci].name, q) == 0 ? 1 : 0;
            cands[nc].learned = lch_history_count(g_cmds[ci].id) > 0 ? 1 : 0;
            cands[nc].prefix = prefix_flag;
            nc++;
        }
    }
    /* insertion sort candidates (best first) */
    for (int qi = 1; qi < nc; qi++) {
        LchCandidate key = cands[qi];
        int j = qi - 1;
        while (j >= 0 && lch_cmp_candidate(idx, &cands[j], &key) > 0) {
            cands[j + 1] = cands[j];
            j--;
        }
        cands[j + 1] = key;
    }
    int n = nc < limit ? nc : limit;
    static char cmd_paths[32][64];
    for (int oi = 0; oi < n; oi++) {
        dst[oi].score = cands[oi].score;
        if (cands[oi].app_index >= 0) {
            dst[oi].name = lch_name(idx, cands[oi].app_index);
            dst[oi].path = lch_path(idx, cands[oi].app_index);
        } else {
            dst[oi].name = g_cmds[cands[oi].cmd_index].name;
            snprintf(cmd_paths[cands[oi].cmd_index], 64, "cmd:%s", g_cmds[cands[oi].cmd_index].id);
            dst[oi].path = cmd_paths[cands[oi].cmd_index];
        }
    }
    return n;
}

/* Run a hit: open an app or perform a built-in command. Records the choice in
 * the learned history so it ranks higher next time. */
static int lch_execute_hit(const LchHit *hit) {
    if (hit == NULL) return -1;
    int rc = 0;
    if (strncmp(hit->path, "cmd:", 4) == 0) {
        const char *id = hit->path + 4;
        rc = -1;
        for (int ci = 0; ci < g_ncmds; ci++) {
            if (strcmp(g_cmds[ci].id, id) == 0) {
                rc = lch_run_command(ci);
                break;
            }
        }
        lch_history_bump(id, 1);
        return rc;
    }
    rc = lch_open_path(hit->path);
    lch_history_bump(hit->name, 1);
    return rc;
}

int launcher_query_into(CPLUS_NULLABLE const char *q, int max, LchHit *out) {
    launcher_init();
    return lch_query(&g_index, q, max, out);
}

int launcher_app_count(void) {
    launcher_init();
    return g_index.napps;
}

static int lch_selftest(void) {
    int pass = 0, total = 0;
    LchIndex *idx = (LchIndex *)calloc(1, sizeof(LchIndex));
    if (idx == NULL) return 1;
    idx->pool = (char *)malloc(LCH_POOL_BYTES);
    idx->pool_cap = LCH_POOL_BYTES;
    if (idx->pool == NULL) {
        free(idx);
        return 1;
    }
    lch_add(idx, "Google Chrome", "/Applications/Google Chrome.app");
    lch_add(idx, "Chromium", "/Applications/Chromium.app");
    lch_add(idx, "Chess", "/System/Applications/Chess.app");
    lch_add(idx, "Character Viewer", "/System/Applications/Character Viewer.app");
    lch_add(idx, "Chrome Canary", "/Applications/Chrome Canary.app");
    lch_add(idx, "Calculator", "/System/Applications/Calculator.app");
    lch_add(idx, "Finder", "/System/Applications/Finder.app");
    lch_add(idx, "Activity Monitor", "/System/Applications/Activity Monitor.app");
    lch_add(idx, "chat", "/Applications/chat.app");
    lch_build_index(idx);

    LchHit hits[16];
    int n = lch_query(idx, "chr", 8, hits);
    total++;
    int idx_google = -1, idx_chromium = -1, idx_canary = -1, idx_chess = -1, idx_calc = -1, idx_char = -1;
    for (int ri = 0; ri < n; ri++) {
        if (strcmp(hits[ri].name, "Google Chrome") == 0) idx_google = ri;
        if (strcmp(hits[ri].name, "Chromium") == 0) idx_chromium = ri;
        if (strcmp(hits[ri].name, "Chrome Canary") == 0) idx_canary = ri;
        if (strcmp(hits[ri].name, "Chess") == 0) idx_chess = ri;
        if (strcmp(hits[ri].name, "Calculator") == 0) idx_calc = ri;
        if (strcmp(hits[ri].name, "Character Viewer") == 0) idx_char = ri;
    }
    /* chr: prefix matches (Chrome Canary, Chromium), word-boundary prefix
     * (Google Chrome), then pure subsequence (Character Viewer). "Chess" has
     * no 'r' and "Calculator" has no 'h', so neither may match. */
    if (n >= 4 && idx_google >= 0 && idx_chromium >= 0 && idx_char >= 0 && idx_chess < 0 && idx_calc < 0) pass++;
    else printf("FAIL: chr matches n=%d google=%d chromium=%d char=%d chess=%d calc=%d\n", n, idx_google, idx_chromium, idx_char, idx_chess, idx_calc);

    total++;
    if (idx_google >= 0 && idx_canary >= 0 && idx_chromium >= 0 && idx_char >= 0 &&
        idx_chromium < idx_canary && idx_canary < idx_google && idx_google < idx_char) pass++;
    else printf("FAIL: chr ranking chromium=%d canary=%d google=%d char=%d\n", idx_chromium, idx_canary, idx_google, idx_char);

    total++;
    n = lch_query(idx, "ch", 16, hits);
    if (n >= 4 && strcmp(hits[0].name, "chat") == 0) pass++;
    else printf("FAIL: exact match should win for 'ch', top=%s\n", n > 0 ? hits[0].name : "<none>");

    total++;
    n = lch_query(idx, "chrome", 16, hits);
    int g_pos = -1, c_pos = -1;
    for (int ci = 0; ci < n; ci++) {
        if (strcmp(hits[ci].name, "Google Chrome") == 0) g_pos = ci;
        if (strcmp(hits[ci].name, "Chrome Canary") == 0) c_pos = ci;
    }
    if (n == 2 && c_pos == 0 && g_pos == 1) pass++;
    else printf("FAIL: 'chrome' ranking n=%d canary=%d google=%d\n", n, c_pos, g_pos);

    total++;
    n = lch_query(idx, "zzzz", 8, hits);
    if (n == 0) pass++;
    else printf("FAIL: nonsense query returned %d\n", n);

    total++;
    n = lch_query(idx, "", 32, hits);
    if (n == idx->napps) pass++;
    else printf("FAIL: empty query returned %d of %d\n", n, idx->napps);

    total++;
    n = lch_query(idx, "am", 8, hits);
    int am_ok = 0;
    for (int ai = 0; ai < n; ai++) if (strcmp(hits[ai].name, "Activity Monitor") == 0) am_ok = 1;
    if (am_ok) pass++;
    else printf("FAIL: word-boundary 'am' did not match Activity Monitor\n");

    total++;
    int buckets_ok = idx->bucket_start[0] == 0 && idx->bucket_end[26] <= LCH_MAX_APPS * 6;
    int prev_end = 0;
    for (int bi = 0; bi < 27; bi++) {
        if (idx->bucket_end[bi] < idx->bucket_start[bi]) buckets_ok = 0;
        if (bi > 0 && idx->bucket_start[bi] != prev_end) buckets_ok = 0;
        prev_end = idx->bucket_end[bi];
    }
    /* "Google Chrome" must be registered in both G and C buckets */
    if (buckets_ok && idx->bucket_end[2] - idx->bucket_start[2] >= 4 &&
        idx->bucket_end[6] - idx->bucket_start[6] >= 1) pass++;
    else printf("FAIL: prefix index buckets malformed\n");

    printf("macos-launcher selftest: %d/%d checks, synthetic apps=%d\n", pass, total, idx->napps);
    free(idx->pool);
    free(idx);
    if (pass == total) {
        printf("SELFTEST PASS %d/%d\n", pass, total);
        return 0;
    }
    printf("SELFTEST FAIL %d/%d\n", pass, total);
    return 1;
}

int main(int argc, char **argv) {
    char **args = argv;
    CPLUS_NULLABLE const char *query = NULL;
    int limit = 10;
    int json = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(args[i], "--selftest") == 0) {
            return lch_selftest();
        } else if (strcmp(args[i], "--list") == 0) {
            launcher_init();
            for (int k = 0; k < g_index.napps; k++) {
                int ai = (int)g_index.sorted[k];
                printf("%s\t%s\n", lch_name(&g_index, ai), lch_path(&g_index, ai));
            }
            return 0;
        } else if (strcmp(args[i], "--bench") == 0) {
            launcher_init();
            LchHit bh[16];
            const int iters = 20000;
            struct timespec t0;
            struct timespec t1;
            clock_gettime(CLOCK_MONOTONIC, &t0);
            int hitsum = 0;
            for (int bi = 0; bi < iters; bi++) hitsum += lch_query(&g_index, "chr", 10, bh);
            clock_gettime(CLOCK_MONOTONIC, &t1);
            double ns = (double)(t1.tv_sec - t0.tv_sec) * 1e9 + (double)(t1.tv_nsec - t0.tv_nsec);
            printf("query_us_per_query=%.3f\n", ns / (double)iters / 1000.0);
            printf("avg_hits=%.2f\n", (double)hitsum / (double)iters);
            printf("indexed_apps=%d\n", g_index.napps);
            return 0;
        } else if (strcmp(args[i], "--count") == 0) {
            launcher_init();
            printf("%d\n", g_index.napps);
            return 0;
        } else if (strcmp(args[i], "--query") == 0 && i + 1 < argc) {
            query = args[i + 1];
            i++;
        } else if (strcmp(args[i], "--limit") == 0 && i + 1 < argc) {
            limit = atoi(args[i + 1]);
            if (limit < 1) limit = 1;
            if (limit > 64) limit = 64;
            i++;
        } else if (strcmp(args[i], "--json") == 0) {
            json = 1;
        } else if (strcmp(args[i], "--commands") == 0) {
            for (int ci = 0; ci < g_ncmds; ci++) {
                printf("%s\t%s\t%s | %s | %s\n", g_cmds[ci].id, g_cmds[ci].name, g_cmds[ci].alias1, g_cmds[ci].alias2, g_cmds[ci].alias3);
            }
            return 0;
        } else if (strcmp(args[i], "--run") == 0 && i + 1 < argc) {
            launcher_init();
            LchHit rh[8];
            int rn = lch_query(&g_index, args[i + 1], 8, rh);
            if (rn <= 0) {
                fprintf(stderr, "run: nothing matches '%s'\n", args[i + 1]);
                return 1;
            }
            int rc = lch_execute_hit(&rh[0]);
            if (rc != 0) {
                fprintf(stderr, "run: '%s' failed (accessibility permission?)\n", rh[0].name);
                return 1;
            }
            printf("ran %s (%s)\n", rh[0].name, rh[0].path);
            return 0;
        } else if (strcmp(args[i], "--version") == 0) {
            printf("macos-launcher 2.0.0 (C+ fuzzy launcher: apps, window layouts, appearance, clipboard)\n");
            return 0;
        } else if (strcmp(args[i], "--help") == 0 || strcmp(args[i], "-h") == 0) {
            printf("usage: macos-launcher                 open the launcher (Option+Space toggles it)\n");
            printf("       macos-launcher --show [query]  open the panel with an initial query\n");
            printf("       macos-launcher --query <q>     headless: print ranked matches\n");
            printf("       macos-launcher --list          print indexed apps\n");
            printf("       macos-launcher --count         print number of indexed apps\n");
            printf("       macos-launcher --commands      list the built-in commands (window layouts, appearance, ...)\n");
            printf("       macos-launcher --run <query>   run the top match (app or command) headlessly\n");
            printf("       macos-launcher --bench         in-process query latency (us/query)\n");
            printf("       macos-launcher --selftest      headless ranking checks\n");
            printf("       macos-launcher --version\n");
            return 0;
        } else if (strcmp(args[i], "--show") == 0) {
            const char *q = "";
            if (i + 1 < argc && args[i + 1][0] != '-') {
                q = args[i + 1];
                i++;
            }
            return launcher_run_gui(q);
        }
    }
    if (query != NULL) {
        launcher_init();
        LchHit hits[64];
        int n = lch_query(&g_index, query, limit, hits);
        if (json) {
            printf("[\n");
            for (int ji = 0; ji < n; ji++) {
                printf("  {\"score\": %d, \"name\": \"%s\", \"path\": \"%s\"}%s\n",
                       hits[ji].score, hits[ji].name, hits[ji].path, ji + 1 < n ? "," : "");
            }
            printf("]\n");
        } else {
            for (int ti = 0; ti < n; ti++) {
                printf("%d\t%s\t%s\n", hits[ti].score, hits[ti].name, hits[ti].path);
            }
        }
        return 0;
    }
    return launcher_run_gui(NULL);
}

int launcher_run_gui(CPLUS_NULLABLE const char *initial_query) {
    launcher_init();
    cplus_gfx_window g = {0};
    if (!cplus_gfx_open(&g, "macos-launcher", 720, 520)) return 1;
    SDL_StartTextInput(g.window);
    char query[LCH_MAX_QUERY];
    query[0] = '\0';
    if (initial_query != NULL) snprintf(query, sizeof(query), "%s", initial_query);
    int selected = 0;
    int running = 1;
    for (int frame = 0; running; frame++) {
        LchHit hits[16];
        int n = lch_query(&g_index, query, 12, hits);
        if (selected >= n) selected = n > 0 ? n - 1 : 0;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) running = 0;
            else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                const char *t = ev.text.text;
                if (t != NULL) {
                    size_t ql = strlen(query);
                    size_t tl = strlen(t);
                    if (ql + tl < sizeof(query) - 1) strcat(query, t);
                    selected = 0;
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                SDL_Keycode key = ev.key.key;
                if (key == SDLK_ESCAPE) running = 0;
                else if (key == SDLK_BACKSPACE) {
                    size_t ql = strlen(query);
                    if (ql > 0) query[ql - 1] = '\0';
                    selected = 0;
                } else if (key == SDLK_DOWN) {
                    if (selected + 1 < n) selected++;
                } else if (key == SDLK_UP) {
                    if (selected > 0) selected--;
                } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                    if (n > 0 && selected < n) lch_execute_hit(&hits[selected]);
                }
            }
        }
        cplus_gfx_clear(&g, 24, 27, 36);
        cplus_gfx_rect(&g, 24, 24, 672, 44, 40, 46, 64);
        cplus_gfx_color(&g, 240, 242, 248);
        char line[320];
        snprintf(line, sizeof(line), "> %s", query);
        cplus_gfx_text(&g, 36, 40, line);
        for (int i = 0; i < n && i < 12; i++) {
            if (i == selected) cplus_gfx_rect(&g, 24, 84 + i * 30, 672, 28, 66, 84, 130);
            cplus_gfx_color(&g, 225, 230, 242);
            snprintf(line, sizeof(line), "%s%s  %s", hits[i].path[0] == 'c' && hits[i].path[1] == 'm' && hits[i].path[2] == 'd' ? "[command] " : "", hits[i].name, "");
            cplus_gfx_text(&g, 38, 92 + i * 30, line);
            cplus_gfx_color(&g, 130, 142, 170);
            cplus_gfx_text(&g, 420, 92 + i * 30, hits[i].path);
        }
        cplus_gfx_color(&g, 120, 130, 155);
        cplus_gfx_text(&g, 24, 480, "Type to filter - Up/Down select - Return runs - Esc quits (apps + window layouts, appearance, saver, sleep)");
        cplus_gfx_present(&g);
        SDL_Delay(16);
    }
    cplus_gfx_close(&g);
    return 0;
}
