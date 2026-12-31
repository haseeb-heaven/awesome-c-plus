/*
 * e-journal — Modern C+ port of awesome-goose src/gui/e_journal (Goose).
 *
 * Quiet, local-first desktop journal: two-pane notebook (search + tag pills +
 * entry list on the left, multi-line writing surface on the right), four
 * persistent themes (Warm, Dark, Slate, Forest), undo-capable body editor with
 * live word/character counts and unsaved indicator, create/edit/save/duplicate/
 * confirmed-delete, atomic JSON persistence and backup export/import, UTC
 * timestamps formatted from Unix seconds.
 *
 *   e-journal                          open the SDL3 window
 *   e-journal --selftest               headless model/JSON/editor checks
 *   e-journal --demo                   start from the 4 seeded demo entries
 *   e-journal --db FILE                alternate JSON database path
 *   e-journal --theme warm|dark|slate|forest
 *   e-journal --frames N --shot FILE   render and save a PNG frame
 *   e-journal --script FILE            drive real input events from a script
 *   e-journal --bench N                time N rendered frames (JSON row)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <cplus/string.h>
#include "../../common/cui.hp"

#define THEME_WARM 0
#define THEME_DARK 1
#define THEME_SLATE 2
#define THEME_FOREST 3

#define VIEW_JOURNAL 0
#define VIEW_SETTINGS 1

#define MAX_ENTRIES 64
#define TITLE_MAX 128
#define TAGS_MAX 128
#define BODY_MAX 4096

/* ---------------- small text helpers ---------------- */

static void copy_bounded(char *dst, const char *src, int cap) {
    if (cap <= 0)
        return;
    int n = (int)strlen(src);
    if (n > cap - 1)
        n = cap - 1;
    memcpy(dst, src, (size_t)n);
    dst[n] = 0;
}

static void trim_copy(const char *s, char *out, int out_sz) {
    int a = 0;
    int b = (int)strlen(s);
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    int n = b - a;
    if (n > out_sz - 1) n = out_sz - 1;
    if (n < 0) n = 0;
    memcpy(out, s + a, (size_t)n);
    out[n] = 0;
}

