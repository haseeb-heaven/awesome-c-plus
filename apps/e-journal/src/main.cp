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

typedef struct {
    const char *name;
    int is_dark;
    CuColor bg;
    CuColor sidebar;
    CuColor field;
    CuColor text;
    CuColor weak_text;
    CuColor accent;
    CuColor accent_text;
    CuColor accent_soft;
    CuColor hover;
    CuColor stroke;
    CuColor danger;
    CuColor on_danger;
    CuColor success;
} Palette;

typedef struct {
    long id;
    long revision;
    long created_at;
    long updated_at;
    char title[TITLE_MAX];
    char tags[TAGS_MAX];
    char body[BODY_MAX];
} Entry;

typedef struct {
    int theme;
    long next_id;
    int n;
    Entry entries[MAX_ENTRIES];
} Store;

static Palette palette_of(int t) {
    Palette p;
    if (t == THEME_DARK) {
        p.name = "Dark"; p.is_dark = 1;
        p.bg = cui_rgb(21, 20, 25); p.sidebar = cui_rgb(29, 27, 33); p.field = cui_rgb(36, 33, 40);
        p.text = cui_rgb(234, 226, 212); p.weak_text = cui_rgb(164, 154, 139); p.accent = cui_rgb(212, 162, 76);
        p.accent_text = cui_rgb(27, 23, 16); p.accent_soft = cui_rgb(69, 58, 37); p.hover = cui_rgb(43, 40, 48);
        p.stroke = cui_rgb(55, 50, 60); p.danger = cui_rgb(229, 133, 122); p.on_danger = cui_rgb(35, 18, 16);
        p.success = cui_rgb(143, 191, 135);
        return p;
    }
    if (t == THEME_SLATE) {
        p.name = "Slate"; p.is_dark = 1;
        p.bg = cui_rgb(18, 22, 28); p.sidebar = cui_rgb(24, 30, 38); p.field = cui_rgb(32, 40, 50);
        p.text = cui_rgb(227, 234, 242); p.weak_text = cui_rgb(147, 161, 179); p.accent = cui_rgb(95, 168, 211);
        p.accent_text = cui_rgb(13, 20, 27); p.accent_soft = cui_rgb(42, 63, 82); p.hover = cui_rgb(35, 45, 57);
        p.stroke = cui_rgb(51, 64, 78); p.danger = cui_rgb(224, 122, 122); p.on_danger = cui_rgb(27, 15, 16);
        p.success = cui_rgb(127, 200, 169);
        return p;
    }
    if (t == THEME_FOREST) {
        p.name = "Forest"; p.is_dark = 0;
        p.bg = cui_rgb(241, 244, 236); p.sidebar = cui_rgb(228, 234, 219); p.field = cui_rgb(249, 251, 245);
        p.text = cui_rgb(45, 58, 46); p.weak_text = cui_rgb(109, 124, 106); p.accent = cui_rgb(63, 107, 79);
        p.accent_text = cui_rgb(247, 251, 247); p.accent_soft = cui_rgb(201, 220, 201); p.hover = cui_rgb(221, 230, 213);
        p.stroke = cui_rgb(200, 211, 192); p.danger = cui_rgb(166, 75, 60); p.on_danger = cui_rgb(255, 247, 242);
        p.success = cui_rgb(63, 107, 79);
        return p;
    }
    p.name = "Warm"; p.is_dark = 0;
    p.bg = cui_rgb(246, 241, 231); p.sidebar = cui_rgb(239, 231, 217); p.field = cui_rgb(252, 249, 243);
    p.text = cui_rgb(59, 50, 39); p.weak_text = cui_rgb(122, 107, 89); p.accent = cui_rgb(150, 78, 38);
    p.accent_text = cui_rgb(255, 249, 241); p.accent_soft = cui_rgb(228, 211, 184); p.hover = cui_rgb(234, 224, 206);
    p.stroke = cui_rgb(217, 203, 182); p.danger = cui_rgb(166, 58, 46); p.on_danger = cui_rgb(255, 247, 242);
    p.success = cui_rgb(63, 107, 63);
    return p;
}

static int theme_from_name(const char *s) {
    if (strcmp(s, "dark") == 0 || strcmp(s, "Dark") == 0) return THEME_DARK;
    if (strcmp(s, "slate") == 0 || strcmp(s, "Slate") == 0) return THEME_SLATE;
    if (strcmp(s, "forest") == 0 || strcmp(s, "Forest") == 0) return THEME_FOREST;
    return THEME_WARM;
}

static const char *theme_key(int t) {
    if (t == THEME_DARK) return "dark";
    if (t == THEME_SLATE) return "slate";
    if (t == THEME_FOREST) return "forest";
    return "warm";
}

/* ---------------- model helpers ---------------- */

static void copy_bounded(char *dst, const char *src, int cap) {
    if (cap <= 0)
        return;
    int n = (int)strlen(src);
    if (n > cap - 1)
        n = cap - 1;
    memcpy(dst, src, (size_t)n);
    dst[n] = 0;
}

/* Trim into out (may equal s's buffer only when out != s). */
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

typedef struct {
    char items[16][32];
    int n;
} TagList;

static const char *tag_item(const TagList *tl, int idx) {
    if (idx < 0 || idx >= tl->n || idx >= 16)
        return "";
    return tl->items[idx];
}

static void split_tags(const char *raw, TagList *out) {
    out->n = 0;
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
            if (clean[0] != 0 && out->n < 16) {
                int dup = 0;
                for (int k = 0; k < out->n; k++) {
                    if (strcmp(out->items[k], clean) == 0) {
                        dup = 1;
                        break;
                    }
                }
                if (!dup)
                    copy_bounded(out->items[out->n++], clean, 32);
            }
            start = i + 1;
        }
    }
}

