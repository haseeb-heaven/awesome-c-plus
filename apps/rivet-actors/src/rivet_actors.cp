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
/* text, time and small OS helpers */
class Text {
    Text(void) { }

    void copy_str(char *dst, size_t cap, const char *src) {
        if (cap == 0) return;
        snprintf(dst, cap, "%s", src ? src : "");

    }
    void mkdir_p(const char *path) {
        char tmp[512];
        this->copy_str(tmp, sizeof(tmp), path);
        for (int i = 1; tmp[i]; i++) {
            if (tmp[i] == '/') {
                tmp[i] = 0;
                mkdir(tmp, 0755);
                tmp[i] = '/';
            }
        }
        mkdir(tmp, 0755);

    }
    long now_ms(void) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;

    }
    long wall_time(void) {
        return (long)time(nullptr);

    }
    long wall_ms(void) {
        struct timeval tv;
        gettimeofday(&tv, nullptr);
        return (long)tv.tv_sec * 1000L + tv.tv_usec / 1000L;

    }
    void safe_name(const char *in, char *out, size_t cap) {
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
    void write_all(int fd, const char *p, size_t len) {
        size_t off = 0;
        while (off < len) {
            ssize_t w = write(fd, p + off, len - off);
            if (w <= 0) break;
            off += (size_t)w;
        }

    }
    void send_all(int fd, const char *p, size_t len) {
        size_t off = 0;
        while (off < len) {
            ssize_t w = send(fd, p + off, len - off, 0);
            if (w <= 0) break;
            off += (size_t)w;
        }

    }
    char *trim(char *s) {
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
        int n = (int)strlen(s);
        while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
        return s;

    }
    void unquote(char *dst, size_t cap, const char *src) {
        size_t n = strlen(src);
        if (n >= 2 && src[0] == '"' && src[n - 1] == '"') {
            n -= 2;
            src++;
        }
        if (n >= cap) n = cap - 1;
        memcpy(dst, src, n);
        dst[n] = 0;

    }
    const char *read_quoted(const char *s, char *out, int cap) {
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
    int is_stmt_verb(const char *kw) {
        static const char *const verbs[] = {
            "set", "add", "append", "emit", "send", "broadcast", "sendto",
            "kvset", "kvget", "kvdel", "schedule", "return", "sleep", "reply"
        };
        for (int i = 0; i < 14; i++) if (strcmp(kw, verbs[i]) == 0) return 1;
        return 0;

    }
};
static Text U;

class MailEntry {
    int actor;
    char msg[64];
    char arg[VAL_LEN];

    MailEntry(void) { this->actor = 0; this->msg[0] = 0; this->arg[0] = 0; }

    void clear(void) {
        this->actor = 0;
        this->msg[0] = 0;
        this->arg[0] = 0;
    }
};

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
        U.copy_str(e.msg, sizeof(e.msg), msg);
        U.copy_str(e.arg, sizeof(e.arg), arg ? arg : "");
        return this->q.push(e) == 0 ? 1 : 0;
    }

    int pop_for(int actor, char *msg, char *arg) {
        for (int i = 0; i < (int)this->q.length(); i++) {
            MailEntry e = this->q.at((size_t)i);
            if (e.actor == actor) {
                U.copy_str(msg, 64, e.msg);
                U.copy_str(arg, VAL_LEN, e.arg);
                this->q.erase((size_t)i);
                return 1;
            }
        }
        return 0;
    }

    void drop(void) { this->q.drop(); }
};

/* JSON serialisation and parsing helpers (arena-backed text) */
class Json {
    Json(void) { }

    size_t len(string<arena> *s) { return s->length(); }
    void append(string<arena> *s, const char *p) { s->append(p); }
    void adds(string<arena> *s, const char *p) {     s->append(p); 
    }
    void addc(string<arena> *s, char c) {
        char one[2];
        one[0] = c;
        one[1] = 0;
        s->append(one);

    }
    void addint(string<arena> *s, long v) {
        char tmp[32];
        snprintf(tmp, sizeof(tmp), "%ld", v);
        s->append(tmp);

    }
    int is_numeric(const char *v) {
        int i = 0;
        if (!v || !v[0]) return 0;
        if (v[0] == '-') i = 1;
        if (v[i] == 0) return 0;
        for (; v[i]; i++) if (!isdigit((unsigned char)v[i])) return 0;
        return 1;

    }
    void quote(string<arena> *s, const char *p) {
        this->addc(s, '"');
        for (int i = 0; p[i]; i++) {
            unsigned char c = (unsigned char)p[i];
            if (c == '"') this->adds(s, "\\\"");
            else if (c == '\\') this->adds(s, "\\\\");
            else if (c == '\n') this->adds(s, "\\n");
            else if (c == '\r') this->adds(s, "\\r");
            else if (c == '\t') this->adds(s, "\\t");
            else if (c < 0x20) {
                static const char *hex = "0123456789abcdef";
                this->adds(s, "\\u00");
                this->addc(s, hex[(c >> 4) & 15]);
                this->addc(s, hex[c & 15]);
            } else this->addc(s, (char)c);
        }
        this->addc(s, '"');

    }
    void number_or_string(string<arena> *s, const char *v) {
        if (this->is_numeric(v)) this->adds(s, v);
        else this->quote(s, v);

    }
    int get(const char *line, const char *key, char *out, int cap) {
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
    int scan_object(const char *line, const char *key, char keys[][48], char vals[][VAL_LEN], int max, int *count) {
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
                U.copy_str(keys[*count], 48, k);
                U.copy_str(vals[*count], VAL_LEN, v);
                (*count)++;
            }
        }
        return 1;

    }
    int get_array(const char *line, const char *key, char out[][VAL_LEN], int max, int *count) {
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
    void escape(string<arena> *s, const char *p) {
        for (; *p; p++) {
            if (*p == '"' || *p == '\\') this->addc(s, '\\');
            this->addc(s, *p);
        }

    }
};
static Json J;

/* ------------------------------------------------------------------ */
/* model classes                                                      */
/* ------------------------------------------------------------------ */

class Action {
    int op;
    char field[48];
    char value[VAL_LEN];
    char target[96];
    char msg[64];

    Action(void) { this->clear(); }

    void clear(void) {
        this->op = 0;
        this->field[0] = 0;
        this->value[0] = 0;
        this->target[0] = 0;
        this->msg[0] = 0;
    }
    void print(void) {
        static const char *const names[] = {
            "set", "add", "append", "emit", "send", "reply",
            "broadcast", "sendto", "kvset", "kvget", "kvdel",
            "schedule", "return", "sleep", "connset"
        };
        printf(" %s", names[this->op]);
        if (this->op == A_SET || this->op == A_ADD || this->op == A_APPEND || this->op == A_CONNSET) printf(" %s=%s", this->field, this->value);
        else if (this->op == A_EMIT) printf(" %s", this->msg);
        else if (this->op == A_SEND) printf(" %s %s", this->target, this->msg);
        else if (this->op == A_BROADCAST) printf(" %s %s", this->msg, this->value);
        else if (this->op == A_SENDTO) printf(" %s %s %s", this->target, this->msg, this->value);
        else if (this->op == A_KVSET) printf(" %s=%s", this->target, this->value);
        else if (this->op == A_KVGET) printf(" %s->%s", this->target, this->field);
        else if (this->op == A_KVDEL) printf(" %s", this->target);
        else if (this->op == A_SCHEDULE) printf(" %s %s %s", this->value, this->target, this->msg);
        else if (this->op == A_RETURN) printf(" %s", this->value);
        else if (this->op == A_SLEEP) printf(" %s", this->value);

    }
};

class Handler {
    char msg[64];
    int kind;
    int nparams;
    char params[MAX_ARGS][32];
    int nactions;
    Action actions[MAX_ACTIONS];

    void clear(void) { memset(this, 0, sizeof(Handler)); }

    int handles(const char *m) {
        return (this->kind == H_ON || this->kind == H_ACTION) && strcmp(this->msg, m) == 0;
    }
};

class TimerDef {
    char msg[64];
    int interval_ms;

    TimerDef(void) { this->msg[0] = 0; this->interval_ms = 0; }
};

class ActorDef {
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

    void clear(void) { memset(this, 0, sizeof(ActorDef)); }

    int field_index(const char *name) {
        for (int f = 0; f < this->nfields; f++)
            if (strcmp(this->field_names[f], name) == 0) return f;
        return -1;
    }

    int has_event(const char *name) {
        for (int e = 0; e < this->nevents; e++)
            if (strcmp(this->events[e], name) == 0) return 1;
        return 0;
    }