static char lower_ascii(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static int contains_icase(const char *haystack, const char *needle) {
    int nl = (int)strlen(needle);
    int hl = (int)strlen(haystack);
    if (nl == 0) return 1;
    if (nl > hl) return 0;
    for (int i = 0; i <= hl - nl; i++) {
        int matched = 1;
        for (int j = 0; j < nl; j++) {
            if (lower_ascii(haystack[i + j]) != lower_ascii(needle[j])) {
                matched = 0;
                break;
            }
        }
        if (matched) return 1;
    }
    return 0;
}

static int count_words(const char *s) {
    int words = 0;
    int in_w = 0;
    for (const char *p = s; *p; p++) {
        int ws = (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r');
        if (ws)
            in_w = 0;
        else if (!in_w) {
            words++;
            in_w = 1;
        }
    }
    return words;
}

static long now_epoch(void) {
    return (long)time(NULL);
}

/* Civil UTC timestamp from Unix seconds: "YYYY-MM-DD HH:MM:SS UTC". */
static void format_ts(long ts, char *out, int out_sz) {
    long days = ts / 86400;
    long rem = ts % 86400;
    if (rem < 0) {
        rem += 86400;
        days--;
    }
    long z = days + 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    long doe = z - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long y = yoe + era * 400;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long mp = (5 * doy + 2) / 153;
    long d = doy - (153 * mp + 2) / 5 + 1;
    long m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2)
        y += 1;
    long hh = rem / 3600;
    long mm = (rem % 3600) / 60;
    long ss = rem % 60;
    snprintf(out, (size_t)out_sz, "%04ld-%02ld-%02ld %02ld:%02ld:%02ld UTC", y, m, d, hh, mm, ss);
}

static void truncate_ellipsis(const char *s, int max_len, char *out, int out_sz) {
    int n = (int)strlen(s);
    if (n <= max_len) {
        copy_bounded(out, s, out_sz);
        return;
    }
    int keep = max_len - 3;
    if (keep < 0) keep = 0;
    if (keep > out_sz - 4) keep = out_sz - 4;
    memcpy(out, s, (size_t)keep);
    out[keep] = 0;
    strncat(out, "...", (size_t)(out_sz - keep - 1));
}

/* ---------------- theme palette ---------------- */

class Palette {
public:
    const char *name;
    const char *key;
    int is_dark;
    CuiColor bg;
    CuiColor sidebar;
    CuiColor field;
    CuiColor text;
    CuiColor weak_text;
    CuiColor accent;
    CuiColor accent_text;
    CuiColor accent_soft;
    CuiColor hover;
    CuiColor stroke;
    CuiColor danger;
    CuiColor on_danger;
    CuiColor success;

    Palette();
    void load(int t);
    int theme_from_name(const char *s);
};

Palette::Palette() {
    this->load(THEME_WARM);
}

void Palette::load(int t) {
    if (t == THEME_DARK) {
        this->name = "Dark"; this->key = "dark"; this->is_dark = 1;
        this->bg = cui_rgb(21, 20, 25); this->sidebar = cui_rgb(29, 27, 33); this->field = cui_rgb(36, 33, 40);
        this->text = cui_rgb(234, 226, 212); this->weak_text = cui_rgb(164, 154, 139); this->accent = cui_rgb(212, 162, 76);
        this->accent_text = cui_rgb(27, 23, 16); this->accent_soft = cui_rgb(69, 58, 37); this->hover = cui_rgb(43, 40, 48);
        this->stroke = cui_rgb(55, 50, 60); this->danger = cui_rgb(229, 133, 122); this->on_danger = cui_rgb(35, 18, 16);
        this->success = cui_rgb(143, 191, 135);
        return;
    }
    if (t == THEME_SLATE) {
        this->name = "Slate"; this->key = "slate"; this->is_dark = 1;
        this->bg = cui_rgb(18, 22, 28); this->sidebar = cui_rgb(24, 30, 38); this->field = cui_rgb(32, 40, 50);
        this->text = cui_rgb(227, 234, 242); this->weak_text = cui_rgb(147, 161, 179); this->accent = cui_rgb(95, 168, 211);
        this->accent_text = cui_rgb(13, 20, 27); this->accent_soft = cui_rgb(42, 63, 82); this->hover = cui_rgb(35, 45, 57);
        this->stroke = cui_rgb(51, 64, 78); this->danger = cui_rgb(224, 122, 122); this->on_danger = cui_rgb(27, 15, 16);
        this->success = cui_rgb(127, 200, 169);
        return;
    }
    if (t == THEME_FOREST) {
        this->name = "Forest"; this->key = "forest"; this->is_dark = 0;
        this->bg = cui_rgb(241, 244, 236); this->sidebar = cui_rgb(228, 234, 219); this->field = cui_rgb(249, 251, 245);
        this->text = cui_rgb(45, 58, 46); this->weak_text = cui_rgb(109, 124, 106); this->accent = cui_rgb(63, 107, 79);
        this->accent_text = cui_rgb(247, 251, 247); this->accent_soft = cui_rgb(201, 220, 201); this->hover = cui_rgb(221, 230, 213);
        this->stroke = cui_rgb(200, 211, 192); this->danger = cui_rgb(166, 75, 60); this->on_danger = cui_rgb(255, 247, 242);
        this->success = cui_rgb(63, 107, 79);
        return;
    }
    this->name = "Warm"; this->key = "warm"; this->is_dark = 0;
    this->bg = cui_rgb(246, 241, 231); this->sidebar = cui_rgb(239, 231, 217); this->field = cui_rgb(252, 249, 243);
    this->text = cui_rgb(59, 50, 39); this->weak_text = cui_rgb(122, 107, 89); this->accent = cui_rgb(150, 78, 38);
    this->accent_text = cui_rgb(255, 249, 241); this->accent_soft = cui_rgb(228, 211, 184); this->hover = cui_rgb(234, 224, 206);
    this->stroke = cui_rgb(217, 203, 182); this->danger = cui_rgb(166, 58, 46); this->on_danger = cui_rgb(255, 247, 242);
    this->success = cui_rgb(63, 107, 63);
}

int Palette::theme_from_name(const char *s) {
    if (strcmp(s, "dark") == 0 || strcmp(s, "Dark") == 0) return THEME_DARK;
    if (strcmp(s, "slate") == 0 || strcmp(s, "Slate") == 0) return THEME_SLATE;
    if (strcmp(s, "forest") == 0 || strcmp(s, "Forest") == 0) return THEME_FOREST;
    return THEME_WARM;
}

/* ---------------- tags ---------------- */

class TagList {
public:
    char items[16][32];
    int n;

    void split(const char *raw);
    const char *item(int idx);
    int has(const char *tag);
    void add_unique(const char *tag);
    void normalize(const char *raw, char *out, int out_sz);
};

const char *TagList::item(int idx) {
    if (idx < 0 || idx >= this->n || idx >= 16)
        return "";
    return this->items[idx];
}

void TagList::add_unique(const char *tag) {
    for (int k = 0; k < this->n; k++) {
        if (strcmp(this->items[k], tag) == 0)
            return;
    }
    if (this->n < 16)
        copy_bounded(this->items[this->n++], tag, 32);
}

void TagList::split(const char *raw) {
    this->n = 0;
    int len = (int)strlen(raw);
    int start = 0;
    for (int i = 0; i <= len; i++) {
        if (i == len || raw[i] == ',') {
            char part[64];
            int n = i - start;
            if (n > 62) n = 62;
            memcpy(part, raw + start, (size_t)n);
            part[n] = 0;
            char clean[64];
            trim_copy(part, clean, sizeof(clean));
            if (clean[0] != 0)
                this->add_unique(clean);
            start = i + 1;
        }
    }
}

int TagList::has(const char *tag) {
    for (int i = 0; i < this->n; i++) {
        if (strcmp(this->items[i], tag) == 0)
            return 1;
    }
    return 0;
}

void TagList::normalize(const char *raw, char *out, int out_sz) {
    this->split(raw);
    out[0] = 0;
    for (int i = 0; i < this->n; i++) {
        if (i > 0)
            strncat(out, ", ", (size_t)(out_sz - strlen(out) - 1));
        strncat(out, this->items[i], (size_t)(out_sz - strlen(out) - 1));
    }
}

/* ---------------- journal entry ---------------- */

class Entry {
public:
    long id;
    long revision;
    long created_at;
    long updated_at;
    char title[TITLE_MAX];
    char tags[TAGS_MAX];
    char body[BODY_MAX];

    Entry();
    void copy_from(Entry *src);
    void set_title(const char *s);
    void set_tags(const char *s);
    void set_body(const char *s);
    const char *title_c(void);
    const char *tags_c(void);
    const char *body_c(void);
    int has_tag(const char *tag);
    int matches(const char *query);
};

Entry::Entry() {
    this->id = 0;
    this->revision = 1;
    this->created_at = 0;
    this->updated_at = 0;
    this->title[0] = 0;
    this->tags[0] = 0;
    this->body[0] = 0;
}

void Entry::copy_from(Entry *src) {
    this->id = src->id;
    this->revision = src->revision;
    this->created_at = src->created_at;
    this->updated_at = src->updated_at;
    copy_bounded(this->title, src->title_c(), TITLE_MAX);
    copy_bounded(this->tags, src->tags_c(), TAGS_MAX);
    copy_bounded(this->body, src->body_c(), BODY_MAX);
}

void Entry::set_title(const char *s) {
    copy_bounded(this->title, s, TITLE_MAX);
}

void Entry::set_tags(const char *s) {
    copy_bounded(this->tags, s, TAGS_MAX);
}

void Entry::set_body(const char *s) {
    copy_bounded(this->body, s, BODY_MAX);
}

const char *Entry::title_c(void) {
    return this->title;
}

const char *Entry::tags_c(void) {
    return this->tags;
}

const char *Entry::body_c(void) {
    return this->body;
}

int Entry::has_tag(const char *tag) {
    if (tag == NULL || tag[0] == 0)
        return 1;
    TagList tl;
    tl.split(this->tags);
    return tl.has(tag);
}

int Entry::matches(const char *query) {
    return contains_icase(this->title, query) || contains_icase(this->body, query) ||
           contains_icase(this->tags, query);
}

/* ---------------- JSON writer ---------------- */

class JsonOut {
public:
    string data;

    JsonOut();
    void reset(void);
    const char *text(void);
    void push(const char *s);
    void push_ch(char c);
    void push_json_string(const char *s);
    void push_int(long v);
};

JsonOut::JsonOut() {
    this->data.clear();
}

void JsonOut::reset(void) {
    this->data.clear();
}

const char *JsonOut::text(void) {
    return this->data.c_str();
}

void JsonOut::push(const char *s) {
    this->data.append(s);
}

void JsonOut::push_ch(char c) {
    this->data.push_back(c);
}

void JsonOut::push_json_string(const char *s) {
    this->push_ch('"');
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"') this->push("\\\"");
        else if (c == '\\') this->push("\\\\");
        else if (c == '\n') this->push("\\n");
        else if (c == '\r') this->push("\\r");
        else if (c == '\t') this->push("\\t");
        else if (c < 0x20) {
            char tmp[8];
            snprintf(tmp, sizeof(tmp), "\\u%04x", (int)c);
            this->push(tmp);
        } else {
            this->push_ch((char)c);
        }
    }
    this->push_ch('"');
}

void JsonOut::push_int(long v) {
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%ld", v);
    this->push(tmp);
}

/* --- minimal JSON reader for the journal schema --- */

static const char *j_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

static CPLUS_NULLABLE const char *j_string(const char *p, CPLUS_NULLABLE char *out, int out_sz) {
    if (*p != '"')
        return NULL;
    p++;
    int o = 0;
    while (*p != 0 && *p != '"') {
        char c = *p++;
        if (c == '\\') {
            char e = *p++;
            if (e == 'n') c = '\n';
            else if (e == 't') c = '\t';
            else if (e == 'r') c = '\r';
            else if (e == 'b') c = '\b';
            else if (e == 'f') c = '\f';
            else if (e == 'u') {
                char hex[5];
                for (int i = 0; i < 4; i++) {
                    if (p[i] == 0)
                        return NULL;
                    hex[i] = p[i];
                }
                hex[4] = 0;
                p += 4;
                long cp = strtol(hex, NULL, 16);
                c = cp < 128 ? (char)cp : '?';
            } else {
                c = e;
            }
            if (out != NULL && o < out_sz - 1)
                out[o++] = c;
        } else {
            if (out != NULL && o < out_sz - 1)
                out[o++] = c;
        }
    }
    if (*p != '"')
        return NULL;
    if (out != NULL && out_sz > 0)
        out[o] = 0;
    return p + 1;
}

