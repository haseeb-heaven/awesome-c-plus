/* macos-launcher - fuzzy hotkey launcher
 * Prefix-indexed fuzzy matcher over an arena-backed pool of app names.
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
#include "stdlib/ctl/string.hp"
#include "stdlib/ctl/vector.hp"
#include "stdlib/arena.hp"
#include "stdlib/gfx_sdl3.hp"
#include "stdlib/input.hp"

#include "launcher_core.hp"
#include "mac_shim.h"

#define LCH_MAX_APPS 4096
#define LCH_MAX_QUERY 128
#define LCH_HISTORY_MAX 512

/* ------------------------------------------------------------ commands */

class LchCmd {
    const char *id;
    const char *name;
    const char *alias1;
    const char *alias2;
    const char *alias3;

    LchCmd(void) {
        this->id = "";
        this->name = "";
        this->alias1 = "";
        this->alias2 = "";
        this->alias3 = "";
    }

    void set(const char *i, const char *n, const char *a1, const char *a2, const char *a3) {
        this->id = i;
        this->name = n;
        this->alias1 = a1;
        this->alias2 = a2;
        this->alias3 = a3;
    }

    const char *get_id(void) { return this->id; }

    const char *get_name(void) { return this->name; }

    const char *alias(int k) {
        if (k == 0) return this->alias1;
        if (k == 1) return this->alias2;
        return this->alias3;
    }

    int run(void) {
        const char *cid = this->id;
        if (strcmp(cid, "window-left") == 0) return lch_layout_window(0);
        if (strcmp(cid, "window-right") == 0) return lch_layout_window(1);
        if (strcmp(cid, "window-center") == 0) return lch_layout_window(2);
        if (strcmp(cid, "window-maximize") == 0) return lch_layout_window(3);
        if (strcmp(cid, "toggle-appearance") == 0) return lch_toggle_appearance();
        if (strcmp(cid, "screensaver") == 0) return lch_screensaver();
        if (strcmp(cid, "sleep") == 0) return lch_sleep();
        return -1;
    }

    void print_line(void) {
        printf("%s\t%s\t%s | %s | %s\n", this->id, this->name, this->alias1, this->alias2, this->alias3);
    }
};

class Commands {
    LchCmd items[7];
    int n;

    Commands(void) {
        this->n = 0;
        this->init();
    }

    void init(void) {
        this->items[0].set("window-left", "Window: Left half", "Left half", "window left half", "tile left");
        this->items[1].set("window-right", "Window: Right half", "Right half", "window right half", "tile right");
        this->items[2].set("window-center", "Window: Center", "Center", "window center", "centre");
        this->items[3].set("window-maximize", "Window: Maximize", "Maximize", "window maximize", "full screen");
        this->items[4].set("toggle-appearance", "Toggle System Appearance", "Toggle Dark Mode", "Toggle Light Mode", "Toggle Theme");
        this->items[5].set("screensaver", "Screen saver", "Start screen saver", "screensaver", "saver");
        this->items[6].set("sleep", "Sleep", "Sleep computer", "Sleep Mac", "sleep display");
        this->n = 7;
    }

    int count(void) { return this->n; }

    const char *idOf(int i) { return this->items[i].get_id(); }

    const char *nameOf(int i) { return this->items[i].get_name(); }

    const char *aliasOf(int i, int k) { return this->items[i].alias(k); }

    void printLine(int i) { this->items[i].print_line(); }

    int findId(const char *id) {
        for (int ci = 0; ci < this->n; ci++) {
            if (strcmp(this->items[ci].get_id(), id) == 0) return ci;
        }
        return -1;
    }

    int run(int ci) {
        if (ci < 0 || ci >= this->n) return -1;
        return this->items[ci].run();
    }
};

/* ---------------------------------------------------------- index model */

class LchApp {
    uint32_t name_off;
    uint32_t path_off;
    uint16_t idx;

