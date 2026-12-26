/*
 * rivet-actors — a durable realtime actor runtime in C+ (RivetKit-style API).
 *
 * Actors are declared in a small script file (.rvt): durable state, actions
 * that return values, events that broadcast to connected clients, connection
 * lifecycle hooks (onConnect / onDisconnect with params and per-connection
 * vars), timers, durable one-shot schedules, a per-actor key-value store and
 * sleep.  Every applied message is appended to <data>/<actor>.jsonl, so
 * restarting the runtime replays the log and restores actor state.  Actors
 * are addressed either by their legacy instance name or by type + key
 * (getOrCreate semantics: same key -> same actor/state, new key -> fresh).
 * A single-threaded poll() loop serves a TCP JSON-lines RPC interface.
 *
 *   rivet-actors run <script.rvt> [--port 7800] [--host 127.0.0.1] [--data dir]
 *   rivet-actors call <port> <type>[:<key>] <action> [args...]
 *   rivet-actors send <port> <actor> <msg> [arg]
 *   rivet-actors get  <port> <actor>
 *   rivet-actors list <port>
 *   rivet-actors stats <port>
 *   rivet-actors stop <port>
 *   rivet-actors spawn <port> <type> <name>
 *   rivet-actors mock <script.rvt> <type>[:<key>].<action> [args...] [--data dir]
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
#define MAX_ACTIONS 24
#define MAX_TIMERS 16
#define MAX_EVENTS_DEFS 16
#define MAX_DEFS 32
#define MAX_ACTORS 64
#define MAX_CLIENTS 32
#define MAX_PARAMS 8
#define MAX_KV 64
#define MAX_SCHED 32
#define MAX_PENDING_EVENTS 128
#define MAX_ARGS 4
#define VAL_LEN 256
#define MB_SIZE 64

enum {
    A_SET = 0, A_ADD, A_APPEND, A_EMIT, A_SEND, A_REPLY,
    A_BROADCAST, A_SENDTO, A_KVSET, A_KVGET, A_KVDEL,
    A_SCHEDULE, A_RETURN, A_SLEEP, A_CONNSET
};

enum { H_ON = 0, H_ACTION = 1, H_CONNECT = 2, H_DISCONNECT = 3 };

typedef struct {
    int op;
    char field[48];        /* state field (or per-connection var name) */
    char value[VAL_LEN];   /* expression: literal or $placeholder */
    char target[96];       /* send target / connection id / kv key / scheduled action */
    char msg[64];          /* message / event name / schedule argument */
} Action;

typedef struct {
    char msg[64];          /* handler message or action name */
    int kind;              /* H_* */
    int nparams;
    char params[MAX_ARGS][32];
    int nactions;
    Action actions[MAX_ACTIONS];
} Handler;

typedef struct { char msg[64]; int interval_ms; } TimerDef;

typedef struct {
    char name[64];
    int nfields;
    char field_names[MAX_FIELDS][48];
    char field_defaults[MAX_FIELDS][VAL_LEN];
    int nevents;
    char events[MAX_EVENTS_DEFS][64];
    int nhandlers;
    Handler handlers[MAX_HANDLERS];
    int ntimers;
    TimerDef timers[MAX_TIMERS];
} ActorDef;

/* one queued message: the actor it targets, the message and its argument */
typedef struct MailEntry {
    int actor;
    char msg[64];
    char arg[VAL_LEN];
} MailEntry;

/* one buffered outbound event (broadcast or per-connection send) */
typedef struct {
    int actor;
    char conn[16];         /* empty = every connection to the actor */
    char event[64];
    char data[VAL_LEN];
} OutEvent;

typedef struct {
    long id;
    long due;              /* wall-clock epoch ms */
    char action[64];
    char arg[VAL_LEN];
} Sched;

static void copy_str(char *dst, size_t cap, const char *src);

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

/* one network client slot: socket, input buffer and its logical actor connection */
typedef struct {
    int active;
    int fd;
    int has_conn;          /* a logical connection (connect/subscribe) is open */
    char id[16];           /* "c1", "c2", ... */
    int actor;             /* actor index the connection is attached to */
    int nparams;
    char pkeys[MAX_PARAMS][48];
    char pvals[MAX_PARAMS][VAL_LEN];
    int nvars;
    char vkeys[MAX_PARAMS][48];
    char vvals[MAX_PARAMS][VAL_LEN];
    int len;
    char buf[8192];
} Conn;

class ConnTable {
    Conn slots[MAX_CLIENTS];
    long seq;

    void init(void) {
        for (int i = 0; i < MAX_CLIENTS; i++) {
            memset(&this->slots[i], 0, sizeof(Conn));
            this->slots[i].fd = -1;
            this->slots[i].actor = -1;
        }
        this->seq = 0;
    }

    Conn *slot(int i) { return &this->slots[i]; }

    int alloc(int fd) {
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (!this->slots[i].active) {
                Conn *c = &this->slots[i];
                memset(c, 0, sizeof(Conn));
                c->active = 1;
                c->fd = fd;
                c->actor = -1;
                c->has_conn = 0;
                return i;
            }
        }
        return -1;
    }

    void free_slot(int i) {
        this->slots[i].active = 0;
        this->slots[i].has_conn = 0;
        this->slots[i].fd = -1;
        this->slots[i].actor = -1;
        this->slots[i].len = 0;
        this->slots[i].buf[0] = 0;
    }

    int find_conn(const char *id) {
        if (!id || !id[0]) return -1;
        for (int i = 0; i < MAX_CLIENTS; i++)
            if (this->slots[i].active && this->slots[i].has_conn && strcmp(this->slots[i].id, id) == 0) return i;
        return -1;
    }

    int actor_conns(int actor) {
        int n = 0;
        for (int i = 0; i < MAX_CLIENTS; i++)
            if (this->slots[i].active && this->slots[i].has_conn && this->slots[i].actor == actor) n++;
        return n;
    }

    int total_conns(void) {
        int n = 0;
        for (int i = 0; i < MAX_CLIENTS; i++)
            if (this->slots[i].active && this->slots[i].has_conn) n++;
        return n;
    }

    void next_id(char *out, int cap) {
        this->seq++;
        snprintf(out, (size_t)cap, "c%ld", this->seq);
    }

    void conn_id(int i, char *out, int cap) {
        if (i < 0 || i >= MAX_CLIENTS) { copy_str(out, (size_t)cap, ""); return; }
        copy_str(out, (size_t)cap, this->slots[i].id);
    }

    int get_param(int i, const char *k, char *out, int cap) {
        if (i < 0 || i >= MAX_CLIENTS) return 0;
        Conn *c = &this->slots[i];
        for (int j = 0; j < c->nparams; j++)
            if (strcmp(c->pkeys[j], k) == 0) { copy_str(out, (size_t)cap, c->pvals[j]); return 1; }
        return 0;
    }

    void set_param(int i, const char *k, const char *v) {
        if (i < 0 || i >= MAX_CLIENTS) return;
        Conn *c = &this->slots[i];
        for (int j = 0; j < c->nparams; j++)
            if (strcmp(c->pkeys[j], k) == 0) { copy_str(c->pvals[j], VAL_LEN, v); return; }
        if (c->nparams >= MAX_PARAMS) return;
        copy_str(c->pkeys[c->nparams], 48, k);
        copy_str(c->pvals[c->nparams], VAL_LEN, v);
        c->nparams++;
    }

    int get_var(int i, const char *k, char *out, int cap) {
        if (i < 0 || i >= MAX_CLIENTS) return 0;
        Conn *c = &this->slots[i];
        for (int j = 0; j < c->nvars; j++)
            if (strcmp(c->vkeys[j], k) == 0) { copy_str(out, (size_t)cap, c->vvals[j]); return 1; }
        return 0;
    }

    void set_var(int i, const char *k, const char *v) {
        if (i < 0 || i >= MAX_CLIENTS) return;
        Conn *c = &this->slots[i];
        for (int j = 0; j < c->nvars; j++)
            if (strcmp(c->vkeys[j], k) == 0) { copy_str(c->vvals[j], VAL_LEN, v); return; }
        if (c->nvars >= MAX_PARAMS) return;
        copy_str(c->vkeys[c->nvars], 48, k);
        copy_str(c->vvals[c->nvars], VAL_LEN, v);
        c->nvars++;
    }
};

typedef struct {
    char name[96];         /* instance address: "<type>" or "<type>:<key>" */
    char key[64];
    int def;               /* index into defs */
    char values[MAX_FIELDS][VAL_LEN];
    long next_timer[MAX_TIMERS];
    char log_path[512];
    int log_fd;
    long seq;
    long processed;
    int sleeping;
    long sleep_until;
    int nkv;
    char kv_keys[MAX_KV][64];
    char kv_vals[MAX_KV][VAL_LEN];
    char kv_path[512];
    int nsched;
    Sched scheds[MAX_SCHED];
    long next_sched_id;
    char sched_path[512];
} Actor;

typedef struct {
    int actor;
    int conn;              /* ConnTable slot (or -1) the call arrived on */
    int nargs;
    char args[MAX_ARGS][VAL_LEN];
    Handler *handler;
    char ret[VAL_LEN];
    int has_ret;
} ExecCtx;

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
    OutEvent pevents[MAX_PENDING_EVENTS];
    int npevents;
    ConnTable *conns;

    /* the runtime tables are large, so the single instance lives in static
       storage and is initialised explicitly instead of constructed on a stack */
    void init(void) {
        this->ndefs = 0;
        this->nactors = 0;
        this->data_dir[0] = 0;
        this->total_messages = 0;
        this->verbose = 0;
        this->npevents = 0;
        this->conns = nullptr;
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

static long wall_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return (long)tv.tv_sec * 1000L + tv.tv_usec / 1000L;
}

/* encode an instance name into a safe file name (no '/' or ':') */
static void safe_name(const char *in, char *out, size_t cap) {
    static const char *hex = "0123456789abcdef";
    size_t n = 0;
    for (const char *p = in; *p && n + 4 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c) || c == '-' || c == '_' || c == '.') out[n++] = (char)c;
        else {
            out[n++] = '_';
            out[n++] = hex[(c >> 4) & 15];
            out[n++] = hex[c & 15];
        }
    }
    out[n] = 0;
}