static CPLUS_NULLABLE const char *j_int(const char *p, long *out) {
    CPLUS_NULLABLE char *end = nullptr;
    long v = strtol(p, &end, 10);
    if (end == p)
        return NULL;
    *out = v;
    return end;
}

static CPLUS_NULLABLE const char *j_skip_value(const char *p) {
    p = j_ws(p);
    if (*p == '"') {
        p = j_string(p, nullptr, 0);
        return p;
    }
    if (*p == '{' || *p == '[') {
        char open = *p;
        char close = open == '{' ? '}' : ']';
        int depth = 0;
        while (*p != 0) {
            if (*p == '"') {
                p = j_string(p, nullptr, 0);
                if (p == NULL)
                    return NULL;
                continue;
            }
            if (*p == open) depth++;
            else if (*p == close) {
                depth--;
                if (depth == 0)
                    return p + 1;
            }
            p++;
        }
        return NULL;
    }
    while (*p != 0 && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t')
        p++;
    return p;
}

/* ---------------- journal store ---------------- */

class JournalStore {
public:
    int theme;
    long next_id;
    int n;
    Entry entries[MAX_ENTRIES];
    JsonOut json;

    JournalStore();
    void reset(void);
    void seed_demo(void);
    long find_index(long id);
    void copy_from(JournalStore *src);
    void encode_json(JsonOut *out);
    int save_file(const char *path);
    int decode_json(const char *text, char *err, int err_sz);
    int load_file(const char *path, char *err, int err_sz);
    void collect_tags(TagList *out);
};

JournalStore::JournalStore() {
    this->json = JsonOut();
    this->reset();
}

void JournalStore::reset(void) {
    this->theme = THEME_WARM;
    this->next_id = 1;
    this->n = 0;
    for (int i = 0; i < MAX_ENTRIES; i++)
        this->entries[i] = Entry();
}

void JournalStore::copy_from(JournalStore *src) {
    this->theme = src->theme;
    this->next_id = src->next_id;
    this->n = src->n;
    for (int i = 0; i < src->n; i++)
        this->entries[i].copy_from(&src->entries[i]);
}

void JournalStore::seed_demo(void) {
    this->reset();
    this->theme = THEME_WARM;
    this->next_id = 5;
    this->n = 4;

    Entry *e = &this->entries[0];
    e->id = 4; e->revision = 3; e->created_at = 1795136400; e->updated_at = 1795140000;
    e->set_title("Morning Notes on Goose Architecture");
    e->set_tags("systems, goose, reflection");
    e->set_body(
                 "Spent the morning exploring Goose's stack-based ownership\n"
                 "and value semantics.\n\n"
                 "No garbage collector pauses, explicit copies via copy(x),\n"
                 "and single-pass C23 codegen make desktop apps responsive.\n\n"
                 "Next up:\n"
                 "- Keep entries local-first with atomic JSON writes\n"
                 "- Maintain all four calm notebook themes\n"
                 "  (Warm, Dark, Slate, Forest)\n"
                 "- Keep search and tag filtering instantaneous");

    e = &this->entries[1];
    e->id = 3; e->revision = 2; e->created_at = 1795050000; e->updated_at = 1795054200;
    e->set_title("Ridge Trail & Cedar Creek");
    e->set_tags("outdoors, photography");
    e->set_body("Crisp morning air at 1,800m elevation.\nLight mist across the valley before sunrise.");

    e = &this->entries[2];
    e->id = 2; e->revision = 1; e->created_at = 1794963600; e->updated_at = 1794963600;
    e->set_title("Reading List - Fall 2026");
    e->set_tags("books, notes");
    e->set_body("1. Designing Data-Intensive Applications\n2. Crafting Interpreters\n3. The Art of Doing Science and Engineering");

    e = &this->entries[3];
    e->id = 1; e->revision = 1; e->created_at = 1794877200; e->updated_at = 1794877200;
    e->set_title("Welcome to E-Journal (Goose Edition)");
    e->set_tags("journal, local-first");
    e->set_body("A quiet desktop notebook built in Goose with Nuklear, SDL3 GPU, and local JSON snapshots.");
}

long JournalStore::find_index(long id) {
    for (int i = 0; i < this->n; i++) {
        if (this->entries[i].id == id)
            return i;
    }
    return -1;
}

void JournalStore::collect_tags(TagList *out) {
    out->n = 0;
    for (int e = 0; e < this->n; e++) {
        TagList tl;
        tl.split(this->entries[e].tags_c());
        for (int i = 0; i < tl.n; i++)
            out->add_unique(tl.items[i]);
    }
}

void JournalStore::encode_json(JsonOut *out) {
    Palette pal;
    pal.load(this->theme);
    out->push("{\"version\":1,\"theme\":");
    out->push_json_string(pal.key);
    out->push(",\"next_id\":");
    out->push_int(this->next_id);
    out->push(",\"entries\":[");
    for (int i = 0; i < this->n; i++) {
        if (i > 0) out->push_ch(',');
        out->push_ch('{');
        out->push("\"id\":"); out->push_int(this->entries[i].id); out->push_ch(',');
        out->push("\"revision\":"); out->push_int(this->entries[i].revision); out->push_ch(',');
        out->push("\"created_at\":"); out->push_int(this->entries[i].created_at); out->push_ch(',');
        out->push("\"updated_at\":"); out->push_int(this->entries[i].updated_at); out->push_ch(',');
        out->push("\"title\":"); out->push_json_string(this->entries[i].title_c()); out->push_ch(',');
        out->push("\"tags\":"); out->push_json_string(this->entries[i].tags_c()); out->push_ch(',');
        out->push("\"body\":"); out->push_json_string(this->entries[i].body_c());
        out->push_ch('}');
    }
    out->push("]}\n");
}

int JournalStore::save_file(const char *path) {
    this->json.reset();
    this->encode_json(&this->json);
    const char *json = this->json.text();
    if (json == NULL)
        return 0;
    char tmp[640];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *fp = fopen(tmp, "wb");
    int ok = 0;
    if (fp != NULL) {
        size_t len = strlen(json);
        if (fwrite(json, 1, len, fp) == len)
            ok = 1;
        fclose(fp);
        if (ok) {
            if (rename(tmp, path) != 0)
                ok = 0;
        }
        if (!ok)
            remove(tmp);
    }
    return ok;
}

int JournalStore::decode_json(const char *text, char *err, int err_sz) {
    this->reset();
    if (err != NULL && err_sz > 0)
        err[0] = 0;
    const char *p = j_ws(text);
    if (*p != '{') {
        snprintf(err, (size_t)err_sz, "expected '{'");
        return 0;
    }
    p++;
    for (;;) {
        p = j_ws(p);
        if (*p == '}') {
            p++;
            break;
        }
        char key[64];
        p = j_string(p, key, sizeof(key));
        if (p == NULL) {
            snprintf(err, (size_t)err_sz, "bad object key");
            return 0;
        }
        p = j_ws(p);
        if (*p != ':') {
            snprintf(err, (size_t)err_sz, "expected ':'");
            return 0;
        }
        p = j_ws(p + 1);
        if (strcmp(key, "theme") == 0) {
            char val[32];
            p = j_string(p, val, sizeof(val));
            if (p == NULL) {
                snprintf(err, (size_t)err_sz, "bad theme");
                return 0;
            }
            Palette pal;
            this->theme = pal.theme_from_name(val);
        } else if (strcmp(key, "next_id") == 0) {
            long v = 0;
            p = j_int(p, &v);
            if (p == NULL) {
                snprintf(err, (size_t)err_sz, "bad next_id");
                return 0;
            }
            this->next_id = v;
        } else if (strcmp(key, "entries") == 0) {
            if (*p != '[') {
                snprintf(err, (size_t)err_sz, "entries must be an array");
                return 0;
            }
            p++;
            for (;;) {
                p = j_ws(p);
                if (*p == ']') {
                    p++;
                    break;
                }
                if (*p != '{') {
                    snprintf(err, (size_t)err_sz, "entry must be an object");
                    return 0;
                }
                Entry e = Entry();
                e.revision = 1;
                p++;
                for (;;) {
                    p = j_ws(p);
                    if (*p == '}') {
                        p++;
                        break;
                    }
                    char ek[64];
                    p = j_string(p, ek, sizeof(ek));
                    if (p == NULL) {
                        snprintf(err, (size_t)err_sz, "bad entry key");
                        return 0;
                    }
                    p = j_ws(p);
                    if (*p != ':') {
                        snprintf(err, (size_t)err_sz, "expected ':' in entry");
                        return 0;
                    }
                    p = j_ws(p + 1);
                    if (strcmp(ek, "id") == 0) {
                        p = j_int(p, &e.id);
                    } else if (strcmp(ek, "revision") == 0) {
                        p = j_int(p, &e.revision);
                    } else if (strcmp(ek, "created_at") == 0) {
                        p = j_int(p, &e.created_at);
                    } else if (strcmp(ek, "updated_at") == 0) {
                        p = j_int(p, &e.updated_at);
                    } else if (strcmp(ek, "title") == 0) {
                        p = j_string(p, e.title, TITLE_MAX);
                    } else if (strcmp(ek, "tags") == 0) {
                        p = j_string(p, e.tags, TAGS_MAX);
                    } else if (strcmp(ek, "body") == 0) {
                        p = j_string(p, e.body, BODY_MAX);
                    } else {
                        p = j_skip_value(p);
                    }
                    if (p == NULL) {
                        snprintf(err, (size_t)err_sz, "bad entry value");
                        return 0;
                    }
                    p = j_ws(p);
                    if (*p == ',') {
                        p++;
                        continue;
                    }
                    if (*p == '}') {
                        p++;
                        break;
                    }
                    snprintf(err, (size_t)err_sz, "expected ',' or '}' in entry");
                    return 0;
                }
                if (e.id >= this->next_id)
                    this->next_id = e.id + 1;
                if (this->n < MAX_ENTRIES)
                    this->entries[this->n++].copy_from(&e);
                p = j_ws(p);
                if (*p == ',') {
                    p++;
                    continue;
                }
                if (*p == ']') {
                    p++;
                    break;
                }
                snprintf(err, (size_t)err_sz, "expected ',' or ']' in entries");
                return 0;
            }
        } else {
            p = j_skip_value(p);
            if (p == NULL) {
                snprintf(err, (size_t)err_sz, "bad value");
                return 0;
            }
        }
        p = j_ws(p);
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p == '}') {
            p++;
            break;
        }
        snprintf(err, (size_t)err_sz, "expected ',' or '}'");
        return 0;
    }
    p = j_ws(p);
    if (*p != 0) {
        snprintf(err, (size_t)err_sz, "trailing data after object");
        return 0;
    }
    return 1;
}