    LchApp(void) {
        this->name_off = 0;
        this->path_off = 0;
        this->idx = 0;
    }
};

class LchCandidate {
    int score;
    int app_index;   /* >= 0 for an app, -1 for a command */
    int cmd_index;
    int exact;
    int learned;
    int prefix;

    LchCandidate(void) {
        this->score = 0;
        this->app_index = -1;
        this->cmd_index = -1;
        this->exact = 0;
        this->learned = 0;
        this->prefix = 0;
    }
};

class HistoryEntry {
    uint32_t key_off;
    int count;

    HistoryEntry(void) {
        this->key_off = 0;
        this->count = 0;
    }
};

/* ------------------------------------------------------------ launcher */

class Launcher {
    string<arena> pool;
    vector<LchApp, arena> apps;
    vector<uint16_t, arena> order;
    vector<uint16_t, arena> sorted;
    int bucket_start[27];
    int bucket_end[27];
    int ready;
    int hist_loaded;
    string<arena> hist_pool;
    vector<HistoryEntry, arena> history;
    Commands commands;
    char cmd_paths[32][64];

    Launcher(void) {
        this->ready = 0;
        this->hist_loaded = 0;
        this->commands.init();
    }

    void drop(void) {
        this->history.drop();
        this->hist_pool.drop();
        this->sorted.drop();
        this->order.drop();
        this->apps.drop();
        this->pool.drop();
    }

    int bucketOf(char c) {
        c = (char)tolower((unsigned char)c);
        if (c >= 'a' && c <= 'z') return c - 'a';
        return 26;
    }

    const char *name(int i) {
        return this->pool.c_str() + this->apps.at((size_t)i).name_off;
    }

    const char *path(int i) {
        return this->pool.c_str() + this->apps.at((size_t)i).path_off;
    }

    int nameExists(const char *nm) {
        for (int i = 0; i < (int)this->apps.length(); i++) {
            if (strcasecmp(this->name(i), nm) == 0) return 1;
        }
        return 0;
    }

    int add(const char *nm, const char *pth) {
        if ((int)this->apps.length() >= LCH_MAX_APPS) return 0;
        if (this->nameExists(nm)) return 0;
        LchApp e = LchApp();
        e.name_off = (uint32_t)this->pool.len();
        this->pool.append(nm);
        this->pool.push_back('\0');
        e.path_off = (uint32_t)this->pool.len();
        this->pool.append(pth);
        this->pool.push_back('\0');
        this->apps.push(e);
        return 1;
    }

    int cmpNames(int a, int b) {
        const char *na = this->name(a);
        const char *nb = this->name(b);
        int c = this->bucketOf(na[0]) - this->bucketOf(nb[0]);
        if (c != 0) return c;
        return strcasecmp(na, nb);
    }

    /* Build the prefix index. Every app is sorted by name, then registered in
     * each first-character bucket of every word in its name ("Google Chrome"
     * lands in both the G and C buckets), so a query starting with any word
     * prefix finds it without scanning the whole pool. */
    int hasWordInitial(const char *nm, int bucket) {
        const char *s = nm;
        for (size_t i = 0; s[i] != '\0'; i++) {
            int at_word = (i == 0 || s[i - 1] == ' ' || s[i - 1] == '-' || s[i - 1] == '_');
            if (!at_word) continue;
            if (this->bucketOf(s[i]) == bucket) return 1;
        }
        return 0;
    }