static void write_all(int fd, const char *p, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, p + off, len - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
}

static void send_all(int fd, const char *p, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t w = send(fd, p + off, len - off, 0);
        if (w <= 0) break;
        off += (size_t)w;
    }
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

static int is_numeric(const char *v) {
    int i = 0;
    if (!v || !v[0]) return 0;
    if (v[0] == '-') i = 1;
    if (v[i] == 0) return 0;
    for (; v[i]; i++) if (!isdigit((unsigned char)v[i])) return 0;
    return 1;
}

static void json_number_or_string(string<arena> *s, const char *v) {
    if (is_numeric(v)) sb_adds(s, v);
    else json_quote(s, v);
}

/* ------------------------------------------------------------------ */
/* JSON-lines parsing: a flat object of string values (+ nested state) */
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

/* parse a nested flat JSON object under "key" into parallel key/value arrays */
static int json_scan_object(const char *line, const char *key, char keys[][48],
                            char vals[][VAL_LEN], int max, int *count) {
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(line, pat);
    *count = 0;
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t') p++;
    if (*p != ':') return 0;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '{') return 0;
    p++;
    while (*p && *p != '}') {
        while (*p == ' ' || *p == ',' || *p == '\t') p++;
        if (*p == '}' || !*p) break;
        if (*p != '"') break;
        char k[48];
        int kn = 0;
        p++;
        while (*p && *p != '"' && kn < 47) k[kn++] = *p++;
        k[kn] = 0;
        if (*p == '"') p++;
        while (*p == ' ' || *p == ':' || *p == '\t') p++;
        char v[VAL_LEN];
        int vn = 0;
        if (*p == '"') {
            p++;
            while (*p && *p != '"' && vn < VAL_LEN - 1) {
                if (*p == '\\' && p[1]) {
                    p++;
                    char c = *p;
                    if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; else if (c == 'r') c = '\r';
                    v[vn++] = c;
                    p++;
                } else v[vn++] = *p++;
            }
            if (*p == '"') p++;
        } else {
            while (*p && *p != ',' && *p != '}' && *p != ' ' && vn < VAL_LEN - 1) v[vn++] = *p++;
        }
        v[vn] = 0;
        if (*count < max) {
            copy_str(keys[*count], 48, k);
            copy_str(vals[*count], VAL_LEN, v);
            (*count)++;
        }
    }
    return 1;
}

/* parse a JSON array of scalars under "key" (the "args" of an action call) */
static int json_get_array(const char *line, const char *key, char out[][VAL_LEN], int max, int *count) {
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(line, pat);
    *count = 0;
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t') p++;
    if (*p != ':') return 0;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '[') return 0;
    p++;
    while (*p && *p != ']') {
        while (*p == ' ' || *p == ',' || *p == '\t') p++;
        if (*p == ']' || !*p) break;
        if (*count >= max) break;
        char *slot = out[*count];
        int n = 0;
        if (*p == '"') {
            p++;
            while (*p && *p != '"' && n < VAL_LEN - 1) {
                if (*p == '\\' && p[1]) {
                    p++;
                    char c = *p;
                    if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; else if (c == 'r') c = '\r';
                    slot[n++] = c;
                    p++;
                } else slot[n++] = *p++;
            }
            if (*p == '"') p++;
        } else {
            while (*p && *p != ',' && *p != ']' && *p != ' ' && n < VAL_LEN - 1) slot[n++] = *p++;
        }
        slot[n] = 0;
        (*count)++;
    }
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

/* read a double-quoted token; returns a pointer just past the closing quote */
static const char *read_quoted(const char *s, char *out, int cap) {
    while (*s == ' ' || *s == '\t') s++;
    if (*s != '"') return nullptr;
    s++;
    int n = 0;
    while (*s && *s != '"' && n < cap - 1) {
        if (*s == '\\' && s[1]) {
            s++;
            char c = *s;
            if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; else if (c == 'r') c = '\r';
            out[n++] = c;
            s++;
        } else out[n++] = *s++;
    }
    if (*s != '"') return nullptr;
    s++;
    out[n] = 0;
    return s;
}

static int is_stmt_verb(const char *kw) {
    static const char *const verbs[] = {
        "set", "add", "append", "emit", "send", "broadcast", "sendto",
        "kvset", "kvget", "kvdel", "schedule", "return", "sleep", "reply"
    };
    for (int i = 0; i < 14; i++) if (strcmp(kw, verbs[i]) == 0) return 1;
    return 0;
}