int JournalStore::load_file(const char *path, char *err, int err_sz) {
    size_t got = 0;
    char *raw = cui_read_file(path, &got, 1024 * 1024);
    if (raw == NULL) {
        snprintf(err, (size_t)err_sz, "unable to read file");
        return 0;
    }
    int ok = this->decode_json(raw, err, err_sz);
    free(raw);
    return ok;
}

/* ---------------- button styles ---------------- */

class JournalButtons {
public:
    CuiButtonStyle primary;
    CuiButtonStyle soft;
    CuiButtonStyle ghost;
    CuiButtonStyle danger;
    CuiButtonStyle selected;

    JournalButtons();
    void adopt(Palette *p);
};

JournalButtons::JournalButtons() {
    this->primary = CuiButtonStyle();
    this->soft = CuiButtonStyle();
    this->ghost = CuiButtonStyle();
    this->danger = CuiButtonStyle();
    this->selected = CuiButtonStyle();
}

void JournalButtons::adopt(Palette *p) {
    this->primary.set(p->accent, p->accent, p->accent, p->accent_text, p->accent);
    this->soft.set(p->accent_soft, p->hover, p->accent_soft, p->text, p->stroke);
    this->ghost.set(p->sidebar, p->hover, p->accent_soft, p->text, p->stroke);
    this->danger.set(p->danger, p->danger, p->danger, p->on_danger, p->danger);
    this->selected.set(p->accent_soft, p->accent_soft, p->accent_soft, p->text, p->accent);
    this->primary.radius = 6.0;
    this->soft.radius = 6.0;
    this->ghost.radius = 6.0;
    this->danger.radius = 6.0;
    this->selected.radius = 6.0;
}

/* ---------------- application ---------------- */

class JournalApp {
public:
    JournalStore store;
    int view;
    long selected_id;
    int confirm_delete;
    CuiEdit title_edit;
    CuiEdit tags_edit;
    CuiEdit body_edit;
    CuiEdit search_edit;
    string filter_tag;
    string notice;
    int notice_err;
    string db_path;
    int demo;
    int frames_seen;

    JournalApp();
    void default_db_path(void);
    void set_notice(const char *s, int err);
    void set_filter_tag(const char *s);
    void load_entry_into_editors(long id);
    int dirty(void);
    int visible_count(void);
    void command(char **tok, int nt);
    void save_entry(void);
    void duplicate_entry(void);
    void delete_entry(void);
    void new_entry(void);
    void draw_label_button_mid(Cui *c, double x, double y, double w, double h, const char *label, int px, CuiColor col);
    int ui(Cui *c);
};

JournalApp::JournalApp() {
    this->store = JournalStore();
    this->view = VIEW_JOURNAL;
    this->selected_id = -1;
    this->confirm_delete = 0;
    this->title_edit = CuiEdit();
    this->title_edit.init(0);
    this->tags_edit = CuiEdit();
    this->tags_edit.init(0);
    this->body_edit = CuiEdit();
    this->body_edit.init(1);
    this->search_edit = CuiEdit();
    this->search_edit.init(0);
    this->filter_tag.clear();
    this->notice.clear();
    this->db_path.clear();
    this->notice_err = 0;
    this->demo = 0;
    this->frames_seen = 0;
}

