/*
 * rivet-actors — a durable realtime actor runtime in C+.
 *
 * Actors are declared in a small script file (.rvt): state fields, message
 * handlers (a short list of actions) and timers.  Every applied message is
 * appended to <data>/<actor>.jsonl, so restarting the runtime replays the log
 * and restores actor state.  A single-threaded poll() loop serves a TCP
 * JSON-lines RPC interface: send / get / list / spawn / stats / stop.
 *
 *   rivet-actors run <script.rvt> [--port 7800] [--host 127.0.0.1] [--data dir]
 *   rivet-actors send <port> <actor> <msg> [arg]
 *   rivet-actors get  <port> <actor>
 *   rivet-actors list <port>
 *   rivet-actors stats <port>
 *   rivet-actors stop <port>
 *   rivet-actors check <script.rvt>
 */
#include <cplus/cplus.h>

#include "stdlib/arena.hp"
#include "stdlib/error.hp"
#include "stdlib/ctl/vector.hp"
#include "stdlib/ctl/string.hp"
#include "stdlib/string.hp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <time.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* ------------------------------------------------------------------ */
/* limits + model                                                      */
/* ------------------------------------------------------------------ */

#define MAX_FIELDS 16
#define MAX_HANDLERS 64
#define MAX_ACTIONS 16
#define MAX_TIMERS 16
#define MAX_DEFS 32
#define MAX_ACTORS 32
#define MAX_CLIENTS 32
#define VAL_LEN 256
#define MB_SIZE 64

enum { A_SET = 0, A_ADD, A_APPEND, A_EMIT, A_SEND, A_REPLY };

typedef struct {
    int op;
    char field[48];
    char value[VAL_LEN];   /* "$arg" is substituted at delivery time */
    char target[64];
    char msg[64];
} Action;

typedef struct { char msg[64]; int nactions; Action actions[MAX_ACTIONS]; } Handler;
typedef struct { char msg[64]; int interval_ms; } TimerDef;

typedef struct {
    char name[64];
    int nfields;
    char field_names[MAX_FIELDS][48];
    char field_defaults[MAX_FIELDS][VAL_LEN];
    int nhandlers;
    Handler handlers[MAX_HANDLERS];
    int ntimers;
    TimerDef timers[MAX_TIMERS];
} ActorDef;

static void copy_str(char *dst, size_t cap, const char *src);

/* one queued message: the actor it targets, the message and its argument */
typedef struct MailEntry {
    int actor;
    char msg[64];
    char arg[VAL_LEN];
} MailEntry;

/* actor mailboxes: a CTL vector in the arena policy (no malloc per message) */
class Mailbox {
    vector<MailEntry, arena> q;

    Mailbox(void) { }

    int pending(int actor) {
        int n = 0;
        for (int i = 0; i < (int)this->q.length(); i++) {
            MailEntry e = this->q.at((size_t)i);
            if (e.actor == actor) n++;
        }
        return n;
    }

    int push_for(int actor, const char *msg, const char *arg) {
        MailEntry e;
        if (this->pending(actor) >= MB_SIZE) return 0;
        memset(&e, 0, sizeof(e));
        e.actor = actor;
        copy_str(e.msg, sizeof(e.msg), msg);
        copy_str(e.arg, sizeof(e.arg), arg ? arg : "");
        return this->q.push(e) == 0 ? 1 : 0;
    }

    int pop_for(int actor, char *msg, char *arg) {
        for (int i = 0; i < (int)this->q.length(); i++) {
            MailEntry e = this->q.at((size_t)i);
            if (e.actor == actor) {
                copy_str(msg, 64, e.msg);
                copy_str(arg, VAL_LEN, e.arg);
                this->q.erase((size_t)i);
                return 1;
            }
        }
        return 0;
    }

    void drop(void) { this->q.drop(); }
};

typedef struct {
    char name[64];
    int def;                         /* index into defs */
    char values[MAX_FIELDS][VAL_LEN];
    long next_timer[MAX_TIMERS];
    char log_path[512];
    int log_fd;
    long seq;
    long processed;
    int created;
} Actor;

/* runtime: the actor tables, the script definitions and the message mailboxes */
class Runtime {
    ActorDef defs[MAX_DEFS];
    int ndefs;
    Actor actors[MAX_ACTORS];
    int nactors;
    char data_dir[384];
    long total_messages;
    int verbose;
    Mailbox mailbox;

    /* the runtime tables are large, so the single instance lives in static
       storage and is initialised explicitly instead of constructed on a stack */
    void init(void) {
        this->ndefs = 0;
        this->nactors = 0;
        this->data_dir[0] = 0;
        this->total_messages = 0;
        this->verbose = 0;
        this->mailbox = Mailbox();
    }