    int has_handler(const char *name, int action_only) {
        for (int i = 0; i < this->nhandlers; i++) {
            if (action_only && this->handlers[i].kind != H_ACTION && this->handlers[i].kind != H_ON) continue;
            if (!action_only && this->handlers[i].kind != H_ON && this->handlers[i].kind != H_ACTION) continue;
            if (strcmp(this->handlers[i].msg, name) == 0) return 1;
        }
        return 0;
    }
    int parse_stmt(Handler *h, const char *text, int linen, char *err, size_t errcap) {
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
            char *act = U.trim(part);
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
            char *r = U.trim(rest);
            if (strcmp(verb, "reply") == 0) {
                a->op = A_REPLY;
            } else if (strcmp(verb, "return") == 0) {
                a->op = A_RETURN;
                U.unquote(a->value, VAL_LEN, r);
            } else if (strcmp(verb, "sleep") == 0) {
                a->op = A_SLEEP;
                U.copy_str(a->value, VAL_LEN, r);
            } else if (strcmp(verb, "add") == 0) {
                char fname[48], num[VAL_LEN];
                if (sscanf(r, "%47s %255s", fname, num) != 2) {
                    snprintf(err, errcap, "line %d: 'add' needs <field> <number>", linen);
                    return 0;
                }
                a->op = A_ADD;
                U.copy_str(a->field, 48, fname);
                U.copy_str(a->value, VAL_LEN, num);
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
                    U.copy_str(a->field, 48, lhs + 5);
                } else {
                    a->op = strcmp(verb, "set") == 0 ? A_SET : A_APPEND;
                    U.copy_str(a->field, 48, lhs);
                }
                U.unquote(a->value, VAL_LEN, v);
            } else if (strcmp(verb, "emit") == 0) {
                a->op = A_EMIT;
                U.unquote(a->msg, 64, r);
            } else if (strcmp(verb, "send") == 0) {
                char tgt[64], msg[64];
                if (sscanf(r, "%63s %63s", tgt, msg) != 2) {
                    snprintf(err, errcap, "line %d: 'send' needs <actor> <message>", linen);
                    return 0;
                }
                a->op = A_SEND;
                U.unquote(a->target, sizeof(a->target), tgt);
                U.unquote(a->msg, 64, msg);
            } else if (strcmp(verb, "broadcast") == 0) {
                char ev[64];
                const char *after = U.read_quoted(r, ev, sizeof(ev));
                if (!after) {
                    char tok[64];
                    if (sscanf(r, "%63s", tok) != 1) {
                        snprintf(err, errcap, "line %d: 'broadcast' needs an event name", linen);
                        return 0;
                    }
                    U.copy_str(ev, 64, tok);
                    after = r + strlen(tok);
                }
                a->op = A_BROADCAST;
                U.copy_str(a->msg, 64, ev);
                U.unquote(a->value, VAL_LEN, U.trim((char *)after));
            } else if (strcmp(verb, "sendto") == 0) {
                char cid[64], ev[64];
                if (sscanf(r, "%63s", cid) != 1) {
                    snprintf(err, errcap, "line %d: 'sendto' needs <conn> <event> [data]", linen);
                    return 0;
                }
                const char *after = r + strlen(cid);
                const char *rest2 = U.read_quoted(after, ev, sizeof(ev));
                if (!rest2) {
                    snprintf(err, errcap, "line %d: 'sendto' needs a quoted event name", linen);
                    return 0;
                }
                a->op = A_SENDTO;
                U.unquote(a->target, sizeof(a->target), cid);
                U.copy_str(a->msg, 64, ev);
                U.unquote(a->value, VAL_LEN, U.trim((char *)rest2));
            } else if (strcmp(verb, "kvset") == 0) {
                char key[64];
                if (sscanf(r, "%63s", key) != 1) {
                    snprintf(err, errcap, "line %d: 'kvset' needs <key> <value>", linen);
                    return 0;
                }
                a->op = A_KVSET;
                U.unquote(a->target, sizeof(a->target), key);
                U.unquote(a->value, VAL_LEN, U.trim(r + strlen(key)));
            } else if (strcmp(verb, "kvget") == 0) {
                char key[64], dest[48];
                if (sscanf(r, "%63s %47s", key, dest) != 2) {
                    snprintf(err, errcap, "line %d: 'kvget' needs <key> <field>", linen);
                    return 0;
                }
                a->op = A_KVGET;
                U.unquote(a->target, sizeof(a->target), key);
                U.copy_str(a->field, 48, dest);
            } else if (strcmp(verb, "kvdel") == 0) {
                char key[64];
                if (sscanf(r, "%63s", key) != 1) {
                    snprintf(err, errcap, "line %d: 'kvdel' needs <key>", linen);
                    return 0;
                }
                a->op = A_KVDEL;
                U.unquote(a->target, sizeof(a->target), key);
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
                const char *rest2 = U.read_quoted(after, tgt, sizeof(tgt));
                if (!rest2) {
                    char tok[64];
                    if (sscanf(after, "%63s", tok) != 1) {
                        snprintf(err, errcap, "line %d: 'schedule' needs an action name", linen);
                        return 0;
                    }
                    U.copy_str(tgt, 64, tok);
                    rest2 = after + strlen(tok);
                }
                a->op = A_SCHEDULE;
                U.copy_str(a->value, VAL_LEN, ms);
                U.copy_str(a->target, sizeof(a->target), tgt);
                U.unquote(a->msg, 64, U.trim((char *)rest2));
            } else {
                snprintf(err, errcap, "line %d: unknown action '%s'", linen, verb);
                return 0;
            }
            h->nactions++;
        }
        return 1;

    }
};

class OutEvent {
    int actor;
    char conn[16];
    char event[64];
    char data[VAL_LEN];

    OutEvent(void) { this->actor = 0; this->conn[0] = 0; this->event[0] = 0; this->data[0] = 0; }
};

class Sched {
    long id;
    long due;
    char action[64];
    char arg[VAL_LEN];

    Sched(void) { this->clear(); }

    void clear(void) {
        this->id = 0;
        this->due = 0;
        this->action[0] = 0;
        this->arg[0] = 0;
    }
};

class Conn {
    int active;
    int fd;
    int has_conn;
    char id[16];
    int actor;
    int nparams;
    char pkeys[MAX_PARAMS][48];
    char pvals[MAX_PARAMS][VAL_LEN];
    int nvars;
    char vkeys[MAX_PARAMS][48];
    char vvals[MAX_PARAMS][VAL_LEN];
    int len;
    char buf[8192];

    Conn(void) { this->clear(); }

    void clear(void) {
        memset(this, 0, sizeof(Conn));
        this->fd = -1;
        this->actor = -1;
    }

    void release(void) {
        this->active = 0;
        this->has_conn = 0;
        this->fd = -1;
        this->actor = -1;
        this->len = 0;
        this->buf[0] = 0;
    }

    int get_param(const char *k, char *out, int cap) {
        for (int j = 0; j < this->nparams; j++)
            if (strcmp(this->pkeys[j], k) == 0) { U.copy_str(out, (size_t)cap, this->pvals[j]); return 1; }
        return 0;
    }

    void set_param(const char *k, const char *v) {
        for (int j = 0; j < this->nparams; j++)
            if (strcmp(this->pkeys[j], k) == 0) { U.copy_str(this->pvals[j], VAL_LEN, v); return; }
        if (this->nparams >= MAX_PARAMS) return;
        U.copy_str(this->pkeys[this->nparams], 48, k);
        U.copy_str(this->pvals[this->nparams], VAL_LEN, v);
        this->nparams++;
    }

    int get_var(const char *k, char *out, int cap) {
        for (int j = 0; j < this->nvars; j++)
            if (strcmp(this->vkeys[j], k) == 0) { U.copy_str(out, (size_t)cap, this->vvals[j]); return 1; }
        return 0;
    }

    void set_var(const char *k, const char *v) {
        for (int j = 0; j < this->nvars; j++)
            if (strcmp(this->vkeys[j], k) == 0) { U.copy_str(this->vvals[j], VAL_LEN, v); return; }
        if (this->nvars >= MAX_PARAMS) return;
        U.copy_str(this->vkeys[this->nvars], 48, k);
        U.copy_str(this->vvals[this->nvars], VAL_LEN, v);
        this->nvars++;
    }
    void params_json(string<arena> *s) {
        J.addc(s, '{');
        for (int i = 0; i < this->nparams; i++) {
            if (i) J.addc(s, ',');
            J.quote(s, this->pkeys[i]);
            J.addc(s, ':');
            J.number_or_string(s, this->pvals[i]);
        }
        J.addc(s, '}');

    }
    void vars_json(string<arena> *s) {
        J.addc(s, '{');
        for (int i = 0; i < this->nvars; i++) {
            if (i) J.addc(s, ',');
            J.quote(s, this->vkeys[i]);
            J.addc(s, ':');
            J.number_or_string(s, this->vvals[i]);
        }
        J.addc(s, '}');

    }
};

class Actor {
    char name[96];
    char key[64];
    int def;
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

    void clear(void) {
        memset(this, 0, sizeof(Actor));
        this->log_fd = -1;
    }