void JournalApp::default_db_path(void) {
    const char *home = getenv("HOME");
    char buf[512];
    if (home != NULL && home[0] != 0)
        snprintf(buf, sizeof(buf), "%s/.heaven_e_journal.json", home);
    else
        snprintf(buf, sizeof(buf), "e_journal_data.json");
    this->db_path.clear();
    this->db_path.append(buf);
}

void JournalApp::set_notice(const char *s, int err) {
    this->notice.clear();
    this->notice.append(s);
    this->notice_err = err;
}

void JournalApp::set_filter_tag(const char *s) {
    this->filter_tag.clear();
    this->filter_tag.append(s);
}

void JournalApp::load_entry_into_editors(long id) {
    long idx = this->store.find_index(id);
    if (idx < 0)
        return;
    Entry *e = &this->store.entries[idx];
    this->title_edit.set(e->title_c());
    this->tags_edit.set(e->tags_c());
    this->body_edit.set(e->body_c());
    this->confirm_delete = 0;
}

int JournalApp::dirty(void) {
    long idx = this->store.find_index(this->selected_id);
    char clean[TITLE_MAX];
    trim_copy(this->title_edit.text(), clean, sizeof(clean));
    if (idx < 0) {
        char ctags[128];
        trim_copy(this->tags_edit.text(), ctags, sizeof(ctags));
        const char *body = this->body_edit.text();
        return clean[0] != 0 || ctags[0] != 0 || body[0] != 0;
    }
    Entry *orig = &this->store.entries[idx];
    char norm[TAGS_MAX];
    TagList tl;
    tl.normalize(this->tags_edit.text(), norm, sizeof(norm));
    return strcmp(clean, orig->title_c()) != 0 ||
           strcmp(this->body_edit.text(), orig->body_c()) != 0 ||
           strcmp(norm, orig->tags_c()) != 0;
}

int JournalApp::visible_count(void) {
    int shown = 0;
    const char *query = this->search_edit.text();
    for (int i = 0; i < this->store.n; i++) {
        Entry *e = &this->store.entries[i];
        if (e->matches(query) && e->has_tag(this->filter_tag.c_str()))
            shown++;
    }
    return shown;
}

void JournalApp::command(char **tok, int nt) {
    if (nt < 1)
        return;
    if (strcmp(tok[0], "state") == 0) {
        Palette pal;
        pal.load(this->store.theme);
        printf("STATE {\"theme\":\"%s\",\"entries\":%d,\"visible\":%d,\"selected\":%ld,\"title\":\"",
               pal.key, this->store.n, this->visible_count(), this->selected_id);
        const char *t = this->title_edit.text();
        for (const char *p = t; *p; p++) {
            if (*p == '"') printf("\\\"");
            else if (*p == '\n') printf("\\n");
            else if (*p == '\\') printf("\\\\");
            else putchar(*p);
        }
        printf("\",\"dirty\":%s,\"view\":\"%s\",\"filter_tag\":\"%s\",\"notice\":\"%s\"}\n",
               this->dirty() ? "true" : "false",
               this->view == VIEW_SETTINGS ? "settings" : "journal",
               this->filter_tag.c_str(), this->notice.c_str());
        fflush(stdout);
    } else if (strcmp(tok[0], "titles") == 0) {
        printf("TITLES ");
        for (int i = 0; i < this->store.n; i++)
            printf("%s%s", i ? " | " : "", this->store.entries[i].title_c());
        printf("\n");
        fflush(stdout);
    } else if (strcmp(tok[0], "press") == 0 && nt >= 2) {
        if (strcmp(tok[1], "new") == 0) {
            this->new_entry();
        } else if (strcmp(tok[1], "select") == 0 && nt >= 3) {
            long id = atol(tok[2]);
            if (this->store.find_index(id) >= 0) {
                this->selected_id = id;
                this->load_entry_into_editors(id);
            }
        } else if (strcmp(tok[1], "filter") == 0 && nt >= 3) {
            this->set_filter_tag(strcmp(tok[2], "-") == 0 ? "" : tok[2]);
        }
    }
}

void JournalApp::new_entry(void) {
    this->view = VIEW_JOURNAL;
    this->selected_id = -1;
    this->title_edit.set("");
    this->tags_edit.set("");
    this->body_edit.set("");
    this->confirm_delete = 0;
    this->set_notice("New entry draft ready.", 0);
}

void JournalApp::save_entry(void) {
    char clean_title[TITLE_MAX];
    char clean_tags[TAGS_MAX];
    trim_copy(this->title_edit.text(), clean_title, sizeof(clean_title));
    if (clean_title[0] == 0) {
        this->set_notice("Add a title before saving this entry.", 1);
        return;
    }
    long idx = this->store.find_index(this->selected_id);
    TagList tl;
    tl.normalize(this->tags_edit.text(), clean_tags, sizeof(clean_tags));
    this->tags_edit.set(clean_tags);
    long now = now_epoch();
    const char *body = this->body_edit.text();
    if (idx >= 0) {
        Entry *e = &this->store.entries[idx];
        e->set_title(clean_title);
        e->set_tags(clean_tags);
        e->set_body(body);
        e->updated_at = now;
        e->revision++;
    } else {
        if (this->store.n >= MAX_ENTRIES) {
            this->set_notice("Journal is full (64 entries).", 1);
            return;
        }
        Entry ne = Entry();
        ne.id = this->store.next_id++;
        ne.revision = 1;
        ne.created_at = now;
        ne.updated_at = now;
        ne.set_title(clean_title);
        ne.set_tags(clean_tags);
        ne.set_body(body);
        for (int k = this->store.n - 1; k >= 0; k--)
            this->store.entries[k + 1].copy_from(&this->store.entries[k]);
        this->store.entries[0].copy_from(&ne);
        this->store.n++;
        this->selected_id = ne.id;
    }
    if (!this->demo) {
        if (this->store.save_file(this->db_path.c_str())) {
            this->set_notice("Saved to local journal.", 0);
        } else {
            char buf[256];
            snprintf(buf, sizeof(buf), "Error: failed writing %s", this->db_path.c_str());
            this->set_notice(buf, 1);
        }
    } else {
        this->set_notice("Saved (demo mode).", 0);
    }
    this->confirm_delete = 0;
}

void JournalApp::duplicate_entry(void) {
    long idx = this->store.find_index(this->selected_id);
    if (idx < 0 || this->store.n >= MAX_ENTRIES)
        return;
    Entry dup = Entry();
    dup.copy_from(&this->store.entries[idx]);
    long now = now_epoch();
    dup.id = this->store.next_id++;
    dup.revision = 1;
    dup.created_at = now;
    dup.updated_at = now;
    char title[160];
    snprintf(title, sizeof(title), "%s (Copy)", this->store.entries[idx].title_c());
    dup.set_title(title);
    this->store.entries[this->store.n].copy_from(&dup);
    this->store.n++;
    this->selected_id = dup.id;
    this->title_edit.set(dup.title_c());
    this->tags_edit.set(dup.tags_c());
    this->body_edit.set(dup.body_c());
    if (!this->demo)
        this->store.save_file(this->db_path.c_str());
    char buf[128];
    snprintf(buf, sizeof(buf), "Duplicated entry #%ld", dup.id);
    this->set_notice(buf, 0);
}