    void drop(void) { this->mailbox.drop(); }
};

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static void copy_str(char *dst, size_t cap, const char *src) {
    if (cap == 0) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

static void mkdir_p(const char *path) {
    char tmp[512];
    copy_str(tmp, sizeof(tmp), path);
    for (int i = 1; tmp[i]; i++) {
        if (tmp[i] == '/') {
            tmp[i] = 0;
            mkdir(tmp, 0755);
            tmp[i] = '/';
        }
    }
    mkdir(tmp, 0755);
}

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static long wall_time(void) {
    return (long)time(nullptr);
}

/* growable UTF-8 text: arena-backed CTL string<arena>, no manual free */
static void sb_adds(string<arena> *s, const char *p) { s->append(p); }
static void sb_addc(string<arena> *s, char c) {
    char one[2];
    one[0] = c;
    one[1] = 0;
    s->append(one);
}
static void sb_addint(string<arena> *s, long v) {
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%ld", v);
    s->append(tmp);
}

/* JSON string escaping (quotes, backslash, control chars) */
static void json_quote(string<arena> *s, const char *p) {
    sb_addc(s, '"');
    for (int i = 0; p[i]; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c == '"') sb_adds(s, "\\\"");
        else if (c == '\\') sb_adds(s, "\\\\");
        else if (c == '\n') sb_adds(s, "\\n");
        else if (c == '\r') sb_adds(s, "\\r");
        else if (c == '\t') sb_adds(s, "\\t");
        else if (c < 0x20) {
            static const char *hex = "0123456789abcdef";
            sb_adds(s, "\\u00");
            sb_addc(s, hex[(c >> 4) & 15]);
            sb_addc(s, hex[c & 15]);
        } else sb_addc(s, (char)c);
    }
    sb_addc(s, '"');
}

static void json_number_or_string(string<arena> *s, const char *v) {
    int numeric = v[0] != 0;
    int i = 0;
    if (v[0] == '-') i = 1;
    if (v[i] == 0) numeric = 0;
    for (; v[i]; i++) if (!isdigit((unsigned char)v[i])) numeric = 0;
    if (numeric) sb_adds(s, v);
    else json_quote(s, v);
}

/* ------------------------------------------------------------------ */
/* JSON-lines parsing: a flat object of string values (+ one state obj) */
/* ------------------------------------------------------------------ */

/* find "key" in a flat JSON line and copy its string value; returns 1 if found */
static int json_get(const char *line, const char *key, char *out, int cap) {
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(line, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t') p++;
    if (*p != ':') return 0;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '"') {
        p++;
        int n = 0;
        while (*p && *p != '"' && n < cap - 1) {
            if (*p == '\\' && p[1]) {
                p++;
                char c = *p;
                if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; else if (c == 'r') c = '\r';
                out[n++] = c;
                p++;
            } else out[n++] = *p++;
        }
        out[n] = 0;
        return 1;
    }
    int n = 0;
    while (*p && *p != ',' && *p != '}' && *p != ' ' && n < cap - 1) out[n++] = *p++;
    out[n] = 0;
    return 1;
}

/* extract the "state" object of a log line into the actor's value slots */
static void parse_state_into(const char *line, Actor *a, ActorDef *def) {
    const char *p = strstr(line, "\"state\"");
    if (!p) return;
    p = strchr(p, '{');
    if (!p) return;
    p++;
    while (*p && *p != '}') {
        while (*p == ' ' || *p == ',') p++;
        if (*p != '"') break;
        char key[48];
        int k = 0;
        p++;
        while (*p && *p != '"' && k < 47) key[k++] = *p++;
        key[k] = 0;
        if (*p == '"') p++;
        while (*p == ' ' || *p == ':') p++;
        char val[VAL_LEN];
        int vn = 0;
        if (*p == '"') {
            p++;
            while (*p && *p != '"' && vn < VAL_LEN - 1) {
                if (*p == '\\' && p[1]) {
                    p++;
                    char c = *p;
                    if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; else if (c == 'r') c = '\r';
                    val[vn++] = c;
                    p++;
                } else val[vn++] = *p++;
            }
            if (*p == '"') p++;
        } else {
            while (*p && *p != ',' && *p != '}' && vn < VAL_LEN - 1) val[vn++] = *p++;
        }
        val[vn] = 0;
        for (int f = 0; f < def->nfields; f++)
            if (strcmp(def->field_names[f], key) == 0) copy_str(a->values[f], VAL_LEN, val);
    }
}

/* ------------------------------------------------------------------ */
/* script parsing                                                      */
/* ------------------------------------------------------------------ */

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    int n = (int)strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
    return s;
}