    void wake(void) {
        if (this->sleeping) {
            this->sleeping = 0;
            this->sleep_until = 0;
        }
    }
    int kv_index(const char *key) {
        for (int i = 0; i < this->nkv; i++) if (strcmp(this->kv_keys[i], key) == 0) return i;
        return -1;

    }
    void kv_write(const char *key, const char *val, int del) {
        if (!this->kv_path[0]) return;
        int fd = open(this->kv_path, O_WRONLY | O_APPEND | O_CREAT, 0644);
        if (fd < 0) return;
        string<arena> s = "";
        J.adds(&s, "{\"key\":");
        J.quote(&s, key);
        if (del) J.adds(&s, ",\"del\":true}\n");
        else {
            J.adds(&s, ",\"value\":");
            J.quote(&s, val);
            J.adds(&s, "}\n");
        }
        U.write_all(fd, s.c_str(), J.len(&s));
        s.drop();
        close(fd);

    }
    void kv_set(const char *key, const char *val) {
        int i = this->kv_index(key);
        if (i >= 0) {
            U.copy_str(this->kv_vals[i], VAL_LEN, val);
        } else if (this->nkv < MAX_KV) {
            U.copy_str(this->kv_keys[this->nkv], 64, key);
            U.copy_str(this->kv_vals[this->nkv], VAL_LEN, val);
            this->nkv++;
        }
        this->kv_write(key, val, 0);

    }
    void kv_del(const char *key) {
        int i = this->kv_index(key);
        if (i >= 0) {
            for (int j = i; j + 1 < this->nkv; j++) {
                U.copy_str(this->kv_keys[j], 64, this->kv_keys[j + 1]);
                U.copy_str(this->kv_vals[j], VAL_LEN, this->kv_vals[j + 1]);
            }
            this->nkv--;
        }
        this->kv_write(key, "", 1);

    }
    void kv_find(const char *key, char *out, int cap) {
        int i = this->kv_index(key);
        U.copy_str(out, (size_t)cap, i >= 0 ? this->kv_vals[i] : "");

    }
    int kv_load(void) {
        if (!this->kv_path[0]) return 0;
        FILE *fp = fopen(this->kv_path, "rb");
        if (!fp) return 0;
        char line[4096];
        int n = 0;
        while (fgets(line, sizeof(line), fp)) {
            char key[64], val[VAL_LEN], del[16];
            if (!J.get(line, "key", key, sizeof(key))) continue;
            int isdel = J.get(line, "del", del, sizeof(del));
            if (isdel) {
                int i = this->kv_index(key);
                if (i >= 0) {
                    for (int j = i; j + 1 < this->nkv; j++) {
                        U.copy_str(this->kv_keys[j], 64, this->kv_keys[j + 1]);
                        U.copy_str(this->kv_vals[j], VAL_LEN, this->kv_vals[j + 1]);
                    }
                    this->nkv--;
                }
                continue;
            }
            if (!J.get(line, "value", val, sizeof(val))) val[0] = 0;
            int i = this->kv_index(key);
            if (i >= 0) U.copy_str(this->kv_vals[i], VAL_LEN, val);
            else if (this->nkv < MAX_KV) {
                U.copy_str(this->kv_keys[this->nkv], 64, key);
                U.copy_str(this->kv_vals[this->nkv], VAL_LEN, val);
                this->nkv++;
            }
            n++;
        }
        fclose(fp);
        return n;

    }
    void sched_save(void) {
        if (!this->sched_path[0]) return;
        int fd = open(this->sched_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) return;
        string<arena> s = "";
        for (int i = 0; i < this->nsched; i++) {
            J.adds(&s, "{\"id\":");
            J.addint(&s, this->scheds[i].id);
            J.adds(&s, ",\"due\":");
            J.addint(&s, this->scheds[i].due);
            J.adds(&s, ",\"action\":");
            J.quote(&s, this->scheds[i].action);
            J.adds(&s, ",\"arg\":");
            J.quote(&s, this->scheds[i].arg);
            J.adds(&s, "}\n");
        }
        U.write_all(fd, s.c_str(), J.len(&s));
        s.drop();
        close(fd);

    }
    int sched_load(void) {
        if (!this->sched_path[0]) return 0;
        FILE *fp = fopen(this->sched_path, "rb");
        if (!fp) return 0;
        char line[4096];
        while (fgets(line, sizeof(line), fp)) {
            if (line[0] != '{' || this->nsched >= MAX_SCHED) continue;
            char tmp[32];
            Sched *sc = &this->scheds[this->nsched];
            memset(sc, 0, sizeof(*sc));
            if (J.get(line, "id", tmp, sizeof(tmp))) sc->id = atol(tmp);
            if (J.get(line, "due", tmp, sizeof(tmp))) sc->due = atol(tmp);
            J.get(line, "action", sc->action, 64);
            J.get(line, "arg", sc->arg, VAL_LEN);
            if (sc->id > this->next_sched_id) this->next_sched_id = sc->id;
            this->nsched++;
        }
        fclose(fp);
        return this->nsched;

    }
    long sched_add(long delay_ms, const char *action, const char *arg) {
        if (this->nsched >= MAX_SCHED) return -1;
        this->next_sched_id++;
        Sched *sc = &this->scheds[this->nsched++];
        memset(sc, 0, sizeof(*sc));
        sc->id = this->next_sched_id;
        sc->due = U.wall_ms() + (delay_ms > 0 ? delay_ms : 0);
        U.copy_str(sc->action, 64, action);
        U.copy_str(sc->arg, VAL_LEN, arg ? arg : "");
        this->sched_save();
        return sc->id;

    }
    void kv_json(string<arena> *s) {
        J.addc(s, '{');
        for (int i = 0; i < this->nkv; i++) {
            if (i) J.addc(s, ',');
            J.quote(s, this->kv_keys[i]);
            J.addc(s, ':');
            J.number_or_string(s, this->kv_vals[i]);
        }
        J.addc(s, '}');

    }
    void load_state_line(const char *line, ActorDef *def) {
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
                if (strcmp(def->field_names[f], key) == 0) U.copy_str(this->values[f], VAL_LEN, val);
        }

    }
};

class ExecCtx {
    int actor;
    int conn;
    int nargs;
    char args[MAX_ARGS][VAL_LEN];
    Handler *handler;
    char ret[VAL_LEN];
    int has_ret;

    void clear(void) {
        memset(this, 0, sizeof(ExecCtx));
        this->conn = -1;
    }

    ExecCtx(void) { this->clear(); }
};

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
        if (i < 0 || i >= MAX_CLIENTS) { U.copy_str(out, (size_t)cap, ""); return; }
        U.copy_str(out, (size_t)cap, this->slots[i].id);
    }

    int get_param(int i, const char *k, char *out, int cap) {
        if (i < 0 || i >= MAX_CLIENTS) return 0;
        Conn *c = &this->slots[i];
        for (int j = 0; j < c->nparams; j++)
            if (strcmp(c->pkeys[j], k) == 0) { U.copy_str(out, (size_t)cap, c->pvals[j]); return 1; }
        return 0;
    }

    void set_param(int i, const char *k, const char *v) {
        if (i < 0 || i >= MAX_CLIENTS) return;
        Conn *c = &this->slots[i];
        for (int j = 0; j < c->nparams; j++)
            if (strcmp(c->pkeys[j], k) == 0) { U.copy_str(c->pvals[j], VAL_LEN, v); return; }
        if (c->nparams >= MAX_PARAMS) return;
        U.copy_str(c->pkeys[c->nparams], 48, k);
        U.copy_str(c->pvals[c->nparams], VAL_LEN, v);
        c->nparams++;
    }

    int get_var(int i, const char *k, char *out, int cap) {
        if (i < 0 || i >= MAX_CLIENTS) return 0;
        Conn *c = &this->slots[i];
        for (int j = 0; j < c->nvars; j++)
            if (strcmp(c->vkeys[j], k) == 0) { U.copy_str(out, (size_t)cap, c->vvals[j]); return 1; }
        return 0;
    }

    void set_var(int i, const char *k, const char *v) {
        if (i < 0 || i >= MAX_CLIENTS) return;
        Conn *c = &this->slots[i];
        for (int j = 0; j < c->nvars; j++)
            if (strcmp(c->vkeys[j], k) == 0) { U.copy_str(c->vvals[j], VAL_LEN, v); return; }
        if (c->nvars >= MAX_PARAMS) return;
        U.copy_str(c->vkeys[c->nvars], 48, k);
        U.copy_str(c->vvals[c->nvars], VAL_LEN, v);
        c->nvars++;
    }
};

/* ------------------------------------------------------------------ */
/* globals: the single runtime, the connection table and stop flag      */
/* ------------------------------------------------------------------ */

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