static int parse_stmt(ActorDef *def, Handler *h, const char *text, int linen, char *err, size_t errcap) {
    if (!h) {
        snprintf(err, errcap, "line %d: statement before any handler", linen);
        return 0;
    }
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
        } else if (strcmp(verb, "return") == 0) {
            a->op = A_RETURN;
            unquote(a->value, VAL_LEN, r);
        } else if (strcmp(verb, "sleep") == 0) {
            a->op = A_SLEEP;
            copy_str(a->value, VAL_LEN, r);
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
            char lhs[48];
            int k = 0;
            while (r[k] && r[k] != ' ' && r[k] != '\t' && k < 47) { lhs[k] = r[k]; k++; }
            lhs[k] = 0;
            const char *v = r + k;
            while (*v == ' ' || *v == '\t') v++;
            if (!lhs[0]) {
                snprintf(err, errcap, "line %d: '%s' needs <field> <value>", linen, verb);
                return 0;
            }
            if (strcmp(verb, "set") == 0 && strncmp(lhs, "conn.", 5) == 0) {
                a->op = A_CONNSET;
                copy_str(a->field, 48, lhs + 5);
            } else {
                a->op = strcmp(verb, "set") == 0 ? A_SET : A_APPEND;
                copy_str(a->field, 48, lhs);
            }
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
            unquote(a->target, sizeof(a->target), tgt);
            unquote(a->msg, 64, msg);
        } else if (strcmp(verb, "broadcast") == 0) {
            char ev[64];
            const char *after = read_quoted(r, ev, sizeof(ev));
            if (!after) {
                char tok[64];
                if (sscanf(r, "%63s", tok) != 1) {
                    snprintf(err, errcap, "line %d: 'broadcast' needs an event name", linen);
                    return 0;
                }
                copy_str(ev, 64, tok);
                after = r + strlen(tok);
            }
            a->op = A_BROADCAST;
            copy_str(a->msg, 64, ev);
            unquote(a->value, VAL_LEN, trim((char *)after));
        } else if (strcmp(verb, "sendto") == 0) {
            char cid[64], ev[64];
            if (sscanf(r, "%63s", cid) != 1) {
                snprintf(err, errcap, "line %d: 'sendto' needs <conn> <event> [data]", linen);
                return 0;
            }
            const char *after = r + strlen(cid);
            const char *rest2 = read_quoted(after, ev, sizeof(ev));
            if (!rest2) {
                snprintf(err, errcap, "line %d: 'sendto' needs a quoted event name", linen);
                return 0;
            }
            a->op = A_SENDTO;
            unquote(a->target, sizeof(a->target), cid);
            copy_str(a->msg, 64, ev);
            unquote(a->value, VAL_LEN, trim((char *)rest2));
        } else if (strcmp(verb, "kvset") == 0) {
            char key[64];
            if (sscanf(r, "%63s", key) != 1) {
                snprintf(err, errcap, "line %d: 'kvset' needs <key> <value>", linen);
                return 0;
            }
            a->op = A_KVSET;
            unquote(a->target, sizeof(a->target), key);
            unquote(a->value, VAL_LEN, trim(r + strlen(key)));
        } else if (strcmp(verb, "kvget") == 0) {
            char key[64], dest[48];
            if (sscanf(r, "%63s %47s", key, dest) != 2) {
                snprintf(err, errcap, "line %d: 'kvget' needs <key> <field>", linen);
                return 0;
            }
            a->op = A_KVGET;
            unquote(a->target, sizeof(a->target), key);
            copy_str(a->field, 48, dest);
        } else if (strcmp(verb, "kvdel") == 0) {
            char key[64];
            if (sscanf(r, "%63s", key) != 1) {
                snprintf(err, errcap, "line %d: 'kvdel' needs <key>", linen);
                return 0;
            }
            a->op = A_KVDEL;
            unquote(a->target, sizeof(a->target), key);
        } else if (strcmp(verb, "schedule") == 0) {
            char ms[32];
            int k = 0;
            while (r[k] && r[k] != ' ' && r[k] != '\t' && k < 31) { ms[k] = r[k]; k++; }
            ms[k] = 0;
            if (!ms[0]) {
                snprintf(err, errcap, "line %d: 'schedule' needs <ms> <action> [arg]", linen);
                return 0;
            }
            const char *after = r + k;
            char tgt[64];
            const char *rest2 = read_quoted(after, tgt, sizeof(tgt));
            if (!rest2) {
                char tok[64];
                if (sscanf(after, "%63s", tok) != 1) {
                    snprintf(err, errcap, "line %d: 'schedule' needs an action name", linen);
                    return 0;
                }
                copy_str(tgt, 64, tok);
                rest2 = after + strlen(tok);
            }
            a->op = A_SCHEDULE;
            copy_str(a->value, VAL_LEN, ms);
            copy_str(a->target, sizeof(a->target), tgt);
            unquote(a->msg, 64, trim((char *)rest2));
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
    int cur = -1;          /* current actor definition */
    int body = -1;         /* handler currently receiving body lines */
    while (fgets(line, sizeof(line), fp)) {
        linen++;
        char *hash = strchr(line, '#');
        if (hash) *hash = 0;
        char *s = trim(line);
        if (!*s) continue;
        char kw[32];
        if (sscanf(s, "%31s", kw) != 1) continue;
        if (is_stmt_verb(kw)) {
            if (cur < 0 || body < 0) {
                snprintf(err, errcap, "line %d: '%s' outside a handler", linen, kw);
                fclose(fp);
                return 0;
            }
            if (!parse_stmt(&rt->defs[cur], &rt->defs[cur].handlers[body], s, linen, err, errcap)) {
                fclose(fp);
                return 0;
            }
            continue;
        }
        if (strcmp(kw, "actor") == 0) {
            char name[64];
            if (sscanf(s, "actor %63s", name) != 1) {
                snprintf(err, errcap, "line %d: 'actor' needs a name", linen);
                fclose(fp);
                return 0;
            }
            if (rt->ndefs >= MAX_DEFS) { snprintf(err, errcap, "line %d: too many actors", linen); fclose(fp); return 0; }
            cur = rt->ndefs++;
            body = -1;
            memset(&rt->defs[cur], 0, sizeof(ActorDef));
            copy_str(rt->defs[cur].name, 64, name);
        } else if (strcmp(kw, "field") == 0 || strcmp(kw, "state") == 0) {
            if (cur < 0) { snprintf(err, errcap, "line %d: '%s' before any 'actor'", linen, kw); fclose(fp); return 0; }
            ActorDef *d = &rt->defs[cur];
            char fname[48], rest[VAL_LEN];
            if (sscanf(s, "%31s %47s = %255[^\n]", kw, fname, rest) != 3) {
                if (sscanf(s, "%31s %47s", kw, fname) != 2) {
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
            body = -1;
        } else if (strcmp(kw, "event") == 0) {
            if (cur < 0) { snprintf(err, errcap, "line %d: 'event' before any 'actor'", linen); fclose(fp); return 0; }
            ActorDef *d = &rt->defs[cur];
            char ev[64];
            if (!read_quoted(s + 5, ev, sizeof(ev))) {
                if (sscanf(s, "event %63s", ev) != 1) {
                    snprintf(err, errcap, "line %d: 'event' needs a name", linen);
                    fclose(fp);
                    return 0;
                }
            }
            if (d->nevents >= MAX_EVENTS_DEFS) { snprintf(err, errcap, "line %d: too many events", linen); fclose(fp); return 0; }
            copy_str(d->events[d->nevents], 64, ev);
            d->nevents++;
            body = -1;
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
            Handler *h = &d->handlers[d->nhandlers];
            memset(h, 0, sizeof(*h));
            h->kind = H_ON;
            copy_str(h->msg, 64, msg);
            body = d->nhandlers;
            d->nhandlers++;
            if (colon) {
                if (!parse_stmt(d, h, colon + 1, linen, err, errcap)) { fclose(fp); return 0; }
            }
        } else if (strcmp(kw, "action") == 0) {
            if (cur < 0) { snprintf(err, errcap, "line %d: 'action' before any 'actor'", linen); fclose(fp); return 0; }
            ActorDef *d = &rt->defs[cur];
            char name[64];
            if (sscanf(s, "action %63s", name) != 1) {
                snprintf(err, errcap, "line %d: 'action' needs a name", linen);
                fclose(fp);
                return 0;
            }
            if (d->nhandlers >= MAX_HANDLERS) { snprintf(err, errcap, "line %d: too many handlers", linen); fclose(fp); return 0; }
            Handler *h = &d->handlers[d->nhandlers];
            memset(h, 0, sizeof(*h));
            h->kind = H_ACTION;
            copy_str(h->msg, 64, name);
            /* parameter names follow the action name (comma or space separated) */
            const char *p = s + 6;
            while (*p == ' ' || *p == '\t') p++;
            while (*p && *p != ' ' && *p != '\t') p++;
            while (*p) {
                while (*p == ' ' || *p == '\t' || *p == ',') p++;
                if (!*p) break;
                char pn[32];
                int k = 0;
                while (*p && *p != ' ' && *p != '\t' && *p != ',' && k < 31) pn[k++] = *p++;
                pn[k] = 0;
                if (h->nparams < MAX_ARGS) copy_str(h->params[h->nparams++], 32, pn);
            }
            body = d->nhandlers;
            d->nhandlers++;
        } else if (strcmp(kw, "onConnect") == 0 || strcmp(kw, "onDisconnect") == 0) {
            if (cur < 0) { snprintf(err, errcap, "line %d: '%s' before any 'actor'", linen, kw); fclose(fp); return 0; }
            ActorDef *d = &rt->defs[cur];
            if (d->nhandlers >= MAX_HANDLERS) { snprintf(err, errcap, "line %d: too many handlers", linen); fclose(fp); return 0; }
            Handler *h = &d->handlers[d->nhandlers];
            memset(h, 0, sizeof(*h));
            h->kind = strcmp(kw, "onConnect") == 0 ? H_CONNECT : H_DISCONNECT;
            copy_str(h->msg, 64, kw);
            body = d->nhandlers;
            d->nhandlers++;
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
            body = -1;
        } else {
            snprintf(err, errcap, "line %d: unknown directive '%s'", linen, kw);
            fclose(fp);
            return 0;
        }
    }
    fclose(fp);
    /* validate that every statement names declared fields / events / actions */
    for (int i = 0; i < rt->ndefs; i++) {
        ActorDef *d = &rt->defs[i];
        for (int h = 0; h < d->nhandlers; h++) {
            Handler *hd = &d->handlers[h];
            for (int k = 0; k < hd->nactions; k++) {
                Action *a = &hd->actions[k];
                if (a->op == A_SET || a->op == A_ADD || a->op == A_APPEND || a->op == A_KVGET) {
                    int found = 0;
                    for (int f = 0; f < d->nfields; f++)
                        if (strcmp(d->field_names[f], a->field) == 0) found = 1;
                    if (!found) {
                        snprintf(err, errcap, "actor '%s': handler \"%s\" uses undeclared field '%s'", d->name,
                                 hd->msg, a->field);
                        return 0;
                    }
                } else if (a->op == A_BROADCAST) {
                    if (d->nevents > 0) {
                        int found = 0;
                        for (int e = 0; e < d->nevents; e++)
                            if (strcmp(d->events[e], a->msg) == 0) found = 1;
                        if (!found) {
                            snprintf(err, errcap, "actor '%s': broadcast of undeclared event '%s'", d->name, a->msg);
                            return 0;
                        }
                    }
                } else if (a->op == A_SCHEDULE) {
                    int found = 0;
                    for (int h2 = 0; h2 < d->nhandlers; h2++)
                        if ((d->handlers[h2].kind == H_ON || d->handlers[h2].kind == H_ACTION) &&
                            strcmp(d->handlers[h2].msg, a->target) == 0) found = 1;
                    if (!found) {
                        snprintf(err, errcap, "actor '%s': schedule names unknown action '%s'", d->name, a->target);
                        return 0;
                    }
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

/* "<type>" for the default key, "<type>:<key>" for a keyed actor */
static void instance_name(const char *type, const char *key, char *out, size_t cap) {
    if (key && key[0]) snprintf(out, cap, "%s:%s", type, key);
    else copy_str(out, cap, type);
}

static int actor_field_index(ActorDef *def, const char *name) {
    for (int f = 0; f < def->nfields; f++) if (strcmp(def->field_names[f], name) == 0) return f;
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
    if (a->log_fd >= 0) write_all(a->log_fd, s.c_str(), s.length());
    s.drop();
}

/* --- per-actor key-value store (durable, append-only log) ---------- */

static int actor_kv_index(Actor *a, const char *key) {
    for (int i = 0; i < a->nkv; i++) if (strcmp(a->kv_keys[i], key) == 0) return i;
    return -1;
}

static void actor_kv_write(Actor *a, const char *key, const char *val, int del) {
    if (!a->kv_path[0]) return;
    int fd = open(a->kv_path, O_WRONLY | O_APPEND | O_CREAT, 0644);
    if (fd < 0) return;
    string<arena> s = "";
    sb_adds(&s, "{\"key\":");
    json_quote(&s, key);
    if (del) sb_adds(&s, ",\"del\":true}\n");
    else {
        sb_adds(&s, ",\"value\":");
        json_quote(&s, val);
        sb_adds(&s, "}\n");
    }
    write_all(fd, s.c_str(), s.length());
    s.drop();
    close(fd);
}

static void actor_kv_set(Runtime *rt, Actor *a, const char *key, const char *val) {
    (void)rt;
    int i = actor_kv_index(a, key);
    if (i >= 0) {
        copy_str(a->kv_vals[i], VAL_LEN, val);
    } else if (a->nkv < MAX_KV) {
        copy_str(a->kv_keys[a->nkv], 64, key);
        copy_str(a->kv_vals[a->nkv], VAL_LEN, val);
        a->nkv++;
    }
    actor_kv_write(a, key, val, 0);
}

static void actor_kv_del(Runtime *rt, Actor *a, const char *key) {
    (void)rt;
    int i = actor_kv_index(a, key);
    if (i >= 0) {
        for (int j = i; j + 1 < a->nkv; j++) {
            copy_str(a->kv_keys[j], 64, a->kv_keys[j + 1]);
            copy_str(a->kv_vals[j], VAL_LEN, a->kv_vals[j + 1]);
        }
        a->nkv--;
    }
    actor_kv_write(a, key, "", 1);
}

static void actor_kv_find(Actor *a, const char *key, char *out, int cap) {
    int i = actor_kv_index(a, key);
    copy_str(out, (size_t)cap, i >= 0 ? a->kv_vals[i] : "");
}

static int actor_kv_load(Actor *a) {
    if (!a->kv_path[0]) return 0;
    FILE *fp = fopen(a->kv_path, "rb");
    if (!fp) return 0;
    char line[4096];
    int n = 0;
    while (fgets(line, sizeof(line), fp)) {
        char key[64], val[VAL_LEN], del[16];
        if (!json_get(line, "key", key, sizeof(key))) continue;
        int isdel = json_get(line, "del", del, sizeof(del));
        if (isdel) {
            int i = actor_kv_index(a, key);
            if (i >= 0) {
                for (int j = i; j + 1 < a->nkv; j++) {
                    copy_str(a->kv_keys[j], 64, a->kv_keys[j + 1]);
                    copy_str(a->kv_vals[j], VAL_LEN, a->kv_vals[j + 1]);
                }
                a->nkv--;
            }
            continue;
        }
        if (!json_get(line, "value", val, sizeof(val))) val[0] = 0;
        int i = actor_kv_index(a, key);
        if (i >= 0) copy_str(a->kv_vals[i], VAL_LEN, val);
        else if (a->nkv < MAX_KV) {
            copy_str(a->kv_keys[a->nkv], 64, key);
            copy_str(a->kv_vals[a->nkv], VAL_LEN, val);
            a->nkv++;
        }
        n++;
    }
    fclose(fp);
    return n;
}

/* --- durable one-shot schedules ------------------------------------- */

static void actor_sched_save(Actor *a) {
    if (!a->sched_path[0]) return;
    int fd = open(a->sched_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    string<arena> s = "";
    for (int i = 0; i < a->nsched; i++) {
        sb_adds(&s, "{\"id\":");
        sb_addint(&s, a->scheds[i].id);
        sb_adds(&s, ",\"due\":");
        sb_addint(&s, a->scheds[i].due);
        sb_adds(&s, ",\"action\":");
        json_quote(&s, a->scheds[i].action);
        sb_adds(&s, ",\"arg\":");
        json_quote(&s, a->scheds[i].arg);
        sb_adds(&s, "}\n");
    }
    write_all(fd, s.c_str(), s.length());
    s.drop();
    close(fd);
}

static int actor_sched_load(Actor *a) {
    if (!a->sched_path[0]) return 0;
    FILE *fp = fopen(a->sched_path, "rb");
    if (!fp) return 0;
    char line[4096];
    while (fgets(line, sizeof(line), fp)) {
        if (line[0] != '{' || a->nsched >= MAX_SCHED) continue;
        char tmp[32];
        Sched *sc = &a->scheds[a->nsched];
        memset(sc, 0, sizeof(*sc));
        if (json_get(line, "id", tmp, sizeof(tmp))) sc->id = atol(tmp);
        if (json_get(line, "due", tmp, sizeof(tmp))) sc->due = atol(tmp);
        json_get(line, "action", sc->action, 64);
        json_get(line, "arg", sc->arg, VAL_LEN);
        if (sc->id > a->next_sched_id) a->next_sched_id = sc->id;
        a->nsched++;
    }
    fclose(fp);
    return a->nsched;
}

static long actor_sched_add(Actor *a, long delay_ms, const char *action, const char *arg) {
    if (a->nsched >= MAX_SCHED) return -1;
    a->next_sched_id++;
    Sched *sc = &a->scheds[a->nsched++];
    memset(sc, 0, sizeof(*sc));
    sc->id = a->next_sched_id;
    sc->due = wall_ms() + (delay_ms > 0 ? delay_ms : 0);
    copy_str(sc->action, 64, action);
    copy_str(sc->arg, VAL_LEN, arg ? arg : "");
    actor_sched_save(a);
    return sc->id;
}

/* --- actor lifecycle ------------------------------------------------ */

static int actor_start(Runtime *rt, int defi, const char *key, const char *instance, char *err, size_t errcap) {
    if (rt->nactors >= MAX_ACTORS) { snprintf(err, errcap, "too many actor instances"); return -1; }
    ActorDef *def = &rt->defs[defi];
    char name[96];
    if (instance && instance[0]) copy_str(name, sizeof(name), instance);
    else instance_name(def->name, key, name, sizeof(name));
    if (find_actor(rt, name) >= 0) { snprintf(err, errcap, "actor '%s' already exists", name); return -1; }
    Actor *a = &rt->actors[rt->nactors];
    memset(a, 0, sizeof(*a));
    a->log_fd = -1;
    copy_str(a->name, sizeof(a->name), name);
    copy_str(a->key, sizeof(a->key), key ? key : "");
    a->def = defi;
    for (int f = 0; f < def->nfields; f++) copy_str(a->values[f], VAL_LEN, def->field_defaults[f]);
    a->seq = 0;
    if (rt->data_dir[0]) {
        char safe[256];
        safe_name(name, safe, sizeof(safe));
        snprintf(a->log_path, sizeof(a->log_path), "%s/%s.jsonl", rt->data_dir, safe);
        snprintf(a->kv_path, sizeof(a->kv_path), "%s/%s.kv.jsonl", rt->data_dir, safe);
        snprintf(a->sched_path, sizeof(a->sched_path), "%s/%s.sched.jsonl", rt->data_dir, safe);
        /* replay the message log if it exists */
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
        actor_kv_load(a);
        actor_sched_load(a);
        a->log_fd = open(a->log_path, O_WRONLY | O_APPEND | O_CREAT, 0644);
        if (a->log_fd < 0) {
            snprintf(err, errcap, "cannot open log %s: %s", a->log_path, strerror(errno));
            return -1;
        }
    }
    for (int t = 0; t < def->ntimers; t++) a->next_timer[t] = now_ms() + def->timers[t].interval_ms;
    rt->nactors++;
    return rt->nactors - 1;
}

static void registry_add(Runtime *rt, const char *type, const char *key, const char *name) {
    if (!rt->data_dir[0]) return;
    char reg[512];
    snprintf(reg, sizeof(reg), "%s/instances.txt", rt->data_dir);
    FILE *rf = fopen(reg, "ab");
    if (rf) {
        fprintf(rf, "%s\t%s\t%s\n", type, key ? key : "", name ? name : "");
        fclose(rf);
    }
}

/* getOrCreate(type, key): the same type+key always resolves to the same actor */
static int actor_find_or_create(Runtime *rt, const char *type, const char *key, char *err, size_t errcap) {
    char name[96];
    instance_name(type, key, name, sizeof(name));
    int ai = find_actor(rt, name);
    if (ai >= 0) return ai;
    int di = find_def(rt, type);
    if (di < 0) { snprintf(err, errcap, "unknown actor type"); return -1; }
    ai = actor_start(rt, di, key, name, err, errcap);
    if (ai >= 0) registry_add(rt, type, key, "");
    return ai;
}

static int actor_enqueue(Runtime *rt, int ai, const char *msg, const char *arg) {
    return rt->mailbox.push_for(ai, msg, arg);
}

static int actor_pop(Runtime *rt, int ai, char *msg, char *arg) {
    return rt->mailbox.pop_for(ai, msg, arg);
}

static void actor_wake(Actor *a) {
    if (a->sleeping) {
        a->sleeping = 0;
        a->sleep_until = 0;
    }
}

/* resolve a statement operand: $arg / $argN / $name / $param.x / $conn / $conn.var */
static void resolve_expr(Runtime *rt, Actor *a, ExecCtx *cx, const char *expr, int allow_field, char *out, int cap) {
    ActorDef *def = &rt->defs[a->def];
    const char *e = expr ? expr : "";
    if (e[0] == '$') {
        const char *r = e + 1;
        if (!r[0]) { copy_str(out, (size_t)cap, e); return; }
        if (strncmp(r, "param.", 6) == 0) {
            char v[VAL_LEN];
            v[0] = 0;
            if (cx->conn >= 0 && rt->conns) rt->conns->get_param(cx->conn, r + 6, v, VAL_LEN);
            copy_str(out, (size_t)cap, v);
            return;
        }
        if (strncmp(r, "conn.", 5) == 0) {
            char v[VAL_LEN];
            v[0] = 0;
            if (cx->conn >= 0 && rt->conns) rt->conns->get_var(cx->conn, r + 5, v, VAL_LEN);
            copy_str(out, (size_t)cap, v);
            return;
        }
        if (strcmp(r, "conn") == 0) {
            char id[16];
            id[0] = 0;
            if (cx->conn >= 0 && rt->conns) rt->conns->conn_id(cx->conn, id, sizeof(id));
            copy_str(out, (size_t)cap, id);
            return;
        }
        if (strncmp(r, "arg", 3) == 0 && (r[3] == 0 || (r[3] >= '1' && r[3] <= '9' && r[4] == 0))) {
            int idx = (r[3] >= '1' && r[3] <= '9') ? r[3] - '1' : 0;
            copy_str(out, (size_t)cap, idx < cx->nargs ? cx->args[idx] : "");
            return;
        }
        if (cx->handler) {
            for (int i = 0; i < cx->handler->nparams; i++) {
                if (strcmp(cx->handler->params[i], r) == 0) {
                    copy_str(out, (size_t)cap, i < cx->nargs ? cx->args[i] : "");
                    return;
                }
            }
        }
        copy_str(out, (size_t)cap, "");
        return;
    }
    if (allow_field && e[0]) {
        int f = actor_field_index(def, e);
        if (f >= 0) { copy_str(out, (size_t)cap, a->values[f]); return; }
    }
    copy_str(out, (size_t)cap, e);
}

static void runtime_push_event(Runtime *rt, int ai, const char *conn, const char *event, const char *data) {
    if (rt->npevents >= MAX_PENDING_EVENTS) return;
    OutEvent *e = &rt->pevents[rt->npevents++];
    e->actor = ai;
    copy_str(e->conn, sizeof(e->conn), conn ? conn : "");
    copy_str(e->event, sizeof(e->event), event);
    copy_str(e->data, sizeof(e->data), data ? data : "");
}

static void run_actions(Runtime *rt, int ai, Handler *h, ExecCtx *cx) {
    Actor *a = &rt->actors[ai];
    ActorDef *def = &rt->defs[a->def];
    cx->actor = ai;
    cx->handler = h;
    for (int k = 0; k < h->nactions; k++) {
        Action *act = &h->actions[k];
        char val[VAL_LEN];
        if (act->op == A_REPLY) continue;
        if (act->op == A_RETURN) {
            resolve_expr(rt, a, cx, act->value, 1, val, VAL_LEN);
            copy_str(cx->ret, VAL_LEN, val);
            cx->has_ret = 1;
            break;
        }
        if (act->op == A_SLEEP) {
            char msbuf[32];
            a->sleeping = 1;
            if (act->value[0]) {
                resolve_expr(rt, a, cx, act->value, 0, msbuf, sizeof(msbuf));
                a->sleep_until = now_ms() + atol(msbuf);
            } else a->sleep_until = -1;
            continue;
        }
        if (act->op == A_EMIT) {
            actor_enqueue(rt, ai, act->msg, "");
            continue;
        }
        if (act->op == A_SEND) {
            int ti = find_actor(rt, act->target);
            if (ti >= 0) actor_enqueue(rt, ti, act->msg, "");
            continue;
        }
        if (act->op == A_BROADCAST) {
            resolve_expr(rt, a, cx, act->value, 1, val, VAL_LEN);
            runtime_push_event(rt, ai, "", act->msg, val);
            continue;
        }
        if (act->op == A_SENDTO) {
            char cid[16];
            resolve_expr(rt, a, cx, act->target, 0, cid, sizeof(cid));
            resolve_expr(rt, a, cx, act->value, 1, val, VAL_LEN);
            runtime_push_event(rt, ai, cid, act->msg, val);
            continue;
        }
        if (act->op == A_CONNSET) {
            resolve_expr(rt, a, cx, act->value, 0, val, VAL_LEN);
            if (cx->conn >= 0 && rt->conns) rt->conns->set_var(cx->conn, act->field, val);
            continue;
        }
        if (act->op == A_KVSET) {
            char key[64];
            resolve_expr(rt, a, cx, act->target, 0, key, sizeof(key));
            resolve_expr(rt, a, cx, act->value, 1, val, VAL_LEN);
            actor_kv_set(rt, a, key, val);
            continue;
        }
        if (act->op == A_KVGET) {
            char key[64];
            resolve_expr(rt, a, cx, act->target, 0, key, sizeof(key));
            int f = actor_field_index(def, act->field);
            if (f >= 0) {
                char v[VAL_LEN];
                actor_kv_find(a, key, v, sizeof(v));
                copy_str(a->values[f], VAL_LEN, v);
            }
            continue;
        }
        if (act->op == A_KVDEL) {
            char key[64];
            resolve_expr(rt, a, cx, act->target, 0, key, sizeof(key));
            actor_kv_del(rt, a, key);
            continue;
        }
        if (act->op == A_SCHEDULE) {
            char msbuf[32], argbuf[VAL_LEN];
            resolve_expr(rt, a, cx, act->value, 0, msbuf, sizeof(msbuf));
            resolve_expr(rt, a, cx, act->msg, 1, argbuf, VAL_LEN);
            actor_sched_add(a, atol(msbuf), act->target, argbuf);
            continue;
        }
        int f = actor_field_index(def, act->field);
        if (f < 0) continue;
        resolve_expr(rt, a, cx, act->value, 0, val, VAL_LEN);
        if (act->op == A_SET) {
            copy_str(a->values[f], VAL_LEN, val);
        } else if (act->op == A_ADD) {
            char tmp[32];
            snprintf(tmp, sizeof(tmp), "%ld", atol(a->values[f]) + atol(val));
            copy_str(a->values[f], VAL_LEN, tmp);
        } else if (act->op == A_APPEND) {
            char tmp[VAL_LEN];
            if (a->values[f][0]) snprintf(tmp, sizeof(tmp), "%s %s", a->values[f], val);
            else snprintf(tmp, sizeof(tmp), "%s", val);
            copy_str(a->values[f], VAL_LEN, tmp);
        }
    }
}

static void exec_handler(Runtime *rt, int ai, Handler *h, ExecCtx *cx, const char *log_msg, const char *log_arg) {
    run_actions(rt, ai, h, cx);
    Actor *a = &rt->actors[ai];
    a->seq++;
    a->processed++;
    rt->total_messages++;
    actor_log_line(rt, a, log_msg, log_arg ? log_arg : "");
}

/* apply one queued message to an actor; returns 1 if a handler matched */
static int actor_apply(Runtime *rt, int ai, const char *msg, const char *arg) {
    Actor *a = &rt->actors[ai];
    ActorDef *def = &rt->defs[a->def];
    Handler *h = nullptr;
    for (int i = 0; i < def->nhandlers; i++)
        if ((def->handlers[i].kind == H_ON || def->handlers[i].kind == H_ACTION) &&
            strcmp(def->handlers[i].msg, msg) == 0) { h = &def->handlers[i]; break; }
    ExecCtx cx;
    memset(&cx, 0, sizeof(cx));
    cx.actor = ai;
    cx.conn = -1;
    cx.nargs = 1;
    copy_str(cx.args[0], VAL_LEN, arg);
    exec_handler(rt, ai, h, &cx, msg, arg);
    return h != nullptr;
}

/* run the onConnect / onDisconnect hook of an actor for a connection slot */
static void run_hook(Runtime *rt, int ai, int kind, int connslot) {
    ActorDef *def = &rt->defs[rt->actors[ai].def];
    for (int i = 0; i < def->nhandlers; i++) {
        if (def->handlers[i].kind != kind) continue;
        ExecCtx cx;
        memset(&cx, 0, sizeof(cx));
        cx.actor = ai;
        cx.conn = connslot;
        cx.nargs = 0;
        exec_handler(rt, ai, &def->handlers[i], &cx, def->handlers[i].msg, "");
        return;
    }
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

/* fire due one-shot schedules and wake actors whose sleep expired */
static int runtime_fire_schedules(Runtime *rt) {
    long wnow = wall_ms();
    long mnow = now_ms();
    int fired = 0;
    for (int i = 0; i < rt->nactors; i++) {
        Actor *a = &rt->actors[i];
        if (a->sleeping && a->sleep_until > 0 && mnow >= a->sleep_until) {
            a->sleeping = 0;
            a->sleep_until = 0;
        }
        int changed = 0;
        for (int s = 0; s < a->nsched; s++) {
            if (a->scheds[s].due <= wnow) {
                actor_enqueue(rt, i, a->scheds[s].action, a->scheds[s].arg);
                fired++;
                changed = 1;
                for (int j = s; j + 1 < a->nsched; j++) a->scheds[j] = a->scheds[j + 1];
                a->nsched--;
                s--;
            }
        }
        if (changed) actor_sched_save(a);
    }
    if (fired) runtime_drain(rt);
    return fired;
}

/* ------------------------------------------------------------------ */
/* outbound events (broadcast / per-connection send)                   */
/* ------------------------------------------------------------------ */

static void event_line(Runtime *rt, OutEvent *e, string<arena> *s) {
    sb_adds(s, "{\"event\":");
    json_quote(s, e->event);
    sb_adds(s, ",\"data\":");
    json_number_or_string(s, e->data);
    sb_adds(s, ",\"actor\":");
    json_quote(s, rt->actors[e->actor].name);
    sb_addc(s, '}');
}

static void flush_events(Runtime *rt, ConnTable *ct, string<arena> *capture) {
    for (int i = 0; i < rt->npevents; i++) {
        OutEvent *e = &rt->pevents[i];
        string<arena> line = "";
        event_line(rt, e, &line);
        if (capture) {
            if (capture->length() > 0) capture->append(",");
            capture->append(line.c_str());
        }
        if (ct) {
            for (int s = 0; s < MAX_CLIENTS; s++) {
                Conn *c = ct->slot(s);
                if (!c->active || !c->has_conn || c->actor != e->actor) continue;
                if (e->conn[0] && strcmp(c->id, e->conn) != 0) continue;
                send_all(c->fd, line.c_str(), line.length());
                send_all(c->fd, "\n", 1);
            }
        }
        line.drop();
    }
    rt->npevents = 0;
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

static void params_json(Conn *c, string<arena> *s) {
    sb_addc(s, '{');
    for (int i = 0; i < c->nparams; i++) {
        if (i) sb_addc(s, ',');
        json_quote(s, c->pkeys[i]);
        sb_addc(s, ':');
        json_number_or_string(s, c->pvals[i]);
    }
    sb_addc(s, '}');
}

static void vars_json(Conn *c, string<arena> *s) {
    sb_addc(s, '{');
    for (int i = 0; i < c->nvars; i++) {
        if (i) sb_addc(s, ',');
        json_quote(s, c->vkeys[i]);
        sb_addc(s, ':');
        json_number_or_string(s, c->vvals[i]);
    }
    sb_addc(s, '}');
}

static void kv_json(Runtime *rt, string<arena> *s, Actor *a) {
    (void)rt;
    sb_addc(s, '{');
    for (int i = 0; i < a->nkv; i++) {
        if (i) sb_addc(s, ',');
        json_quote(s, a->kv_keys[i]);
        sb_addc(s, ':');
        json_number_or_string(s, a->kv_vals[i]);
    }
    sb_addc(s, '}');
}

static void rpc_error(string<arena> *out, const char *msg) {
    sb_adds(out, "{\"ok\":false,\"error\":");
    json_quote(out, msg);
    sb_adds(out, "}");
}

/* resolve the actor addressed by a request: either type+key or a legacy actor name.
   returns 1 when found/created, 0 when the request has no actor address, -1 on error */
static int request_actor(Runtime *rt, const char *line, int create, int *ai_out,
                         char *type_out, char *key_out, int type_cap, int key_cap,
                         char *err, size_t errcap) {
    char type[64], key[64], name[96];
    if (json_get(line, "type", type, sizeof(type))) {
        if (!json_get(line, "key", key, sizeof(key))) key[0] = 0;
        instance_name(type, key, name, sizeof(name));
        int ai = find_actor(rt, name);
        if (ai < 0) {
            if (!create) { snprintf(err, errcap, "unknown actor"); return -1; }
            ai = actor_find_or_create(rt, type, key, err, errcap);
            if (ai < 0) return -1;
        }
        *ai_out = ai;
        if (type_out) copy_str(type_out, (size_t)type_cap, type);
        if (key_out) copy_str(key_out, (size_t)key_cap, key);
        return 1;
    }
    char actor[96];
    if (!json_get(line, "actor", actor, sizeof(actor))) {
        snprintf(err, errcap, "missing 'type' or 'actor'");
        return 0;
    }
    int ai = find_actor(rt, actor);
    if (ai < 0 && create) {
        const char *colon = strchr(actor, ':');
        if (colon) {
            char t[64], k[64];
            int tn = (int)(colon - actor);
            if (tn > 63) tn = 63;
            memcpy(t, actor, (size_t)tn);
            t[tn] = 0;
            copy_str(k, sizeof(k), colon + 1);
            ai = actor_find_or_create(rt, t, k, err, errcap);
        }
    }
    if (ai < 0) { snprintf(err, errcap, "unknown actor"); return -1; }
    *ai_out = ai;
    Actor *a = &rt->actors[ai];
    if (type_out) copy_str(type_out, (size_t)type_cap, rt->defs[a->def].name);
    if (key_out) copy_str(key_out, (size_t)key_cap, a->key);
    return 1;
}

/* close a logical connection (run onDisconnect) without touching the socket */
static void conn_close(Runtime *rt, ConnTable *ct, int s) {
    Conn *c = ct->slot(s);
    if (!c->active || !c->has_conn) return;
    int ai = c->actor;
    c->has_conn = 0;
    if (ai >= 0 && ai < rt->nactors) run_hook(rt, ai, H_DISCONNECT, s);
}

static void send_err_and_continue(int cslot, ConnTable *ct, const char *msg, string<arena> *out) {
    (void)cslot;
    (void)ct;
    rpc_error(out, msg);
}

static int handle_rpc(Runtime *rt, ConnTable *ct, int cslot, char *line, string<arena> *out, int *should_stop) {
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
            sb_adds(out, ",\"key\":");
            json_quote(out, rt->actors[i].key);
            sb_adds(out, ",\"processed\":");
            sb_addint(out, rt->actors[i].processed);
            sb_adds(out, ",\"connections\":");
            sb_addint(out, ct ? ct->actor_conns(i) : 0);
            sb_adds(out, ",\"sleeping\":");
            sb_adds(out, rt->actors[i].sleeping ? "true" : "false");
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
        sb_adds(out, ",\"connections\":");
        sb_addint(out, ct ? ct->total_conns() : 0);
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
        int ai = actor_start(rt, di, "", name, err, sizeof(err));
        if (ai < 0) { rpc_error(out, err); return 1; }
        registry_add(rt, type, "", name);
        sb_adds(out, "{\"ok\":true,\"actor\":");
        json_quote(out, name);
        sb_adds(out, ",\"state\":");
        state_json(rt, out, &rt->actors[ai]);
        sb_adds(out, "}");
        return 1;
    }
    if (strcmp(op, "getOrCreate") == 0 || strcmp(op, "create") == 0) {
        int ai = -1;
        char type[64], key[64], err[256];
        int r = request_actor(rt, line, 1, &ai, type, key, sizeof(type), sizeof(key), err, sizeof(err));
        if (r <= 0) { rpc_error(out, r == 0 ? err : err); return 1; }
        actor_wake(&rt->actors[ai]);
        sb_adds(out, "{\"ok\":true,\"actor\":");
        json_quote(out, rt->actors[ai].name);
        sb_adds(out, ",\"type\":");
        json_quote(out, type);
        sb_adds(out, ",\"key\":");
        json_quote(out, key);
        sb_adds(out, ",\"state\":");
        state_json(rt, out, &rt->actors[ai]);
        sb_adds(out, ",\"processed\":");
        sb_addint(out, rt->actors[ai].processed);
        sb_adds(out, ",\"sleeping\":");
        sb_adds(out, rt->actors[ai].sleeping ? "true" : "false");
        sb_adds(out, "}");
        return 1;
    }
    if (strcmp(op, "get") == 0) {
        int ai = -1;
        char type[64], key[64], err[256];
        if (json_get(line, "actor", type, sizeof(type)) || json_get(line, "type", type, sizeof(type))) {
            /* fall through to common lookup */
        } else {
            rpc_error(out, "missing 'actor'");
            return 1;
        }
        int r = request_actor(rt, line, 0, &ai, type, key, sizeof(type), sizeof(key), err, sizeof(err));
        if (r <= 0) { rpc_error(out, (r == 0) ? err : err); return 1; }
        actor_wake(&rt->actors[ai]);
        sb_adds(out, "{\"ok\":true,\"actor\":");
        json_quote(out, rt->actors[ai].name);
        sb_adds(out, ",\"type\":");
        json_quote(out, type);
        sb_adds(out, ",\"key\":");
        json_quote(out, key);
        sb_adds(out, ",\"state\":");
        state_json(rt, out, &rt->actors[ai]);
        sb_adds(out, ",\"processed\":");
        sb_addint(out, rt->actors[ai].processed);
        sb_adds(out, ",\"sleeping\":");
        sb_adds(out, rt->actors[ai].sleeping ? "true" : "false");
        sb_adds(out, "}");
        return 1;
    }
    if (strcmp(op, "call") == 0) {
        int ai = -1;
        char type[64], key[64], err[256];
        int r = request_actor(rt, line, 1, &ai, type, key, sizeof(type), sizeof(key), err, sizeof(err));
        if (r <= 0) { rpc_error(out, err); return 1; }
        char action[64];
        if (!json_get(line, "action", action, sizeof(action))) { rpc_error(out, "missing 'action'"); return 1; }
        Actor *a = &rt->actors[ai];
        ActorDef *def = &rt->defs[a->def];
        Handler *h = nullptr;
        for (int i = 0; i < def->nhandlers; i++) {
            if ((def->handlers[i].kind == H_ACTION || def->handlers[i].kind == H_ON) &&
                strcmp(def->handlers[i].msg, action) == 0) { h = &def->handlers[i]; break; }
        }
        if (!h) {
            char emsg[160];
            snprintf(emsg, sizeof(emsg), "no action '%s' on actor '%s'", action, def->name);
            rpc_error(out, emsg);
            return 1;
        }
        actor_wake(a);
        char args[MAX_ARGS][VAL_LEN];
        int nargs = 0;
        if (!json_get_array(line, "args", args, MAX_ARGS, &nargs)) {
            char single[VAL_LEN];
            if (json_get(line, "arg", single, sizeof(single))) {
                copy_str(args[0], VAL_LEN, single);
                nargs = 1;
            }
        }
        ExecCtx cx;
        memset(&cx, 0, sizeof(cx));
        cx.actor = ai;
        cx.conn = (cslot >= 0 && ct && ct->slot(cslot)->has_conn) ? cslot : -1;
        cx.nargs = nargs;
        for (int i = 0; i < nargs; i++) copy_str(cx.args[i], VAL_LEN, args[i]);
        exec_handler(rt, ai, h, &cx, action, nargs > 0 ? args[0] : "");
        runtime_drain(rt);
        sb_adds(out, "{\"ok\":true,\"actor\":");
        json_quote(out, a->name);
        sb_adds(out, ",\"type\":");
        json_quote(out, type);
        sb_adds(out, ",\"key\":");
        json_quote(out, key);
        sb_adds(out, ",\"action\":");
        json_quote(out, action);
        sb_adds(out, ",\"result\":");
        json_number_or_string(out, cx.has_ret ? cx.ret : "");
        sb_adds(out, ",\"state\":");
        state_json(rt, out, a);
        sb_adds(out, "}");
        return 1;
    }
    if (strcmp(op, "send") == 0) {
        char actor[96], msg[64], arg[VAL_LEN];
        if (!json_get(line, "actor", actor, sizeof(actor))) { rpc_error(out, "missing 'actor'"); return 1; }
        if (!json_get(line, "msg", msg, sizeof(msg))) { rpc_error(out, "missing 'msg'"); return 1; }
        if (!json_get(line, "arg", arg, sizeof(arg))) arg[0] = 0;
        int ai = find_actor(rt, actor);
        if (ai < 0) { rpc_error(out, "unknown actor"); return 1; }
        ActorDef *def = &rt->defs[rt->actors[ai].def];
        int known = 0;
        for (int i = 0; i < def->nhandlers; i++)
            if ((def->handlers[i].kind == H_ON || def->handlers[i].kind == H_ACTION) &&
                strcmp(def->handlers[i].msg, msg) == 0) known = 1;
        if (!known) { rpc_error(out, "no handler for message"); return 1; }
        actor_wake(&rt->actors[ai]);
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
    if (strcmp(op, "connect") == 0 || strcmp(op, "subscribe") == 0) {
        if (!ct || cslot < 0) { rpc_error(out, "connect requires a socket"); return 1; }
        int ai = -1;
        char type[64], key[64], err[256];
        int r = request_actor(rt, line, 1, &ai, type, key, sizeof(type), sizeof(key), err, sizeof(err));
        if (r <= 0) { rpc_error(out, err); return 1; }
        Conn *c = ct->slot(cslot);
        if (c->has_conn) { rpc_error(out, "this socket is already connected"); return 1; }
        actor_wake(&rt->actors[ai]);
        c->has_conn = 1;
        c->actor = ai;
        c->nparams = 0;
        c->nvars = 0;
        ct->next_id(c->id, sizeof(c->id));
        char pkeys[MAX_PARAMS][48], pvals[MAX_PARAMS][VAL_LEN];
        int np = 0;
        if (json_scan_object(line, "params", pkeys, pvals, MAX_PARAMS, &np)) {
            for (int i = 0; i < np; i++) ct->set_param(cslot, pkeys[i], pvals[i]);
        }
        run_hook(rt, ai, H_CONNECT, cslot);
        runtime_drain(rt);
        sb_adds(out, "{\"ok\":true,\"conn_id\":");
        json_quote(out, c->id);
        sb_adds(out, ",\"actor\":");
        json_quote(out, rt->actors[ai].name);
        sb_adds(out, ",\"type\":");
        json_quote(out, type);
        sb_adds(out, ",\"key\":");
        json_quote(out, key);
        sb_adds(out, ",\"params\":");
        params_json(c, out);
        sb_adds(out, ",\"vars\":");
        vars_json(c, out);
        sb_adds(out, ",\"state\":");
        state_json(rt, out, &rt->actors[ai]);
        sb_adds(out, "}");
        return 1;
    }
    if (strcmp(op, "disconnect") == 0) {
        int s = -1;
        char cid[16];
        if (json_get(line, "conn", cid, sizeof(cid))) s = ct ? ct->find_conn(cid) : -1;
        else if (cslot >= 0 && ct) s = cslot;
        if (s < 0 || !ct || !ct->slot(s)->has_conn) { rpc_error(out, "unknown connection"); return 1; }
        char id[16];
        ct->conn_id(s, id, sizeof(id));
        conn_close(rt, ct, s);
        runtime_drain(rt);
        sb_adds(out, "{\"ok\":true,\"conn_id\":");
        json_quote(out, id);
        sb_adds(out, ",\"disconnected\":true}");
        return 1;
    }
    if (strcmp(op, "connections") == 0) {
        char filter_type[64], filter_key[64];
        int has_type = json_get(line, "type", filter_type, sizeof(filter_type));
        int has_key = json_get(line, "key", filter_key, sizeof(filter_key));
        if (!has_key) filter_key[0] = 0;
        sb_adds(out, "{\"ok\":true,\"connections\":[");
        int first = 1;
        if (ct) {
            /* list in connection-creation order (c1, c2, ...), independent of
               which socket slot the OS accepted first */
            int idx[MAX_CLIENTS];
            int nmatch = 0;
            for (int s = 0; s < MAX_CLIENTS; s++) {
                Conn *c = ct->slot(s);
                if (!c->active || !c->has_conn) continue;
                if (c->actor < 0 || c->actor >= rt->nactors) continue;
                Actor *a = &rt->actors[c->actor];
                const char *t = rt->defs[a->def].name;
                if (has_type && strcmp(t, filter_type) != 0) continue;
                if (has_key && strcmp(a->key, filter_key) != 0) continue;
                idx[nmatch++] = s;
            }
            for (int x = 1; x < nmatch; x++) {
                int cur = idx[x];
                Conn *cc = ct->slot(cur);
                long cseq = (cc->id[0] == 'c') ? atol(cc->id + 1) : 0;
                int y = x - 1;
                while (y >= 0) {
                    Conn *pc = ct->slot(idx[y]);
                    long pseq = (pc->id[0] == 'c') ? atol(pc->id + 1) : 0;
                    if (pseq <= cseq) break;
                    idx[y + 1] = idx[y];
                    y--;
                }
                idx[y + 1] = cur;
            }
            for (int x = 0; x < nmatch; x++) {
                int s = idx[x];
                Conn *c = ct->slot(s);
                if (c->actor < 0 || c->actor >= rt->nactors) continue;
                Actor *a = &rt->actors[c->actor];
                const char *t = rt->defs[a->def].name;
                if (!first) sb_addc(out, ',');
                first = 0;
                sb_adds(out, "{\"conn_id\":");
                json_quote(out, c->id);
                sb_adds(out, ",\"actor\":");
                json_quote(out, a->name);
                sb_adds(out, ",\"type\":");
                json_quote(out, t);
                sb_adds(out, ",\"key\":");
                json_quote(out, a->key);
                sb_adds(out, ",\"params\":");
                params_json(c, out);
                sb_adds(out, ",\"vars\":");
                vars_json(c, out);
                sb_addc(out, '}');
            }
        }
        sb_adds(out, "]}");
        return 1;
    }
    if (strcmp(op, "kv.set") == 0 || strcmp(op, "kv.get") == 0 || strcmp(op, "kv.del") == 0 ||
        strcmp(op, "kv.list") == 0) {
        int ai = -1;
        char type[64], key[64], err[256];
        int r = request_actor(rt, line, 1, &ai, type, key, sizeof(type), sizeof(key), err, sizeof(err));
        if (r <= 0) { rpc_error(out, err); return 1; }
        Actor *a = &rt->actors[ai];
        actor_wake(a);
        char k[64], v[VAL_LEN];
        if (strcmp(op, "kv.list") == 0) {
            sb_adds(out, "{\"ok\":true,\"actor\":");
            json_quote(out, a->name);
            sb_adds(out, ",\"kv\":");
            kv_json(rt, out, a);
            sb_adds(out, "}");
            return 1;
        }
        if (!json_get(line, "k", k, sizeof(k))) { rpc_error(out, "missing 'k'"); return 1; }
        if (strcmp(op, "kv.get") == 0) {
            int found = actor_kv_index(a, k) >= 0;
            actor_kv_find(a, k, v, sizeof(v));
            sb_adds(out, "{\"ok\":true,\"actor\":");
            json_quote(out, a->name);
            sb_adds(out, ",\"k\":");
            json_quote(out, k);
            sb_adds(out, ",\"value\":");
            json_number_or_string(out, v);
            sb_adds(out, ",\"found\":");
            sb_adds(out, found ? "true" : "false");
            sb_adds(out, "}");
            return 1;
        }
        if (strcmp(op, "kv.del") == 0) {
            actor_kv_del(rt, a, k);
            sb_adds(out, "{\"ok\":true,\"actor\":");
            json_quote(out, a->name);
            sb_adds(out, ",\"k\":");
            json_quote(out, k);
            sb_adds(out, ",\"deleted\":true}");
            return 1;
        }
        if (!json_get(line, "v", v, sizeof(v))) v[0] = 0;
        actor_kv_set(rt, a, k, v);
        sb_adds(out, "{\"ok\":true,\"actor\":");
        json_quote(out, a->name);
        sb_adds(out, ",\"k\":");
        json_quote(out, k);
        sb_adds(out, ",\"value\":");
        json_number_or_string(out, v);
        sb_adds(out, "}");
        return 1;
    }
    if (strcmp(op, "schedule") == 0) {
        int ai = -1;
        char type[64], key[64], err[256];
        int r = request_actor(rt, line, 1, &ai, type, key, sizeof(type), sizeof(key), err, sizeof(err));
        if (r <= 0) { rpc_error(out, err); return 1; }
        Actor *a = &rt->actors[ai];
        char dly[32], action[64], arg[VAL_LEN];
        if (!json_get(line, "delay_ms", dly, sizeof(dly))) { rpc_error(out, "missing 'delay_ms'"); return 1; }
        if (!json_get(line, "action", action, sizeof(action))) { rpc_error(out, "missing 'action'"); return 1; }
        if (!json_get(line, "arg", arg, sizeof(arg))) arg[0] = 0;
        ActorDef *def = &rt->defs[a->def];
        int known = 0;
        for (int i = 0; i < def->nhandlers; i++)
            if ((def->handlers[i].kind == H_ACTION || def->handlers[i].kind == H_ON) &&
                strcmp(def->handlers[i].msg, action) == 0) known = 1;
        if (!known) { rpc_error(out, "unknown action"); return 1; }
        long id = actor_sched_add(a, atol(dly), action, arg);
        if (id < 0) { rpc_error(out, "schedule table full"); return 1; }
        sb_adds(out, "{\"ok\":true,\"actor\":");
        json_quote(out, a->name);
        sb_adds(out, ",\"id\":");
        sb_addint(out, id);
        sb_adds(out, ",\"pending\":");
        sb_addint(out, a->nsched);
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
        "  rivet-actors call <port> <type>[:<key>] <action> [args...]\n"
        "  rivet-actors send <port> <actor> <msg> [arg]\n"
        "  rivet-actors get <port> <actor>\n"
        "  rivet-actors list <port>\n"
        "  rivet-actors stats <port>\n"
        "  rivet-actors stop <port>\n"
        "  rivet-actors spawn <port> <type> <name>\n"
        "  rivet-actors mock <script.rvt> <type>[:<key>].<action> [args...] [--data DIR]\n"
        "  rivet-actors check <script.rvt>\n"
        "  rivet-actors --version\n"
        "\n"
        "script (.rvt):\n"
        "  actor counter\n"
        "    state count = 0\n"
        "    event \"newCount\"\n"
        "    action inc\n"
        "      add count 1\n"
        "      broadcast \"newCount\" count\n"
        "      return count\n"
        "    onConnect\n"
        "      set conn.user $param.user\n"
        "    onDisconnect\n"
        "      broadcast \"left\" $conn.user\n"
        "    timer \"tick\" every 1000\n");
}

/* ------------------------------------------------------------------ */
/* server                                                              */
/* ------------------------------------------------------------------ */

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

static ConnTable g_ct;

static int runtime_boot(Runtime *rt, const char *data, char *err, size_t errcap) {
    if (data) copy_str(rt->data_dir, sizeof(rt->data_dir), data);
    else snprintf(rt->data_dir, sizeof(rt->data_dir), "rivet-data");
    mkdir_p(rt->data_dir);
    /* default: one instance per declared actor type (empty key) */
    for (int i = 0; i < rt->ndefs; i++) {
        if (actor_start(rt, i, "", rt->defs[i].name, err, errcap) < 0) return 0;
    }
    /* keyed / spawned instances are remembered in <data>/instances.txt */
    char reg[512];
    snprintf(reg, sizeof(reg), "%s/instances.txt", rt->data_dir);
    FILE *rf = fopen(reg, "rb");
    if (rf) {
        char rline[256];
        while (fgets(rline, sizeof(rline), rf)) {
            char tname[64], kname[64], iname[96];
            kname[0] = 0;
            iname[0] = 0;
            char *tab1 = strchr(rline, '\t');
            if (tab1) {
                *tab1 = 0;
                copy_str(tname, sizeof(tname), trim(rline));
                char *kpart = tab1 + 1;
                char *tab2 = strchr(kpart, '\t');
                if (tab2) *tab2 = 0;
                copy_str(kname, sizeof(kname), kpart);
                if (tab2) copy_str(iname, sizeof(iname), trim(tab2 + 1));
            } else {
                if (sscanf(rline, "%63s %95s", tname, iname) != 2) continue;
            }
            char derived[96];
            instance_name(tname, kname, derived, sizeof(derived));
            const char *use = iname[0] ? iname : derived;
            int di = find_def(rt, tname);
            if (di >= 0 && find_actor(rt, use) < 0) {
                if (actor_start(rt, di, kname, use, err, errcap) < 0)
                    fprintf(stderr, "rivet: cannot restore instance %s: %s\n", use, err);
            }
        }
        fclose(rf);
    }
    return 1;
}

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
    rt->conns = &g_ct;
    g_ct.init();
    if (!runtime_boot(rt, data, err, sizeof(err))) {
        fprintf(stderr, "rivet: %s\n", err);
        return 1;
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
    int order[MAX_CLIENTS];

    while (!g_stop) {
        long now = now_ms();
        long wait = 1000;
        long wnow = wall_ms();
        for (int i = 0; i < rt->nactors; i++) {
            Actor *a = &rt->actors[i];
            ActorDef *def = &rt->defs[a->def];
            for (int t = 0; t < def->ntimers; t++) {
                long due = a->next_timer[t] - now;
                if (due < wait) wait = due;
            }
            for (int s = 0; s < a->nsched; s++) {
                long due = a->scheds[s].due - wnow;
                if (due < wait) wait = due;
            }
            if (a->sleeping && a->sleep_until > 0) {
                long due = a->sleep_until - now;
                if (due < wait) wait = due;
            }
        }
        if (wait < 0) wait = 0;

        int nfds = 1;
        fds[0].fd = lfd;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        for (int s = 0; s < MAX_CLIENTS; s++) {
            Conn *c = g_ct.slot(s);
            if (!c->active) continue;
            fds[nfds].fd = c->fd;
            fds[nfds].events = POLLIN;
            fds[nfds].revents = 0;
            order[nfds] = s;
            nfds++;
        }
        int pr = poll(fds, (nfds_t)nfds, (int)wait);
        if (pr < 0 && errno != EINTR) { perror("poll"); break; }

        if (fds[0].revents & POLLIN) {
            for (;;) {
                int cfd = accept(lfd, nullptr, nullptr);
                if (cfd < 0) break;
                int s = g_ct.alloc(cfd);
                if (s < 0) { close(cfd); continue; }
                fcntl(cfd, F_SETFL, fcntl(cfd, F_GETFL, 0) | O_NONBLOCK);
            }
        }
        for (int i = 1; i < nfds; i++) {
            if (!(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            int s = order[i];
            Conn *c = g_ct.slot(s);
            if (!c->active) continue;
            ssize_t got = recv(c->fd, c->buf + c->len, (size_t)(8191 - c->len), 0);
            if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
            if (got <= 0) {
                conn_close(rt, &g_ct, s);
                runtime_drain(rt);
                flush_events(rt, &g_ct, nullptr);
                close(c->fd);
                g_ct.free_slot(s);
                continue;
            }
            c->len += (int)got;
            c->buf[c->len] = 0;
            char *nl;
            while ((nl = strchr(c->buf, '\n')) != nullptr) {
                *nl = 0;
                string<arena> out = "";
                int stop = 0;
                handle_rpc(rt, &g_ct, s, c->buf, &out, &stop);
                sb_addc(&out, '\n');
                if (c->active) send_all(c->fd, out.c_str(), out.length());
                out.drop();
                flush_events(rt, &g_ct, nullptr);
                int rest = c->len - (int)(nl - c->buf) - 1;
                memmove(c->buf, nl + 1, (size_t)rest + 1);
                c->len = rest;
                if (stop) { g_stop = 1; break; }
            }
        }

        /* timers, durable schedules, sleep wake-ups */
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
        runtime_fire_schedules(rt);
        if (rt->npevents > 0) flush_events(rt, &g_ct, nullptr);
    }

    for (int s = 0; s < MAX_CLIENTS; s++) {
        Conn *c = g_ct.slot(s);
        if (!c->active) continue;
        conn_close(rt, &g_ct, s);
        close(c->fd);
        g_ct.free_slot(s);
    }
    close(lfd);
    for (int i = 0; i < rt->nactors; i++) if (rt->actors[i].log_fd >= 0) close(rt->actors[i].log_fd);
    printf("rivet-actors stopped (%ld messages processed)\n", rt->total_messages);
    return 0;
}

/* ------------------------------------------------------------------ */
/* mock: in-process client (no network)                                */
/* ------------------------------------------------------------------ */

static int cmd_mock(Runtime *rt, int argc, char **argv) {
    const char *script = nullptr;
    const char *call = nullptr;
    const char *data = nullptr;
    const char *pos[MAX_ARGS];
    int npos = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--data") == 0 && i + 1 < argc) data = argv[++i];
        else if (!script) script = argv[i];
        else if (!call) call = argv[i];
        else if (npos < MAX_ARGS) pos[npos++] = argv[i];
    }
    if (!script) { usage(); return 2; }
    if (!call) { usage(); return 2; }
    /* split <type>[:<key>].<action> (also accepts <type>[<key>].<action>) */
    char spec[128], action[64];
    const char *dot = strrchr(call, '.');
    if (!dot || dot == call) { fprintf(stderr, "rivet: mock expects <type>[:<key>].<action>\n"); return 2; }
    int sn = (int)(dot - call);
    if (sn > 127) sn = 127;
    memcpy(spec, call, (size_t)sn);
    spec[sn] = 0;
    copy_str(action, sizeof(action), dot + 1);
    char type[64], key[64];
    char *bracket = strchr(spec, '[');
    char *colon = strchr(spec, ':');
    if (bracket && spec[sn - 1] == ']') {
        int tn = (int)(bracket - spec);
        if (tn > 63) tn = 63;
        memcpy(type, spec, (size_t)tn);
        type[tn] = 0;
        int kn = sn - tn - 2;
        if (kn > 63) kn = 63;
        memcpy(key, bracket + 1, (size_t)kn);
        key[kn] = 0;
    } else if (colon) {
        int tn = (int)(colon - spec);
        if (tn > 63) tn = 63;
        memcpy(type, spec, (size_t)tn);
        type[tn] = 0;
        copy_str(key, sizeof(key), colon + 1);
    } else {
        copy_str(type, sizeof(type), spec);
        key[0] = 0;
    }

    char err[512];
    if (!parse_script(rt, script, err, sizeof(err))) {
        fprintf(stderr, "rivet: script error: %s\n", err);
        return 1;
    }
    rt->conns = &g_ct;
    g_ct.init();
    if (data) {
        if (!runtime_boot(rt, data, err, sizeof(err))) {
            fprintf(stderr, "rivet: %s\n", err);
            return 1;
        }
    } else {
        /* in-memory actors: no log files, fresh state */
        for (int i = 0; i < rt->ndefs; i++)
            actor_start(rt, i, "", rt->defs[i].name, err, sizeof(err));
    }

    string<arena> req = "";
    sb_adds(&req, "{\"op\":\"call\",\"type\":");
    json_quote(&req, type);
    sb_adds(&req, ",\"key\":");
    json_quote(&req, key);
    sb_adds(&req, ",\"action\":");
    json_quote(&req, action);
    sb_adds(&req, ",\"args\":[");
    for (int i = 0; i < npos; i++) {
        if (i) sb_addc(&req, ',');
        json_quote(&req, pos[i]);
    }
    sb_adds(&req, "]}");

    string<arena> out = "";
    int stop = 0;
    handle_rpc(rt, &g_ct, -1, (char *)req.c_str(), &out, &stop);
    string<arena> ev = "";
    flush_events(rt, nullptr, &ev);
    int ok = strstr(out.c_str(), "\"ok\":true") != nullptr;
    /* splice the captured broadcast events into the reply */
    size_t n = out.length();
    if (n > 0 && out.c_str()[n - 1] == '}') {
        printf("%.*s,\"events\":[%s]}\n", (int)(n - 1), out.c_str(), ev.c_str());
    } else {
        printf("%s\n", out.c_str());
    }
    for (int i = 0; i < rt->nactors; i++) if (rt->actors[i].log_fd >= 0) close(rt->actors[i].log_fd);
    out.drop();
    ev.drop();
    req.drop();
    return ok ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* script check                                                        */
/* ------------------------------------------------------------------ */

static void print_action(Action *a) {
    static const char *const names[] = {
        "set", "add", "append", "emit", "send", "reply",
        "broadcast", "sendto", "kvset", "kvget", "kvdel",
        "schedule", "return", "sleep", "connset"
    };
    printf(" %s", names[a->op]);
    if (a->op == A_SET || a->op == A_ADD || a->op == A_APPEND || a->op == A_CONNSET) printf(" %s=%s", a->field, a->value);
    else if (a->op == A_EMIT) printf(" %s", a->msg);
    else if (a->op == A_SEND) printf(" %s %s", a->target, a->msg);
    else if (a->op == A_BROADCAST) printf(" %s %s", a->msg, a->value);
    else if (a->op == A_SENDTO) printf(" %s %s %s", a->target, a->msg, a->value);
    else if (a->op == A_KVSET) printf(" %s=%s", a->target, a->value);
    else if (a->op == A_KVGET) printf(" %s->%s", a->target, a->field);
    else if (a->op == A_KVDEL) printf(" %s", a->target);
    else if (a->op == A_SCHEDULE) printf(" %s %s %s", a->value, a->target, a->msg);
    else if (a->op == A_RETURN) printf(" %s", a->value);
    else if (a->op == A_SLEEP) printf(" %s", a->value);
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
        for (int e = 0; e < d->nevents; e++) printf("  event \"%s\"\n", d->events[e]);
        for (int h = 0; h < d->nhandlers; h++) {
            Handler *hd = &d->handlers[h];
            if (hd->kind == H_CONNECT) printf("  onConnect:");
            else if (hd->kind == H_DISCONNECT) printf("  onDisconnect:");
            else if (hd->kind == H_ACTION) {
                printf("  action \"%s\"", hd->msg);
                for (int p = 0; p < hd->nparams; p++) printf(" %s", hd->params[p]);
                printf(":");
            } else printf("  on \"%s\":", hd->msg);
            for (int k = 0; k < hd->nactions; k++) print_action(&hd->actions[k]);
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
    if (strcmp(cmd, "--version") == 0) { printf("rivet-actors 0.2.0\n"); return 0; }
    if (strcmp(cmd, "run") == 0) return cmd_run(rt, argc - 2, argv + 2);
    if (strcmp(cmd, "mock") == 0) return cmd_mock(rt, argc - 2, argv + 2);
    if (strcmp(cmd, "check") == 0) {
        if (argc < 3) { usage(); return 2; }
        return cmd_check(rt, argv[2]);
    }
    if (strcmp(cmd, "call") == 0) {
        if (argc < 5) { usage(); return 2; }
        char type[64], key[64];
        const char *addr = argv[3];
        const char *colon = strchr(addr, ':');
        if (colon) {
            int tn = (int)(colon - addr);
            if (tn > 63) tn = 63;
            memcpy(type, addr, (size_t)tn);
            type[tn] = 0;
            copy_str(key, sizeof(key), colon + 1);
        } else {
            copy_str(type, sizeof(type), addr);
            key[0] = 0;
        }
        string<arena> s = "";
        sb_adds(&s, "{\"op\":\"call\",\"type\":");
        json_quote(&s, type);
        sb_adds(&s, ",\"key\":");
        json_quote(&s, key);
        sb_adds(&s, ",\"action\":");
        json_quote(&s, argv[4]);
        sb_adds(&s, ",\"args\":[");
        for (int i = 5; i < argc; i++) {
            if (i > 5) sb_addc(&s, ',');
            json_quote(&s, argv[i]);
        }
        sb_adds(&s, "]}\n");
        int rc = client_call(atoi(argv[2]), s.c_str());
        s.drop();
        return rc;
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