void JournalApp::delete_entry(void) {
    long idx = this->store.find_index(this->selected_id);
    if (idx < 0)
        return;
    for (int i = (int)idx; i < this->store.n - 1; i++)
        this->store.entries[i].copy_from(&this->store.entries[i + 1]);
    this->store.n--;
    if (this->store.n > 0) {
        this->selected_id = this->store.entries[0].id;
        this->load_entry_into_editors(this->selected_id);
    } else {
        this->selected_id = -1;
        this->title_edit.set("");
        this->tags_edit.set("");
        this->body_edit.set("");
    }
    if (!this->demo)
        this->store.save_file(this->db_path.c_str());
    this->set_notice("Entry deleted.", 0);
    this->confirm_delete = 0;
}

void JournalApp::draw_label_button_mid(Cui *c, double x, double y, double w, double h, const char *label, int px, CuiColor col) {
    int tw = c->text_w(px, label);
    c->text((int)(x + (w - (double)tw) / 2.0), (int)(y + (h - (double)px) / 2.0 - 1.0), px, label, col);
}

int JournalApp::ui(Cui *c) {
    Palette p;
    p.load(this->store.theme);
    JournalButtons bt;
    bt.adopt(&p);

    c->clear(p.bg);

    double pad_x = 12.0, pad_y = 10.0, gap = 8.0;
    double win_w = (double)c->lw - pad_x * 2.0;
    double win_h = (double)c->lh - pad_y * 2.0;
    double y = pad_y;

    double ratios[9];
    ratios[0] = 0.18; ratios[1] = 0.095; ratios[2] = 0.095; ratios[3] = 0.075; ratios[4] = 0.085;
    ratios[5] = 0.085; ratios[6] = 0.085; ratios[7] = 0.095; ratios[8] = 0.205;
    double xs[9];
    double acc = pad_x;
    for (int i = 0; i < 9; i++) {
        xs[i] = acc;
        acc += ratios[i] * win_w;
    }
    double top_h = 34.0;
    char header[64];
    snprintf(header, sizeof(header), "E-Journal  (%d)", this->store.n);
    c->text((int)xs[0], (int)(y + 8.0), 16, header, p.text);
    if (c->button(xs[1], y, ratios[1] * win_w - gap, top_h,
                  "Journal", 14, this->view == VIEW_JOURNAL ? &bt.soft : &bt.ghost))
        this->view = VIEW_JOURNAL;
    if (c->button(xs[2], y, ratios[2] * win_w - gap, top_h,
                  "Settings", 14, this->view == VIEW_SETTINGS ? &bt.soft : &bt.ghost))
        this->view = VIEW_SETTINGS;
    c->text_r((int)(xs[4] - gap), (int)(y + 9.0), 14, "Theme:", p.weak_text);
    const char *theme_names[4];
    theme_names[0] = "Warm";
    theme_names[1] = "Dark";
    theme_names[2] = "Slate";
    theme_names[3] = "Forest";
    for (int i = 0; i < 4; i++) {
        int ti = 4 + i;
        if (ti > 7) break;
        if (c->button(xs[ti], y, ratios[ti] * win_w - gap, top_h, theme_names[i], 14,
                      this->store.theme == i ? &bt.soft : &bt.ghost))
            this->store.theme = i;
    }
    if (c->button(xs[8], y, ratios[8] * win_w, top_h, "+ New Entry", 14, &bt.primary))
        this->new_entry();
    y += top_h + gap;

    double content_h = win_h - (y - pad_y);
    double notice_h = 24.0;
    double pane_h = content_h - notice_h - gap - 6.0;
    if (pane_h < 260.0) pane_h = 260.0;

    if (this->view == VIEW_JOURNAL) {
        double left_w = (win_w - gap) * 0.35;
        double right_w = (win_w - gap) - left_w;
        double left_x = pad_x;
        double right_x = pad_x + left_w + gap;
        double box_r = 6.0;

        /* ---- sidebar ---- */
        c->rrect(left_x, y, left_w, pane_h, box_r, p.sidebar, 255);
        c->rframe(left_x, y, left_w, pane_h, box_r, 1.0, p.stroke, 255);
        double sx = left_x + 10.0;
        double sw = left_w - 20.0;
        double sy = y + 10.0;

        c->text((int)sx, (int)sy, 12, "Search & Filter", p.weak_text);
        sy += 22.0;
        if (c->edit_draw(&this->search_edit, 1, sx, sy, sw, 30.0, 14, p.field, p.text, p.stroke, p.accent))
            this->confirm_delete = 0;
        sy += 30.0 + gap;

        TagList tags;
        this->store.collect_tags(&tags);
        int pill_cols = tags.n + 1 < 3 ? tags.n + 1 : 3;
        double pill_w = (sw - gap * (double)(pill_cols - 1)) / (double)pill_cols;
        int shown_tags = tags.n < 5 ? tags.n : 5;
        int total_pills = shown_tags + 1;
        for (int pi = 0; pi < total_pills; pi++) {
            int row = pi / pill_cols;
            int col = pi % pill_cols;
            double px_ = sx + (double)col * (pill_w + gap);
            double py_ = sy + (double)row * (26.0 + gap);
            if (pi == 0) {
                if (c->button(px_, py_, pill_w, 26.0, "All", 13,
                              this->filter_tag.c_str()[0] == 0 ? &bt.soft : &bt.ghost))
                    this->set_filter_tag("");
            } else if (pi >= 1 && pi <= tags.n) {
                const char *tname = tags.item(pi - 1);
                char lbl[64];
                truncate_ellipsis(tname, 11, lbl, sizeof(lbl));
                if (c->button(px_, py_, pill_w, 26.0, lbl, 13,
                              strcmp(this->filter_tag.c_str(), tname) == 0 ? &bt.soft : &bt.ghost))
                    this->set_filter_tag(tname);
            }
        }
        int pill_rows = (total_pills + pill_cols - 1) / pill_cols;
        sy += (double)pill_rows * (26.0 + gap) + 2.0;

        c->text((int)sx, (int)sy, 12, "Entries", p.weak_text);
        sy += 20.0;

        int shown_count = 0;
        const char *query = this->search_edit.text();
        for (int ei = 0; ei < this->store.n; ei++) {
            Entry *e = &this->store.entries[ei];
            if (!e->matches(query) || !e->has_tag(this->filter_tag.c_str()))
                continue;
            if (sy + 42.0 > y + pane_h - 6.0)
                break;
            shown_count++;
            int is_sel = e->id == this->selected_id;
            char card_lbl[64];
            truncate_ellipsis(e->title_c(), 34, card_lbl, sizeof(card_lbl));
            if (c->button(sx, sy, sw, 42.0, card_lbl,
                          (int)(sw > 260.0 ? 15.0 : 13.0), is_sel ? &bt.selected : &bt.ghost)) {
                this->selected_id = e->id;
                this->load_entry_into_editors(e->id);
                c->focus_id = 0;
                char nb[128];
                snprintf(nb, sizeof(nb), "Opened entry #%ld", e->id);
                this->set_notice(nb, 0);
            }
            sy += 42.0 + gap;
        }
        if (shown_count == 0) {
            this->draw_label_button_mid(c, sx, sy, sw, 28.0, "No matching entries.", 14, p.weak_text);
        }

        /* ---- editor pane ---- */
        c->rrect(right_x, y, right_w, pane_h, box_r, p.bg, 255);
        c->rframe(right_x, y, right_w, pane_h, box_r, 1.0, p.stroke, 255);
        double ex = right_x + 10.0;
        double ew = right_w - 20.0;
        double ey = y + 10.0;

        double lbl_w = ew * 0.12;
        double fld_x = ex + lbl_w;
        double fld_w = ew - lbl_w;

        c->text((int)ex, (int)(ey + 7.0), 14, "Title", p.weak_text);
        c->edit_draw(&this->title_edit, 2, fld_x, ey, fld_w, 32.0, 17, p.field, p.text, p.stroke, p.accent);
        ey += 32.0 + gap;

        c->text((int)ex, (int)(ey + 7.0), 14, "Tags", p.weak_text);
        c->edit_draw(&this->tags_edit, 3, fld_x, ey, fld_w, 30.0, 14, p.field, p.text, p.stroke, p.accent);
        ey += 30.0 + gap;

        long cur_idx = this->store.find_index(this->selected_id);
        int dirty = this->dirty();
        char meta_left[160];
        if (cur_idx >= 0) {
            char ts[64];
            format_ts(this->store.entries[cur_idx].updated_at, ts, sizeof(ts));
            snprintf(meta_left, sizeof(meta_left), "Updated: %s  (rev %ld)", ts,
                     this->store.entries[cur_idx].revision);
        } else {
            snprintf(meta_left, sizeof(meta_left), "Draft (unsaved new entry)");
        }
        const char *body_text = this->body_edit.text();
        char meta_right[128];
        snprintf(meta_right, sizeof(meta_right), "%d words \xc2\xb7 %d chars \xc2\xb7 %s",
                 count_words(body_text), (int)strlen(body_text), dirty ? "* Unsaved" : "Saved");
        c->text((int)ex, (int)ey, 13, meta_left, p.weak_text);
        c->text_r((int)(ex + ew), (int)ey, 13, meta_right, dirty ? p.accent : p.success);
        ey += 22.0 + gap;

        double action_h = 34.0;
        double body_h = (y + pane_h - 10.0) - action_h - gap - ey;
        if (body_h < 140.0) body_h = 140.0;
        c->edit_draw(&this->body_edit, 4, ex, ey, ew, body_h, 16, p.field, p.text, p.stroke, p.accent);
        ey += body_h + gap;

        double bw = (ew - gap * 3.0) / 4.0;
        if (c->button(ex, ey, bw, action_h, "Save", 15, &bt.primary))
            this->save_entry();
        if (c->button(ex + (bw + gap), ey, bw, action_h, "Duplicate", 15, &bt.ghost))
            this->duplicate_entry();
        if (!this->confirm_delete) {
            if (c->button(ex + (bw + gap) * 2.0, ey, bw, action_h, "Delete", 15, &bt.danger)) {
                if (cur_idx >= 0)
                    this->confirm_delete = 1;
            }
        } else {
            if (c->button(ex + (bw + gap) * 2.0, ey, bw, action_h, "Confirm Delete", 14, &bt.danger))
                this->delete_entry();
            if (c->button(ex + (bw + gap) * 3.0, ey, bw, action_h, "Cancel", 15, &bt.ghost))
                this->confirm_delete = 0;
        }
    } else {
        /* ---- settings view ---- */
        double box_r = 6.0;
        c->rrect(pad_x, y, win_w, pane_h, box_r, p.sidebar, 255);
        c->rframe(pad_x, y, win_w, pane_h, box_r, 1.0, p.stroke, 255);
        double sx = pad_x + 12.0;
        double sw = win_w - 24.0;
        double sy = y + 12.0;
        c->text((int)sx, (int)sy, 16, "E-Journal Settings & Local Storage", p.text);
        sy += 28.0 + gap;
        char line[700];
        snprintf(line, sizeof(line), "Active Theme: %s  |  Database file: %s", p.name, this->db_path.c_str());
        c->text((int)sx, (int)sy, 14, line, p.weak_text);
        sy += 24.0 + gap;
        double bw = (sw - gap * 3.0) / 4.0;
        for (int i = 0; i < 4; i++) {
            char lbl[48];
            snprintf(lbl, sizeof(lbl), "Theme: %s", theme_names[i]);
            if (c->button(sx + (double)i * (bw + gap), sy, bw, 36.0, lbl, 14,
                          this->store.theme == i ? &bt.soft : &bt.ghost))
                this->store.theme = i;
        }
        sy += 36.0 + gap;
        double bw2 = (sw - gap) / 2.0;
        if (c->button(sx, sy, bw2, 36.0, "Export JSON Backup (e_journal_backup.json)", 14, &bt.primary)) {
            if (this->store.save_file("e_journal_backup.json")) {
                this->set_notice("Exported backup to e_journal_backup.json", 0);
            } else {
                this->set_notice("Failed to export backup.", 1);
            }
        }
        if (c->button(sx + bw2 + gap, sy, bw2, 36.0, "Import JSON Backup (e_journal_backup.json)", 14, &bt.ghost)) {
            JournalStore *imp = (JournalStore *)malloc(sizeof(JournalStore));
            if (imp != NULL)
                *imp = JournalStore();
            char err[128];
            if (imp != NULL && imp->load_file("e_journal_backup.json", err, sizeof(err))) {
                this->store.copy_from(imp);
                this->confirm_delete = 0;
                if (this->store.n > 0) {
                    this->selected_id = this->store.entries[0].id;
                    this->load_entry_into_editors(this->selected_id);
                } else {
                    this->selected_id = -1;
                    this->title_edit.set("");
                    this->tags_edit.set("");
                    this->body_edit.set("");
                }
                char nb[128];
                snprintf(nb, sizeof(nb), "Imported %d entries from backup.", this->store.n);
                this->set_notice(nb, 0);
            } else {
                char nb[256];
                snprintf(nb, sizeof(nb), "Import failed: %s", imp != NULL ? err : "out of memory");
                this->set_notice(nb, 1);
            }
            if (imp != NULL)
                free(imp);
        }
        sy += 36.0 + gap;
        c->text((int)sx, (int)sy, 13,
                "About: E-Journal Goose Edition - inspired by haseeb-heaven/e-journal (MIT)", p.weak_text);
    }

    /* ---- bottom notice bar ---- */
    double ny = y + pane_h + gap + 6.0;
    c->text((int)pad_x, (int)ny, 13, this->notice.c_str(), this->notice_err ? p.danger : p.weak_text);

    if (c->key_pressed(SDLK_ESCAPE))
        c->quit = 1;

    return 0;
}