static void normalize_tags_text(const char *raw, char *out, int out_sz) {
    TagList tl;
    split_tags(raw, &tl);
    out[0] = 0;
    for (int i = 0; i < tl.n; i++) {
        if (i > 0)
            strncat(out, ", ", (size_t)(out_sz - strlen(out) - 1));
        strncat(out, tl.items[i], (size_t)(out_sz - strlen(out) - 1));
    }
}

static int entry_has_tag(const Entry *e, const char *tag) {
    if (tag == NULL || tag[0] == 0)
        return 1;
    TagList tl;
    split_tags(e->tags, &tl);
    for (int i = 0; i < tl.n; i++) {
        if (strcmp(tl.items[i], tag) == 0)
            return 1;
    }
    return 0;
}

static int collect_all_tags(const Store *st, TagList *out) {
    out->n = 0;
    for (int e = 0; e < st->n; e++) {
        TagList tl;
        split_tags(st->entries[e].tags, &tl);
        for (int i = 0; i < tl.n; i++) {
            int seen = 0;
            for (int x = 0; x < out->n; x++) {
                if (strcmp(out->items[x], tl.items[i]) == 0) {
                    seen = 1;
                    break;
                }
            }
            if (!seen && out->n < 16)
                copy_bounded(out->items[out->n++], tl.items[i], 32);
        }
    }
    return out->n;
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

static long find_entry_index(const Store *st, long id) {
    for (int i = 0; i < st->n; i++) {
        if (st->entries[i].id == id)
            return i;
    }
    return -1;
}

/* ---------------- JSON persistence ---------------- */

typedef struct {
    char *buf;
    int len;
    int cap;
} StrBuf;

static void sb_init(StrBuf *sb, int cap) {
    sb->cap = cap;
    sb->len = 0;
    sb->buf = (char *)malloc((size_t)cap);
    if (sb->buf != NULL)
        sb->buf[0] = 0;
}

static void sb_push(StrBuf *sb, const char *s) {
    if (sb->buf == NULL)
        return;
    int n = (int)strlen(s);
    if (sb->len + n + 1 > sb->cap)
        return;
    memcpy(sb->buf + sb->len, s, (size_t)n + 1);
    sb->len += n;
}

static void sb_push_ch(StrBuf *sb, char c) {
    if (sb->buf == NULL)
        return;
    if (sb->len + 2 > sb->cap)
        return;
    sb->buf[sb->len++] = c;
    sb->buf[sb->len] = 0;
}

static void sb_push_json_string(StrBuf *sb, const char *s) {
    sb_push_ch(sb, '"');
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"') sb_push(sb, "\\\"");
        else if (c == '\\') sb_push(sb, "\\\\");
        else if (c == '\n') sb_push(sb, "\\n");
        else if (c == '\r') sb_push(sb, "\\r");
        else if (c == '\t') sb_push(sb, "\\t");
        else if (c < 0x20) {
            char tmp[8];
            snprintf(tmp, sizeof(tmp), "\\u%04x", (int)c);
            sb_push(sb, tmp);
        } else {
            sb_push_ch(sb, (char)c);
        }
    }
    sb_push_ch(sb, '"');
}

static void sb_push_int(StrBuf *sb, long v) {
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%ld", v);
    sb_push(sb, tmp);
}

static int encode_store_json(const Store *st, CPLUS_NULLABLE char **out) {
    *out = nullptr;
    StrBuf sb;
    sb_init(&sb, 1024 * 256);
    if (sb.buf == NULL)
        return 0;
    sb_push(&sb, "{\"version\":1,\"theme\":");
    sb_push_json_string(&sb, theme_key(st->theme));
    sb_push(&sb, ",\"next_id\":");
    sb_push_int(&sb, st->next_id);
    sb_push(&sb, ",\"entries\":[");
    for (int i = 0; i < st->n; i++) {
        const Entry *e = &st->entries[i];
        if (i > 0) sb_push_ch(&sb, ',');
        sb_push_ch(&sb, '{');
        sb_push(&sb, "\"id\":"); sb_push_int(&sb, e->id); sb_push_ch(&sb, ',');
        sb_push(&sb, "\"revision\":"); sb_push_int(&sb, e->revision); sb_push_ch(&sb, ',');
        sb_push(&sb, "\"created_at\":"); sb_push_int(&sb, e->created_at); sb_push_ch(&sb, ',');
        sb_push(&sb, "\"updated_at\":"); sb_push_int(&sb, e->updated_at); sb_push_ch(&sb, ',');
        sb_push(&sb, "\"title\":"); sb_push_json_string(&sb, e->title); sb_push_ch(&sb, ',');
        sb_push(&sb, "\"tags\":"); sb_push_json_string(&sb, e->tags); sb_push_ch(&sb, ',');
        sb_push(&sb, "\"body\":"); sb_push_json_string(&sb, e->body);
        sb_push_ch(&sb, '}');
    }
    sb_push(&sb, "]}\n");
    *out = sb.buf;
    return 1;
}

static int save_store_file(const char *path, const Store *st) {
    CPLUS_NULLABLE char *json = nullptr;
    if (!encode_store_json(st, &json))
        return 0;
    if (json == nullptr)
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
    free(json);
    return ok;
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
        }
        if (out != NULL && o < out_sz - 1)
            out[o++] = c;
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
    /* number / true / false / null */
    while (*p != 0 && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t')
        p++;
    return p;
}