static ConnTable g_ct;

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

    void usage(void) {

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
    int parse_script(const char *path, char *err, size_t errcap) {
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
            char *s = U.trim(line);
            if (!*s) continue;
            char kw[32];
            if (sscanf(s, "%31s", kw) != 1) continue;
            if (U.is_stmt_verb(kw)) {
                if (cur < 0 || body < 0) {
                    snprintf(err, errcap, "line %d: '%s' outside a handler", linen, kw);
                    fclose(fp);
                    return 0;
                }
                if (!this->defs[cur].parse_stmt(&this->defs[cur].handlers[body], s, linen, err, errcap)) {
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
                if (this->ndefs >= MAX_DEFS) { snprintf(err, errcap, "line %d: too many actors", linen); fclose(fp); return 0; }
                cur = this->ndefs++;
                body = -1;
                memset(&this->defs[cur], 0, sizeof(ActorDef));
                U.copy_str(this->defs[cur].name, 64, name);
            } else if (strcmp(kw, "field") == 0 || strcmp(kw, "state") == 0) {
                if (cur < 0) { snprintf(err, errcap, "line %d: '%s' before any 'actor'", linen, kw); fclose(fp); return 0; }
                ActorDef *d = &this->defs[cur];
                char fname[48], rest[VAL_LEN];
                if (sscanf(s, "%31s %47s = %255[^\n]", kw, fname, rest) != 3) {
                    if (sscanf(s, "%31s %47s", kw, fname) != 2) {
                        snprintf(err, errcap, "line %d: bad field declaration", linen);
                        fclose(fp);
                        return 0;
                    }
                    rest[0] = 0;
                    U.copy_str(rest, VAL_LEN, "0");
                }
                if (d->nfields >= MAX_FIELDS) { snprintf(err, errcap, "line %d: too many fields", linen); fclose(fp); return 0; }
                U.copy_str(d->field_names[d->nfields], 48, fname);
                char val[VAL_LEN];
                U.unquote(val, VAL_LEN, U.trim(rest));
                U.copy_str(d->field_defaults[d->nfields], VAL_LEN, val);
                d->nfields++;
                body = -1;
            } else if (strcmp(kw, "event") == 0) {
                if (cur < 0) { snprintf(err, errcap, "line %d: 'event' before any 'actor'", linen); fclose(fp); return 0; }
                ActorDef *d = &this->defs[cur];
                char ev[64];
                if (!U.read_quoted(s + 5, ev, sizeof(ev))) {
                    if (sscanf(s, "event %63s", ev) != 1) {
                        snprintf(err, errcap, "line %d: 'event' needs a name", linen);
                        fclose(fp);
                        return 0;
                    }
                }
                if (d->nevents >= MAX_EVENTS_DEFS) { snprintf(err, errcap, "line %d: too many events", linen); fclose(fp); return 0; }
                U.copy_str(d->events[d->nevents], 64, ev);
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
                ActorDef *d = &this->defs[cur];
                if (d->nhandlers >= MAX_HANDLERS) { snprintf(err, errcap, "line %d: too many handlers", linen); fclose(fp); return 0; }
                Handler *h = &d->handlers[d->nhandlers];
                memset(h, 0, sizeof(*h));
                h->kind = H_ON;
                U.copy_str(h->msg, 64, msg);
                body = d->nhandlers;
                d->nhandlers++;
                if (colon) {
                    if (!d->parse_stmt(h, colon + 1, linen, err, errcap)) { fclose(fp); return 0; }
                }
            } else if (strcmp(kw, "action") == 0) {
                if (cur < 0) { snprintf(err, errcap, "line %d: 'action' before any 'actor'", linen); fclose(fp); return 0; }
                ActorDef *d = &this->defs[cur];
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
                U.copy_str(h->msg, 64, name);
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
                    if (h->nparams < MAX_ARGS) U.copy_str(h->params[h->nparams++], 32, pn);
                }
                body = d->nhandlers;
                d->nhandlers++;
            } else if (strcmp(kw, "onConnect") == 0 || strcmp(kw, "onDisconnect") == 0) {
                if (cur < 0) { snprintf(err, errcap, "line %d: '%s' before any 'actor'", linen, kw); fclose(fp); return 0; }
                ActorDef *d = &this->defs[cur];
                if (d->nhandlers >= MAX_HANDLERS) { snprintf(err, errcap, "line %d: too many handlers", linen); fclose(fp); return 0; }
                Handler *h = &d->handlers[d->nhandlers];
                memset(h, 0, sizeof(*h));
                h->kind = strcmp(kw, "onConnect") == 0 ? H_CONNECT : H_DISCONNECT;
                U.copy_str(h->msg, 64, kw);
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
                ActorDef *d = &this->defs[cur];
                if (d->ntimers >= MAX_TIMERS) { snprintf(err, errcap, "line %d: too many timers", linen); fclose(fp); return 0; }
                d->timers[d->ntimers].interval_ms = ms;
                U.copy_str(d->timers[d->ntimers].msg, 64, msg);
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
        for (int i = 0; i < this->ndefs; i++) {
            ActorDef *d = &this->defs[i];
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
                        if (d->nevents > 0 && !d->has_event(a->msg)) {
                            snprintf(err, errcap, "actor '%s': broadcast of undeclared event '%s'", d->name, a->msg);
                            return 0;
                        }
                    } else if (a->op == A_SCHEDULE) {
                        if (!d->has_handler(a->target, 0)) {
                            snprintf(err, errcap, "actor '%s': schedule names unknown action '%s'", d->name, a->target);
                            return 0;
                        }
                    }
                }
            }
        }
        if (this->ndefs == 0) { snprintf(err, errcap, "script defines no actors"); return 0; }
        return 1;

    }
    int find_def(const char *name) {
        for (int i = 0; i < this->ndefs; i++) if (strcmp(this->defs[i].name, name) == 0) return i;
        return -1;

    }
    int find_actor(const char *name) {
        for (int i = 0; i < this->nactors; i++) if (strcmp(this->actors[i].name, name) == 0) return i;
        return -1;

    }
    void instance_name(const char *type, const char *key, char *out, size_t cap) {
        if (key && key[0]) snprintf(out, cap, "%s:%s", type, key);
        else U.copy_str(out, cap, type);

    }
    void actor_log_line(Actor *a, const char *msg, const char *arg) {
        ActorDef *def = &this->defs[a->def];
        string<arena> s = "";
        J.adds(&s, "{\"seq\":");
        J.addint(&s, a->seq);
        J.adds(&s, ",\"msg\":");
        J.quote(&s, msg);
        J.adds(&s, ",\"arg\":");
        J.quote(&s, arg);
        J.adds(&s, ",\"ts\":");
        J.addint(&s, U.wall_time());
        J.adds(&s, ",\"state\":{");
        for (int f = 0; f < def->nfields; f++) {
            if (f) J.addc(&s, ',');
            J.quote(&s, def->field_names[f]);
            J.addc(&s, ':');
            J.number_or_string(&s, a->values[f]);
        }
        J.adds(&s, "}}\n");
        if (a->log_fd >= 0) U.write_all(a->log_fd, s.c_str(), J.len(&s));
        s.drop();

    }
    int actor_start(int defi, const char *key, const char *instance, char *err, size_t errcap) {
        if (this->nactors >= MAX_ACTORS) { snprintf(err, errcap, "too many actor instances"); return -1; }
        ActorDef *def = &this->defs[defi];
        char name[96];
        if (instance && instance[0]) U.copy_str(name, sizeof(name), instance);
        else this->instance_name(def->name, key, name, sizeof(name));
        if (this->find_actor(name) >= 0) { snprintf(err, errcap, "actor '%s' already exists", name); return -1; }
        Actor *a = &this->actors[this->nactors];
        memset(a, 0, sizeof(*a));
        a->log_fd = -1;
        U.copy_str(a->name, sizeof(a->name), name);
        U.copy_str(a->key, sizeof(a->key), key ? key : "");
        a->def = defi;
        for (int f = 0; f < def->nfields; f++) U.copy_str(a->values[f], VAL_LEN, def->field_defaults[f]);
        a->seq = 0;
        if (this->data_dir[0]) {
            char safe[256];
            U.safe_name(name, safe, sizeof(safe));
            snprintf(a->log_path, sizeof(a->log_path), "%s/%s.jsonl", this->data_dir, safe);
            snprintf(a->kv_path, sizeof(a->kv_path), "%s/%s.kv.jsonl", this->data_dir, safe);
            snprintf(a->sched_path, sizeof(a->sched_path), "%s/%s.sched.jsonl", this->data_dir, safe);
            /* replay the message log if it exists */
            FILE *fp = fopen(a->log_path, "rb");
            if (fp) {
                char line[4096];
                while (fgets(line, sizeof(line), fp)) {
                    if (line[0] != '{') continue;
                    long seq = 0;
                    char tmp[32];
                    if (J.get(line, "seq", tmp, sizeof(tmp))) seq = atol(tmp);
                    if (seq > a->seq) a->seq = seq;
                    a->load_state_line(line, def);
                    a->processed++;
                }
                fclose(fp);
            }
            a->kv_load();
            a->sched_load();
            a->log_fd = open(a->log_path, O_WRONLY | O_APPEND | O_CREAT, 0644);
            if (a->log_fd < 0) {
                snprintf(err, errcap, "cannot open log %s: %s", a->log_path, strerror(errno));
                return -1;
            }
        }
        for (int t = 0; t < def->ntimers; t++) a->next_timer[t] = U.now_ms() + def->timers[t].interval_ms;
        this->nactors++;
        return this->nactors - 1;

    }
    void registry_add(const char *type, const char *key, const char *name) {
        if (!this->data_dir[0]) return;
        char reg[512];
        snprintf(reg, sizeof(reg), "%s/instances.txt", this->data_dir);
        FILE *rf = fopen(reg, "ab");
        if (rf) {
            fprintf(rf, "%s\t%s\t%s\n", type, key ? key : "", name ? name : "");
            fclose(rf);
        }

    }
    int actor_find_or_create(const char *type, const char *key, char *err, size_t errcap) {
        char name[96];
        this->instance_name(type, key, name, sizeof(name));
        int ai = this->find_actor(name);
        if (ai >= 0) return ai;
        int di = this->find_def(type);
        if (di < 0) { snprintf(err, errcap, "unknown actor type"); return -1; }
        ai = this->actor_start(di, key, name, err, errcap);
        if (ai >= 0) this->registry_add(type, key, "");
        return ai;

    }
    int actor_enqueue(int ai, const char *msg, const char *arg) {
        return this->mailbox.push_for(ai, msg, arg);

    }
    int actor_pop(int ai, char *msg, char *arg) {
        return this->mailbox.pop_for(ai, msg, arg);

    }
    void resolve_expr(Actor *a, ExecCtx *cx, const char *expr, int allow_field, char *out, int cap) {
        ActorDef *def = &this->defs[a->def];
        const char *e = expr ? expr : "";
        if (e[0] == '$') {
            const char *r = e + 1;
            if (!r[0]) { U.copy_str(out, (size_t)cap, e); return; }
            if (strncmp(r, "param.", 6) == 0) {
                char v[VAL_LEN];
                v[0] = 0;
                if (cx->conn >= 0 && this->conns) this->conns->get_param(cx->conn, r + 6, v, VAL_LEN);
                U.copy_str(out, (size_t)cap, v);
                return;
            }
            if (strncmp(r, "conn.", 5) == 0) {
                char v[VAL_LEN];
                v[0] = 0;
                if (cx->conn >= 0 && this->conns) this->conns->get_var(cx->conn, r + 5, v, VAL_LEN);
                U.copy_str(out, (size_t)cap, v);
                return;
            }
            if (strcmp(r, "conn") == 0) {
                char id[16];
                id[0] = 0;
                if (cx->conn >= 0 && this->conns) this->conns->conn_id(cx->conn, id, sizeof(id));
                U.copy_str(out, (size_t)cap, id);
                return;
            }
            if (strncmp(r, "arg", 3) == 0 && (r[3] == 0 || (r[3] >= '1' && r[3] <= '9' && r[4] == 0))) {
                int idx = (r[3] >= '1' && r[3] <= '9') ? r[3] - '1' : 0;
                U.copy_str(out, (size_t)cap, idx < cx->nargs ? cx->args[idx] : "");
                return;
            }
            if (cx->handler) {
                for (int i = 0; i < cx->handler->nparams; i++) {
                    if (strcmp(cx->handler->params[i], r) == 0) {
                        U.copy_str(out, (size_t)cap, i < cx->nargs ? cx->args[i] : "");
                        return;
                    }
                }
            }
            U.copy_str(out, (size_t)cap, "");
            return;
        }
        if (allow_field && e[0]) {
            int f = def->field_index(e);
            if (f >= 0) { U.copy_str(out, (size_t)cap, a->values[f]); return; }
        }
        U.copy_str(out, (size_t)cap, e);

    }
    void runtime_push_event(int ai, const char *conn, const char *event, const char *data) {
        if (this->npevents >= MAX_PENDING_EVENTS) return;
        OutEvent *e = &this->pevents[this->npevents++];
        e->actor = ai;
        U.copy_str(e->conn, sizeof(e->conn), conn ? conn : "");
        U.copy_str(e->event, sizeof(e->event), event);
        U.copy_str(e->data, sizeof(e->data), data ? data : "");

    }
    void run_actions(int ai, Handler *h, ExecCtx *cx) {
        Actor *a = &this->actors[ai];
        ActorDef *def = &this->defs[a->def];
        cx->actor = ai;
        cx->handler = h;
        for (int k = 0; k < h->nactions; k++) {
            Action *act = &h->actions[k];
            char val[VAL_LEN];
            if (act->op == A_REPLY) continue;
            if (act->op == A_RETURN) {
                this->resolve_expr(a, cx, act->value, 1, val, VAL_LEN);
                U.copy_str(cx->ret, VAL_LEN, val);
                cx->has_ret = 1;
                break;
            }
            if (act->op == A_SLEEP) {
                char msbuf[32];
                a->sleeping = 1;
                if (act->value[0]) {
                    this->resolve_expr(a, cx, act->value, 0, msbuf, sizeof(msbuf));
                    a->sleep_until = U.now_ms() + atol(msbuf);
                } else a->sleep_until = -1;
                continue;
            }
            if (act->op == A_EMIT) {
                this->actor_enqueue(ai, act->msg, "");
                continue;
            }
            if (act->op == A_SEND) {
                int ti = this->find_actor(act->target);
                if (ti >= 0) this->actor_enqueue(ti, act->msg, "");
                continue;
            }
            if (act->op == A_BROADCAST) {
                this->resolve_expr(a, cx, act->value, 1, val, VAL_LEN);
                this->runtime_push_event(ai, "", act->msg, val);
                continue;
            }
            if (act->op == A_SENDTO) {
                char cid[16];
                this->resolve_expr(a, cx, act->target, 0, cid, sizeof(cid));
                this->resolve_expr(a, cx, act->value, 1, val, VAL_LEN);
                this->runtime_push_event(ai, cid, act->msg, val);
                continue;
            }
            if (act->op == A_CONNSET) {
                this->resolve_expr(a, cx, act->value, 0, val, VAL_LEN);
                if (cx->conn >= 0 && this->conns) this->conns->set_var(cx->conn, act->field, val);
                continue;
            }
            if (act->op == A_KVSET) {
                char key[64];
                this->resolve_expr(a, cx, act->target, 0, key, sizeof(key));
                this->resolve_expr(a, cx, act->value, 1, val, VAL_LEN);
                a->kv_set(key, val);
                continue;
            }
            if (act->op == A_KVGET) {
                char key[64];
                this->resolve_expr(a, cx, act->target, 0, key, sizeof(key));
                int f = def->field_index(act->field);
                if (f >= 0) {
                    char v[VAL_LEN];
                    a->kv_find(key, v, sizeof(v));
                    U.copy_str(a->values[f], VAL_LEN, v);
                }
                continue;
            }
            if (act->op == A_KVDEL) {
                char key[64];
                this->resolve_expr(a, cx, act->target, 0, key, sizeof(key));
                a->kv_del(key);
                continue;
            }
            if (act->op == A_SCHEDULE) {
                char msbuf[32], argbuf[VAL_LEN];
                this->resolve_expr(a, cx, act->value, 0, msbuf, sizeof(msbuf));
                this->resolve_expr(a, cx, act->msg, 1, argbuf, VAL_LEN);
                a->sched_add(atol(msbuf), act->target, argbuf);
                continue;
            }
            int f = def->field_index(act->field);
            if (f < 0) continue;
            this->resolve_expr(a, cx, act->value, 0, val, VAL_LEN);
            if (act->op == A_SET) {
                U.copy_str(a->values[f], VAL_LEN, val);
            } else if (act->op == A_ADD) {
                char tmp[32];
                snprintf(tmp, sizeof(tmp), "%ld", atol(a->values[f]) + atol(val));
                U.copy_str(a->values[f], VAL_LEN, tmp);
            } else if (act->op == A_APPEND) {
                char tmp[VAL_LEN];
                if (a->values[f][0]) snprintf(tmp, sizeof(tmp), "%s %s", a->values[f], val);
                else snprintf(tmp, sizeof(tmp), "%s", val);
                U.copy_str(a->values[f], VAL_LEN, tmp);
            }
        }

    }
    void exec_handler(int ai, Handler *h, ExecCtx *cx, const char *log_msg, const char *log_arg) {
        this->run_actions(ai, h, cx);
        Actor *a = &this->actors[ai];
        a->seq++;
        a->processed++;
        this->total_messages++;
        this->actor_log_line(a, log_msg, log_arg ? log_arg : "");

    }
    int actor_apply(int ai, const char *msg, const char *arg) {
        Actor *a = &this->actors[ai];
        ActorDef *def = &this->defs[a->def];
        Handler *h = nullptr;
        for (int i = 0; i < def->nhandlers; i++)
            if (def->handlers[i].handles(msg)) { h = &def->handlers[i]; break; }
        ExecCtx cx = ExecCtx();
        cx.actor = ai;
        cx.conn = -1;
        cx.nargs = 1;
        U.copy_str(cx.args[0], VAL_LEN, arg);
        this->exec_handler(ai, h, &cx, msg, arg);
        return h != nullptr;

    }
    void run_hook(int ai, int kind, int connslot) {
        ActorDef *def = &this->defs[this->actors[ai].def];
        for (int i = 0; i < def->nhandlers; i++) {
            if (def->handlers[i].kind != kind) continue;
            ExecCtx cx = ExecCtx();
            cx.actor = ai;
            cx.conn = connslot;
            cx.nargs = 0;
            this->exec_handler(ai, &def->handlers[i], &cx, def->handlers[i].msg, "");
            return;
        }

    }
    void runtime_drain(void) {
        int guard = 1000;
        int any = 1;
        while (any && guard-- > 0) {
            any = 0;
            for (int i = 0; i < this->nactors; i++) {
                char msg[64], arg[VAL_LEN];
                while (this->actor_pop(i, msg, arg)) {
                    this->actor_apply(i, msg, arg);
                    any = 1;
                }
            }
        }

    }
    int runtime_fire_schedules(void) {
        long wnow = U.wall_ms();
        long mnow = U.now_ms();
        int fired = 0;
        for (int i = 0; i < this->nactors; i++) {
            Actor *a = &this->actors[i];
            if (a->sleeping && a->sleep_until > 0 && mnow >= a->sleep_until) {
                a->sleeping = 0;
                a->sleep_until = 0;
            }
            int changed = 0;
            for (int s = 0; s < a->nsched; s++) {
                if (a->scheds[s].due <= wnow) {
                    this->actor_enqueue(i, a->scheds[s].action, a->scheds[s].arg);
                    fired++;
                    changed = 1;
                    for (int j = s; j + 1 < a->nsched; j++) a->scheds[j] = a->scheds[j + 1];
                    a->nsched--;
                    s--;
                }
            }
            if (changed) a->sched_save();
        }
        if (fired) this->runtime_drain();
        return fired;

    }
    void event_line(OutEvent *e, string<arena> *s) {
        J.adds(s, "{\"event\":");
        J.quote(s, e->event);
        J.adds(s, ",\"data\":");
        J.number_or_string(s, e->data);
        J.adds(s, ",\"actor\":");
        J.quote(s, this->actors[e->actor].name);
        J.addc(s, '}');

    }
    void flush_events(ConnTable *ct, string<arena> *capture) {
        for (int i = 0; i < this->npevents; i++) {
            OutEvent *e = &this->pevents[i];
            string<arena> line = "";
            this->event_line(e, &line);
            if (capture) {
                if (J.len(capture) > 0) J.append(capture, ",");
                J.append(capture, line.c_str());
            }
            if (ct) {
                for (int s = 0; s < MAX_CLIENTS; s++) {
                    Conn *c = ct->slot(s);
                    if (!c->active || !c->has_conn || c->actor != e->actor) continue;
                    if (e->conn[0] && strcmp(c->id, e->conn) != 0) continue;
                    U.send_all(c->fd, line.c_str(), J.len(&line));
                    U.send_all(c->fd, "\n", 1);
                }
            }
            line.drop();
        }
        this->npevents = 0;

    }
    void state_json(string<arena> *s, Actor *a) {
        ActorDef *def = &this->defs[a->def];
        J.addc(s, '{');
        for (int f = 0; f < def->nfields; f++) {
            if (f) J.addc(s, ',');
            J.quote(s, def->field_names[f]);
            J.addc(s, ':');
            J.number_or_string(s, a->values[f]);
        }
        J.addc(s, '}');

    }
    void rpc_error(string<arena> *out, const char *msg) {
        J.adds(out, "{\"ok\":false,\"error\":");
        J.quote(out, msg);
        J.adds(out, "}");

    }
    int request_actor(const char *line, int create, int *ai_out, char *type_out, char *key_out, int type_cap, int key_cap, char *err, size_t errcap) {
        char type[64], key[64], name[96];
        if (J.get(line, "type", type, sizeof(type))) {
            if (!J.get(line, "key", key, sizeof(key))) key[0] = 0;
            this->instance_name(type, key, name, sizeof(name));
            int ai = this->find_actor(name);
            if (ai < 0) {
                if (!create) { snprintf(err, errcap, "unknown actor"); return -1; }
                ai = this->actor_find_or_create(type, key, err, errcap);
                if (ai < 0) return -1;
            }
            *ai_out = ai;
            if (type_out) U.copy_str(type_out, (size_t)type_cap, type);
            if (key_out) U.copy_str(key_out, (size_t)key_cap, key);
            return 1;
        }
        char actor[96];
        if (!J.get(line, "actor", actor, sizeof(actor))) {
            snprintf(err, errcap, "missing 'type' or 'actor'");
            return 0;
        }
        int ai = this->find_actor(actor);
        if (ai < 0 && create) {
            const char *colon = strchr(actor, ':');
            if (colon) {
                char t[64], k[64];
                int tn = (int)(colon - actor);
                if (tn > 63) tn = 63;
                memcpy(t, actor, (size_t)tn);
                t[tn] = 0;
                U.copy_str(k, sizeof(k), colon + 1);
                ai = this->actor_find_or_create(t, k, err, errcap);
            }
        }
        if (ai < 0) { snprintf(err, errcap, "unknown actor"); return -1; }
        *ai_out = ai;
        Actor *a = &this->actors[ai];
        if (type_out) U.copy_str(type_out, (size_t)type_cap, this->defs[a->def].name);
        if (key_out) U.copy_str(key_out, (size_t)key_cap, a->key);
        return 1;

    }
    void conn_close(ConnTable *ct, int s) {
        Conn *c = ct->slot(s);
        if (!c->active || !c->has_conn) return;
        int ai = c->actor;
        c->has_conn = 0;
        if (ai >= 0 && ai < this->nactors) this->run_hook(ai, H_DISCONNECT, s);

    }
    void send_err_and_continue(int cslot, ConnTable *ct, const char *msg, string<arena> *out) {
        (void)cslot;
        (void)ct;
        this->rpc_error(out, msg);

    }
    int handle_rpc(ConnTable *ct, int cslot, char *line, string<arena> *out, int *should_stop) {
        char op[32];
        if (!J.get(line, "op", op, sizeof(op))) { this->rpc_error(out, "missing 'op'"); return 1; }
        if (strcmp(op, "stop") == 0) {
            J.adds(out, "{\"ok\":true,\"stopping\":true}");
            *should_stop = 1;
            return 1;
        }
        if (strcmp(op, "list") == 0) {
            J.adds(out, "{\"ok\":true,\"actors\":[");
            for (int i = 0; i < this->nactors; i++) {
                if (i) J.addc(out, ',');
                J.adds(out, "{\"name\":");
                J.quote(out, this->actors[i].name);
                J.adds(out, ",\"type\":");
                J.quote(out, this->defs[this->actors[i].def].name);
                J.adds(out, ",\"key\":");
                J.quote(out, this->actors[i].key);
                J.adds(out, ",\"processed\":");
                J.addint(out, this->actors[i].processed);
                J.adds(out, ",\"connections\":");
                J.addint(out, ct ? ct->actor_conns(i) : 0);
                J.adds(out, ",\"sleeping\":");
                J.adds(out, this->actors[i].sleeping ? "true" : "false");
                J.adds(out, ",\"state\":");
                this->state_json(out, &this->actors[i]);
                J.addc(out, '}');
            }
            J.adds(out, "]}");
            return 1;
        }
        if (strcmp(op, "stats") == 0) {
            J.adds(out, "{\"ok\":true,\"actors\":");
            J.addint(out, this->nactors);
            J.adds(out, ",\"messages\":");
            J.addint(out, this->total_messages);
            J.adds(out, ",\"connections\":");
            J.addint(out, ct ? ct->total_conns() : 0);
            J.adds(out, ",\"uptime_ms\":");
            J.addint(out, U.now_ms());
            J.adds(out, "}");
            return 1;
        }
        if (strcmp(op, "spawn") == 0) {
            char type[64], name[64];
            if (!J.get(line, "actor", type, sizeof(type))) { this->rpc_error(out, "missing 'actor'"); return 1; }
            if (!J.get(line, "name", name, sizeof(name))) U.copy_str(name, sizeof(name), type);
            int di = this->find_def(type);
            if (di < 0) { this->rpc_error(out, "unknown actor type"); return 1; }
            char err[256];
            int ai = this->actor_start(di, "", name, err, sizeof(err));
            if (ai < 0) { this->rpc_error(out, err); return 1; }
            this->registry_add(type, "", name);
            J.adds(out, "{\"ok\":true,\"actor\":");
            J.quote(out, name);
            J.adds(out, ",\"state\":");
            this->state_json(out, &this->actors[ai]);
            J.adds(out, "}");
            return 1;
        }
        if (strcmp(op, "getOrCreate") == 0 || strcmp(op, "create") == 0) {
            int ai = -1;
            char type[64], key[64], err[256];
            int r = this->request_actor(line, 1, &ai, type, key, sizeof(type), sizeof(key), err, sizeof(err));
            if (r <= 0) { this->rpc_error(out, r == 0 ? err : err); return 1; }
            this->actors[ai].wake();
            J.adds(out, "{\"ok\":true,\"actor\":");
            J.quote(out, this->actors[ai].name);
            J.adds(out, ",\"type\":");
            J.quote(out, type);
            J.adds(out, ",\"key\":");
            J.quote(out, key);
            J.adds(out, ",\"state\":");
            this->state_json(out, &this->actors[ai]);
            J.adds(out, ",\"processed\":");
            J.addint(out, this->actors[ai].processed);
            J.adds(out, ",\"sleeping\":");
            J.adds(out, this->actors[ai].sleeping ? "true" : "false");
            J.adds(out, "}");
            return 1;
        }
        if (strcmp(op, "get") == 0) {
            int ai = -1;
            char type[64], key[64], err[256];
            if (J.get(line, "actor", type, sizeof(type)) || J.get(line, "type", type, sizeof(type))) {
                /* fall through to common lookup */
            } else {
                this->rpc_error(out, "missing 'actor'");
                return 1;
            }
            int r = this->request_actor(line, 0, &ai, type, key, sizeof(type), sizeof(key), err, sizeof(err));
            if (r <= 0) { this->rpc_error(out, (r == 0) ? err : err); return 1; }
            this->actors[ai].wake();
            J.adds(out, "{\"ok\":true,\"actor\":");
            J.quote(out, this->actors[ai].name);
            J.adds(out, ",\"type\":");
            J.quote(out, type);
            J.adds(out, ",\"key\":");
            J.quote(out, key);
            J.adds(out, ",\"state\":");
            this->state_json(out, &this->actors[ai]);
            J.adds(out, ",\"processed\":");
            J.addint(out, this->actors[ai].processed);
            J.adds(out, ",\"sleeping\":");
            J.adds(out, this->actors[ai].sleeping ? "true" : "false");
            J.adds(out, "}");
            return 1;
        }
        if (strcmp(op, "call") == 0) {
            int ai = -1;
            char type[64], key[64], err[256];
            int r = this->request_actor(line, 1, &ai, type, key, sizeof(type), sizeof(key), err, sizeof(err));
            if (r <= 0) { this->rpc_error(out, err); return 1; }
            char action[64];
            if (!J.get(line, "action", action, sizeof(action))) { this->rpc_error(out, "missing 'action'"); return 1; }
            Actor *a = &this->actors[ai];
            ActorDef *def = &this->defs[a->def];
            Handler *h = nullptr;
            for (int i = 0; i < def->nhandlers; i++) {
                if (def->handlers[i].handles(action)) { h = &def->handlers[i]; break; }
            }
            if (!h) {
                char emsg[160];
                snprintf(emsg, sizeof(emsg), "no action '%s' on actor '%s'", action, def->name);
                this->rpc_error(out, emsg);
                return 1;
            }
            a->wake();
            char args[MAX_ARGS][VAL_LEN];
            int nargs = 0;
            if (!J.get_array(line, "args", args, MAX_ARGS, &nargs)) {
                char single[VAL_LEN];
                if (J.get(line, "arg", single, sizeof(single))) {
                    U.copy_str(args[0], VAL_LEN, single);
                    nargs = 1;
                }
            }
            ExecCtx cx = ExecCtx();
            cx.actor = ai;
            cx.conn = (cslot >= 0 && ct && ct->slot(cslot)->has_conn) ? cslot : -1;
            cx.nargs = nargs;
            for (int i = 0; i < nargs; i++) U.copy_str(cx.args[i], VAL_LEN, args[i]);
            this->exec_handler(ai, h, &cx, action, nargs > 0 ? args[0] : "");
            this->runtime_drain();
            J.adds(out, "{\"ok\":true,\"actor\":");
            J.quote(out, a->name);
            J.adds(out, ",\"type\":");
            J.quote(out, type);
            J.adds(out, ",\"key\":");
            J.quote(out, key);
            J.adds(out, ",\"action\":");
            J.quote(out, action);
            J.adds(out, ",\"result\":");
            J.number_or_string(out, cx.has_ret ? cx.ret : "");
            J.adds(out, ",\"state\":");
            this->state_json(out, a);
            J.adds(out, "}");
            return 1;
        }
        if (strcmp(op, "send") == 0) {
            char actor[96], msg[64], arg[VAL_LEN];
            if (!J.get(line, "actor", actor, sizeof(actor))) { this->rpc_error(out, "missing 'actor'"); return 1; }
            if (!J.get(line, "msg", msg, sizeof(msg))) { this->rpc_error(out, "missing 'msg'"); return 1; }
            if (!J.get(line, "arg", arg, sizeof(arg))) arg[0] = 0;
            int ai = this->find_actor(actor);
            if (ai < 0) { this->rpc_error(out, "unknown actor"); return 1; }
            ActorDef *def = &this->defs[this->actors[ai].def];
            int known = 0;
            for (int i = 0; i < def->nhandlers; i++)
                if (def->handlers[i].handles(msg)) known = 1;
            if (!known) { this->rpc_error(out, "no handler for message"); return 1; }
            this->actors[ai].wake();
            this->actor_apply(ai, msg, arg);
            this->runtime_drain();
            J.adds(out, "{\"ok\":true,\"actor\":");
            J.quote(out, actor);
            J.adds(out, ",\"msg\":");
            J.quote(out, msg);
            J.adds(out, ",\"state\":");
            this->state_json(out, &this->actors[ai]);
            J.adds(out, "}");
            return 1;
        }
        if (strcmp(op, "connect") == 0 || strcmp(op, "subscribe") == 0) {
            if (!ct || cslot < 0) { this->rpc_error(out, "connect requires a socket"); return 1; }
            int ai = -1;
            char type[64], key[64], err[256];
            int r = this->request_actor(line, 1, &ai, type, key, sizeof(type), sizeof(key), err, sizeof(err));
            if (r <= 0) { this->rpc_error(out, err); return 1; }
            Conn *c = ct->slot(cslot);
            if (c->has_conn) { this->rpc_error(out, "this socket is already connected"); return 1; }
            this->actors[ai].wake();
            c->has_conn = 1;
            c->actor = ai;
            c->nparams = 0;
            c->nvars = 0;
            ct->next_id(c->id, sizeof(c->id));
            char pkeys[MAX_PARAMS][48], pvals[MAX_PARAMS][VAL_LEN];
            int np = 0;
            if (J.scan_object(line, "params", pkeys, pvals, MAX_PARAMS, &np)) {
                for (int i = 0; i < np; i++) ct->set_param(cslot, pkeys[i], pvals[i]);
            }
            this->run_hook(ai, H_CONNECT, cslot);
            this->runtime_drain();
            J.adds(out, "{\"ok\":true,\"conn_id\":");
            J.quote(out, c->id);
            J.adds(out, ",\"actor\":");
            J.quote(out, this->actors[ai].name);
            J.adds(out, ",\"type\":");
            J.quote(out, type);
            J.adds(out, ",\"key\":");
            J.quote(out, key);
            J.adds(out, ",\"params\":");
            c->params_json(out);
            J.adds(out, ",\"vars\":");
            c->vars_json(out);
            J.adds(out, ",\"state\":");
            this->state_json(out, &this->actors[ai]);
            J.adds(out, "}");
            return 1;
        }
        if (strcmp(op, "disconnect") == 0) {
            int s = -1;
            char cid[16];
            if (J.get(line, "conn", cid, sizeof(cid))) s = ct ? ct->find_conn(cid) : -1;
            else if (cslot >= 0 && ct) s = cslot;
            if (s < 0 || !ct || !ct->slot(s)->has_conn) { this->rpc_error(out, "unknown connection"); return 1; }
            char id[16];
            ct->conn_id(s, id, sizeof(id));
            this->conn_close(ct, s);
            this->runtime_drain();
            J.adds(out, "{\"ok\":true,\"conn_id\":");
            J.quote(out, id);
            J.adds(out, ",\"disconnected\":true}");
            return 1;
        }
        if (strcmp(op, "connections") == 0) {
            char filter_type[64], filter_key[64];
            int has_type = J.get(line, "type", filter_type, sizeof(filter_type));
            int has_key = J.get(line, "key", filter_key, sizeof(filter_key));
            if (!has_key) filter_key[0] = 0;
            J.adds(out, "{\"ok\":true,\"connections\":[");
            int first = 1;
            if (ct) {
                /* list in connection-creation order (c1, c2, ...), independent of
                   which socket slot the OS accepted first */
                int idx[MAX_CLIENTS];
                int nmatch = 0;
                for (int s = 0; s < MAX_CLIENTS; s++) {
                    Conn *c = ct->slot(s);
                    if (!c->active || !c->has_conn) continue;
                    if (c->actor < 0 || c->actor >= this->nactors) continue;
                    Actor *a = &this->actors[c->actor];
                    const char *t = this->defs[a->def].name;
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
                    if (c->actor < 0 || c->actor >= this->nactors) continue;
                    Actor *a = &this->actors[c->actor];
                    const char *t = this->defs[a->def].name;
                    if (!first) J.addc(out, ',');
                    first = 0;
                    J.adds(out, "{\"conn_id\":");
                    J.quote(out, c->id);
                    J.adds(out, ",\"actor\":");
                    J.quote(out, a->name);
                    J.adds(out, ",\"type\":");
                    J.quote(out, t);
                    J.adds(out, ",\"key\":");
                    J.quote(out, a->key);
                    J.adds(out, ",\"params\":");
                    c->params_json(out);
                    J.adds(out, ",\"vars\":");
                    c->vars_json(out);
                    J.addc(out, '}');
                }
            }
            J.adds(out, "]}");
            return 1;
        }
        if (strcmp(op, "kv.set") == 0 || strcmp(op, "kv.get") == 0 || strcmp(op, "kv.del") == 0 ||
            strcmp(op, "kv.list") == 0) {
            int ai = -1;
            char type[64], key[64], err[256];
            int r = this->request_actor(line, 1, &ai, type, key, sizeof(type), sizeof(key), err, sizeof(err));
            if (r <= 0) { this->rpc_error(out, err); return 1; }
            Actor *a = &this->actors[ai];
            a->wake();
            char k[64], v[VAL_LEN];
            if (strcmp(op, "kv.list") == 0) {
                J.adds(out, "{\"ok\":true,\"actor\":");
                J.quote(out, a->name);
                J.adds(out, ",\"kv\":");
                a->kv_json(out);
                J.adds(out, "}");
                return 1;
            }
            if (!J.get(line, "k", k, sizeof(k))) { this->rpc_error(out, "missing 'k'"); return 1; }
            if (strcmp(op, "kv.get") == 0) {
                int found = a->kv_index(k) >= 0;
                a->kv_find(k, v, sizeof(v));
                J.adds(out, "{\"ok\":true,\"actor\":");
                J.quote(out, a->name);
                J.adds(out, ",\"k\":");
                J.quote(out, k);
                J.adds(out, ",\"value\":");
                J.number_or_string(out, v);
                J.adds(out, ",\"found\":");
                J.adds(out, found ? "true" : "false");
                J.adds(out, "}");
                return 1;
            }
            if (strcmp(op, "kv.del") == 0) {
                a->kv_del(k);
                J.adds(out, "{\"ok\":true,\"actor\":");
                J.quote(out, a->name);
                J.adds(out, ",\"k\":");
                J.quote(out, k);
                J.adds(out, ",\"deleted\":true}");
                return 1;
            }
            if (!J.get(line, "v", v, sizeof(v))) v[0] = 0;
            a->kv_set(k, v);
            J.adds(out, "{\"ok\":true,\"actor\":");
            J.quote(out, a->name);
            J.adds(out, ",\"k\":");
            J.quote(out, k);
            J.adds(out, ",\"value\":");
            J.number_or_string(out, v);
            J.adds(out, "}");
            return 1;
        }
        if (strcmp(op, "schedule") == 0) {
            int ai = -1;
            char type[64], key[64], err[256];
            int r = this->request_actor(line, 1, &ai, type, key, sizeof(type), sizeof(key), err, sizeof(err));
            if (r <= 0) { this->rpc_error(out, err); return 1; }
            Actor *a = &this->actors[ai];
            char dly[32], action[64], arg[VAL_LEN];
            if (!J.get(line, "delay_ms", dly, sizeof(dly))) { this->rpc_error(out, "missing 'delay_ms'"); return 1; }
            if (!J.get(line, "action", action, sizeof(action))) { this->rpc_error(out, "missing 'action'"); return 1; }
            if (!J.get(line, "arg", arg, sizeof(arg))) arg[0] = 0;
            ActorDef *def = &this->defs[a->def];
            int known = 0;
            for (int i = 0; i < def->nhandlers; i++)
                if (def->handlers[i].handles(action)) known = 1;
            if (!known) { this->rpc_error(out, "unknown action"); return 1; }
            long id = a->sched_add(atol(dly), action, arg);
            if (id < 0) { this->rpc_error(out, "schedule table full"); return 1; }
            J.adds(out, "{\"ok\":true,\"actor\":");
            J.quote(out, a->name);
            J.adds(out, ",\"id\":");
            J.addint(out, id);
            J.adds(out, ",\"pending\":");
            J.addint(out, a->nsched);
            J.adds(out, "}");
            return 1;
        }
        this->rpc_error(out, "unknown op");
        return 1;

    }
    int runtime_boot(const char *data, char *err, size_t errcap) {
        if (data) U.copy_str(this->data_dir, sizeof(this->data_dir), data);
        else snprintf(this->data_dir, sizeof(this->data_dir), "rivet-data");
        U.mkdir_p(this->data_dir);
        /* default: one instance per declared actor type (empty key) */
        for (int i = 0; i < this->ndefs; i++) {
            if (this->actor_start(i, "", this->defs[i].name, err, errcap) < 0) return 0;
        }
        /* keyed / spawned instances are remembered in <data>/instances.txt */
        char reg[512];
        snprintf(reg, sizeof(reg), "%s/instances.txt", this->data_dir);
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
                    U.copy_str(tname, sizeof(tname), U.trim(rline));
                    char *kpart = tab1 + 1;
                    char *tab2 = strchr(kpart, '\t');
                    if (tab2) *tab2 = 0;
                    U.copy_str(kname, sizeof(kname), kpart);
                    if (tab2) U.copy_str(iname, sizeof(iname), U.trim(tab2 + 1));
                } else {
                    if (sscanf(rline, "%63s %95s", tname, iname) != 2) continue;
                }
                char derived[96];
                this->instance_name(tname, kname, derived, sizeof(derived));
                const char *use = iname[0] ? iname : derived;
                int di = this->find_def(tname);
                if (di >= 0 && this->find_actor(use) < 0) {
                    if (this->actor_start(di, kname, use, err, errcap) < 0)
                        fprintf(stderr, "rivet: cannot restore instance %s: %s\n", use, err);
                }
            }
            fclose(rf);
        }
        return 1;

    }
    int cmd_run(int argc, char **argv) {
        const char *script = nullptr;
        int port = 7800;
        const char *host = "127.0.0.1";
        const char *data = nullptr;
        for (int i = 0; i < argc; i++) {
            if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
            else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) host = argv[++i];
            else if (strcmp(argv[i], "--data") == 0 && i + 1 < argc) data = argv[++i];
            else if (strcmp(argv[i], "--verbose") == 0) this->verbose = 1;
            else if (!script) script = argv[i];
            else { fprintf(stderr, "rivet: unexpected argument '%s'\n", argv[i]); return 2; }
        }
        if (!script) { this->usage(); return 2; }
        char err[512];
        if (!this->parse_script(script, err, sizeof(err))) {
            fprintf(stderr, "rivet: script error: %s\n", err);
            return 1;
        }
        this->conns = &g_ct;
        g_ct.init();
        if (!this->runtime_boot(data, err, sizeof(err))) {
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

        printf("rivet-actors listening on %s:%d  data=%s  actors=%d\n", host, port, this->data_dir, this->nactors);
        fflush(stdout);

        struct pollfd fds[MAX_CLIENTS + 1];
        int order[MAX_CLIENTS];

        while (!g_stop) {
            long now = U.now_ms();
            long wait = 1000;
            long wnow = U.wall_ms();
            for (int i = 0; i < this->nactors; i++) {
                Actor *a = &this->actors[i];
                ActorDef *def = &this->defs[a->def];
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
                    this->conn_close(&g_ct, s);
                    this->runtime_drain();
                    this->flush_events(&g_ct, nullptr);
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
                    this->handle_rpc(&g_ct, s, c->buf, &out, &stop);
                    J.addc(&out, '\n');
                    if (c->active) U.send_all(c->fd, out.c_str(), J.len(&out));
                    out.drop();
                    this->flush_events(&g_ct, nullptr);
                    int rest = c->len - (int)(nl - c->buf) - 1;
                    memmove(c->buf, nl + 1, (size_t)rest + 1);
                    c->len = rest;
                    if (stop) { g_stop = 1; break; }
                }
            }

            /* timers, durable schedules, sleep wake-ups */
            now = U.now_ms();
            int fired = 0;
            for (int i = 0; i < this->nactors; i++) {
                Actor *a = &this->actors[i];
                ActorDef *def = &this->defs[a->def];
                for (int t = 0; t < def->ntimers; t++) {
                    if (now >= a->next_timer[t]) {
                        this->actor_enqueue(i, def->timers[t].msg, "");
                        a->next_timer[t] = now + def->timers[t].interval_ms;
                        fired++;
                    }
                }
            }
            if (fired) this->runtime_drain();
            this->runtime_fire_schedules();
            if (this->npevents > 0) this->flush_events(&g_ct, nullptr);
        }

        for (int s = 0; s < MAX_CLIENTS; s++) {
            Conn *c = g_ct.slot(s);
            if (!c->active) continue;
            this->conn_close(&g_ct, s);
            close(c->fd);
            g_ct.free_slot(s);
        }
        close(lfd);
        for (int i = 0; i < this->nactors; i++) if (this->actors[i].log_fd >= 0) close(this->actors[i].log_fd);
        printf("rivet-actors stopped (%ld messages processed)\n", this->total_messages);
        return 0;

    }
    int cmd_mock(int argc, char **argv) {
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
        if (!script) { this->usage(); return 2; }
        if (!call) { this->usage(); return 2; }
        /* split <type>[:<key>].<action> (also accepts <type>[<key>].<action>) */
        char spec[128], action[64];
        const char *dot = strrchr(call, '.');
        if (!dot || dot == call) { fprintf(stderr, "rivet: mock expects <type>[:<key>].<action>\n"); return 2; }
        int sn = (int)(dot - call);
        if (sn > 127) sn = 127;
        memcpy(spec, call, (size_t)sn);
        spec[sn] = 0;
        U.copy_str(action, sizeof(action), dot + 1);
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
            U.copy_str(key, sizeof(key), colon + 1);
        } else {
            U.copy_str(type, sizeof(type), spec);
            key[0] = 0;
        }

        char err[512];
        if (!this->parse_script(script, err, sizeof(err))) {
            fprintf(stderr, "rivet: script error: %s\n", err);
            return 1;
        }
        this->conns = &g_ct;
        g_ct.init();
        if (data) {
            if (!this->runtime_boot(data, err, sizeof(err))) {
                fprintf(stderr, "rivet: %s\n", err);
                return 1;
            }
        } else {
            /* in-memory actors: no log files, fresh state */
            for (int i = 0; i < this->ndefs; i++)
                this->actor_start(i, "", this->defs[i].name, err, sizeof(err));
        }

        string<arena> req = "";
        J.adds(&req, "{\"op\":\"call\",\"type\":");
        J.quote(&req, type);
        J.adds(&req, ",\"key\":");
        J.quote(&req, key);
        J.adds(&req, ",\"action\":");
        J.quote(&req, action);
        J.adds(&req, ",\"args\":[");
        for (int i = 0; i < npos; i++) {
            if (i) J.addc(&req, ',');
            J.quote(&req, pos[i]);
        }
        J.adds(&req, "]}");

        string<arena> out = "";
        int stop = 0;
        this->handle_rpc(&g_ct, -1, (char *)req.c_str(), &out, &stop);
        string<arena> ev = "";
        this->flush_events(nullptr, &ev);
        int ok = strstr(out.c_str(), "\"ok\":true") != nullptr;
        /* splice the captured broadcast events into the reply */
        size_t n = J.len(&out);
        if (n > 0 && out.c_str()[n - 1] == '}') {
            printf("%.*s,\"events\":[%s]}\n", (int)(n - 1), out.c_str(), ev.c_str());
        } else {
            printf("%s\n", out.c_str());
        }
        for (int i = 0; i < this->nactors; i++) if (this->actors[i].log_fd >= 0) close(this->actors[i].log_fd);
        out.drop();
        ev.drop();
        req.drop();
        return ok ? 0 : 1;

    }
    int cmd_check(const char *script) {
        char err[512];
        if (!this->parse_script(script, err, sizeof(err))) {
            fprintf(stderr, "rivet: script error: %s\n", err);
            return 1;
        }
        for (int i = 0; i < this->ndefs; i++) {
            ActorDef *d = &this->defs[i];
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
                for (int k = 0; k < hd->nactions; k++) hd->actions[k].print();
                printf("\n");
            }
            for (int t = 0; t < d->ntimers; t++)
                printf("  timer \"%s\" every %d ms\n", d->timers[t].msg, d->timers[t].interval_ms);
        }
        return 0;

    }
};