/* ---------------- selftest ---------------- */

static int g_pass = 0, g_fail = 0;

static void check(int ok, const char *name) {
    if (ok) {
        g_pass++;
        printf("PASS %s\n", name);
    } else {
        g_fail++;
        printf("FAIL %s\n", name);
    }
}

static int run_selftest(void) {
    JournalStore st;
    JournalStore loaded;
    st.seed_demo();
    check(st.n == 4, "demo store seeds 4 entries");

    char norm[TAGS_MAX];
    TagList tl;
    tl.normalize("  goose , systems, goose,  notes ", norm, sizeof(norm));
    check(strcmp(norm, "goose, systems, notes") == 0, "tag normalization + dedupe");

    check(contains_icase(st.entries[0].title_c(), "architecture"), "case-insensitive search");
    check(st.entries[0].has_tag("systems"), "tag filter hit");
    check(!st.entries[0].has_tag("books"), "tag filter miss");

    char ts[64];
    format_ts(1795140000, ts, sizeof(ts));
    check(strncmp(ts, "2026-11-", 8) == 0 && strstr(ts, "UTC") != NULL, "UTC timestamp format");
    format_ts(0, ts, sizeof(ts));
    check(strcmp(ts, "1970-01-01 00:00:00 UTC") == 0, "epoch timestamp format");

    char tmp_path[256];
    snprintf(tmp_path, sizeof(tmp_path), "/tmp/cplus_e_journal_test.json");
    check(st.save_file(tmp_path), "atomic save writes database");
    char err[128];
    check(loaded.load_file(tmp_path, err, sizeof(err)), "load after atomic save");
    remove(tmp_path);
    check(loaded.n == 4 && strcmp(loaded.entries[0].title_c(), st.entries[0].title_c()) == 0,
          "decoded entry title roundtrip");
    check(strstr(loaded.entries[0].body_c(), "Next up:") != NULL, "multi-line body roundtrip");
    Palette rpal;
    rpal.load(loaded.theme);
    check(strcmp(rpal.key, "warm") == 0, "theme roundtrip");
    check(loaded.next_id == 5, "next_id roundtrip");

    JournalStore bad;
    int bad_ok = bad.decode_json("{\"entries\":[", err, sizeof(err));
    check(!bad_ok && err[0] != 0, "invalid JSON rejected cleanly with error");

    check(count_words("hello world\n\n  three ") == 3, "word counter");
    char shortbuf[32];
    truncate_ellipsis("abcdefghijklmnopqrstuvwxyz", 11, shortbuf, sizeof(shortbuf));
    check(strcmp(shortbuf, "abcdefgh...") == 0, "ellipsis truncation");

    /* editable buffer: insert, newline, backspace, undo */
    CuiEdit ed = CuiEdit();
    ed.init(1);
    ed.set("Existing");
    ed.insert(" + updated", 10);
    check(strcmp(ed.text(), "Existing + updated") == 0, "multi-line editor insert");
    ed.insert("\nSecond!", 8);
    check(strcmp(ed.text(), "Existing + updated\nSecond!") == 0, "editor accepts newline");
    ed.backspace();
    check(strcmp(ed.text(), "Existing + updated\nSecond") == 0, "editor backspace");
    check(ed.undo() && strcmp(ed.text(), "Existing + updated\nSecond!") == 0, "undo restores backspaced char");
    check(ed.undo() && strcmp(ed.text(), "Existing + updated") == 0, "undo removes pasted newline");
    check(ed.undo() && strcmp(ed.text(), "Existing") == 0, "undo returns to original text");

    printf("SELFTEST %s (%d checks, %d passed, %d failed)\n",
           g_fail == 0 ? "PASSED" : "FAILED", g_pass + g_fail, g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

static void journal_cmd(void *ctx, char **tok, int nt) {
    JournalApp *app = (JournalApp *)ctx;
    app->command(tok, nt);
}

int main(int argc, char **argv) {
    int selftest = 0;
    int demo = 0;
    CPLUS_NULLABLE const char *shot = nullptr;
    CPLUS_NULLABLE const char *script = nullptr;
    CPLUS_NULLABLE const char *db_arg = nullptr;
    int override_theme = -1;
    int frames = -1;
    int bench = 0;

    Palette probe_pal;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0 || strcmp(argv[i], "--test") == 0) {
            selftest = 1;
        } else if (strcmp(argv[i], "--demo") == 0) {
            demo = 1;
        } else if (strcmp(argv[i], "--db") == 0 && i + 1 < argc) {
            db_arg = argv[++i];
        } else if (strcmp(argv[i], "--theme") == 0 && i + 1 < argc) {
            override_theme = probe_pal.theme_from_name(argv[++i]);
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if ((strcmp(argv[i], "--shot") == 0 || strcmp(argv[i], "--screenshot") == 0) && i + 1 < argc) {
            shot = argv[++i];
        } else if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) {
            script = argv[++i];
        } else if (strcmp(argv[i], "--bench") == 0 && i + 1 < argc) {
            bench = atoi(argv[++i]);
            frames = bench;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("usage: e-journal [--selftest] [--demo] [--db FILE] [--theme warm|dark|slate|forest] [--frames N] [--shot FILE] [--script FILE] [--bench N]\n");
            return 0;
        }
    }
    if (selftest)
        return run_selftest();

    JournalApp app;
    app.demo = demo;
    app.view = VIEW_JOURNAL;
    if (db_arg != nullptr) {
        app.db_path.clear();
        app.db_path.append(db_arg);
    } else {
        app.default_db_path();
    }

    if (demo) {
        app.store.seed_demo();
    } else {
        char err[128];
        int have = 0;
        FILE *probe = fopen(app.db_path.c_str(), "rb");
        if (probe != NULL) {
            fclose(probe);
            have = app.store.load_file(app.db_path.c_str(), err, sizeof(err));
        }
        if (!have)
            app.store.seed_demo();
    }
    if (override_theme >= 0)
        app.store.theme = override_theme;
    app.set_notice("Local journal ready.", 0);

    if (app.store.n > 0) {
        app.selected_id = app.store.entries[0].id;
        app.load_entry_into_editors(app.selected_id);
    } else {
        app.selected_id = -1;
    }

    Cui c = Cui();
    if (!c.open_mode("C+ E-Journal", 1020, 660, 1, bench > 0 ? 0 : 1)) {
        fprintf(stderr, "e-journal: failed to open the SDL3 window\n");
        return 1;
    }
    c.frames_limit = frames > 0 ? frames : -1;
    c.bench = bench > 0 ? 1 : 0;
    c.on_command = journal_cmd;
    c.cmd_ctx = &app;
    if (shot != nullptr)
        snprintf(c.shot_path, sizeof(c.shot_path), "%s", shot);
    if (script != nullptr)
        c.script_load(script);

    Uint64 bench_start = SDL_GetPerformanceCounter();
    while (!c.quit) {
        c.begin_frame();
        if (c.script_active)
            c.script_step();
        c.pump();
        c.sync_size();
        app.ui(&c);
        if (shot != nullptr && !c.script_active && c.frame_count == c.frames_limit - 1)
            c.shot_pending = 1;
        c.end_frame();
        if (c.frames_limit > 0 && c.frame_count >= c.frames_limit)
            break;
    }
    double bench_sec = (double)(SDL_GetPerformanceCounter() - bench_start) / (double)c.freq;
    if (bench > 0) {
        int rendered = c.frame_count > 0 ? c.frame_count : 1;
        double ms = bench_sec * 1000.0 / (double)rendered;
        printf("{\"frames\":%d,\"ms_per_frame\":%.4f,\"fps\":%.2f}\n", rendered, ms, 1000.0 / ms);
    }
    c.close();
    return 0;
}
