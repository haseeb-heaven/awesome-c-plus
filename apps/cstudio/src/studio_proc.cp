/* cstudio process layer: build/test runner, pty terminal, LSP client/server, LLDB debugger.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <poll.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <dirent.h>
#ifdef __APPLE__
#include <util.h>
#else
#include <pty.h>
#endif
#include "cplus/cplus.h"
#include "studio.h"

char g_csa_self[CSA_MAX_PATH] = "cstudio";

/* ================= child process with captured output ================= */

int studio_proc_start(StudioProc *p, const char *dir, const char *cmd) {
    if (p == NULL || cmd == NULL) return 0;
    memset(p, 0, sizeof(StudioProc));
    p->fd = -1;
    p->exit_code = -1;
    int fds[2];
    if (pipe(fds) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return 0;
    }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        close(fds[1]);
        if (dir != NULL && dir[0] != '\0') {
            if (chdir(dir) != 0) _exit(126);
        }
        execl("/bin/bash", "bash", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    int flags = fcntl(fds[0], F_GETFL, 0);
    if (flags >= 0) fcntl(fds[0], F_SETFL, flags | O_NONBLOCK);
    p->pid = (int)pid;
    p->fd = fds[0];
    p->active = 1;
    p->done = 0;
    p->out[0] = '\0';
    p->out_len = 0;
    return 1;
}

int studio_proc_update(StudioProc *p) {
    if (p == NULL || !p->active) return 0;
    if (p->fd >= 0) {
        for (int guard = 0; guard < 64; guard++) {
            int room = CSA_PROC_CAP - 1 - p->out_len;
            if (room <= 0) break;
            ssize_t got = read(p->fd, p->out + p->out_len, (size_t)room);
            if (got > 0) {
                p->out_len += (int)got;
                p->out[p->out_len] = '\0';
                continue;
            }
            if (got == 0) {
                close(p->fd);
                p->fd = -1;
                break;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            close(p->fd);
            p->fd = -1;
            break;
        }
    }
    int status = 0;
    pid_t r = waitpid((pid_t)p->pid, &status, WNOHANG);
    if (r == (pid_t)p->pid) {
        p->exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        p->done = 1;
        p->active = 0;
    } else if (p->fd < 0 && r < 0) {
        p->done = 1;
        p->active = 0;
    }
    return p->done;
}

void studio_proc_kill(StudioProc *p) {
    if (p == NULL || !p->active) return;
    kill((pid_t)p->pid, SIGTERM);
    if (p->fd >= 0) {
        close(p->fd);
        p->fd = -1;
    }
    int status = 0;
    waitpid((pid_t)p->pid, &status, WNOHANG);
    p->active = 0;
    p->done = 1;
    if (p->exit_code < 0) p->exit_code = 143;
}

int studio_run_capture(const char *dir, const char *cmd, char *out, int out_cap, int *exit_code, int timeout_ms) {
    if (out != NULL && out_cap > 0) out[0] = '\0';
    if (exit_code != NULL) *exit_code = -1;
    char full[2048];
    if (dir != NULL && dir[0] != '\0') snprintf(full, sizeof full, "cd '%s' && %s", dir, cmd);
    else snprintf(full, sizeof full, "%s", cmd);
    StudioProc p;
    if (!studio_proc_start(&p, NULL, full)) return 0;
    long long deadline = studio_now_ms() + (long long)timeout_ms;
    while (!p.done) {
        studio_proc_update(&p);
        if (p.done) break;
        if (studio_now_ms() > deadline) {
            studio_proc_kill(&p);
            break;
        }
        struct pollfd pf;
        pf.fd = p.fd;
        pf.events = POLLIN;
        pf.revents = 0;
        if (p.fd >= 0) poll(&pf, 1, 20);
        else usleep(10000);
    }
    if (out != NULL && out_cap > 0) snprintf(out, (size_t)out_cap, "%s", p.out);
    if (exit_code != NULL) *exit_code = p.exit_code;
    return 1;
}

/* ================= pty terminal ================= */

int studio_pty_start(StudioPty *p, const char *dir, const char *cmd, int cols, int rows) {
    if (p == NULL) return 0;
    memset(p, 0, sizeof(StudioPty));
    p->fd = -1;
    p->exit_code = -1;
    struct winsize ws;
    memset(&ws, 0, sizeof ws);
    ws.ws_col = (unsigned short)cols;
    ws.ws_row = (unsigned short)rows;
    int master = -1;
    pid_t pid = forkpty(&master, NULL, NULL, &ws);
    if (pid < 0) return 0;
    if (pid == 0) {
        if (dir != NULL && dir[0] != '\0') {
            if (chdir(dir) != 0) _exit(126);
        }
        setenv("TERM", "xterm-256color", 1);
        execl("/bin/bash", "bash", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    int flags = fcntl(master, F_GETFL, 0);
    if (flags >= 0) fcntl(master, F_SETFL, flags | O_NONBLOCK);
    p->pid = (int)pid;
    p->fd = master;
    p->active = 1;
    p->done = 0;
    p->out[0] = '\0';
    p->out_len = 0;
    return 1;
}

int studio_pty_update(StudioPty *p) {
    if (p == NULL || p->done) return 0;
    if (p->fd >= 0) {
        for (int guard = 0; guard < 64; guard++) {
            int room = CSA_PROC_CAP - 1 - p->out_len;
            if (room <= 0) break;
            ssize_t got = read(p->fd, p->out + p->out_len, (size_t)room);
            if (got > 0) {
                p->out_len += (int)got;
                p->out[p->out_len] = '\0';
                continue;
            }
            if (got == 0) {
                close(p->fd);
                p->fd = -1;
                break;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EIO || errno == EBADF) {
                close(p->fd);
                p->fd = -1;
                break;
            }
            if (errno == EINTR) continue;
            close(p->fd);
            p->fd = -1;
            break;
        }
    }
    int status = 0;
    pid_t r = waitpid((pid_t)p->pid, &status, WNOHANG);
    if (r == (pid_t)p->pid) {
        p->exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        p->done = 1;
        p->active = 0;
    }
    return p->done;
}

void studio_pty_write(StudioPty *p, const char *data, int len) {
    if (p == NULL || p->fd < 0 || data == NULL || len <= 0) return;
    ssize_t w = write(p->fd, data, (size_t)len);
    (void)w;
}

void studio_pty_resize(StudioPty *p, int cols, int rows) {
    if (p == NULL || p->fd < 0) return;
    struct winsize ws;
    memset(&ws, 0, sizeof ws);
    ws.ws_col = (unsigned short)cols;
    ws.ws_row = (unsigned short)rows;
    ioctl(p->fd, TIOCSWINSZ, &ws);
}

void studio_pty_close(StudioPty *p) {
    if (p == NULL) return;
    if (p->pid > 0 && !p->done) {
        kill((pid_t)p->pid, SIGHUP);
        int status = 0;
        waitpid((pid_t)p->pid, &status, WNOHANG);
    }
    if (p->fd >= 0) {
        close(p->fd);
        p->fd = -1;
    }
    p->active = 0;
    p->done = 1;
}

/* ================= LSP framing (client + shared) ================= */

int studio_lsp_send(StudioLspClient *c, const char *body) {
    if (c == NULL || c->wfd < 0 || body == NULL) return 0;
    char hdr[64];
    int blen = (int)strlen(body);
    int hl = snprintf(hdr, sizeof hdr, "Content-Length: %d\r\n\r\n", blen);
    if (write(c->wfd, hdr, (size_t)hl) != hl) return 0;
    int done = 0;
    while (done < blen) {
        ssize_t w = write(c->wfd, body + done, (size_t)(blen - done));
        if (w <= 0) return 0;
        done += (int)w;
    }
    return 1;
}

int studio_lsp_send_request(StudioLspClient *c, const char *method, const char *params, int *out_id) {
    if (c == NULL || method == NULL) return 0;
    c->next_id++;
    if (out_id != NULL) *out_id = c->next_id;
    char body[65536];
    if (params != NULL && params[0] != '\0') {
        snprintf(body, sizeof body, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":\"%s\",\"params\":%s}", c->next_id, method, params);
    } else {
        snprintf(body, sizeof body, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":\"%s\",\"params\":{}}", c->next_id, method);
    }
    studio_lsp_send(c, body);
    return c->next_id;
}

int studio_lsp_spawn(StudioLspClient *c, const char *dir, const char *cmd) {
    if (c == NULL || cmd == NULL) return 0;
    memset(c, 0, sizeof(StudioLspClient));
    c->wfd = -1;
    c->rfd = -1;
    int to_child[2];
    int from_child[2];
    if (pipe(to_child) != 0) return 0;
    if (pipe(from_child) != 0) {
        close(to_child[0]);
        close(to_child[1]);
        return 0;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(to_child[0]);
        close(to_child[1]);
        close(from_child[0]);
        close(from_child[1]);
        return 0;
    }
    if (pid == 0) {
        dup2(to_child[0], 0);
        dup2(from_child[1], 1);
        close(to_child[0]);
        close(to_child[1]);
        close(from_child[0]);
        close(from_child[1]);
        if (dir != NULL && dir[0] != '\0') {
            if (chdir(dir) != 0) _exit(126);
        }
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    close(to_child[0]);
    close(from_child[1]);
    c->pid = (int)pid;
    c->wfd = to_child[1];
    c->rfd = from_child[0];
    c->active = 1;
    c->buf[0] = '\0';
    c->buf_len = 0;
    return 1;
}

/* reads one complete LSP message body into out; 1 = message, 0 = timeout, -1 = eof */
int studio_lsp_read(StudioLspClient *c, char *out, int out_cap, int timeout_ms) {
    if (c == NULL || c->rfd < 0 || out == NULL) return -1;
    long long deadline = studio_now_ms() + (long long)timeout_ms;
    for (;;) {
        /* look for a complete frame in c->buf */
        char *hdr_end = NULL;
        for (int i = 0; i + 3 < c->buf_len; i++) {
            if (c->buf[i] == '\r' && c->buf[i + 1] == '\n' && c->buf[i + 2] == '\r' && c->buf[i + 3] == '\n') {
                hdr_end = c->buf + i;
                break;
            }
        }
        if (hdr_end != NULL) {
            int clen = -1;
            char *cl = strstr(c->buf, "Content-Length:");
            if (cl != NULL && cl < hdr_end) clen = atoi(cl + 15);
            if (clen < 0) {
                /* malformed frame: drop the header */
                int drop = (int)(hdr_end - c->buf) + 4;
                memmove(c->buf, c->buf + drop, (size_t)(c->buf_len - drop));
                c->buf_len -= drop;
                c->buf[c->buf_len] = '\0';
                continue;
            }
            int body_off = (int)(hdr_end - c->buf) + 4;
            if (c->buf_len - body_off >= clen) {
                int take = clen < out_cap - 1 ? clen : out_cap - 1;
                memcpy(out, c->buf + body_off, (size_t)take);
                out[take] = '\0';
                int total = body_off + clen;
                memmove(c->buf, c->buf + total, (size_t)(c->buf_len - total));
                c->buf_len -= total;
                c->buf[c->buf_len] = '\0';
                return 1;
            }
        }
        long long remain = deadline - studio_now_ms();
        struct pollfd pf;
        pf.fd = c->rfd;
        pf.events = POLLIN;
        pf.revents = 0;
        int wait_ms = remain > 50 ? 50 : (remain > 0 ? (int)remain : 0);
        int pr = poll(&pf, 1, wait_ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (pr == 0) {
            if (studio_now_ms() >= deadline) return 0;
            continue;
        }
        int room = (int)sizeof(c->buf) - 1 - c->buf_len;
        if (room <= 0) return -1;
        ssize_t got = read(c->rfd, c->buf + c->buf_len, (size_t)room);
        if (got > 0) {
            c->buf_len += (int)got;
            c->buf[c->buf_len] = '\0';
            continue;
        }
        if (got == 0) return -1;
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
        return -1;
    }
}

void studio_lsp_close(StudioLspClient *c) {
    if (c == NULL) return;
    if (c->wfd >= 0) {
        close(c->wfd);
        c->wfd = -1;
    }
    if (c->rfd >= 0) {
        close(c->rfd);
        c->rfd = -1;
    }
    if (c->pid > 0) {
        kill((pid_t)c->pid, SIGTERM);
        int status = 0;
        waitpid((pid_t)c->pid, &status, WNOHANG);
        c->pid = 0;
    }
    c->active = 0;
}

/* ================= LSP server (C+ language server) ================= */

typedef struct {
    char uri[768];
    char path[CSA_MAX_PATH];
    char *text;
    int len;
    int used;
} LspDoc;

static LspDoc g_lsp_docs[8];

static LspDoc *lsp_doc_find(const char *uri) {
    if (uri == NULL) return NULL;
    for (int i = 0; i < 8; i++) {
        if (g_lsp_docs[i].used && strcmp(g_lsp_docs[i].uri, uri) == 0) return &g_lsp_docs[i];
    }
    return NULL;
}

static void lsp_uri_to_path(const char *uri, char *out, int out_cap) {
    if (out == NULL || out_cap <= 0) return;
    out[0] = '\0';
    if (uri == NULL) return;
    const char *p = uri;
    if (strncmp(p, "file://", 7) == 0) p += 7;
    while (*p == '/') p++;
    snprintf(out, (size_t)out_cap, "/%s", p);
}

static LspDoc *lsp_doc_set(const char *uri, const char *text, int len) {
    if (uri == NULL || text == NULL) return NULL;
    LspDoc *d = lsp_doc_find(uri);
    if (d == NULL) {
        for (int i = 0; i < 8; i++) {
            if (!g_lsp_docs[i].used) {
                d = &g_lsp_docs[i];
                break;
            }
        }
    }
    if (d == NULL) return NULL;
    if (d->used && strcmp(d->uri, uri) != 0) {
        free(d->text);
        memset(d, 0, sizeof(LspDoc));
    }
    CPLUS_NULLABLE char *copy = (CPLUS_NULLABLE char *)malloc((size_t)len + 1);
    if (copy == NULL) return NULL;
    if (len > 0) memcpy(copy, text, (size_t)len);
    copy[len] = '\0';
    if (d->text != NULL) free(d->text);
    d->text = copy;
    d->len = len;
    d->used = 1;
    snprintf(d->uri, sizeof d->uri, "%s", uri);
    lsp_uri_to_path(uri, d->path, (int)sizeof d->path);
    return d;
}

static void lsp_write_raw(const char *body) {
    char hdr[64];
    int blen = (int)strlen(body);
    int hl = snprintf(hdr, sizeof hdr, "Content-Length: %d\r\n\r\n", blen);
    ssize_t w1 = write(1, hdr, (size_t)hl);
    ssize_t w2 = write(1, body, (size_t)blen);
    (void)w1;
    (void)w2;
}

static void lsp_send_diagnostics(LspDoc *d) {
    if (d == NULL) return;
    StudioDiag diags[64];
    char raw[CSA_PROC_CAP];
    int n = 0;
    if (d->path[0] != '\0') {
        const char *cplus = studio_cplus();
        char dir[CSA_MAX_PATH];
        snprintf(dir, sizeof dir, "%s", d->path);
        char *slash = strrchr(dir, '/');
        if (slash != NULL) *slash = '\0';
        else snprintf(dir, sizeof dir, "/tmp");
        /* check the in-memory buffer: write it beside the real file so relative
         * #includes resolve, then remove the temp file */
        char tmp_path[CSA_MAX_PATH];
        snprintf(tmp_path, sizeof tmp_path, "%s/.cstudio_lsp_%d.cp", dir, (int)getpid());
        FILE *tf = fopen(tmp_path, "wb");
        if (tf != NULL) {
            if (d->len > 0) {
                size_t wrote = fwrite(d->text, 1, (size_t)d->len, tf);
                (void)wrote;
            }
            fclose(tf);
            StudioProc p;
            char full[1600];
            snprintf(full, sizeof full, "cd '%s' && '%s' check '%s' --default --no-werror 2>&1", dir, cplus, tmp_path);
            raw[0] = '\0';
            if (studio_proc_start(&p, NULL, full)) {
                long long deadline = studio_now_ms() + 30000;
                while (!p.done && studio_now_ms() < deadline) {
                    studio_proc_update(&p);
                    if (p.done) break;
                    usleep(5000);
                }
                if (!p.done) studio_proc_kill(&p);
                snprintf(raw, sizeof raw, "%s", p.out);
            }
            n = studio_parse_diagnostics(raw, dir, diags, 64);
            unlink(tmp_path);
        }
    }
    char *body = (char *)malloc(CSASTUDIO_DIAG_CAP);
    if (body == NULL) return;
    int o = 0;
    o += snprintf(body + o, CSASTUDIO_DIAG_CAP - (size_t)o,
                  "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":\"%s\",\"diagnostics\":[",
                  d->uri);
    for (int i = 0; i < n && o < CSASTUDIO_DIAG_CAP - 600; i++) {
        char em[1024];
        studio_json_escape(diags[i].message, em, (int)sizeof em);
        int l = diags[i].line > 0 ? diags[i].line - 1 : 0;
        int c = diags[i].col > 0 ? diags[i].col - 1 : 0;
        int sev = diags[i].severity == 1 ? 1 : (diags[i].severity == 2 ? 2 : 3);
        o += snprintf(body + o, CSASTUDIO_DIAG_CAP - (size_t)o,
                      "%s{\"range\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}},\"severity\":%d,\"source\":\"c+\",\"message\":\"%s\"}",
                      i > 0 ? "," : "", l, c, l, c + 1, sev, em);
    }
    o += snprintf(body + o, CSASTUDIO_DIAG_CAP - (size_t)o, "]}}");
    lsp_write_raw(body);
    free(body);
}

static void lsp_respond_raw(const char *id_raw, const char *result_json) {
    char body[CSASTUDIO_RESP_CAP];
    snprintf(body, sizeof body, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":%s}", id_raw, result_json);
    lsp_write_raw(body);
}

static void lsp_symbol_range(int line, int col, char *out, int cap) {
    int l = line > 0 ? line - 1 : 0;
    int c = col > 0 ? col - 1 : 0;
    snprintf(out, (size_t)cap, "{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}}", l, c, l, c + 1);
}

static void lsp_handle_document_symbol(LspDoc *d, const char *id_raw) {
    if (d == NULL) {
        lsp_respond_raw(id_raw, "[]");
        return;
    }
    static StudioSymbol syms[CSA_MAX_SYMBOLS];
    int n = studio_symbols(d->text, d->len, syms, CSA_MAX_SYMBOLS);
    char *body = (char *)malloc(CSASTUDIO_RESP_CAP);
    if (body == NULL) return;
    int o = snprintf(body, CSASTUDIO_RESP_CAP, "[");
    for (int i = 0; i < n && o < CSASTUDIO_RESP_CAP - 1024; i++) {
        char en[256];
        char es[512];
        studio_json_escape(syms[i].name, en, (int)sizeof en);
        studio_json_escape(syms[i].signature, es, (int)sizeof es);
        int kind = 12;
        if (syms[i].kind == 1) kind = 23;
        else if (syms[i].kind == 2) kind = 10;
        else if (syms[i].kind == 3) kind = 14;
        else if (syms[i].kind == 4) kind = 26;
        char rng[160];
        lsp_symbol_range(syms[i].line, syms[i].col, rng, (int)sizeof rng);
        o += snprintf(body + o, CSASTUDIO_RESP_CAP - (size_t)o,
                      "%s{\"name\":\"%s\",\"detail\":\"%s\",\"kind\":%d,\"range\":%s,\"selectionRange\":%s}",
                      i > 0 ? "," : "", en, es, kind, rng, rng);
    }
    snprintf(body + o, CSASTUDIO_RESP_CAP - (size_t)o, "]");
    lsp_respond_raw(id_raw, body);
    free(body);
}

static StudioSymbol *lsp_symbol_at(StudioSymbol *syms, int n, int line0, int col0) {
    for (int i = 0; i < n; i++) {
        if (syms[i].line == line0 + 1) {
            int c = syms[i].col - 1;
            int nlen = (int)strlen(syms[i].name);
            if (col0 >= c && col0 <= c + nlen) return &syms[i];
        }
    }
    for (int i = 0; i < n; i++) {
        if (syms[i].line == line0 + 1) return &syms[i];
    }
    return NULL;
}

static void lsp_handle_hover(LspDoc *d, const char *params, const char *id_raw) {
    if (d == NULL) {
        lsp_respond_raw(id_raw, "null");
        return;
    }
    int line = 0;
    int chr = 0;
    studio_json_get_int(params, "line", &line);
    studio_json_get_int(params, "character", &chr);
    static StudioSymbol syms[CSA_MAX_SYMBOLS];
    int n = studio_symbols(d->text, d->len, syms, CSA_MAX_SYMBOLS);
    StudioSymbol *s = lsp_symbol_at(syms, n, line, chr);
    if (s == NULL) {
        lsp_respond_raw(id_raw, "null");
        return;
    }
    char md[1024];
    snprintf(md, sizeof md, "```c\\n%s\\n```\\n\\n**%s** `%s` - declared at line %d, column %d",
             s->signature, studio_symbol_kind_name(s->kind), s->name, s->line, s->col);
    char emd[2048];
    studio_json_escape(md, emd, (int)sizeof emd);
    char result[2400];
    char rng[160];
    lsp_symbol_range(s->line, s->col, rng, (int)sizeof rng);
    snprintf(result, sizeof result, "{\"contents\":{\"kind\":\"markdown\",\"value\":\"%s\"},\"range\":%s}", emd, rng);
    lsp_respond_raw(id_raw, result);
}

static int lsp_ident_char(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static void lsp_word_at(const LspDoc *d, int line0, int col0, char *out, int out_cap) {
    if (out == NULL || out_cap <= 0) return;
    out[0] = '\0';
    if (d == NULL || d->text == NULL) return;
    int ln = 0;
    int i = 0;
    while (i < d->len && ln < line0) {
        if (d->text[i] == '\n') ln++;
        i++;
    }
    int start = i;
    while (i < d->len && d->text[i] != '\n') i++;
    int end = i;
    int p = start + col0;
    if (p > end) p = end;
    while (p > start && lsp_ident_char((unsigned char)d->text[p - 1])) p--;
    int q = p;
    while (q < end && lsp_ident_char((unsigned char)d->text[q])) q++;
    int n = q - p;
    if (n <= 0) return;
    if (n > out_cap - 1) n = out_cap - 1;
    memcpy(out, d->text + p, (size_t)n);
    out[n] = '\0';
}

static int lsp_find_decl_in_file(const char *path, const char *name, int *out_line, int *out_col) {
    int got = 0;
    CPLUS_NULLABLE char *slurped = studio_slurp(path, &got);
    if (slurped == NULL) return 0;
    static StudioSymbol syms[CSA_MAX_SYMBOLS];
    int n = studio_symbols(slurped, got, syms, CSA_MAX_SYMBOLS);
    free(slurped);
    for (int i = 0; i < n; i++) {
        if (strcmp(syms[i].name, name) == 0) {
            if (out_line != NULL) *out_line = syms[i].line;
            if (out_col != NULL) *out_col = syms[i].col;
            return 1;
        }
    }
    return 0;
}

static void lsp_handle_definition(LspDoc *d, const char *params, const char *id_raw) {
    if (d == NULL) {
        lsp_respond_raw(id_raw, "null");
        return;
    }
    int line = 0;
    int chr = 0;
    studio_json_get_int(params, "line", &line);
    studio_json_get_int(params, "character", &chr);
    char word[128];
    lsp_word_at(d, line, chr, word, (int)sizeof word);
    if (word[0] == '\0') {
        lsp_respond_raw(id_raw, "null");
        return;
    }
    static StudioSymbol syms[CSA_MAX_SYMBOLS];
    int n = studio_symbols(d->text, d->len, syms, CSA_MAX_SYMBOLS);
    for (int i = 0; i < n; i++) {
        if (strcmp(syms[i].name, word) == 0) {
            char result[1200];
            char rng[160];
            lsp_symbol_range(syms[i].line, syms[i].col, rng, (int)sizeof rng);
            snprintf(result, sizeof result, "{\"uri\":\"%s\",\"range\":%s}", d->uri, rng);
            lsp_respond_raw(id_raw, result);
            return;
        }
    }
    /* look in sibling source files */
    if (d->path[0] != '\0') {
        char dir[CSA_MAX_PATH];
        snprintf(dir, sizeof dir, "%s", d->path);
        char *slash = strrchr(dir, '/');
        if (slash != NULL) *slash = '\0';
        DIR *dp = opendir(dir);
        if (dp != NULL) {
            struct dirent *ent;
            while ((ent = readdir(dp)) != NULL) {
                if (!studio_ends_with(ent->d_name, ".cp") && !studio_ends_with(ent->d_name, ".hp") &&
                    !studio_ends_with(ent->d_name, ".h") && !studio_ends_with(ent->d_name, ".c")) continue;
                char fp[CSA_MAX_PATH];
                studio_join_path(fp, (int)sizeof fp, dir, ent->d_name);
                int dl = 0;
                int dc = 0;
                if (lsp_find_decl_in_file(fp, word, &dl, &dc)) {
                    char result[1600];
                    char rng[160];
                    lsp_symbol_range(dl, dc, rng, (int)sizeof rng);
                    snprintf(result, sizeof result, "{\"uri\":\"file://%s\",\"range\":%s}", fp, rng);
                    lsp_respond_raw(id_raw, result);
                    closedir(dp);
                    return;
                }
            }
            closedir(dp);
        }
    }
    lsp_respond_raw(id_raw, "null");
}

static int lsp_handle_message(char *msg) {
    char method[128];
    method[0] = '\0';
    studio_json_get_string(msg, "method", method, (int)sizeof method);
    char id_raw[64];
    int has_id = studio_json_get_raw(msg, "id", id_raw, (int)sizeof id_raw);
    if (strcmp(method, "initialize") == 0) {
        const char *caps = "{\"capabilities\":{\"textDocumentSync\":1,\"documentSymbolProvider\":true,\"hoverProvider\":true,\"definitionProvider\":true,\"completionProvider\":{\"triggerCharacters\":[\".\",\":\"]}},\"serverInfo\":{\"name\":\"cstudio-lsp\",\"version\":\"" CSA_VERSION "\"}}";
        lsp_respond_raw(has_id ? id_raw : "null", caps);
        return 1;
    }
    if (strcmp(method, "initialized") == 0) return 1;
    if (strcmp(method, "shutdown") == 0) {
        if (has_id) lsp_respond_raw(id_raw, "null");
        return 1;
    }
    if (strcmp(method, "exit") == 0) return 0;
    if (strcmp(method, "textDocument/didOpen") == 0) {
        char uri[768];
        uri[0] = '\0';
        char *td = (char *)malloc(CSASTUDIO_RESP_CAP);
        char *text = (char *)malloc(CSASTUDIO_RESP_CAP);
        if (td != NULL && text != NULL) {
            td[0] = '\0';
            text[0] = '\0';
            if (studio_json_get_raw(msg, "textDocument", td, (int)CSASTUDIO_RESP_CAP)) {
                studio_json_get_string(td, "uri", uri, (int)sizeof uri);
                if (studio_json_get_string(td, "text", text, (int)CSASTUDIO_RESP_CAP)) {
                    LspDoc *d = lsp_doc_set(uri, text, (int)strlen(text));
                    if (d != NULL) lsp_send_diagnostics(d);
                }
            }
        }
        free(td);
        free(text);
        return 1;
    }
    if (strcmp(method, "textDocument/didChange") == 0) {
        char uri[768];
        uri[0] = '\0';
        studio_json_get_string(msg, "uri", uri, (int)sizeof uri);
        char *cc = (char *)malloc(CSASTUDIO_RESP_CAP);
        char *text = (char *)malloc(CSASTUDIO_RESP_CAP);
        if (cc != NULL && text != NULL) {
            cc[0] = '\0';
            text[0] = '\0';
            if (studio_json_get_raw(msg, "contentChanges", cc, (int)CSASTUDIO_RESP_CAP)) {
                if (studio_json_get_string(cc, "text", text, (int)CSASTUDIO_RESP_CAP)) {
                    LspDoc *d = lsp_doc_set(uri, text, (int)strlen(text));
                    if (d != NULL) lsp_send_diagnostics(d);
                }
            }
        }
        free(cc);
        free(text);
        return 1;
    }
    if (strcmp(method, "textDocument/didClose") == 0) {
        char uri[768];
        uri[0] = '\0';
        studio_json_get_string(msg, "uri", uri, (int)sizeof uri);
        LspDoc *d = lsp_doc_find(uri);
        if (d != NULL) {
            d->used = 0;
            free(d->text);
            d->text = NULL;
        }
        return 1;
    }
    if (strcmp(method, "textDocument/documentSymbol") == 0) {
        char uri[768];
        uri[0] = '\0';
        studio_json_get_string(msg, "uri", uri, (int)sizeof uri);
        LspDoc *d = lsp_doc_find(uri);
        if (d == NULL) {
            char path[CSA_MAX_PATH];
            lsp_uri_to_path(uri, path, (int)sizeof path);
            int flen = 0;
            FILE *f = fopen(path, "rb");
            if (f != NULL) {
                fseek(f, 0, SEEK_END);
                long sz = ftell(f);
                rewind(f);
                if (sz >= 0 && sz < 4 * 1024 * 1024) {
                    char *tb = (char *)malloc((size_t)sz + 1);
                    if (tb != NULL) {
                        size_t got = fread(tb, 1, (size_t)sz, f);
                        tb[got] = '\0';
                        flen = (int)got;
                        d = lsp_doc_set(uri, tb, flen);
                        free(tb);
                    }
                }
                fclose(f);
            }
        }
        lsp_handle_document_symbol(d, has_id ? id_raw : "null");
        return 1;
    }
    if (strcmp(method, "textDocument/hover") == 0) {
        char uri[768];
        uri[0] = '\0';
        studio_json_get_string(msg, "uri", uri, (int)sizeof uri);
        LspDoc *d = lsp_doc_find(uri);
        lsp_handle_hover(d, msg, has_id ? id_raw : "null");
        return 1;
    }
    if (strcmp(method, "textDocument/definition") == 0) {
        char uri[768];
        uri[0] = '\0';
        studio_json_get_string(msg, "uri", uri, (int)sizeof uri);
        LspDoc *d = lsp_doc_find(uri);
        lsp_handle_definition(d, msg, has_id ? id_raw : "null");
        return 1;
    }
    if (has_id) {
        char body[512];
        char em[256];
        studio_json_escape(method, em, (int)sizeof em);
        snprintf(body, sizeof body, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":-32601,\"message\":\"Method not found: %s\"}}", id_raw, em);
        lsp_write_raw(body);
    }
    return 1;
}

int studio_lsp_server_run(void) {
    CPLUS_NULLABLE char *sbuf = (char *)malloc(CSASTUDIO_LSP_READ_CAP);
    if (sbuf == NULL) return 1;
    int len = 0;
    int alive = 1;
    while (alive) {
        /* find complete frame */
        char *hdr_end = NULL;
        for (int i = 0; i + 3 < len; i++) {
            if (sbuf[i] == '\r' && sbuf[i + 1] == '\n' && sbuf[i + 2] == '\r' && sbuf[i + 3] == '\n') {
                hdr_end = sbuf + i;
                break;
            }
        }
        if (hdr_end != NULL) {
            char *cl = strstr(sbuf, "Content-Length:");
            int clen = cl != NULL ? atoi(cl + 15) : -1;
            int body_off = (int)(hdr_end - sbuf) + 4;
            if (clen < 0) {
                memmove(sbuf, sbuf + body_off, (size_t)(len - body_off));
                len -= body_off;
                continue;
            }
            if (len - body_off >= clen) {
                CPLUS_NULLABLE char *msg = (CPLUS_NULLABLE char *)malloc((size_t)clen + 1);
                if (msg != NULL) {
                    memcpy(msg, sbuf + body_off, (size_t)clen);
                    msg[clen] = '\0';
                    int total = body_off + clen;
                    memmove(sbuf, sbuf + total, (size_t)(len - total));
                    len -= total;
                    int keep = lsp_handle_message(msg);
                    free(msg);
                    if (!keep) {
                        alive = 0;
                        break;
                    }
                }
                continue;
            }
        }
        if (len >= CSASTUDIO_LSP_READ_CAP - 1) {
            alive = 0;
            break;
        }
        ssize_t got = read(0, sbuf + len, (size_t)(CSASTUDIO_LSP_READ_CAP - 1 - len));
        if (got <= 0) {
            alive = 0;
            break;
        }
        len += (int)got;
    }
    free(sbuf);
    return 0;
}

/* ================= LSP client probe ================= */

int studio_lsp_probe(const char *file, const char *server_cmd) {
    if (file == NULL) return 1;
    char abs_file[CSA_MAX_PATH];
    if (realpath(file, abs_file) == NULL) snprintf(abs_file, sizeof abs_file, "%s", file);
    int flen = 0;
    FILE *f = fopen(abs_file, "rb");
    if (f == NULL) {
        fprintf(stderr, "cstudio: cannot open %s\n", abs_file);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    if (sz < 0 || sz > 2 * 1024 * 1024) {
        fclose(f);
        return 1;
    }
    char *text = (char *)malloc((size_t)sz + 1);
    if (text == NULL) {
        fclose(f);
        return 1;
    }
    size_t got = fread(text, 1, (size_t)sz, f);
    text[got] = '\0';
    flen = (int)got;
    fclose(f);

    char cmd[CSA_MAX_PATH * 2];
    if (server_cmd != NULL && server_cmd[0] != '\0') snprintf(cmd, sizeof cmd, "%s", server_cmd);
    else snprintf(cmd, sizeof cmd, "'%s' --lsp", g_csa_self);

    StudioLspClient c;
    if (!studio_lsp_spawn(&c, NULL, cmd)) {
        fprintf(stderr, "cstudio: cannot spawn LSP server\n");
        free(text);
        return 1;
    }
    char uri[900];
    snprintf(uri, sizeof uri, "file://%s", abs_file);
    char *body = (char *)malloc(CSASTUDIO_RESP_CAP);
    char *resp = (char *)malloc(CSASTUDIO_RESP_CAP);
    if (body == NULL || resp == NULL) {
        studio_lsp_close(&c);
        free(text);
        return 1;
    }
    int init_id = 0;
    studio_lsp_send_request(&c, "initialize", "{\"processId\":null,\"rootUri\":null,\"capabilities\":{}}", &init_id);
    studio_lsp_send(&c, "{\"jsonrpc\":\"2.0\",\"method\":\"initialized\",\"params\":{}}");
    int init_ok = 0;
    char caps[256];
    caps[0] = '\0';
    char server_name[64];
    server_name[0] = '\0';
    long long deadline = studio_now_ms() + 8000;
    while (studio_now_ms() < deadline) {
        int r = studio_lsp_read(&c, resp, CSASTUDIO_RESP_CAP, 6000);
        if (r <= 0) break;
        int rid = 0;
        if (studio_json_get_int(resp, "id", &rid) && rid == init_id) {
            init_ok = 1;
            if (studio_json_get_raw(resp, "capabilities", caps, (int)sizeof caps)) {
                if (strstr(caps, "documentSymbolProvider") != NULL) {
                    if (strstr(caps, "hoverProvider") != NULL) server_name[0] = 'y';
                    else server_name[0] = 'p';
                }
            }
            break;
        }
    }
    printf("{\"initialize\":%s,\"capabilities\":[\"%s\"]}\n", init_ok ? "true" : "false",
           strstr(caps, "documentSymbolProvider") != NULL ? "documentSymbolProvider,hoverProvider,definitionProvider,textDocumentSync" : "");

    char *full = (char *)malloc(CSASTUDIO_RESP_CAP);
    if (full == NULL) {
        studio_lsp_close(&c);
        return 1;
    }
    char *esc = (char *)malloc((size_t)flen * 6 + 16);
    if (esc != NULL) {
        studio_json_escape(text, esc, flen * 6 + 15);
        snprintf(full, CSASTUDIO_RESP_CAP,
                 "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"%s\",\"languageId\":\"cplus\",\"version\":1,\"text\":\"%s\"}}}",
                 uri, esc);
        free(esc);
        studio_lsp_send(&c, full);
    }

    char sym_params[1024];
    snprintf(sym_params, sizeof sym_params, "{\"textDocument\":{\"uri\":\"%s\"}}", uri);
    int sym_id = 0;
    int hov_id = 0;
    int def_id = 0;
    int sent_followup = 0;
    studio_lsp_send_request(&c, "textDocument/documentSymbol", sym_params, &sym_id);

    int have_sym = 0;
    int have_hov = 0;
    int have_def = 0;
    int diag_count = -1;
    char diag_first[512];
    diag_first[0] = '\0';
    char *sym_json = (char *)malloc(32768);
    char hover_txt[2048];
    hover_txt[0] = '\0';
    char def_json[2048];
    def_json[0] = '\0';
    int sym_count = 0;
    if (sym_json == NULL) {
        free(full);
        free(body);
        free(resp);
        free(text);
        studio_lsp_close(&c);
        return 1;
    }
    sym_json[0] = '\0';
    deadline = studio_now_ms() + 25000;
    while (studio_now_ms() < deadline) {
        int r = studio_lsp_read(&c, resp, CSASTUDIO_RESP_CAP, 6000);
        if (r <= 0) break;
        if (strstr(resp, "\"method\":\"textDocument/publishDiagnostics\"") != NULL) {
            char raw[32768];
            if (studio_json_get_raw(resp, "diagnostics", raw, (int)sizeof raw)) {
                int cnt = 0;
                const char *p = raw;
                while ((p = strstr(p, "\"message\"")) != NULL) {
                    cnt++;
                    p += 9;
                }
                diag_count = cnt;
                if (cnt > 0) studio_json_get_string(raw, "message", diag_first, (int)sizeof diag_first);
            }
            if (!sent_followup && have_hov && have_def && have_sym) break;
            continue;
        }
        int rid = 0;
        if (!studio_json_get_int(resp, "id", &rid)) continue;
        if (rid == sym_id) {
            have_sym = 1;
            studio_json_get_raw(resp, "result", sym_json, 32768);
            int soff = 0;
            while (sym_json[soff] != '\0') {
                const char *hit = strstr(sym_json + soff, "\"name\"");
                if (hit == NULL) break;
                sym_count++;
                soff = (int)(hit - sym_json) + 6;
            }
            /* hover/definition at the first symbol's declaration position */
            if (sym_count > 0 && !sent_followup) {
                int line = 0;
                int chr = 0;
                if (studio_json_get_int(sym_json, "line", &line) && studio_json_get_int(sym_json, "character", &chr)) {
                    sent_followup = 1;
                    char hp[1024];
                    snprintf(hp, sizeof hp, "{\"textDocument\":{\"uri\":\"%s\"},\"position\":{\"line\":%d,\"character\":%d}}", uri, line, chr);
                    studio_lsp_send_request(&c, "textDocument/hover", hp, &hov_id);
                    studio_lsp_send_request(&c, "textDocument/definition", hp, &def_id);
                }
            }
        } else if (rid == hov_id) {
            have_hov = 1;
            char hr[4096];
            if (studio_json_get_raw(resp, "result", hr, (int)sizeof hr)) {
                studio_json_get_string(hr, "value", hover_txt, (int)sizeof hover_txt);
            }
        } else if (rid == def_id) {
            have_def = 1;
            char dr[2048];
            if (studio_json_get_raw(resp, "result", dr, (int)sizeof dr)) {
                snprintf(def_json, sizeof def_json, "%s", dr);
            }
        }
        if (have_sym && have_hov && have_def && diag_count >= 0) break;
    }
    free(sym_json);
    printf("{\"symbols\":%d,\"raw\":\"%s\"}\n", sym_count, sym_count > 0 ? "ok" : "none");
    char ehov[2048];
    studio_json_escape(hover_txt, ehov, (int)sizeof ehov);
    printf("{\"hover\":\"%s\"}\n", ehov);
    char edef[2048];
    studio_json_escape(def_json, edef, (int)sizeof edef);
    printf("{\"definition\":\"%s\"}\n", edef);
    char ediag[1024];
    studio_json_escape(diag_first, ediag, (int)sizeof ediag);
    printf("{\"diagnostics\":%d,\"first\":\"%s\"}\n", diag_count < 0 ? 0 : diag_count, ediag);
    free(full);
    free(body);
    free(resp);
    free(text);
    studio_lsp_close(&c);
    return 0;
}

/* ================= LLDB debugger driver ================= */

static void lldb_trim_prompt(char *s) {
    if (s == NULL) return;
    char *p = strstr(s, "(lldb) ");
    if (p != NULL) *p = '\0';
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ')) s[--n] = '\0';
}

static void lldb_strip_cr(char *s) {
    if (s == NULL) return;
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] == '\r') s[i] = ' ';
    }
}

static int lldb_ends_with_prompt(const StudioLldb *dbg) {
    int n = dbg->buf_len;
    while (n > 0 && (dbg->buf[n - 1] == '\r' || dbg->buf[n - 1] == '\n' || dbg->buf[n - 1] == ' ')) n--;
    if (n < 6) return 0;
    return strncmp(dbg->buf + n - 6, "(lldb)", 6) == 0;
}

static void lldb_read_once(StudioLldb *dbg, int wait_ms) {
    struct pollfd pf;
    pf.fd = dbg->rfd;
    pf.events = POLLIN;
    pf.revents = 0;
    int pr = poll(&pf, 1, wait_ms);
    if (pr <= 0) return;
    ssize_t got = read(dbg->rfd, dbg->buf + dbg->buf_len, (size_t)((int)sizeof(dbg->buf) - 1 - dbg->buf_len));
    if (got > 0) {
        dbg->buf_len += (int)got;
        dbg->buf[dbg->buf_len] = '\0';
    }
}

/* read until the pty stream ends with a fresh "(lldb) " prompt */
static int lldb_wait_prompt(StudioLldb *dbg, int timeout_ms) {
    long long deadline = studio_now_ms() + (long long)timeout_ms;
    while (studio_now_ms() < deadline) {
        lldb_read_once(dbg, 40);
        if (lldb_ends_with_prompt(dbg)) {
            /* settle briefly so any trailing bytes are included */
            long long settle = studio_now_ms() + 120;
            while (studio_now_ms() < settle) lldb_read_once(dbg, 20);
            return 1;
        }
    }
    return 0;
}

static void lldb_drain(StudioLldb *dbg) {
    for (int guard = 0; guard < 8; guard++) lldb_read_once(dbg, 20);
    dbg->buf[0] = '\0';
    dbg->buf_len = 0;
}

int studio_lldb_start(StudioLldb *dbg, const char *binary) {
    if (dbg == NULL || binary == NULL) return 0;
    memset(dbg, 0, sizeof(StudioLldb));
    dbg->wfd = -1;
    dbg->rfd = -1;
    struct winsize ws;
    memset(&ws, 0, sizeof ws);
    ws.ws_col = 200;
    ws.ws_row = 50;
    int master = -1;
    pid_t pid = forkpty(&master, NULL, NULL, &ws);
    if (pid < 0) return 0;
    if (pid == 0) {
        setenv("TERM", "dumb", 1);
        const char *lldb_path = "/usr/bin/lldb";
        struct stat st;
        if (stat(lldb_path, &st) != 0) lldb_path = "lldb";
        execl(lldb_path, "lldb", binary, (char *)NULL);
        _exit(127);
    }
    int flags = fcntl(master, F_GETFL, 0);
    if (flags >= 0) fcntl(master, F_SETFL, flags | O_NONBLOCK);
    dbg->pid = (int)pid;
    dbg->wfd = master;
    dbg->rfd = master;
    dbg->active = 1;
    dbg->buf[0] = '\0';
    dbg->buf_len = 0;
    /* the first prompt arrives at the start of the startup banner */
    long long deadline = studio_now_ms() + 8000;
    dbg->ready = 0;
    while (studio_now_ms() < deadline) {
        lldb_read_once(dbg, 40);
        if (strstr(dbg->buf, "(lldb) ") != NULL) {
            dbg->ready = 1;
            break;
        }
    }
    lldb_drain(dbg);
    return dbg->ready;
}

int studio_lldb_cmd(StudioLldb *dbg, const char *cmd, int timeout_ms) {
    if (dbg == NULL || dbg->wfd < 0 || cmd == NULL) return 0;
    lldb_drain(dbg);
    size_t cl = strlen(cmd);
    if (write(dbg->wfd, cmd, cl) != (ssize_t)cl) return 0;
    if (write(dbg->wfd, "\r", 1) != 1) return 0;
    int ok = lldb_wait_prompt(dbg, timeout_ms);
    /* remove every backend prompt marker and the echoed command */
    char cleaned[131072];
    int o = 0;
    const char *p = dbg->buf;
    while (*p != '\0' && o < (int)sizeof cleaned - 8) {
        if (strncmp(p, "(lldb) ", 7) == 0) {
            p += 7;
            continue;
        }
        cleaned[o++] = *p++;
    }
    cleaned[o] = '\0';
    /* drop lines that are just the echoed command */
    char out[131072];
    int oo = 0;
    const char *q = cleaned;
    while (*q != '\0' && oo < (int)sizeof out - 2) {
        const char *nl = strchr(q, '\n');
        int ll = nl != NULL ? (int)(nl - q) : (int)strlen(q);
        char lb[1024];
        int take = ll < 1023 ? ll : 1023;
        memcpy(lb, q, (size_t)take);
        lb[take] = '\0';
        lldb_strip_cr(lb);
        const char *tb = lb;
        while (*tb == ' ') tb++;
        int is_echo = strcmp(tb, cmd) == 0;
        if (!is_echo) {
            size_t tl0 = strlen(tb);
            char tcopy[1024];
            snprintf(tcopy, sizeof tcopy, "%s", tb);
            while (tl0 > 0 && tcopy[tl0 - 1] == ' ') tcopy[--tl0] = '\0';
            if (strcmp(tcopy, cmd) == 0) is_echo = 1;
        }
        if (!is_echo) {
            int tl = (int)strlen(tb);
            if (tl > 0) {
                int room = (int)sizeof out - oo - 2;
                int cpy = tl < room ? tl : room;
                memcpy(out + oo, tb, (size_t)cpy);
                oo += cpy;
                out[oo++] = '\n';
            }
        }
        if (nl == NULL) break;
        q = nl + 1;
    }
    out[oo] = '\0';
    snprintf(dbg->last_out, sizeof dbg->last_out, "%s", out);
    dbg->buf[0] = '\0';
    dbg->buf_len = 0;
    return ok;
}

static void lldb_parse_stop(StudioLldb *dbg, const char *out) {
    dbg->stopped = 0;
    dbg->stop_file[0] = '\0';
    dbg->stop_line = 0;
    dbg->stop_func[0] = '\0';
    if (out == NULL) return;
    if (strstr(out, "exited with status") != NULL) return;
    if (strstr(out, "stopped") == NULL && strstr(out, "frame #0") == NULL) return;
    const char *p = strstr(out, "frame #0:");
    if (p == NULL) return;
    const char *at = strstr(p, " at ");
    if (at == NULL) return;
    at += 4;
    char loc[512];
    int k = 0;
    while (at[k] != '\0' && at[k] != '\n' && at[k] != '\r' && at[k] != ':' && k < 511) {
        loc[k] = at[k];
        k++;
    }
    loc[k] = '\0';
    if (at[k] == ':') {
        dbg->stop_line = atoi(at + k + 1);
    }
    snprintf(dbg->stop_file, sizeof dbg->stop_file, "%s", loc);
    /* function name: between '`' and '(' or ' at ' */
    const char *tick = strchr(p, '`');
    if (tick != NULL) {
        const char *q = tick + 1;
        const char *paren = strchr(q, '(');
        const char *at2 = strstr(q, " at ");
        if (at2 != NULL && (paren == NULL || at2 < paren)) paren = at2;
        int fl = 0;
        if (paren != NULL) fl = (int)(paren - q);
        if (fl > 0 && fl < (int)sizeof dbg->stop_func) {
            memcpy(dbg->stop_func, q, (size_t)fl);
            dbg->stop_func[fl] = '\0';
        }
    }
    dbg->stopped = dbg->stop_line > 0;
}

int studio_lldb_break(StudioLldb *dbg, const char *file, int line) {
    char cmd[512];
    snprintf(cmd, sizeof cmd, "breakpoint set -f '%s' -l %d", studio_basename(file), line);
    return studio_lldb_cmd(dbg, cmd, 8000);
}

int studio_lldb_run(StudioLldb *dbg, int timeout_ms) {
    int ok = studio_lldb_cmd(dbg, "run", timeout_ms);
    lldb_parse_stop(dbg, dbg->last_out);
    return ok;
}

int studio_lldb_refresh_stop(StudioLldb *dbg) {
    if (dbg == NULL) return 0;
    dbg->vars[0] = '\0';
    dbg->bt[0] = '\0';
    if (studio_lldb_cmd(dbg, "frame variable", 8000)) {
        snprintf(dbg->vars, sizeof dbg->vars, "%s", dbg->last_out);
        lldb_strip_cr(dbg->vars);
    }
    if (studio_lldb_cmd(dbg, "bt", 8000)) {
        snprintf(dbg->bt, sizeof dbg->bt, "%s", dbg->last_out);
        lldb_strip_cr(dbg->bt);
    }
    return dbg->stopped;
}

int studio_lldb_step(StudioLldb *dbg, const char *cmd, int timeout_ms) {
    int ok = studio_lldb_cmd(dbg, cmd, timeout_ms);
    lldb_parse_stop(dbg, dbg->last_out);
    return ok;
}

void studio_lldb_close(StudioLldb *dbg) {
    if (dbg == NULL) return;
    if (dbg->wfd >= 0) {
        if (dbg->active) {
            const char *q = "quit\r";
            ssize_t w = write(dbg->wfd, q, strlen(q));
            (void)w;
        }
        close(dbg->wfd);
        dbg->wfd = -1;
        dbg->rfd = -1;
    }
    if (dbg->pid > 0) {
        kill((pid_t)dbg->pid, SIGTERM);
        int status = 0;
        waitpid((pid_t)dbg->pid, &status, WNOHANG);
        dbg->pid = 0;
    }
    dbg->active = 0;
}

int studio_debug_prepare(const char *dir_in, const char *entry, char *out_bin, int out_cap) {
    if (dir_in == NULL || entry == NULL || out_bin == NULL) return 0;
    char dir[CSA_MAX_PATH];
    if (realpath(dir_in, dir) == NULL) snprintf(dir, sizeof dir, "%s", dir_in);
    char cwd[CSA_MAX_PATH];
    if (getcwd(cwd, sizeof cwd) == NULL) cwd[0] = '\0';
    char mk[1600];
    snprintf(mk, sizeof mk, "cd '%s' && mkdir -p .cstudio", dir);
    int rc = 0;
    char out[8192];
    studio_run_capture(NULL, mk, out, (int)sizeof out, &rc, 10000);
    const char *cplus = studio_cplus();
    char cmd1[2400];
    snprintf(cmd1, sizeof cmd1, "'%s' build '%s' --emit-c '.cstudio/debug.c' -o '.cstudio/debug-raw' 2>&1", cplus, entry);
    char out1[CSA_PROC_CAP];
    int rc1 = -1;
    studio_run_capture(dir, cmd1, out1, (int)sizeof out1, &rc1, 60000);
    if (rc1 != 0) {
        fprintf(stderr, "cstudio: debug lowering failed:\n%s\n", out1);
        return 0;
    }
    /* resolve the SDK root from the compiler location */
    char root[CSA_MAX_PATH];
    snprintf(root, sizeof root, "%s", studio_cplus());
    char *sb = strrchr(root, '/');
    if (sb != NULL) *sb = '\0';
    char *sb2 = strrchr(root, '/');
    if (sb2 != NULL) *sb2 = '\0';
    char entry_dir[CSA_MAX_PATH];
    snprintf(entry_dir, sizeof entry_dir, "%s/%s", dir, entry);
    char *es = strrchr(entry_dir, '/');
    if (es != NULL) *es = '\0';

    char cmd2[3000];
    snprintf(cmd2, sizeof cmd2,
             "clang -g -O0 -std=gnu17 -I'%s' -I'%s/include' -I'%s/third_party/ctl' -I'%s' '.cstudio/debug.c' -o '.cstudio/cstudio-debug' 2>&1",
             root, root, root, entry_dir);
    char out2[CSA_PROC_CAP];
    int rc2 = -1;
    studio_run_capture(dir, cmd2, out2, (int)sizeof out2, &rc2, 60000);
    if (rc2 != 0) {
        fprintf(stderr, "cstudio: debug build failed:\n%s\n", out2);
        return 0;
    }
    snprintf(out_bin, (size_t)out_cap, "%s/.cstudio/cstudio-debug", dir);
    (void)cwd;
    return 1;
}

int studio_debug_probe(const char *project_dir, const char *file, int line) {
    StudioConfig cfg;
    studio_config_load(project_dir, &cfg);
    if (cfg.entry[0] == '\0') {
        fprintf(stderr, "cstudio: project has no entry file\n");
        return 1;
    }
    char bin[CSA_MAX_PATH];
    if (!studio_debug_prepare(project_dir, cfg.entry, bin, (int)sizeof bin)) return 1;
    StudioLldb dbg;
    if (!studio_lldb_start(&dbg, bin)) {
        fprintf(stderr, "cstudio: cannot start lldb\n");
        return 1;
    }
    int bp_ok = studio_lldb_break(&dbg, file, line);
    studio_lldb_run(&dbg, 20000);
    studio_lldb_refresh_stop(&dbg);
    char efile[512];
    studio_json_escape(dbg.stop_file, efile, (int)sizeof efile);
    char efunc[512];
    studio_json_escape(dbg.stop_func, efunc, (int)sizeof efunc);
    printf("{\"binary\":\"%s\",\"breakpoint\":%s,\"stopped\":%s,\"file\":\"%s\",\"line\":%d,\"func\":\"%s\",\"vars\":[",
           bin, bp_ok ? "true" : "false", dbg.stopped ? "true" : "false", efile, dbg.stop_line, efunc);
    int vfirst = 1;
    char *vl = dbg.vars;
    while (*vl != '\0') {
        char *nl = strchr(vl, '\n');
        int ll = nl != NULL ? (int)(nl - vl) : (int)strlen(vl);
        if (ll > 0) {
            char vbuf[512];
            int take = ll < 511 ? ll : 511;
            memcpy(vbuf, vl, (size_t)take);
            vbuf[take] = '\0';
            char ev[1024];
            studio_json_escape(vbuf, ev, (int)sizeof ev);
            printf("%s\"%s\"", vfirst ? "" : ",", ev);
            vfirst = 0;
        }
        if (nl == NULL) break;
        vl = nl + 1;
    }
    printf("],\"backtrace\":[");
    int bfirst = 1;
    char *bl = dbg.bt;
    while (*bl != '\0') {
        char *nl = strchr(bl, '\n');
        int ll = nl != NULL ? (int)(nl - bl) : (int)strlen(bl);
        if (ll > 0) {
            char bbuf[512];
            int take = ll < 511 ? ll : 511;
            memcpy(bbuf, bl, (size_t)take);
            bbuf[take] = '\0';
            char eb[1024];
            studio_json_escape(bbuf, eb, (int)sizeof eb);
            printf("%s\"%s\"", bfirst ? "" : ",", eb);
            bfirst = 0;
        }
        if (nl == NULL) break;
        bl = nl + 1;
    }
    printf("]}\n");
    studio_lldb_close(&dbg);
    return dbg.stopped ? 0 : 2;
}