    void buildIndex(void) {
        int napps = (int)this->apps.length();
        this->sorted.clear();
        for (int i = 0; i < napps; i++) this->sorted.push((uint16_t)i);
        for (int si = 1; si < napps; si++) {
            uint16_t key = this->sorted.at((size_t)si);
            int j = si - 1;
            while (j >= 0 && this->cmpNames((int)this->sorted.at((size_t)j), (int)key) > 0) {
                this->sorted.set((size_t)(j + 1), this->sorted.at((size_t)j));
                j--;
            }
            this->sorted.set((size_t)(j + 1), key);
        }
        int pos = 0;
        this->order.clear();
        for (int bb = 0; bb < 27; bb++) {
            this->bucket_start[bb] = pos;
            for (int k = 0; k < napps; k++) {
                int ai = (int)this->sorted.at((size_t)k);
                if (this->hasWordInitial(this->name(ai), bb)) {
                    if (pos < LCH_MAX_APPS * 6) {
                        this->order.push((uint16_t)ai);
                        pos++;
                    }
                }
            }
            this->bucket_end[bb] = pos;
        }
    }

    int indexDir(const char *dir, const char *suffix) {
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
            char nm[512];
            size_t take = nl - sl;
            if (take >= sizeof(nm)) take = sizeof(nm) - 1;
            memcpy(nm, n, take);
            nm[take] = '\0';
            if (this->add(nm, full)) added++;
        }
        closedir(d);
        return added;
    }

    void init(void) {
        if (this->ready) return;
        this->indexDir("/Applications", ".app");
        this->indexDir("/Applications/Utilities", ".app");
        this->indexDir("/System/Applications", ".app");
        this->indexDir("/System/Applications/Utilities", ".app");
        const char *home = getenv("HOME");
        if (home != NULL) {
            char userapps[1024];
            snprintf(userapps, sizeof(userapps), "%s/Applications", home);
            this->indexDir(userapps, ".app");
        }
        this->buildIndex();
        this->ready = 1;
    }

    /* ----------------------------------------------------- learned history */

    void historyPath(char *out, size_t cap) {
        const char *home = getenv("HOME");
        if (home == NULL) home = "/tmp";
        snprintf(out, cap, "%s/Library/Application Support/macos-launcher/history.tsv", home);
    }

    void historyLoad(void) {
        if (this->hist_loaded) return;
        this->hist_loaded = 1;
        char pathbuf[1024];
        this->historyPath(pathbuf, sizeof(pathbuf));
        FILE *f = fopen(pathbuf, "r");
        if (f == NULL) return;
        char line[256];
        while (fgets(line, sizeof(line), f) != NULL && (int)this->history.length() < LCH_HISTORY_MAX) {
            char *tab = strchr(line, '\t');
            if (tab == NULL) continue;
            *tab = '\0';
            int count = atoi(tab + 1);
            if (count <= 0) continue;
            size_t len = strlen(line);
            if (len >= 128) len = 127;
            HistoryEntry e = HistoryEntry();
            e.key_off = (uint32_t)this->hist_pool.len();
            for (size_t k = 0; k < len; k++) this->hist_pool.push_back(line[k]);
            e.count = count;
            this->history.push(e);
        }
        fclose(f);
    }

    int historyCount(const char *key) {
        this->historyLoad();
        for (int i = 0; i < (int)this->history.length(); i++) {
            HistoryEntry e = this->history.at((size_t)i);
            const char *k = this->hist_pool.c_str() + e.key_off;
            if (strcmp(k, key) == 0) return e.count;
        }
        return 0;
    }

    int historyBump(const char *key, int delta) {
        this->historyLoad();
        if (this->historyCount(key) == 0 && (int)this->history.length() < LCH_HISTORY_MAX) {
            HistoryEntry e = HistoryEntry();
            e.key_off = (uint32_t)this->hist_pool.len();
            size_t klen = strlen(key);
            if (klen > 127) klen = 127;
            for (size_t k = 0; k < klen; k++) this->hist_pool.push_back(key[k]);
            e.count = 0;
            this->history.push(e);
        }
        for (int i = 0; i < (int)this->history.length(); i++) {
            HistoryEntry e = this->history.at((size_t)i);
            const char *k = this->hist_pool.c_str() + e.key_off;
            if (strcmp(k, key) == 0) {
                e.count += delta;
                if (e.count < 0) e.count = 0;
                this->history.set((size_t)i, e);
                char pathbuf[1024];
                this->historyPath(pathbuf, sizeof(pathbuf));
                /* make sure the folder exists */
                char dir[1024];
                snprintf(dir, sizeof(dir), "%s", pathbuf);
                char *slash = strrchr(dir, '/');
                if (slash != NULL) {
                    *slash = '\0';
                    char mkdir_cmd[1100];
                    snprintf(mkdir_cmd, sizeof(mkdir_cmd), "mkdir -p \"%s\"", dir);
                    if (system(mkdir_cmd) != 0) { /* best effort */ }
                }
                FILE *f = fopen(pathbuf, "w");
                if (f != NULL) {
                    for (int j = 0; j < (int)this->history.length(); j++) {
                        HistoryEntry h = this->history.at((size_t)j);
                        if (h.count > 0) fprintf(f, "%s\t%d\n", this->hist_pool.c_str() + h.key_off, h.count);
                    }
                    fclose(f);
                }
                return 1;
            }
        }
        return 0;
    }

    /* Fuzzy score of a query against an app name. Higher is better, -1 = no match. */
    int scoreName(const char *nm, const char *query) {
        const char *n = nm;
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

    const char *candidateKey(const LchCandidate *c) {
        if (c->app_index >= 0) return this->name(c->app_index);
        return this->commands.nameOf(c->cmd_index);
    }

    int cmpCandidate(const LchCandidate *a, const LchCandidate *b) {
        if (a->exact != b->exact) return a->exact ? -1 : 1;
        if (a->learned != b->learned) return a->learned ? -1 : 1;
        if (a->prefix != b->prefix) return a->prefix ? -1 : 1;
        if (a->score != b->score) return b->score - a->score;
        const char *na = this->candidateKey(a);
        const char *nb = this->candidateKey(b);
        int cmp = strcasecmp(na, nb);
        if (cmp != 0) return cmp;
        return a->app_index - b->app_index;
    }

    int scoreAny(const char *names[], int nnames, const char *q, int *prefix_flag) {
        int best = -1;
        *prefix_flag = 0;
        size_t ql = strlen(q);
        for (int i = 0; i < nnames; i++) {
            if (names[i] == NULL) continue;
            int sc = this->scoreName(names[i], q);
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
    int query(CPLUS_NULLABLE const char *query_text, int limit, LchHit *out) {
        if (limit <= 0 || out == NULL) return 0;
        const char *q = query_text;
        if (q == NULL) q = "";
        LchHit *dst = out;
        LchCandidate cands[LCH_MAX_APPS + 32];
        int nc = 0;
        int napps = (int)this->apps.length();
        if (q[0] == '\0') {
            for (int k = 0; k < napps; k++) {
                int ai = (int)this->sorted.at((size_t)k);
                cands[nc].score = 0;
                cands[nc].app_index = ai;
                cands[nc].cmd_index = -1;
                cands[nc].exact = 0;
                cands[nc].learned = 0;
                cands[nc].prefix = 0;
                nc++;
            }
        } else {
            int b = this->bucketOf(q[0]);
            int b0 = this->bucket_start[b];
            int b1 = this->bucket_end[b];
            size_t ql = strlen(q);
            for (int k = b0; k < b1; k++) {
                int ai = (int)this->order.at((size_t)k);
                const char *nm = this->name(ai);
                int sc = this->scoreName(nm, q);
                if (sc < 0) continue;
                cands[nc].score = sc;
                cands[nc].app_index = ai;
                cands[nc].cmd_index = -1;
                cands[nc].exact = strcasecmp(nm, q) == 0 ? 1 : 0;
                cands[nc].learned = this->historyCount(nm) > 0 ? 1 : 0;
                cands[nc].prefix = strncasecmp(nm, q, ql) == 0 ? 1 : 0;
                nc++;
            }
            for (int ci = 0; ci < this->commands.count(); ci++) {
                const char *names[4];
                names[0] = this->commands.nameOf(ci);
                names[1] = this->commands.aliasOf(ci, 0);
                names[2] = this->commands.aliasOf(ci, 1);
                names[3] = this->commands.aliasOf(ci, 2);
                int prefix_flag = 0;
                int sc = this->scoreAny(names, 4, q, &prefix_flag);
                if (sc < 0) continue;
                cands[nc].score = sc;
                cands[nc].app_index = -1;
                cands[nc].cmd_index = ci;
                cands[nc].exact = strcasecmp(this->commands.nameOf(ci), q) == 0 ? 1 : 0;
                cands[nc].learned = this->historyCount(this->commands.idOf(ci)) > 0 ? 1 : 0;
                cands[nc].prefix = prefix_flag;
                nc++;
            }
        }
        /* insertion sort candidates (best first) */
        for (int qi = 1; qi < nc; qi++) {
            LchCandidate key = cands[qi];
            int j = qi - 1;
            while (j >= 0 && this->cmpCandidate(&cands[j], &key) > 0) {
                cands[j + 1] = cands[j];
                j--;
            }
            cands[j + 1] = key;
        }
        int n = nc < limit ? nc : limit;
        for (int oi = 0; oi < n; oi++) {
            dst[oi].score = cands[oi].score;
            if (cands[oi].app_index >= 0) {
                dst[oi].name = this->name(cands[oi].app_index);
                dst[oi].path = this->path(cands[oi].app_index);
            } else {
                dst[oi].name = this->commands.nameOf(cands[oi].cmd_index);
                snprintf(this->cmd_paths[cands[oi].cmd_index], 64, "cmd:%s", this->commands.idOf(cands[oi].cmd_index));
                dst[oi].path = this->cmd_paths[cands[oi].cmd_index];
            }
        }
        return n;
    }

    /* Run a hit: open an app or perform a built-in command. Records the choice in
     * the learned history so it ranks higher next time. */
    int executeHit(const LchHit *hit) {
        if (hit == NULL) return -1;
        int rc = 0;
        if (strncmp(hit->path, "cmd:", 4) == 0) {
            const char *id = hit->path + 4;
            rc = -1;
            int ci = this->commands.findId(id);
            if (ci >= 0) rc = this->commands.run(ci);
            this->historyBump(id, 1);
            return rc;
        }
        rc = lch_open_path(hit->path);
        this->historyBump(hit->name, 1);
        return rc;
    }

    /* ---------------------------------------------------------- selftest */

    int selftest(void) {
        int pass = 0, total = 0;
        Launcher idx = Launcher();
        idx.add("Google Chrome", "/Applications/Google Chrome.app");
        idx.add("Chromium", "/Applications/Chromium.app");
        idx.add("Chess", "/System/Applications/Chess.app");
        idx.add("Character Viewer", "/System/Applications/Character Viewer.app");
        idx.add("Chrome Canary", "/Applications/Chrome Canary.app");
        idx.add("Calculator", "/System/Applications/Calculator.app");
        idx.add("Finder", "/System/Applications/Finder.app");
        idx.add("Activity Monitor", "/System/Applications/Activity Monitor.app");
        idx.add("chat", "/Applications/chat.app");
        idx.buildIndex();

        LchHit hits[16];
        int n = idx.query("chr", 8, hits);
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
        n = idx.query("ch", 16, hits);
        if (n >= 4 && strcmp(hits[0].name, "chat") == 0) pass++;
        else printf("FAIL: exact match should win for 'ch', top=%s\n", n > 0 ? hits[0].name : "<none>");

        total++;
        n = idx.query("chrome", 16, hits);
        int g_pos = -1, c_pos = -1;
        for (int ci = 0; ci < n; ci++) {
            if (strcmp(hits[ci].name, "Google Chrome") == 0) g_pos = ci;
            if (strcmp(hits[ci].name, "Chrome Canary") == 0) c_pos = ci;
        }
        if (n == 2 && c_pos == 0 && g_pos == 1) pass++;
        else printf("FAIL: 'chrome' ranking n=%d canary=%d google=%d\n", n, c_pos, g_pos);

        total++;
        n = idx.query("zzzz", 8, hits);
        if (n == 0) pass++;
        else printf("FAIL: nonsense query returned %d\n", n);

        total++;
        n = idx.query("", 32, hits);
        if (n == (int)idx.apps.length()) pass++;
        else printf("FAIL: empty query returned %d of %d\n", n, (int)idx.apps.length());

        total++;
        n = idx.query("am", 8, hits);
        int am_ok = 0;
        for (int ai = 0; ai < n; ai++) if (strcmp(hits[ai].name, "Activity Monitor") == 0) am_ok = 1;
        if (am_ok) pass++;
        else printf("FAIL: word-boundary 'am' did not match Activity Monitor\n");

        total++;
        int buckets_ok = idx.bucket_start[0] == 0 && idx.bucket_end[26] <= LCH_MAX_APPS * 6;
        int prev_end = 0;
        for (int bi = 0; bi < 27; bi++) {
            if (idx.bucket_end[bi] < idx.bucket_start[bi]) buckets_ok = 0;
            if (bi > 0 && idx.bucket_start[bi] != prev_end) buckets_ok = 0;
            prev_end = idx.bucket_end[bi];
        }
        /* "Google Chrome" must be registered in both G and C buckets */
        if (buckets_ok && idx.bucket_end[2] - idx.bucket_start[2] >= 4 &&
            idx.bucket_end[6] - idx.bucket_start[6] >= 1) pass++;
        else printf("FAIL: prefix index buckets malformed\n");

        printf("macos-launcher selftest: %d/%d checks, synthetic apps=%d\n", pass, total, (int)idx.apps.length());
        if (pass == total) {
            printf("SELFTEST PASS %d/%d\n", pass, total);
            return 0;
        }
        printf("SELFTEST FAIL %d/%d\n", pass, total);
        return 1;
    }

    /* -------------------------------------------------------------- GUI */

    int runGui(CPLUS_NULLABLE const char *initial_query) {
        this->init();
        cplus_gfx_window g = {0};
        if (!cplus_gfx_open(&g, "macos-launcher", 720, 520)) return 1;
        SDL_StartTextInput(g.window);
        string<arena> query = "";
        if (initial_query != NULL) {
            size_t ilen = strlen(initial_query);
            if (ilen > sizeof(char) * (LCH_MAX_QUERY - 1)) ilen = LCH_MAX_QUERY - 1;
            for (size_t k = 0; k < ilen; k++) query.push_back(initial_query[k]);
        }
        int selected = 0;
        int running = 1;
        for (int frame = 0; running; frame++) {
            LchHit hits[16];
            int n = this->query(query.c_str(), 12, hits);
            if (selected >= n) selected = n > 0 ? n - 1 : 0;
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_QUIT) running = 0;
                else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                    const char *t = ev.text.text;
                    if (t != NULL) {
                        size_t ql = query.len();
                        size_t tl = strlen(t);
                        if (ql + tl < (size_t)(sizeof(char) * (LCH_MAX_QUERY - 1))) {
                            query.append(t);
                        }
                        selected = 0;
                    }
                } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                    SDL_Keycode key = ev.key.key;
                    if (key == SDLK_ESCAPE) running = 0;
                    else if (key == SDLK_BACKSPACE) {
                        if (query.len() > 0) query.pop_back();
                        selected = 0;
                    } else if (key == SDLK_DOWN) {
                        if (selected + 1 < n) selected++;
                    } else if (key == SDLK_UP) {
                        if (selected > 0) selected--;
                    } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                        if (n > 0 && selected < n) this->executeHit(&hits[selected]);
                    }
                }
            }
            cplus_gfx_clear(&g, 24, 27, 36);
            cplus_gfx_rect(&g, 24, 24, 672, 44, 40, 46, 64);
            cplus_gfx_color(&g, 240, 242, 248);
            char line[320];
            snprintf(line, sizeof(line), "> %s", query.c_str());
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

    /* ------------------------------------------------------------- CLI */

    int cli(int argc, char **argv) {
        char **args = argv;
        CPLUS_NULLABLE const char *query_text = NULL;
        int limit = 10;
        int json = 0;
        for (int i = 1; i < argc; i++) {
            if (strcmp(args[i], "--selftest") == 0) {
                return this->selftest();
            } else if (strcmp(args[i], "--list") == 0) {
                this->init();
                for (int k = 0; k < (int)this->apps.length(); k++) {
                    int ai = (int)this->sorted.at((size_t)k);
                    printf("%s\t%s\n", this->name(ai), this->path(ai));
                }
                return 0;
            } else if (strcmp(args[i], "--bench") == 0) {
                this->init();
                LchHit bh[16];
                const int iters = 20000;
                struct timespec t0;
                struct timespec t1;
                clock_gettime(CLOCK_MONOTONIC, &t0);
                int hitsum = 0;
                for (int bi = 0; bi < iters; bi++) hitsum += this->query("chr", 10, bh);
                clock_gettime(CLOCK_MONOTONIC, &t1);
                double ns = (double)(t1.tv_sec - t0.tv_sec) * 1e9 + (double)(t1.tv_nsec - t0.tv_nsec);
                printf("query_us_per_query=%.3f\n", ns / (double)iters / 1000.0);
                printf("avg_hits=%.2f\n", (double)hitsum / (double)iters);
                printf("indexed_apps=%d\n", (int)this->apps.length());
                return 0;
            } else if (strcmp(args[i], "--count") == 0) {
                this->init();
                printf("%d\n", (int)this->apps.length());
                return 0;
            } else if (strcmp(args[i], "--query") == 0 && i + 1 < argc) {
                query_text = args[i + 1];
                i++;
            } else if (strcmp(args[i], "--limit") == 0 && i + 1 < argc) {
                limit = atoi(args[i + 1]);
                if (limit < 1) limit = 1;
                if (limit > 64) limit = 64;
                i++;
            } else if (strcmp(args[i], "--json") == 0) {
                json = 1;
            } else if (strcmp(args[i], "--commands") == 0) {
                for (int ci = 0; ci < this->commands.count(); ci++) {
                    this->commands.printLine(ci);
                }
                return 0;
            } else if (strcmp(args[i], "--run") == 0 && i + 1 < argc) {
                this->init();
                LchHit rh[8];
                int rn = this->query(args[i + 1], 8, rh);
                if (rn <= 0) {
                    fprintf(stderr, "run: nothing matches '%s'\n", args[i + 1]);
                    return 1;
                }
                int rc = this->executeHit(&rh[0]);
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
                return this->runGui(q);
            }
        }
        if (query_text != NULL) {
            this->init();
            LchHit hits[64];
            int n = this->query(query_text, limit, hits);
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
        return this->runGui(NULL);
    }
};

int launcher_query_into(CPLUS_NULLABLE const char *q, int max, LchHit *out) {
    Launcher launcher = Launcher();
    launcher.init();
    return launcher.query(q, max, out);
}

int launcher_app_count(void) {
    Launcher launcher = Launcher();
    launcher.init();
    return (int)launcher.apps.length();
}

int launcher_run_gui(CPLUS_NULLABLE const char *initial_query) {
    Launcher launcher = Launcher();
    return launcher.runGui(initial_query);
}

int main(int argc, char **argv) {
    Launcher launcher = Launcher();
    return launcher.cli(argc, argv);
}