static int decode_store_json(const char *text, Store *st, char *err, int err_sz) {
    st->theme = THEME_WARM;
    st->next_id = 1;
    st->n = 0;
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
            st->theme = theme_from_name(val);
        } else if (strcmp(key, "next_id") == 0) {
            long v = 0;
            p = j_int(p, &v);
            if (p == NULL) {
                snprintf(err, (size_t)err_sz, "bad next_id");
                return 0;
            }
            st->next_id = v;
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
                Entry e;
                memset(&e, 0, sizeof(e));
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
                if (e.id >= st->next_id)
                    st->next_id = e.id + 1;
                if (st->n < MAX_ENTRIES)
                    st->entries[st->n++] = e;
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

static int load_store_file(const char *path, Store *st, char *err, int err_sz) {
    size_t got = 0;
    char *raw = cui_read_file(path, &got, 1024 * 1024);
    if (raw == NULL) {
        snprintf(err, (size_t)err_sz, "unable to read file");
        return 0;
    }
    int ok = decode_store_json(raw, st, err, err_sz);
    free(raw);
    return ok;
}

static void seed_demo_store(Store *s) {
    memset(s, 0, sizeof(*s));
    s->theme = THEME_WARM;
    s->next_id = 5;
    s->n = 4;

    Entry *e = &s->entries[0];
    e->id = 4; e->revision = 3; e->created_at = 1795136400; e->updated_at = 1795140000;
    copy_bounded(e->title, "Morning Notes on Goose Architecture", TITLE_MAX);
    copy_bounded(e->tags, "systems, goose, reflection", TAGS_MAX);
    copy_bounded(e->body,
                 "Spent the morning exploring Goose's stack-based ownership\n"
                 "and value semantics.\n\n"
                 "No garbage collector pauses, explicit copies via copy(x),\n"
                 "and single-pass C23 codegen make desktop apps responsive.\n\n"
                 "Next up:\n"
                 "- Keep entries local-first with atomic JSON writes\n"
                 "- Maintain all four calm notebook themes\n"
                 "  (Warm, Dark, Slate, Forest)\n"
                 "- Keep search and tag filtering instantaneous",
                 BODY_MAX);

    e = &s->entries[1];
    e->id = 3; e->revision = 2; e->created_at = 1795050000; e->updated_at = 1795054200;
    copy_bounded(e->title, "Ridge Trail & Cedar Creek", TITLE_MAX);
    copy_bounded(e->tags, "outdoors, photography", TAGS_MAX);
    copy_bounded(e->body, "Crisp morning air at 1,800m elevation.\nLight mist across the valley before sunrise.", BODY_MAX);

    e = &s->entries[2];
    e->id = 2; e->revision = 1; e->created_at = 1794963600; e->updated_at = 1794963600;
    copy_bounded(e->title, "Reading List - Fall 2026", TITLE_MAX);
    copy_bounded(e->tags, "books, notes", TAGS_MAX);
    copy_bounded(e->body, "1. Designing Data-Intensive Applications\n2. Crafting Interpreters\n3. The Art of Doing Science and Engineering", BODY_MAX);

    e = &s->entries[3];
    e->id = 1; e->revision = 1; e->created_at = 1794877200; e->updated_at = 1794877200;
    copy_bounded(e->title, "Welcome to E-Journal (Goose Edition)", TITLE_MAX);
    copy_bounded(e->tags, "journal, local-first", TAGS_MAX);
    copy_bounded(e->body, "A quiet desktop notebook built in Goose with Nuklear, SDL3 GPU, and local JSON snapshots.", BODY_MAX);
}

static void default_db_path(char *out, int out_sz) {
    const char *home = getenv("HOME");
    if (home != NULL && home[0] != 0) {
        snprintf(out, (size_t)out_sz, "%s/.heaven_e_journal.json", home);
        return;
    }
    snprintf(out, (size_t)out_sz, "e_journal_data.json");
}

static long now_epoch(void) {
    return (long)time(NULL);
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
    Store *st = (Store *)calloc(1, sizeof(Store));
    Store *loaded = (Store *)calloc(1, sizeof(Store));
    if (st == NULL || loaded == NULL) {
        free(st);
        free(loaded);
        printf("SELFTEST FAILED (allocation error)\n");
        return 1;
    }
    seed_demo_store(st);
    check(st->n == 4, "demo store seeds 4 entries");

    char norm[TAGS_MAX];
    normalize_tags_text("  goose , systems, goose,  notes ", norm, sizeof(norm));
    check(strcmp(norm, "goose, systems, notes") == 0, "tag normalization + dedupe");

    check(contains_icase(st->entries[0].title, "architecture"), "case-insensitive search");
    check(entry_has_tag(&st->entries[0], "systems"), "tag filter hit");
    check(!entry_has_tag(&st->entries[0], "books"), "tag filter miss");

    char ts[64];
    format_ts(1795140000, ts, sizeof(ts));
    check(strncmp(ts, "2026-11-", 8) == 0 && strstr(ts, "UTC") != NULL, "UTC timestamp format");
    format_ts(0, ts, sizeof(ts));
    check(strcmp(ts, "1970-01-01 00:00:00 UTC") == 0, "epoch timestamp format");

    char tmp_path[256];
    snprintf(tmp_path, sizeof(tmp_path), "/tmp/cplus_e_journal_test.json");
    check(save_store_file(tmp_path, st), "atomic save writes database");
    char err[128];
    check(load_store_file(tmp_path, loaded, err, sizeof(err)), "load after atomic save");
    remove(tmp_path);
    check(loaded->n == 4 && strcmp(loaded->entries[0].title, st->entries[0].title) == 0,
          "decoded entry title roundtrip");
    check(strstr(loaded->entries[0].body, "Next up:") != NULL, "multi-line body roundtrip");
    check(strcmp(theme_key(loaded->theme), "warm") == 0, "theme roundtrip");
    check(loaded->next_id == 5, "next_id roundtrip");

    Store *bad = (Store *)calloc(1, sizeof(Store));
    if (bad != NULL) {
        int bad_ok = decode_store_json("{\"entries\":[", bad, err, sizeof(err));
        check(!bad_ok && err[0] != 0, "invalid JSON rejected cleanly with error");
        free(bad);
    }

    check(count_words("hello world\n\n  three ") == 3, "word counter");
    char shortbuf[32];
    truncate_ellipsis("abcdefghijklmnopqrstuvwxyz", 11, shortbuf, sizeof(shortbuf));
    check(strcmp(shortbuf, "abcdefgh...") == 0, "ellipsis truncation");

    /* editable buffer: insert, newline, backspace, undo */
    CuiEdit ed;
    cui_edit_init(&ed, 1);
    cui_edit_set(&ed, "Existing");
    cui_edit_insert(&ed, " + updated", 10);
    check(strcmp(ed.buf, "Existing + updated") == 0, "multi-line editor insert");
    cui_edit_insert(&ed, "\nSecond!", 8);
    check(strcmp(ed.buf, "Existing + updated\nSecond!") == 0, "editor accepts newline");
    cui_edit_backspace(&ed);
    check(strcmp(ed.buf, "Existing + updated\nSecond") == 0, "editor backspace");
    check(cui_edit_undo(&ed) && strcmp(ed.buf, "Existing + updated\nSecond!") == 0, "undo restores backspaced char");
    check(cui_edit_undo(&ed) && strcmp(ed.buf, "Existing + updated") == 0, "undo removes pasted newline");
    check(cui_edit_undo(&ed) && strcmp(ed.buf, "Existing") == 0, "undo returns to original text");
    cui_edit_free(&ed);

    free(st);
    free(loaded);
    printf("SELFTEST %s (%d checks, %d passed, %d failed)\n",
           g_fail == 0 ? "PASSED" : "FAILED", g_pass + g_fail, g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

/* ---------------- app ---------------- */

typedef struct {
    Store *store;
    int view;
    long selected_id;
    int confirm_delete;
    CuiEdit title_edit;
    CuiEdit tags_edit;
    CuiEdit body_edit;
    CuiEdit search_edit;
    char filter_tag[32];
    char notice[256];
    int notice_err;
    char db_path[512];
    int demo;
    int frames_seen;
} JournalApp;

static void load_entry_into_editors(JournalApp *app, long id) {
    long idx = find_entry_index(app->store, id);
    if (idx < 0)
        return;
    Entry *e = &app->store->entries[idx];
    cui_edit_set(&app->title_edit, e->title);
    cui_edit_set(&app->tags_edit, e->tags);
    cui_edit_set(&app->body_edit, e->body);
    app->confirm_delete = 0;
}

static int journal_dirty(JournalApp *app) {
    long idx = find_entry_index(app->store, app->selected_id);
    char clean[TITLE_MAX];
    trim_copy(cui_edit_text(&app->title_edit), clean, sizeof(clean));
    if (idx < 0) {
        char ctags[128];
        trim_copy(cui_edit_text(&app->tags_edit), ctags, sizeof(ctags));
        const char *body = cui_edit_text(&app->body_edit);
        return clean[0] != 0 || ctags[0] != 0 || body[0] != 0;
    }
    Entry *orig = &app->store->entries[idx];
    char norm[TAGS_MAX];
    normalize_tags_text(cui_edit_text(&app->tags_edit), norm, sizeof(norm));
    return strcmp(clean, orig->title) != 0 ||
           strcmp(cui_edit_text(&app->body_edit), orig->body) != 0 ||
           strcmp(norm, orig->tags) != 0;
}

static int journal_visible_count(JournalApp *app) {
    int shown = 0;
    const char *query = cui_edit_text(&app->search_edit);
    for (int i = 0; i < app->store->n; i++) {
        Entry *e = &app->store->entries[i];
        int matches = contains_icase(e->title, query) || contains_icase(e->body, query) ||
                      contains_icase(e->tags, query);
        if (matches && entry_has_tag(e, app->filter_tag))
            shown++;
    }
    return shown;
}

static void journal_cmd(void *ctx, char **tok, int nt) {
    JournalApp *app = (JournalApp *)ctx;
    if (nt < 1)
        return;
    if (strcmp(tok[0], "state") == 0) {
        printf("STATE {\"theme\":\"%s\",\"entries\":%d,\"visible\":%d,\"selected\":%ld,\"title\":\"",
               theme_key(app->store->theme), app->store->n, journal_visible_count(app), app->selected_id);
        /* escape quotes/newlines in the title for JSON */
        const char *t = cui_edit_text(&app->title_edit);
        for (const char *p = t; *p; p++) {
            if (*p == '"') printf("\\\"");
            else if (*p == '\n') printf("\\n");
            else if (*p == '\\') printf("\\\\");
            else putchar(*p);
        }
        printf("\",\"dirty\":%s,\"view\":\"%s\",\"filter_tag\":\"%s\",\"notice\":\"%s\"}\n",
               journal_dirty(app) ? "true" : "false",
               app->view == VIEW_SETTINGS ? "settings" : "journal",
               app->filter_tag, app->notice);
        fflush(stdout);
    } else if (strcmp(tok[0], "titles") == 0) {
        printf("TITLES ");
        for (int i = 0; i < app->store->n; i++)
            printf("%s%s", i ? " | " : "", app->store->entries[i].title);
        printf("\n");
        fflush(stdout);
    } else if (strcmp(tok[0], "press") == 0 && nt >= 2) {
        /* repo-level convenience: shortcuts for tests that don't want pixel math */
        if (strcmp(tok[1], "new") == 0) {
            app->view = VIEW_JOURNAL;
            app->selected_id = -1;
            cui_edit_set(&app->title_edit, "");
            cui_edit_set(&app->tags_edit, "");
            cui_edit_set(&app->body_edit, "");
            copy_bounded(app->notice, "New entry draft ready.", sizeof(app->notice));
            app->notice_err = 0;
        } else if (strcmp(tok[1], "select") == 0 && nt >= 3) {
            long id = atol(tok[2]);
            if (find_entry_index(app->store, id) >= 0) {
                app->selected_id = id;
                load_entry_into_editors(app, id);
            }
        } else if (strcmp(tok[1], "filter") == 0 && nt >= 3) {
            copy_bounded(app->filter_tag, strcmp(tok[2], "-") == 0 ? "" : tok[2], sizeof(app->filter_tag));
        }
    }
}

/* ---------------- UI ---------------- */

typedef struct {
    CuiBtn primary;
    CuiBtn soft;
    CuiBtn ghost;
    CuiBtn danger;
    CuiBtn selected;
} Btns;

static Btns make_btns(Palette p) {
    Btns b;
    b.primary = cui_btn_make(p.accent, p.accent, p.accent, p.accent_text, p.accent);
    b.soft = cui_btn_make(p.accent_soft, p.hover, p.accent_soft, p.text, p.stroke);
    b.ghost = cui_btn_make(p.sidebar, p.hover, p.accent_soft, p.text, p.stroke);
    b.danger = cui_btn_make(p.danger, p.danger, p.danger, p.on_danger, p.danger);
    b.selected = cui_btn_make(p.accent_soft, p.accent_soft, p.accent_soft, p.text, p.accent);
    b.primary.radius = 6.0;
    b.soft.radius = 6.0;
    b.ghost.radius = 6.0;
    b.danger.radius = 6.0;
    b.selected.radius = 6.0;
    return b;
}

static void draw_label_button_mid(Cui *c, double x, double y, double w, double h, const char *label, int px, CuColor col) {
    int tw = cui_text_w(c, px, label);
    cui_text(c, (int)(x + (w - (double)tw) / 2.0), (int)(y + (h - (double)px) / 2.0 - 1.0), px, label, col);
}

static void do_save(JournalApp *app) {
    char clean_title[TITLE_MAX];
    char clean_tags[TAGS_MAX];
    trim_copy(cui_edit_text(&app->title_edit), clean_title, sizeof(clean_title));
    if (clean_title[0] == 0) {
        copy_bounded(app->notice, "Add a title before saving this entry.", sizeof(app->notice));
        app->notice_err = 1;
        return;
    }
    long idx = find_entry_index(app->store, app->selected_id);
    normalize_tags_text(cui_edit_text(&app->tags_edit), clean_tags, sizeof(clean_tags));
    cui_edit_set(&app->tags_edit, clean_tags);
    long now = now_epoch();
    const char *body = cui_edit_text(&app->body_edit);
    if (idx >= 0) {
        Entry *e = &app->store->entries[idx];
        copy_bounded(e->title, clean_title, TITLE_MAX);
        copy_bounded(e->tags, clean_tags, TAGS_MAX);
        copy_bounded(e->body, body, BODY_MAX);
        e->updated_at = now;
        e->revision++;
    } else {
        if (app->store->n >= MAX_ENTRIES) {
            copy_bounded(app->notice, "Journal is full (64 entries).", sizeof(app->notice));
            app->notice_err = 1;
            return;
        }
        Entry ne;
        memset(&ne, 0, sizeof(ne));
        ne.id = app->store->next_id++;
        ne.revision = 1;
        ne.created_at = now;
        ne.updated_at = now;
        copy_bounded(ne.title, clean_title, TITLE_MAX);
        copy_bounded(ne.tags, clean_tags, TAGS_MAX);
        copy_bounded(ne.body, body, BODY_MAX);
        /* newest first */
        for (int k = app->store->n - 1; k >= 0; k--)
            app->store->entries[k + 1] = app->store->entries[k];
        app->store->entries[0] = ne;
        app->store->n++;
        app->selected_id = ne.id;
    }
    if (!app->demo) {
        if (save_store_file(app->db_path, app->store)) {
            snprintf(app->notice, sizeof(app->notice), "Saved to local journal.");
            app->notice_err = 0;
        } else {
            snprintf(app->notice, sizeof(app->notice), "Error: failed writing %s", app->db_path);
            app->notice_err = 1;
        }
    } else {
        copy_bounded(app->notice, "Saved (demo mode).", sizeof(app->notice));
        app->notice_err = 0;
    }
    app->confirm_delete = 0;
}

static void do_duplicate(JournalApp *app) {
    long idx = find_entry_index(app->store, app->selected_id);
    if (idx < 0 || app->store->n >= MAX_ENTRIES)
        return;
    Entry src = app->store->entries[idx];
    Entry dup;
    memset(&dup, 0, sizeof(dup));
    long now = now_epoch();
    dup.id = app->store->next_id++;
    dup.revision = 1;
    dup.created_at = now;
    dup.updated_at = now;
    snprintf(dup.title, TITLE_MAX, "%s (Copy)", src.title);
    copy_bounded(dup.tags, src.tags, TAGS_MAX);
    copy_bounded(dup.body, src.body, BODY_MAX);
    app->store->entries[app->store->n++] = dup;
    app->selected_id = dup.id;
    cui_edit_set(&app->title_edit, dup.title);
    cui_edit_set(&app->tags_edit, dup.tags);
    cui_edit_set(&app->body_edit, dup.body);
    if (!app->demo)
        save_store_file(app->db_path, app->store);
    snprintf(app->notice, sizeof(app->notice), "Duplicated entry #%ld", dup.id);
    app->notice_err = 0;
}

static void do_delete(JournalApp *app) {
    long idx = find_entry_index(app->store, app->selected_id);
    if (idx < 0)
        return;
    for (int i = (int)idx; i < app->store->n - 1; i++)
        app->store->entries[i] = app->store->entries[i + 1];
    app->store->n--;
    if (app->store->n > 0) {
        app->selected_id = app->store->entries[0].id;
        load_entry_into_editors(app, app->selected_id);
    } else {
        app->selected_id = -1;
        cui_edit_set(&app->title_edit, "");
        cui_edit_set(&app->tags_edit, "");
        cui_edit_set(&app->body_edit, "");
    }
    if (!app->demo)
        save_store_file(app->db_path, app->store);
    copy_bounded(app->notice, "Entry deleted.", sizeof(app->notice));
    app->notice_err = 0;
    app->confirm_delete = 0;
}

static void do_new_entry(JournalApp *app) {
    app->view = VIEW_JOURNAL;
    app->selected_id = -1;
    cui_edit_set(&app->title_edit, "");
    cui_edit_set(&app->tags_edit, "");
    cui_edit_set(&app->body_edit, "");
    app->confirm_delete = 0;
    copy_bounded(app->notice, "New entry draft ready.", sizeof(app->notice));
    app->notice_err = 0;
}

static int ui_run(JournalApp *app, Cui *c) {
    Palette p = palette_of(app->store->theme);
    Btns bt = make_btns(p);

    cui_clear(c, p.bg);

    double pad_x = 12.0, pad_y = 10.0, gap = 8.0;
    double win_w = (double)c->lw - pad_x * 2.0;
    double win_h = (double)c->lh - pad_y * 2.0;
    double y = pad_y;

    /* --- top bar: 9 cells like the Goose horizontal ratio layout --- */
    double ratios[9] = {0.18, 0.095, 0.095, 0.075, 0.085, 0.085, 0.085, 0.095, 0.205};
    double xs[9];
    double acc = pad_x;
    for (int i = 0; i < 9; i++) {
        xs[i] = acc;
        acc += ratios[i] * win_w;
    }
    double top_h = 34.0;
    char header[64];
    snprintf(header, sizeof(header), "E-Journal  (%d)", app->store->n);
    cui_text(c, (int)xs[0], (int)(y + 8.0), 16, header, p.text);
    if (cui_button(c, xs[1], y, ratios[1] * win_w - gap, top_h,
                   "Journal", 14, app->view == VIEW_JOURNAL ? &bt.soft : &bt.ghost))
        app->view = VIEW_JOURNAL;
    if (cui_button(c, xs[2], y, ratios[2] * win_w - gap, top_h,
                   "Settings", 14, app->view == VIEW_SETTINGS ? &bt.soft : &bt.ghost))
        app->view = VIEW_SETTINGS;
    cui_text_r(c, (int)(xs[4] - gap), (int)(y + 9.0), 14, "Theme:", p.weak_text);
    const char *theme_names[4] = {"Warm", "Dark", "Slate", "Forest"};
    for (int i = 0; i < 4; i++) {
        int ti = 4 + i;
        if (ti > 7) break;
        if (cui_button(c, xs[ti], y, ratios[ti] * win_w - gap, top_h, theme_names[i], 14,
                       app->store->theme == i ? &bt.soft : &bt.ghost))
            app->store->theme = i;
    }
    if (cui_button(c, xs[8], y, ratios[8] * win_w, top_h, "+ New Entry", 14, &bt.primary))
        do_new_entry(app);
    y += top_h + gap;

    double content_h = win_h - (y - pad_y);
    double notice_h = 24.0;
    double pane_h = content_h - notice_h - gap - 6.0;
    if (pane_h < 260.0) pane_h = 260.0;

    if (app->view == VIEW_JOURNAL) {
        double left_w = (win_w - gap) * 0.35;
        double right_w = (win_w - gap) - left_w;
        double left_x = pad_x;
        double right_x = pad_x + left_w + gap;
        double box_r = 6.0;

        /* ---- sidebar ---- */
        cui_rrect(c, left_x, y, left_w, pane_h, box_r, p.sidebar, 255);
        cui_rframe(c, left_x, y, left_w, pane_h, box_r, 1.0, p.stroke, 255);
        double sx = left_x + 10.0;
        double sw = left_w - 20.0;
        double sy = y + 10.0;

        cui_text(c, (int)sx, (int)sy, 12, "Search & Filter", p.weak_text);
        sy += 22.0;
        if (cui_edit_draw(c, &app->search_edit, 1, sx, sy, sw, 30.0, 14, p.field, p.text, p.stroke, p.accent))
            app->confirm_delete = 0;
        sy += 30.0 + gap;

        TagList tags;
        collect_all_tags(app->store, &tags);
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
                if (cui_button(c, px_, py_, pill_w, 26.0, "All", 13,
                               app->filter_tag[0] == 0 ? &bt.soft : &bt.ghost))
                    app->filter_tag[0] = 0;
            } else if (pi >= 1 && pi <= tags.n) {
                const char *tname = tag_item(&tags, pi - 1);
                char lbl[64];
                truncate_ellipsis(tname, 11, lbl, sizeof(lbl));
                if (cui_button(c, px_, py_, pill_w, 26.0, lbl, 13,
                               strcmp(app->filter_tag, tname) == 0 ? &bt.soft : &bt.ghost))
                    copy_bounded(app->filter_tag, tname, sizeof(app->filter_tag));
            }
        }
        int pill_rows = (total_pills + pill_cols - 1) / pill_cols;
        sy += (double)pill_rows * (26.0 + gap) + 2.0;

        cui_text(c, (int)sx, (int)sy, 12, "Entries", p.weak_text);
        sy += 20.0;

        int shown_count = 0;
        const char *query = cui_edit_text(&app->search_edit);
        for (int ei = 0; ei < app->store->n; ei++) {
            Entry *e = &app->store->entries[ei];
            int matches_search = contains_icase(e->title, query) || contains_icase(e->body, query) ||
                                 contains_icase(e->tags, query);
            if (!matches_search || !entry_has_tag(e, app->filter_tag))
                continue;
            if (sy + 42.0 > y + pane_h - 6.0)
                break;
            shown_count++;
            int is_sel = e->id == app->selected_id;
            char card_lbl[64];
            truncate_ellipsis(e->title, 34, card_lbl, sizeof(card_lbl));
            if (cui_button(c, sx, sy, sw, 42.0, card_lbl,
                           (int)(sw > 260.0 ? 15.0 : 13.0), is_sel ? &bt.selected : &bt.ghost)) {
                app->selected_id = e->id;
                load_entry_into_editors(app, e->id);
                c->focus_id = 0;
                snprintf(app->notice, sizeof(app->notice), "Opened entry #%ld", e->id);
                app->notice_err = 0;
            }
            sy += 42.0 + gap;
        }
        if (shown_count == 0) {
            char empty_lbl[64];
            snprintf(empty_lbl, sizeof(empty_lbl), "%s", "No matching entries.");
            draw_label_button_mid(c, sx, sy, sw, 28.0, empty_lbl, 14, p.weak_text);
        }

        /* ---- editor pane ---- */
        cui_rrect(c, right_x, y, right_w, pane_h, box_r, p.bg, 255);
        cui_rframe(c, right_x, y, right_w, pane_h, box_r, 1.0, p.stroke, 255);
        double ex = right_x + 10.0;
        double ew = right_w - 20.0;
        double ey = y + 10.0;

        double lbl_w = ew * 0.12;
        double fld_x = ex + lbl_w;
        double fld_w = ew - lbl_w;

        cui_text(c, (int)ex, (int)(ey + 7.0), 14, "Title", p.weak_text);
        cui_edit_draw(c, &app->title_edit, 2, fld_x, ey, fld_w, 32.0, 17, p.field, p.text, p.stroke, p.accent);
        ey += 32.0 + gap;

        cui_text(c, (int)ex, (int)(ey + 7.0), 14, "Tags", p.weak_text);
        cui_edit_draw(c, &app->tags_edit, 3, fld_x, ey, fld_w, 30.0, 14, p.field, p.text, p.stroke, p.accent);
        ey += 30.0 + gap;

        long cur_idx = find_entry_index(app->store, app->selected_id);
        int dirty = journal_dirty(app);
        char meta_left[160];
        if (cur_idx >= 0) {
            char ts[64];
            format_ts(app->store->entries[cur_idx].updated_at, ts, sizeof(ts));
            snprintf(meta_left, sizeof(meta_left), "Updated: %s  (rev %ld)", ts,
                     app->store->entries[cur_idx].revision);
        } else {
            snprintf(meta_left, sizeof(meta_left), "Draft (unsaved new entry)");
        }
        const char *body_text = cui_edit_text(&app->body_edit);
        char meta_right[128];
        snprintf(meta_right, sizeof(meta_right), "%d words \xc2\xb7 %d chars \xc2\xb7 %s",
                 count_words(body_text), (int)strlen(body_text), dirty ? "* Unsaved" : "Saved");
        cui_text(c, (int)ex, (int)ey, 13, meta_left, p.weak_text);
        cui_text_r(c, (int)(ex + ew), (int)ey, 13, meta_right, dirty ? p.accent : p.success);
        ey += 22.0 + gap;

        double action_h = 34.0;
        double body_h = (y + pane_h - 10.0) - action_h - gap - ey;
        if (body_h < 140.0) body_h = 140.0;
        cui_edit_draw(c, &app->body_edit, 4, ex, ey, ew, body_h, 16, p.field, p.text, p.stroke, p.accent);
        ey += body_h + gap;

        double bw = (ew - gap * 3.0) / 4.0;
        if (cui_button(c, ex, ey, bw, action_h, "Save", 15, &bt.primary))
            do_save(app);
        if (cui_button(c, ex + (bw + gap), ey, bw, action_h, "Duplicate", 15, &bt.ghost))
            do_duplicate(app);
        if (!app->confirm_delete) {
            if (cui_button(c, ex + (bw + gap) * 2.0, ey, bw, action_h, "Delete", 15, &bt.danger)) {
                if (cur_idx >= 0)
                    app->confirm_delete = 1;
            }
        } else {
            if (cui_button(c, ex + (bw + gap) * 2.0, ey, bw, action_h, "Confirm Delete", 14, &bt.danger))
                do_delete(app);
            if (cui_button(c, ex + (bw + gap) * 3.0, ey, bw, action_h, "Cancel", 15, &bt.ghost))
                app->confirm_delete = 0;
        }
    } else {
        /* ---- settings view ---- */
        double box_r = 6.0;
        cui_rrect(c, pad_x, y, win_w, pane_h, box_r, p.sidebar, 255);
        cui_rframe(c, pad_x, y, win_w, pane_h, box_r, 1.0, p.stroke, 255);
        double sx = pad_x + 12.0;
        double sw = win_w - 24.0;
        double sy = y + 12.0;
        cui_text(c, (int)sx, (int)sy, 16, "E-Journal Settings & Local Storage", p.text);
        sy += 28.0 + gap;
        char line[700];
        snprintf(line, sizeof(line), "Active Theme: %s  |  Database file: %s", p.name, app->db_path);
        cui_text(c, (int)sx, (int)sy, 14, line, p.weak_text);
        sy += 24.0 + gap;
        double bw = (sw - gap * 3.0) / 4.0;
        for (int i = 0; i < 4; i++) {
            char lbl[48];
            snprintf(lbl, sizeof(lbl), "Theme: %s", theme_names[i]);
            if (cui_button(c, sx + (double)i * (bw + gap), sy, bw, 36.0, lbl, 14,
                           app->store->theme == i ? &bt.soft : &bt.ghost))
                app->store->theme = i;
        }
        sy += 36.0 + gap;
        double bw2 = (sw - gap) / 2.0;
        if (cui_button(c, sx, sy, bw2, 36.0, "Export JSON Backup (e_journal_backup.json)", 14, &bt.primary)) {
            if (save_store_file("e_journal_backup.json", app->store)) {
                copy_bounded(app->notice, "Exported backup to e_journal_backup.json", sizeof(app->notice));
                app->notice_err = 0;
            } else {
                copy_bounded(app->notice, "Failed to export backup.", sizeof(app->notice));
                app->notice_err = 1;
            }
        }
        if (cui_button(c, sx + bw2 + gap, sy, bw2, 36.0, "Import JSON Backup (e_journal_backup.json)", 14, &bt.ghost)) {
            Store *imp = (Store *)calloc(1, sizeof(Store));
            char err[128];
            if (imp != NULL && load_store_file("e_journal_backup.json", imp, err, sizeof(err))) {
                memcpy(app->store, imp, sizeof(Store));
                app->confirm_delete = 0;
                if (app->store->n > 0) {
                    app->selected_id = app->store->entries[0].id;
                    load_entry_into_editors(app, app->selected_id);
                } else {
                    app->selected_id = -1;
                    cui_edit_set(&app->title_edit, "");
                    cui_edit_set(&app->tags_edit, "");
                    cui_edit_set(&app->body_edit, "");
                }
                snprintf(app->notice, sizeof(app->notice), "Imported %d entries from backup.", app->store->n);
                app->notice_err = 0;
            } else {
                snprintf(app->notice, sizeof(app->notice), "Import failed: %s",
                         imp != NULL ? err : "out of memory");
                app->notice_err = 1;
            }
            if (imp != NULL)
                free(imp);
        }
        sy += 36.0 + gap;
        cui_text(c, (int)sx, (int)sy, 13,
                 "About: E-Journal Goose Edition - inspired by haseeb-heaven/e-journal (MIT)", p.weak_text);
    }

    /* ---- bottom notice bar ---- */
    double ny = y + pane_h + gap + 6.0;
    cui_text(c, (int)pad_x, (int)ny, 13, app->notice, app->notice_err ? p.danger : p.weak_text);

    if (cui_key_pressed(c, SDLK_ESCAPE))
        c->quit = 1;

    (void)bt;
    return 0;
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

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0 || strcmp(argv[i], "--test") == 0) {
            selftest = 1;
        } else if (strcmp(argv[i], "--demo") == 0) {
            demo = 1;
        } else if (strcmp(argv[i], "--db") == 0 && i + 1 < argc) {
            db_arg = argv[++i];
        } else if (strcmp(argv[i], "--theme") == 0 && i + 1 < argc) {
            override_theme = theme_from_name(argv[++i]);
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
    memset(&app, 0, sizeof(app));
    app.store = (Store *)calloc(1, sizeof(Store));
    if (app.store == NULL) {
        fprintf(stderr, "e-journal: out of memory\n");
        return 1;
    }
    app.demo = demo;
    app.view = VIEW_JOURNAL;
    if (db_arg != nullptr)
        snprintf(app.db_path, sizeof(app.db_path), "%s", db_arg);
    else
        default_db_path(app.db_path, sizeof(app.db_path));
    cui_edit_init(&app.title_edit, 0);
    cui_edit_init(&app.tags_edit, 0);
    cui_edit_init(&app.body_edit, 1);
    cui_edit_init(&app.search_edit, 0);

    if (demo) {
        seed_demo_store(app.store);
    } else {
        char err[128];
        int have = 0;
        FILE *probe = fopen(app.db_path, "rb");
        if (probe != NULL) {
            fclose(probe);
            have = load_store_file(app.db_path, app.store, err, sizeof(err));
        }
        if (!have)
            seed_demo_store(app.store);
    }
    if (override_theme >= 0)
        app.store->theme = override_theme;
    copy_bounded(app.notice, "Local journal ready.", sizeof(app.notice));
    app.notice_err = 0;

    if (app.store->n > 0) {
        app.selected_id = app.store->entries[0].id;
        load_entry_into_editors(&app, app.selected_id);
    } else {
        app.selected_id = -1;
    }

    Cui c;
    if (!cui_open_mode(&c, "C+ E-Journal", 1020, 660, 1, bench > 0 ? 0 : 1)) {
        fprintf(stderr, "e-journal: failed to open the SDL3 window\n");
        free(app.store);
        return 1;
    }
    c.frames_limit = frames > 0 ? frames : -1;
    c.bench = bench > 0 ? 1 : 0;
    c.on_command = journal_cmd;
    c.cmd_ctx = &app;
    if (shot != nullptr)
        snprintf(c.shot_path, sizeof(c.shot_path), "%s", shot);
    if (script != nullptr)
        cui_script_load(&c, script);

    Uint64 bench_start = SDL_GetPerformanceCounter();
    while (!c.quit) {
        cui_begin_frame(&c);
        if (c.script_active)
            cui_script_step(&c);
        cui_pump(&c);
        cui_sync_size(&c);
        ui_run(&app, &c);
        if (shot != nullptr && !c.script_active && c.frame_count == c.frames_limit - 1)
            c.shot_pending = 1;
        cui_end_frame(&c);
        if (c.frames_limit > 0 && c.frame_count >= c.frames_limit)
            break;
    }
    double bench_sec = (double)(SDL_GetPerformanceCounter() - bench_start) / (double)c.freq;
    if (bench > 0) {
        int rendered = c.frame_count > 0 ? c.frame_count : 1;
        double ms = bench_sec * 1000.0 / (double)rendered;
        printf("{\"frames\":%d,\"ms_per_frame\":%.4f,\"fps\":%.2f}\n", rendered, ms, 1000.0 / ms);
    }
    cui_edit_free(&app.title_edit);
    cui_edit_free(&app.tags_edit);
    cui_edit_free(&app.body_edit);
    cui_edit_free(&app.search_edit);
    free(app.store);
    cui_close(&c);
    return 0;
}