static void unquote(char *dst, size_t cap, const char *src) {
    size_t n = strlen(src);
    if (n >= 2 && src[0] == '"' && src[n - 1] == '"') {
        n -= 2;
        src++;
    }
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static int parse_actions(ActorDef *def, const char *text, int linen, char *err, size_t errcap) {
    if (!def->nhandlers) {
        snprintf(err, errcap, "line %d: 'on' before any 'actor'", linen);
        return 0;
    }
    Handler *h = &def->handlers[def->nhandlers - 1];
    const char *p = text;
    while (*p) {
        while (*p == ' ' || *p == ';' || *p == '\t') p++;
        if (!*p) break;
        char part[512];
        int n = 0;
        while (*p && *p != ';' && n < 511) part[n++] = *p++;
        part[n] = 0;
        char *act = trim(part);
        if (!*act) continue;
        if (h->nactions >= MAX_ACTIONS) {
            snprintf(err, errcap, "line %d: too many actions in one handler (max %d)", linen, MAX_ACTIONS);
            return 0;
        }
        Action *a = &h->actions[h->nactions];
        memset(a, 0, sizeof(*a));
        char verb[32], rest[512];
        rest[0] = 0;
        if (sscanf(act, "%31s %511[^\n]", verb, rest) < 1) continue;
        char *r = trim(rest);
        if (strcmp(verb, "reply") == 0) {
            a->op = A_REPLY;
        } else if (strcmp(verb, "add") == 0) {
            char fname[48], num[VAL_LEN];
            if (sscanf(r, "%47s %255s", fname, num) != 2) {
                snprintf(err, errcap, "line %d: 'add' needs <field> <number>", linen);
                return 0;
            }
            a->op = A_ADD;
            copy_str(a->field, 48, fname);
            copy_str(a->value, VAL_LEN, num);
        } else if (strcmp(verb, "set") == 0 || strcmp(verb, "append") == 0) {
            char fname[48];
            int k = 0;
            while (r[k] && r[k] != ' ' && r[k] != '\t' && k < 47) { fname[k] = r[k]; k++; }
            fname[k] = 0;
            const char *v = r + k;
            while (*v == ' ' || *v == '\t') v++;
            if (!fname[0]) {
                snprintf(err, errcap, "line %d: '%s' needs <field> <value>", linen, verb);
                return 0;
            }
            a->op = strcmp(verb, "set") == 0 ? A_SET : A_APPEND;
            copy_str(a->field, 48, fname);
            unquote(a->value, VAL_LEN, v);
        } else if (strcmp(verb, "emit") == 0) {
            a->op = A_EMIT;
            unquote(a->msg, 64, r);
        } else if (strcmp(verb, "send") == 0) {
            char tgt[64], msg[64];
            if (sscanf(r, "%63s %63s", tgt, msg) != 2) {
                snprintf(err, errcap, "line %d: 'send' needs <actor> <message>", linen);
                return 0;
            }
            a->op = A_SEND;
            unquote(a->target, 64, tgt);
            unquote(a->msg, 64, msg);
        } else {
            snprintf(err, errcap, "line %d: unknown action '%s'", linen, verb);
            return 0;
        }
        h->nactions++;
    }
    return 1;
}

static int parse_script(Runtime *rt, const char *path, char *err, size_t errcap) {
    FILE *fp = fopen(path, "rb");
    if (!fp) { snprintf(err, errcap, "cannot open script '%s'", path); return 0; }
    char line[1024];
    int linen = 0;
    int cur = -1;
    while (fgets(line, sizeof(line), fp)) {
        linen++;
        char *hash = strchr(line, '#');
        if (hash) *hash = 0;
        char *s = trim(line);
        if (!*s) continue;
        char kw[32];
        if (sscanf(s, "%31s", kw) != 1) continue;
        if (strcmp(kw, "actor") == 0) {
            char name[64];
            if (sscanf(s, "actor %63s", name) != 1) {
                snprintf(err, errcap, "line %d: 'actor' needs a name", linen);
                fclose(fp);
                return 0;
            }
            if (rt->ndefs >= MAX_DEFS) { snprintf(err, errcap, "line %d: too many actors", linen); fclose(fp); return 0; }
            cur = rt->ndefs++;
            memset(&rt->defs[cur], 0, sizeof(ActorDef));
            copy_str(rt->defs[cur].name, 64, name);
        } else if (strcmp(kw, "field") == 0) {
            if (cur < 0) { snprintf(err, errcap, "line %d: 'field' before any 'actor'", linen); fclose(fp); return 0; }
            ActorDef *d = &rt->defs[cur];
            char fname[48], rest[VAL_LEN];
            if (sscanf(s, "field %47s = %255[^\n]", fname, rest) != 2) {
                if (sscanf(s, "field %47s", fname) != 1) {
                    snprintf(err, errcap, "line %d: bad field declaration", linen);
                    fclose(fp);
                    return 0;
                }
                rest[0] = 0;
                copy_str(rest, VAL_LEN, "0");
            }
            if (d->nfields >= MAX_FIELDS) { snprintf(err, errcap, "line %d: too many fields", linen); fclose(fp); return 0; }
            copy_str(d->field_names[d->nfields], 48, fname);
            char val[VAL_LEN];
            unquote(val, VAL_LEN, trim(rest));
            copy_str(d->field_defaults[d->nfields], VAL_LEN, val);
            d->nfields++;
        } else if (strcmp(kw, "on") == 0) {
            if (cur < 0) { snprintf(err, errcap, "line %d: 'on' before any 'actor'", linen); fclose(fp); return 0; }
            char msg[64];
            const char *q1 = strchr(s, '"');
            if (!q1) { snprintf(err, errcap, "line %d: expected a quoted message after 'on'", linen); fclose(fp); return 0; }
            const char *q2 = strchr(q1 + 1, '"');
            if (!q2) { snprintf(err, errcap, "line %d: unterminated message name", linen); fclose(fp); return 0; }
            int n = (int)(q2 - q1 - 1);
            if (n > 63) n = 63;
            memcpy(msg, q1 + 1, (size_t)n);
            msg[n] = 0;
            const char *colon = strchr(q2, ':');
            ActorDef *d = &rt->defs[cur];
            if (d->nhandlers >= MAX_HANDLERS) { snprintf(err, errcap, "line %d: too many handlers", linen); fclose(fp); return 0; }
            Handler *h = &d->handlers[d->nhandlers++];
            memset(h, 0, sizeof(*h));
            copy_str(h->msg, 64, msg);
            if (colon) {
                if (!parse_actions(d, colon + 1, linen, err, errcap)) { fclose(fp); return 0; }
            }
        } else if (strcmp(kw, "timer") == 0) {
            if (cur < 0) { snprintf(err, errcap, "line %d: 'timer' before any 'actor'", linen); fclose(fp); return 0; }
            char msg[64], every[32];
            int ms = 0;
            const char *q1 = strchr(s, '"');
            if (!q1) { snprintf(err, errcap, "line %d: timer needs a quoted message", linen); fclose(fp); return 0; }
            const char *q2 = strchr(q1 + 1, '"');
            if (!q2) { snprintf(err, errcap, "line %d: unterminated timer message", linen); fclose(fp); return 0; }
            int n = (int)(q2 - q1 - 1);
            if (n > 63) n = 63;
            memcpy(msg, q1 + 1, (size_t)n);
            msg[n] = 0;
            if (sscanf(q2 + 1, "%31s %d", every, &ms) < 1 || sscanf(q2 + 1, "%*s %d", &ms) != 1) {
                snprintf(err, errcap, "line %d: timer syntax is: timer \"msg\" every <ms>", linen);
                fclose(fp);
                return 0;
            }
            ActorDef *d = &rt->defs[cur];
            if (d->ntimers >= MAX_TIMERS) { snprintf(err, errcap, "line %d: too many timers", linen); fclose(fp); return 0; }
            d->timers[d->ntimers].interval_ms = ms;
            copy_str(d->timers[d->ntimers].msg, 64, msg);
            d->ntimers++;
        } else {
            snprintf(err, errcap, "line %d: unknown directive '%s'", linen, kw);
            fclose(fp);
            return 0;
        }
    }
    fclose(fp);
    /* validate that every action names a declared field */
    for (int i = 0; i < rt->ndefs; i++) {
        ActorDef *d = &rt->defs[i];
        for (int h = 0; h < d->nhandlers; h++)
            for (int k = 0; k < d->handlers[h].nactions; k++) {
                Action *a = &d->handlers[h].actions[k];
                if (a->op == A_SET || a->op == A_ADD || a->op == A_APPEND) {
                    int found = 0;
                    for (int f = 0; f < d->nfields; f++)
                        if (strcmp(d->field_names[f], a->field) == 0) found = 1;
                    if (!found) {
                        snprintf(err, errcap, "actor '%s': handler \"%s\" uses undeclared field '%s'", d->name,
                                 d->handlers[h].msg, a->field);
                        return 0;
                    }
                }
            }
    }
    if (rt->ndefs == 0) { snprintf(err, errcap, "script defines no actors"); return 0; }
    return 1;
}

/* ------------------------------------------------------------------ */
/* runtime: instances, logs, delivery                                  */
/* ------------------------------------------------------------------ */

static int find_def(Runtime *rt, const char *name) {
    for (int i = 0; i < rt->ndefs; i++) if (strcmp(rt->defs[i].name, name) == 0) return i;
    return -1;
}
static int find_actor(Runtime *rt, const char *name) {
    for (int i = 0; i < rt->nactors; i++) if (strcmp(rt->actors[i].name, name) == 0) return i;
    return -1;
}

static void actor_log_line(Runtime *rt, Actor *a, const char *msg, const char *arg) {
    ActorDef *def = &rt->defs[a->def];
    string<arena> s = "";
    sb_adds(&s, "{\"seq\":");
    sb_addint(&s, a->seq);
    sb_adds(&s, ",\"msg\":");
    json_quote(&s, msg);
    sb_adds(&s, ",\"arg\":");
    json_quote(&s, arg);
    sb_adds(&s, ",\"ts\":");
    sb_addint(&s, wall_time());
    sb_adds(&s, ",\"state\":{");
    for (int f = 0; f < def->nfields; f++) {
        if (f) sb_addc(&s, ',');
        json_quote(&s, def->field_names[f]);
        sb_addc(&s, ':');
        json_number_or_string(&s, a->values[f]);
    }
    sb_adds(&s, "}}\n");
    if (a->log_fd >= 0) {
        size_t len = s.length();
        size_t off = 0;
        const char *p = s.c_str();
        while (off < len) {
            ssize_t w = write(a->log_fd, p + off, len - off);
            if (w <= 0) break;
            off += (size_t)w;
        }
    }
    s.drop();
}

static int actor_start(Runtime *rt, int defi, const char *instance, char *err, size_t errcap) {
    if (rt->nactors >= MAX_ACTORS) { snprintf(err, errcap, "too many actor instances"); return -1; }
    if (find_actor(rt, instance) >= 0) { snprintf(err, errcap, "actor '%s' already exists", instance); return -1; }
    Actor *a = &rt->actors[rt->nactors];
    memset(a, 0, sizeof(*a));
    a->log_fd = -1;
    ActorDef *def = &rt->defs[defi];
    copy_str(a->name, 64, instance);
    a->def = defi;
    for (int f = 0; f < def->nfields; f++) copy_str(a->values[f], VAL_LEN, def->field_defaults[f]);
    snprintf(a->log_path, sizeof(a->log_path), "%s/%s.jsonl", rt->data_dir, instance);
    a->seq = 0;
    /* replay the log if it exists */
    FILE *fp = fopen(a->log_path, "rb");
    if (fp) {
        char line[4096];
        while (fgets(line, sizeof(line), fp)) {
            if (line[0] != '{') continue;
            long seq = 0;
            char tmp[32];
            if (json_get(line, "seq", tmp, sizeof(tmp))) seq = atol(tmp);
            if (seq > a->seq) a->seq = seq;
            parse_state_into(line, a, def);
            a->processed++;
        }
        fclose(fp);
    }
    a->log_fd = open(a->log_path, O_WRONLY | O_APPEND | O_CREAT, 0644);
    if (a->log_fd < 0) {
        snprintf(err, errcap, "cannot open log %s: %s", a->log_path, strerror(errno));
        return -1;
    }
    for (int t = 0; t < def->ntimers; t++) a->next_timer[t] = now_ms() + def->timers[t].interval_ms;
    rt->nactors++;
    return rt->nactors - 1;
}

static int actor_field_index(ActorDef *def, const char *name) {
    for (int f = 0; f < def->nfields; f++) if (strcmp(def->field_names[f], name) == 0) return f;
    return -1;
}

static int actor_enqueue(Runtime *rt, int ai, const char *msg, const char *arg) {
    return rt->mailbox.push_for(ai, msg, arg);
}

static int actor_pop(Runtime *rt, int ai, char *msg, char *arg) {
    return rt->mailbox.pop_for(ai, msg, arg);
}

/* apply one message to an actor (no reply); returns 1 if a handler matched */
static int actor_apply(Runtime *rt, int ai, const char *msg, const char *arg) {
    Actor *a = &rt->actors[ai];
    ActorDef *def = &rt->defs[a->def];
    Handler *h = nullptr;
    for (int i = 0; i < def->nhandlers; i++)
        if (strcmp(def->handlers[i].msg, msg) == 0) { h = &def->handlers[i]; break; }
    for (int k = 0; h && k < h->nactions; k++) {
        Action *act = &h->actions[k];
        if (act->op == A_REPLY) continue;
        if (act->op == A_EMIT) {
            actor_enqueue(rt, ai, act->msg, "");
            continue;
        }
        if (act->op == A_SEND) {
            int ti = find_actor(rt, act->target);
            if (ti >= 0) actor_enqueue(rt, ti, act->msg, "");
            continue;
        }
        int f = actor_field_index(def, act->field);
        if (f < 0) continue;
        const char *val = strcmp(act->value, "$arg") == 0 ? arg : act->value;
        if (act->op == A_SET) {
            copy_str(a->values[f], VAL_LEN, val);
        } else if (act->op == A_ADD) {
            long cur = atol(a->values[f]);
            long delta = atol(val);
            long nv = cur + delta;
            char tmp[32];
            snprintf(tmp, sizeof(tmp), "%ld", nv);
            copy_str(a->values[f], VAL_LEN, tmp);
        } else if (act->op == A_APPEND) {
            char tmp[VAL_LEN];
            if (a->values[f][0]) snprintf(tmp, sizeof(tmp), "%s %s", a->values[f], val);
            else snprintf(tmp, sizeof(tmp), "%s", val);
            copy_str(a->values[f], VAL_LEN, tmp);
        }
    }
    a->seq++;
    a->processed++;
    rt->total_messages++;
    actor_log_line(rt, a, msg, arg);
    return h != nullptr;
}

/* drain every mailbox; delivers synchronously */
static void runtime_drain(Runtime *rt) {
    int guard = 1000;
    int any = 1;
    while (any && guard-- > 0) {
        any = 0;
        for (int i = 0; i < rt->nactors; i++) {
            char msg[64], arg[VAL_LEN];
            while (actor_pop(rt, i, msg, arg)) {
                actor_apply(rt, i, msg, arg);
                any = 1;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* RPC                                                                 */
/* ------------------------------------------------------------------ */

static void state_json(Runtime *rt, string<arena> *s, Actor *a) {
    ActorDef *def = &rt->defs[a->def];
    sb_addc(s, '{');
    for (int f = 0; f < def->nfields; f++) {
        if (f) sb_addc(s, ',');
        json_quote(s, def->field_names[f]);
        sb_addc(s, ':');
        json_number_or_string(s, a->values[f]);
    }
    sb_addc(s, '}');
}

static void rpc_error(string<arena> *out, const char *msg) {
    sb_adds(out, "{\"ok\":false,\"error\":");
    json_quote(out, msg);
    sb_adds(out, "}");
}

static int handle_rpc(Runtime *rt, char *line, string<arena> *out, int *should_stop) {
    char op[32];
    if (!json_get(line, "op", op, sizeof(op))) { rpc_error(out, "missing 'op'"); return 1; }
    if (strcmp(op, "stop") == 0) {
        sb_adds(out, "{\"ok\":true,\"stopping\":true}");
        *should_stop = 1;
        return 1;
    }
    if (strcmp(op, "list") == 0) {
        sb_adds(out, "{\"ok\":true,\"actors\":[");
        for (int i = 0; i < rt->nactors; i++) {
            if (i) sb_addc(out, ',');
            sb_adds(out, "{\"name\":");
            json_quote(out, rt->actors[i].name);
            sb_adds(out, ",\"type\":");
            json_quote(out, rt->defs[rt->actors[i].def].name);
            sb_adds(out, ",\"processed\":");
            sb_addint(out, rt->actors[i].processed);
            sb_adds(out, ",\"state\":");
            state_json(rt, out, &rt->actors[i]);
            sb_addc(out, '}');
        }
        sb_adds(out, "]}");
        return 1;
    }
    if (strcmp(op, "stats") == 0) {
        sb_adds(out, "{\"ok\":true,\"actors\":");
        sb_addint(out, rt->nactors);
        sb_adds(out, ",\"messages\":");
        sb_addint(out, rt->total_messages);
        sb_adds(out, ",\"uptime_ms\":");
        sb_addint(out, now_ms());
        sb_adds(out, "}");
        return 1;
    }
    if (strcmp(op, "spawn") == 0) {
        char type[64], name[64];
        if (!json_get(line, "actor", type, sizeof(type))) { rpc_error(out, "missing 'actor'"); return 1; }
        if (!json_get(line, "name", name, sizeof(name))) copy_str(name, sizeof(name), type);
        int di = find_def(rt, type);
        if (di < 0) { rpc_error(out, "unknown actor type"); return 1; }
        char err[256];
        int ai = actor_start(rt, di, name, err, sizeof(err));
        if (ai < 0) { rpc_error(out, err); return 1; }
        char reg[512];
        snprintf(reg, sizeof(reg), "%s/instances.txt", rt->data_dir);
        FILE *rf = fopen(reg, "ab");
        if (rf) { fprintf(rf, "%s %s\n", type, name); fclose(rf); }
        sb_adds(out, "{\"ok\":true,\"actor\":");
        json_quote(out, name);
        sb_adds(out, ",\"state\":");
        state_json(rt, out, &rt->actors[ai]);
        sb_adds(out, "}");
        return 1;
    }
    if (strcmp(op, "get") == 0) {
        char actor[64];
        if (!json_get(line, "actor", actor, sizeof(actor))) { rpc_error(out, "missing 'actor'"); return 1; }
        int ai = find_actor(rt, actor);
        if (ai < 0) { rpc_error(out, "unknown actor"); return 1; }
        sb_adds(out, "{\"ok\":true,\"actor\":");
        json_quote(out, actor);
        sb_adds(out, ",\"state\":");
        state_json(rt, out, &rt->actors[ai]);
        sb_adds(out, ",\"processed\":");
        sb_addint(out, rt->actors[ai].processed);
        sb_adds(out, "}");
        return 1;
    }
    if (strcmp(op, "send") == 0) {
        char actor[64], msg[64], arg[VAL_LEN];
        if (!json_get(line, "actor", actor, sizeof(actor))) { rpc_error(out, "missing 'actor'"); return 1; }
        if (!json_get(line, "msg", msg, sizeof(msg))) { rpc_error(out, "missing 'msg'"); return 1; }
        if (!json_get(line, "arg", arg, sizeof(arg))) arg[0] = 0;
        int ai = find_actor(rt, actor);
        if (ai < 0) { rpc_error(out, "unknown actor"); return 1; }
        ActorDef *def = &rt->defs[rt->actors[ai].def];
        int known = 0;
        for (int i = 0; i < def->nhandlers; i++) if (strcmp(def->handlers[i].msg, msg) == 0) known = 1;
        if (!known) { rpc_error(out, "no handler for message"); return 1; }
        actor_apply(rt, ai, msg, arg);
        runtime_drain(rt);
        sb_adds(out, "{\"ok\":true,\"actor\":");
        json_quote(out, actor);
        sb_adds(out, ",\"msg\":");
        json_quote(out, msg);
        sb_adds(out, ",\"state\":");
        state_json(rt, out, &rt->actors[ai]);
        sb_adds(out, "}");
        return 1;
    }
    rpc_error(out, "unknown op");
    return 1;
}

/* ------------------------------------------------------------------ */
/* RPC client                                                          */
/* ------------------------------------------------------------------ */

static int client_connect(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { close(fd); return -1; }
    return fd;
}

static int client_call(int port, const char *request) {
    int fd = client_connect(port);
    if (fd < 0) { fprintf(stderr, "rivet: cannot connect to 127.0.0.1:%d\n", port); return 1; }
    size_t n = strlen(request);
    if (send(fd, request, n, 0) != (ssize_t)n) { close(fd); fprintf(stderr, "rivet: send failed\n"); return 1; }
    char buf[8192];
    int len = 0;
    for (;;) {
        ssize_t got = recv(fd, buf + len, sizeof(buf) - 1 - (size_t)len, 0);
        if (got <= 0) break;
        len += (int)got;
        buf[len] = 0;
        if (strchr(buf, '\n')) break;
    }
    close(fd);
    if (len == 0) { fprintf(stderr, "rivet: empty reply\n"); return 1; }
    buf[len] = 0;
    char *nl = strchr(buf, '\n');
    if (nl) *nl = 0;
    printf("%s\n", buf);
    return strstr(buf, "\"ok\":true") ? 0 : 1;
}

static void request_escape(string<arena> *s, const char *p) {
    for (; *p; p++) {
        if (*p == '"' || *p == '\\') sb_addc(s, '\\');
        sb_addc(s, *p);
    }
}

static void usage(void) {
    printf(
        "rivet-actors — durable realtime actor runtime (C+)\n"
        "\n"
        "usage:\n"
        "  rivet-actors run <script.rvt> [--port 7800] [--host 127.0.0.1] [--data DIR] [--verbose]\n"
        "  rivet-actors send <port> <actor> <msg> [arg]\n"
        "  rivet-actors get <port> <actor>\n"
        "  rivet-actors list <port>\n"
        "  rivet-actors stats <port>\n"
        "  rivet-actors stop <port>\n"
        "  rivet-actors spawn <port> <type> <name>\n"
        "  rivet-actors check <script.rvt>\n"
        "  rivet-actors --version\n"
        "\n"
        "script (.rvt):\n"
        "  actor counter\n"
        "    field count = 0\n"
        "    field label = \"counter\"\n"
        "    on \"inc\": add count 1\n"
        "    on \"rename\": set label $arg\n"
        "    on \"tick\": add count 1 ; append label ticked\n"
        "    timer \"tick\" every 1000\n");
}

/* ------------------------------------------------------------------ */
/* server                                                              */
/* ------------------------------------------------------------------ */

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

/* per-client input buffers, fixed capacity (no heap) */
static char g_client_buf[(size_t)MAX_CLIENTS * 8192];
static int g_client_len[MAX_CLIENTS];

static int cmd_run(Runtime *rt, int argc, char **argv) {
    const char *script = nullptr;
    int port = 7800;
    const char *host = "127.0.0.1";
    const char *data = nullptr;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) host = argv[++i];
        else if (strcmp(argv[i], "--data") == 0 && i + 1 < argc) data = argv[++i];
        else if (strcmp(argv[i], "--verbose") == 0) rt->verbose = 1;
        else if (!script) script = argv[i];
        else { fprintf(stderr, "rivet: unexpected argument '%s'\n", argv[i]); return 2; }
    }
    if (!script) { usage(); return 2; }
    char err[512];
    if (!parse_script(rt, script, err, sizeof(err))) {
        fprintf(stderr, "rivet: script error: %s\n", err);
        return 1;
    }
    if (data) copy_str(rt->data_dir, sizeof(rt->data_dir), data);
    else snprintf(rt->data_dir, sizeof(rt->data_dir), "rivet-data");
    mkdir_p(rt->data_dir);

    /* default: one instance per declared actor type */
    for (int i = 0; i < rt->ndefs; i++) {
        if (actor_start(rt, i, rt->defs[i].name, err, sizeof(err)) < 0) {
            fprintf(stderr, "rivet: %s\n", err);
            return 1;
        }
    }
    /* instances created with 'spawn' are remembered in <data>/instances.txt */
    {
        char reg[512];
        snprintf(reg, sizeof(reg), "%s/instances.txt", rt->data_dir);
        FILE *rf = fopen(reg, "rb");
        if (rf) {
            char rline[256];
            while (fgets(rline, sizeof(rline), rf)) {
                char tname[64], iname[64];
                if (sscanf(rline, "%63s %63s", tname, iname) == 2) {
                    int di = find_def(rt, tname);
                    if (di >= 0 && find_actor(rt, iname) < 0) {
                        if (actor_start(rt, di, iname, err, sizeof(err)) < 0)
                            fprintf(stderr, "rivet: cannot restore instance %s: %s\n", iname, err);
                    }
                }
            }
            fclose(rf);
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) { perror("socket"); return 1; }
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) { fprintf(stderr, "rivet: bad host %s\n", host); return 1; }
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "rivet: cannot bind %s:%d: %s\n", host, port, strerror(errno));
        close(lfd);
        return 1;
    }
    if (listen(lfd, 16) != 0) { perror("listen"); close(lfd); return 1; }
    fcntl(lfd, F_SETFL, fcntl(lfd, F_GETFL, 0) | O_NONBLOCK);

    printf("rivet-actors listening on %s:%d  data=%s  actors=%d\n", host, port, rt->data_dir, rt->nactors);
    fflush(stdout);

    struct pollfd fds[MAX_CLIENTS + 1];
    int client_ids[MAX_CLIENTS];
    int nclients = 0;
    char *cbuf = g_client_buf;
    int *clen = g_client_len;

    while (!g_stop) {
        /* timer wake-up */
        long now = now_ms();
        long wait = 1000;
        for (int i = 0; i < rt->nactors; i++) {
            Actor *a = &rt->actors[i];
            ActorDef *def = &rt->defs[a->def];
            for (int t = 0; t < def->ntimers; t++) {
                long due = a->next_timer[t] - now;
                if (due < wait) wait = due;
            }
        }
        if (wait < 0) wait = 0;

        int nfds = 1;
        fds[0].fd = lfd;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        for (int i = 0; i < nclients; i++) {
            fds[nfds].fd = client_ids[i];
            fds[nfds].events = POLLIN;
            fds[nfds].revents = 0;
            nfds++;
        }
        int pr = poll(fds, (nfds_t)nfds, (int)wait);
        if (pr < 0 && errno != EINTR) { perror("poll"); break; }

        if (fds[0].revents & POLLIN) {
            for (;;) {
                int cfd = accept(lfd, nullptr, nullptr);
                if (cfd < 0) break;
                if (nclients >= MAX_CLIENTS) { close(cfd); continue; }
                fcntl(cfd, F_SETFL, fcntl(cfd, F_GETFL, 0) | O_NONBLOCK);
                client_ids[nclients] = cfd;
                clen[nclients] = 0;
                cbuf[(size_t)nclients * 8192] = 0;
                nclients++;
            }
        }
        for (int i = 0; i < nclients; i++) {
            if (!(fds[i + 1].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            char *buf = cbuf + (size_t)i * 8192;
            ssize_t got = recv(client_ids[i], buf + clen[i], (size_t)(8191 - clen[i]), 0);
            if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
            if (got <= 0) {
                close(client_ids[i]);
                client_ids[i] = client_ids[nclients - 1];
                clen[i] = clen[nclients - 1];
                memcpy(cbuf + (size_t)i * 8192, cbuf + (size_t)(nclients - 1) * 8192, 8192);
                nclients--;
                i--;
                continue;
            }
            clen[i] += (int)got;
            buf[clen[i]] = 0;
            char *nl;
            while ((nl = strchr(buf, '\n')) != nullptr) {
                *nl = 0;
                string<arena> out = "";
                int stop = 0;
                handle_rpc(rt, buf, &out, &stop);
                sb_addc(&out, '\n');
                if (send(client_ids[i], out.c_str(), out.length(), 0) < 0) { /* client went away */ }
                out.drop();
                int rest = clen[i] - (int)(nl - buf) - 1;
                memmove(buf, nl + 1, (size_t)rest + 1);
                clen[i] = rest;
                if (stop) { g_stop = 1; break; }
            }
        }

        /* timers */
        now = now_ms();
        int fired = 0;
        for (int i = 0; i < rt->nactors; i++) {
            Actor *a = &rt->actors[i];
            ActorDef *def = &rt->defs[a->def];
            for (int t = 0; t < def->ntimers; t++) {
                if (now >= a->next_timer[t]) {
                    actor_enqueue(rt, i, def->timers[t].msg, "");
                    a->next_timer[t] = now + def->timers[t].interval_ms;
                    fired++;
                }
            }
        }
        if (fired) runtime_drain(rt);
    }

    for (int i = 0; i < nclients; i++) close(client_ids[i]);
    close(lfd);
    for (int i = 0; i < rt->nactors; i++) if (rt->actors[i].log_fd >= 0) close(rt->actors[i].log_fd);
    printf("rivet-actors stopped (%ld messages processed)\n", rt->total_messages);
    return 0;
}

static int cmd_check(Runtime *rt, const char *script) {
    char err[512];
    if (!parse_script(rt, script, err, sizeof(err))) {
        fprintf(stderr, "rivet: script error: %s\n", err);
        return 1;
    }
    for (int i = 0; i < rt->ndefs; i++) {
        ActorDef *d = &rt->defs[i];
        printf("actor %s: %d field(s), %d handler(s), %d timer(s)\n", d->name, d->nfields, d->nhandlers, d->ntimers);
        for (int h = 0; h < d->nhandlers; h++) {
            printf("  on \"%s\":", d->handlers[h].msg);
            for (int k = 0; k < d->handlers[h].nactions; k++) {
                Action *a = &d->handlers[h].actions[k];
                static const char *const names[] = { "set", "add", "append", "emit", "send", "reply" };
                printf(" %s", names[a->op]);
                if (a->op == A_SET || a->op == A_ADD || a->op == A_APPEND) printf(" %s=%s", a->field, a->value);
                else if (a->op == A_EMIT) printf(" %s", a->msg);
                else if (a->op == A_SEND) printf(" %s %s", a->target, a->msg);
            }
            printf("\n");
        }
        for (int t = 0; t < d->ntimers; t++)
            printf("  timer \"%s\" every %d ms\n", d->timers[t].msg, d->timers[t].interval_ms);
    }
    return 0;
}

static Runtime g_rt;

int main(int argc, char **argv) {
    if (argc < 2) { usage(); return 2; }
    g_rt.init();
    Runtime *rt = &g_rt;
    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "help") == 0) { usage(); return 0; }
    if (strcmp(cmd, "--version") == 0) { printf("rivet-actors 0.1.0\n"); return 0; }
    if (strcmp(cmd, "run") == 0) return cmd_run(rt, argc - 2, argv + 2);
    if (strcmp(cmd, "check") == 0) {
        if (argc < 3) { usage(); return 2; }
        return cmd_check(rt, argv[2]);
    }
    if (strcmp(cmd, "send") == 0) {
        if (argc < 5) { usage(); return 2; }
        string<arena> s = "";
        sb_adds(&s, "{\"op\":\"send\",\"actor\":\"");
        request_escape(&s, argv[3]);
        sb_adds(&s, "\",\"msg\":\"");
        request_escape(&s, argv[4]);
        sb_adds(&s, "\",\"arg\":\"");
        if (argc > 5) request_escape(&s, argv[5]);
        sb_adds(&s, "\"}\n");
        int rc = client_call(atoi(argv[2]), s.c_str());
        s.drop();
        return rc;
    }
    if (strcmp(cmd, "get") == 0) {
        if (argc < 4) { usage(); return 2; }
        string<arena> s = "";
        sb_adds(&s, "{\"op\":\"get\",\"actor\":\"");
        request_escape(&s, argv[3]);
        sb_adds(&s, "\"}\n");
        int rc = client_call(atoi(argv[2]), s.c_str());
        s.drop();
        return rc;
    }
    if (strcmp(cmd, "list") == 0) {
        if (argc < 3) { usage(); return 2; }
        return client_call(atoi(argv[2]), "{\"op\":\"list\"}\n");
    }
    if (strcmp(cmd, "stats") == 0) {
        if (argc < 3) { usage(); return 2; }
        return client_call(atoi(argv[2]), "{\"op\":\"stats\"}\n");
    }
    if (strcmp(cmd, "stop") == 0) {
        if (argc < 3) { usage(); return 2; }
        return client_call(atoi(argv[2]), "{\"op\":\"stop\"}\n");
    }
    if (strcmp(cmd, "spawn") == 0) {
        if (argc < 5) { usage(); return 2; }
        string<arena> s = "";
        sb_adds(&s, "{\"op\":\"spawn\",\"actor\":\"");
        request_escape(&s, argv[3]);
        sb_adds(&s, "\",\"name\":\"");
        request_escape(&s, argv[4]);
        sb_adds(&s, "\"}\n");
        int rc = client_call(atoi(argv[2]), s.c_str());
        s.drop();
        return rc;
    }
    fprintf(stderr, "rivet: unknown command '%s'\n", cmd);
    usage();
    return 2;
}