static Runtime g_rt;

/* CLI: RPC client and command dispatch */
class Cli {
    Cli(void) { }

    int client_connect(int port) {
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
    int client_call(int port, const char *request) {
        int fd = this->client_connect(port);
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
    int run(int argc, char **argv) {
        if (argc < 2) { g_rt.usage(); return 2; }
        g_rt.init();
        Runtime *rt = &g_rt;
        const char *cmd = argv[1];
        if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "help") == 0) { g_rt.usage(); return 0; }
        if (strcmp(cmd, "--version") == 0) { printf("rivet-actors 0.2.0\n"); return 0; }
        if (strcmp(cmd, "run") == 0) return rt->cmd_run(argc - 2, argv + 2);
        if (strcmp(cmd, "mock") == 0) return rt->cmd_mock(argc - 2, argv + 2);
        if (strcmp(cmd, "check") == 0) {
            if (argc < 3) { g_rt.usage(); return 2; }
            return rt->cmd_check(argv[2]);
        }
        if (strcmp(cmd, "call") == 0) {
            if (argc < 5) { g_rt.usage(); return 2; }
            char type[64], key[64];
            const char *addr = argv[3];
            const char *colon = strchr(addr, ':');
            if (colon) {
                int tn = (int)(colon - addr);
                if (tn > 63) tn = 63;
                memcpy(type, addr, (size_t)tn);
                type[tn] = 0;
                U.copy_str(key, sizeof(key), colon + 1);
            } else {
                U.copy_str(type, sizeof(type), addr);
                key[0] = 0;
            }
            string<arena> s = "";
            J.adds(&s, "{\"op\":\"call\",\"type\":");
            J.quote(&s, type);
            J.adds(&s, ",\"key\":");
            J.quote(&s, key);
            J.adds(&s, ",\"action\":");
            J.quote(&s, argv[4]);
            J.adds(&s, ",\"args\":[");
            for (int i = 5; i < argc; i++) {
                if (i > 5) J.addc(&s, ',');
                J.quote(&s, argv[i]);
            }
            J.adds(&s, "]}\n");
            int rc = this->client_call(atoi(argv[2]), s.c_str());
            s.drop();
            return rc;
        }
        if (strcmp(cmd, "send") == 0) {
            if (argc < 5) { g_rt.usage(); return 2; }
            string<arena> s = "";
            J.adds(&s, "{\"op\":\"send\",\"actor\":\"");
            J.escape(&s, argv[3]);
            J.adds(&s, "\",\"msg\":\"");
            J.escape(&s, argv[4]);
            J.adds(&s, "\",\"arg\":\"");
            if (argc > 5) J.escape(&s, argv[5]);
            J.adds(&s, "\"}\n");
            int rc = this->client_call(atoi(argv[2]), s.c_str());
            s.drop();
            return rc;
        }
        if (strcmp(cmd, "get") == 0) {
            if (argc < 4) { g_rt.usage(); return 2; }
            string<arena> s = "";
            J.adds(&s, "{\"op\":\"get\",\"actor\":\"");
            J.escape(&s, argv[3]);
            J.adds(&s, "\"}\n");
            int rc = this->client_call(atoi(argv[2]), s.c_str());
            s.drop();
            return rc;
        }
        if (strcmp(cmd, "list") == 0) {
            if (argc < 3) { g_rt.usage(); return 2; }
            return this->client_call(atoi(argv[2]), "{\"op\":\"list\"}\n");
        }
        if (strcmp(cmd, "stats") == 0) {
            if (argc < 3) { g_rt.usage(); return 2; }
            return this->client_call(atoi(argv[2]), "{\"op\":\"stats\"}\n");
        }
        if (strcmp(cmd, "stop") == 0) {
            if (argc < 3) { g_rt.usage(); return 2; }
            return this->client_call(atoi(argv[2]), "{\"op\":\"stop\"}\n");
        }
        if (strcmp(cmd, "spawn") == 0) {
            if (argc < 5) { g_rt.usage(); return 2; }
            string<arena> s = "";
            J.adds(&s, "{\"op\":\"spawn\",\"actor\":\"");
            J.escape(&s, argv[3]);
            J.adds(&s, "\",\"name\":\"");
            J.escape(&s, argv[4]);
            J.adds(&s, "\"}\n");
            int rc = this->client_call(atoi(argv[2]), s.c_str());
            s.drop();
            return rc;
        }
        fprintf(stderr, "rivet: unknown command '%s'\n", cmd);
        g_rt.usage();
        return 2;

    }
};

/* ------------------------------------------------------------------ */
/* entry point                                                         */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv) {
    Cli cli = Cli();
    return cli.run(argc, argv);
}
