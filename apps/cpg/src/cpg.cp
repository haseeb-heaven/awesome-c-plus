/*
 * cpg — a PostgreSQL-inspired client-server relational database in Modern C+.
 *
 *   cpg serve [--data DIR] [--host 127.0.0.1] [--port 5432]
 *             [--auth trust|md5|scram-sha-256] [--user name:password]...
 *   cpg connect / psql-like CLI: cpg [-h host] [-p port] [-U user] [-c SQL]
 *   cpg --selftest | --version | --help
 */
#include "util.hp"
#include "ast.hp"
#include "sql.hp"
#include "engine.hp"
#include "exec.hp"
#include "wire.hp"

static volatile sig_atomic_t g_shutdown = 0;

static void on_signal(int sig) {
    (void)sig;
    g_shutdown = 1;
}

/* ================================================================== */
/* CLI client                                                          */
/* ================================================================== */

typedef struct {
    int fd;
    unsigned char rbuf[8192];
    int rlen;
    int rpos;
    Buf out;
    char user[64];
    char database[64];
    char host[128];
    int port;
    char password[128];
    int has_password;
    int txn_status;
    int last_ok;
    char last_error[512];
    char last_code[8];
    int verbose;
} Client;

static int cl_send(Client *c, char type, const void *payload, int len) {
    buf_addc(&c->out, type);
    buf_add_u32(&c->out, (uint32_t)(len + 4));
    if (len > 0) buf_add(&c->out, payload, (size_t)len);
    return 0;
}

static int cl_flush(Client *c) {
    size_t off = 0;
    while (off < c->out.len) {
        ssize_t w = send(c->fd, c->out.data + off, c->out.len - off, 0);
        if (w <= 0) return -1;
        off += (size_t)w;
    }
    c->out.len = 0;
    return 0;
}

static int cl_read_exact(Client *c, unsigned char *dst, int n) {
    int got = 0;
    while (got < n) {
        if (c->rpos < c->rlen) {
            int take = c->rlen - c->rpos;
            if (take > n - got) take = n - got;
            memcpy(dst + got, c->rbuf + c->rpos, (size_t)take);
            c->rpos += take;
            got += take;
            continue;
        }
        ssize_t r = recv(c->fd, c->rbuf, sizeof(c->rbuf), 0);
        if (r <= 0) return -1;
        c->rlen = (int)r;
        c->rpos = 0;
    }
    return 0;
}

static int cl_read_msg(Client *c, char *type, Buf *body) {
    unsigned char hdr[5];
    if (cl_read_exact(c, hdr, 5) != 0) return -1;
    *type = (char)hdr[0];
    int len = read_i32(hdr + 1);
    if (len < 4 || len > 128 * 1024 * 1024) return -1;
    int blen = len - 4;
    buf_reserve(body, (size_t)blen);
    body->len = 0;
    if (blen > 0 && cl_read_exact(c, (unsigned char *)body->data, blen) != 0) return -1;
    body->len = (size_t)blen;
    if (body->data) body->data[body->len] = '\0';
    return 0;
}

static int cl_parse_error(Buf *body, char *code, size_t codecap, char *msg, size_t msgcap) {
    int off = 0;
    code[0] = '\0';
    msg[0] = '\0';
    while (off < (int)body->len && body->data[off] != '\0') {
        char field = body->data[off++];
        const char *val = body->data + off;
        int vlen = (int)strlen(val);
        if (field == 'C') str_copy(code, codecap, val);
        else if (field == 'M') str_copy(msg, msgcap, val);
        off += vlen + 1;
    }
    return 0;
}

static void cl_prompt_password(Client *c, const char *prompt) {
    struct termios oldt, newt;
    printf("%s", prompt);
    fflush(stdout);
    int fd = open("/dev/tty", O_RDONLY);
    if (fd < 0) fd = 0;
    int tty = tcgetattr(fd, &oldt) == 0;
    if (tty) {
        newt = oldt;
        newt.c_lflag &= (tcflag_t)~ECHO;
        tcsetattr(fd, TCSANOW, &newt);
    }
    char line[128];
    if (fgets(line, sizeof(line), fd < 0 ? stdin : fd) == nullptr) line[0] = '\0';
    if (tty) tcsetattr(fd, TCSANOW, &oldt);
    if (fd > 0) close(fd);
    printf("\n");
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
    str_copy(c->password, sizeof(c->password), line);
    c->has_password = 1;
}

/* SCRAM client exchange ------------------------------------------------ */

typedef struct {
    char client_nonce[128];
    char client_first_bare[256];
    char server_first[512];
    unsigned char salted[32];
    unsigned char auth_message[1024];
    int auth_message_len;
    int iterations;
} ScramClient;

static void scram_make_nonce(char *out, size_t cap) {
    unsigned char raw[18];
    random_bytes(raw, 18);
    Buf b;
    buf_init(&b);
    base64_encode(raw, 18, &b);
    /* base64 may include '+' '/' '=' which are fine in SCRAM nonce (printable except ',') */
    str_copy(out, cap, b.data ? b.data : "nonce");
    buf_free(&b);
}

static int client_scram_initial(Client *c, ScramClient *sc, const unsigned char *mechs, int mlen) {
    int found = 0;
    int off = 0;
    while (off < mlen) {
        const char *m = (const char *)mechs + off;
        int l = (int)strlen(m);
        if (l == 0) break;
        if (strcmp(m, "SCRAM-SHA-256") == 0) found = 1;
        off += l + 1;
    }
    if (!found) {
        fprintf(stderr, "cpg: server does not offer SCRAM-SHA-256\n");
        return -1;
    }
    if (!c->has_password) cl_prompt_password(c, "Password: ");
    scram_make_nonce(sc->client_nonce, sizeof(sc->client_nonce));
    snprintf(sc->client_first_bare, sizeof(sc->client_first_bare), "n=,r=%s", sc->client_nonce);
    char first[320];
    snprintf(first, sizeof(first), "n,,%s", sc->client_first_bare);
    Buf b;
    buf_init(&b);
    buf_adds(&b, "SCRAM-SHA-256");
    buf_addc(&b, '\0');
    buf_add_i32(&b, (int)strlen(first));
    buf_adds(&b, first);
    cl_send(c, 'p', b.data, (int)b.len);
    buf_free(&b);
    cl_flush(c);
    return 0;
}

static int client_scram_continue(Client *c, ScramClient *sc, const char *server_first) {
    str_copy(sc->server_first, sizeof(sc->server_first), server_first);
    /* parse r=, s=, i= */
    const char *rp = strstr(server_first, "r=");
    const char *sp = strstr(server_first, "s=");
    const char *ip = strstr(server_first, "i=");
    if (!rp || !sp || !ip) return -1;
    char combined[512];
    int k = 0;
    rp += 2;
    while (rp[k] && rp[k] != ',' && k < (int)sizeof(combined) - 1) {
        combined[k] = rp[k];
        k++;
    }
    combined[k] = '\0';
    char saltb64[256];
    k = 0;
    sp += 2;
    while (sp[k] && sp[k] != ',' && k < (int)sizeof(saltb64) - 1) {
        saltb64[k] = sp[k];
        k++;
    }
    saltb64[k] = '\0';
    int iterations = atoi(ip + 2);
    if (iterations < 1) iterations = 1;
    sc->iterations = iterations;
    unsigned char salt[128];
    int saltlen = base64_decode(saltb64, salt, sizeof(salt));
    if (saltlen < 0) return -1;
    pbkdf2_sha256((const unsigned char *)c->password, strlen(c->password), salt, (size_t)saltlen, iterations, sc->salted);
    unsigned char client_key[32];
    hmac_sha256(sc->salted, 32, (const unsigned char *)"Client Key", 10, client_key);
    unsigned char stored_key[32];
    sha256_buf(client_key, 32, stored_key);
    char final_no_proof[600];
    snprintf(final_no_proof, sizeof(final_no_proof), "c=biws,r=%s", combined);
    char am[1024];
    snprintf(am, sizeof(am), "%s,%s,%s", sc->client_first_bare, sc->server_first, final_no_proof);
    str_copy((char *)sc->auth_message, sizeof(sc->auth_message), am);
    sc->auth_message_len = (int)strlen(am);
    unsigned char client_sig[32];
    hmac_sha256(stored_key, 32, sc->auth_message, (size_t)sc->auth_message_len, client_sig);
    unsigned char proof[32];
    for (int i = 0; i < 32; i++) proof[i] = (unsigned char)(client_key[i] ^ client_sig[i]);
    Buf p64;
    buf_init(&p64);
    base64_encode(proof, 32, &p64);
    char final[900];
    snprintf(final, sizeof(final), "%s,p=%s", final_no_proof, p64.data ? p64.data : "");
    buf_free(&p64);
    cl_send(c, 'p', final, (int)strlen(final));
    cl_flush(c);
    return 0;
}

static int client_scram_final(Client *c, ScramClient *sc, const char *server_final) {
    const char *vp = strstr(server_final, "v=");
    if (!vp) return -1;
    unsigned char got[64];
    int gl = base64_decode(vp + 2, got, sizeof(got));
    if (gl != 32) return -1;
    unsigned char server_key[32];
    hmac_sha256(sc->salted, 32, (const unsigned char *)"Server Key", 10, server_key);
    unsigned char expect[32];
    hmac_sha256(server_key, 32, sc->auth_message, (size_t)sc->auth_message_len, expect);
    for (int i = 0; i < 32; i++) {
        if (got[i] != expect[i]) {
            fprintf(stderr, "cpg: SCRAM server signature verification failed\n");
            return -1;
        }
    }
    return 0;
}

static int client_connect(Client *c) {
    c->rlen = 0;
    c->rpos = 0;
    buf_init(&c->out);
    c->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (c->fd < 0) {
        snprintf(c->last_error, sizeof(c->last_error), "socket: %s", strerror(errno));
        return -1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)c->port);
    if (inet_pton(AF_INET, c->host, &addr.sin_addr) != 1) {
        struct hostent *he = gethostbyname(c->host);
        if (!he) {
            snprintf(c->last_error, sizeof(c->last_error), "could not resolve host \"%s\"", c->host);
            close(c->fd);
            return -1;
        }
        memcpy(&addr.sin_addr, he->h_addr_list[0], (size_t)he->h_length);
    }
    if (connect(c->fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        snprintf(c->last_error, sizeof(c->last_error), "could not connect to server %s:%d: %s", c->host, c->port, strerror(errno));
        close(c->fd);
        return -1;
    }
    /* startup packet */
    Buf b;
    buf_init(&b);
    buf_add_u32(&b, 0); /* placeholder length */
    buf_add_u32(&b, 196608);
    buf_adds(&b, "user");
    buf_addc(&b, '\0');
    buf_adds(&b, c->user);
    buf_addc(&b, '\0');
    buf_adds(&b, "database");
    buf_addc(&b, '\0');
    buf_adds(&b, c->database);
    buf_addc(&b, '\0');
    buf_adds(&b, "client_encoding");
    buf_addc(&b, '\0');
    buf_adds(&b, "UTF8");
    buf_addc(&b, '\0');
    buf_addc(&b, '\0');
    int total = (int)b.len;
    b.data[0] = (char)((total >> 24) & 0xff);
    b.data[1] = (char)((total >> 16) & 0xff);
    b.data[2] = (char)((total >> 8) & 0xff);
    b.data[3] = (char)(total & 0xff);
    size_t off = 0;
    while (off < b.len) {
        ssize_t w = send(c->fd, b.data + off, b.len - off, 0);
        if (w <= 0) {
            buf_free(&b);
            snprintf(c->last_error, sizeof(c->last_error), "startup send failed");
            return -1;
        }
        off += (size_t)w;
    }
    buf_free(&b);
    ScramClient sc;
    memset(&sc, 0, sizeof(sc));
    int authed = 0;
    for (;;) {
        char type = 0;
        Buf body;
        buf_init(&body);
        if (cl_read_msg(c, &type, &body) != 0) {
            buf_free(&body);
            snprintf(c->last_error, sizeof(c->last_error), "connection closed during startup");
            return -1;
        }
        if (type == 'E') {
            cl_parse_error(&body, c->last_code, sizeof(c->last_code), c->last_error, sizeof(c->last_error));
            buf_free(&body);
            return -1;
        }
        if (type == 'R') {
            int code = body.len >= 4 ? read_i32((unsigned char *)body.data) : -1;
            if (code == 0) {
                authed = 1;
            } else if (code == 5) {
                if (!c->has_password) cl_prompt_password(c, "Password: ");
                unsigned char salt[4];
                if (body.len >= 8) memcpy(salt, body.data + 4, 4);
                char pwuser[256];
                snprintf(pwuser, sizeof(pwuser), "%s%s", c->password, c->user);
                char inner[64];
                md5_hex(pwuser, strlen(pwuser), inner);
                Md5Ctx mctx;
                unsigned char mdig[16];
                md5_init(&mctx);
                md5_update(&mctx, inner, strlen(inner));
                md5_update(&mctx, salt, 4);
                md5_final(&mctx, mdig);
                char outer[40];
                hex_encode(mdig, 16, outer);
                char resp[64];
                snprintf(resp, sizeof(resp), "md5%s", outer);
                cl_send(c, 'p', resp, (int)strlen(resp) + 1);
                cl_flush(c);
            } else if (code == 3) {
                if (!c->has_password) cl_prompt_password(c, "Password: ");
                cl_send(c, 'p', c->password, (int)strlen(c->password) + 1);
                cl_flush(c);
            } else if (code == 10) {
                if (client_scram_initial(c, &sc, (const unsigned char *)body.data + 4, (int)body.len - 4) != 0) {
                    buf_free(&body);
                    snprintf(c->last_error, sizeof(c->last_error), "SCRAM negotiation failed");
                    return -1;
                }
            } else if (code == 11) {
                if (client_scram_continue(c, &sc, body.data + 4) != 0) {
                    buf_free(&body);
                    snprintf(c->last_error, sizeof(c->last_error), "SCRAM continuation failed");
                    return -1;
                }
            } else if (code == 12) {
                if (client_scram_final(c, &sc, body.data + 4) != 0) {
                    buf_free(&body);
                    snprintf(c->last_error, sizeof(c->last_error), "SCRAM server signature mismatch");
                    return -1;
                }
            }
        } else if (type == 'Z') {
            c->txn_status = body.len > 0 ? (unsigned char)body.data[0] : 'I';
            buf_free(&body);
            break;
        }
        buf_free(&body);
    }
    (void)authed;
    c->last_ok = 1;
    return 0;
}

typedef struct {
    int ncols;
    char names[64][64];
    int nrows;
    int cap;
    char ***cells; /* [row][col] malloc'd strings */
} CliResult;

static void cli_result_free(CliResult *r) {
    for (int i = 0; i < r->nrows; i++) {
        if (!r->cells[i]) continue;
        for (int c = 0; c < r->ncols; c++) free(r->cells[i][c]);
        free(r->cells[i]);
    }
    if (r->cells) free(r->cells);
    r->cells = nullptr;
    r->nrows = 0;
    r->ncols = 0;
}

static void cli_result_add(CliResult *r, char **row) {
    if (r->nrows >= r->cap) {
        r->cap = r->cap ? r->cap * 2 : 16;
        r->cells = (char ***)xrealloc(r->cells, sizeof(char **) * (size_t)r->cap);
    }
    r->cells[r->nrows++] = row;
}

static void print_json_escaped(const char *s) {
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"') printf("\\\"");
        else if (*p == '\\') printf("\\\\");
        else if (*p == '\n') printf("\\n");
        else if (*p == '\r') printf("\\r");
        else if (*p == '\t') printf("\\t");
        else if (*p < 0x20) printf("\\u%04x", *p);
        else putchar(*p);
    }
    putchar('"');
}

static void cli_result_print(CliResult *r, const char *mode, int expanded) {
    if (strcmp(mode, "json") == 0) {
        printf("[");
        for (int i = 0; i < r->nrows; i++) {
            if (i > 0) printf(",");
            printf("\n  {");
            for (int c = 0; c < r->ncols; c++) {
                if (c > 0) printf(", ");
                print_json_escaped(r->names[c]);
                printf(": ");
                if (r->cells[i][c]) print_json_escaped(r->cells[i][c]);
                else printf("null");
            }
            printf("}");
        }
        printf("\n]\n");
        return;
    }
    if (strcmp(mode, "csv") == 0) {
        for (int c = 0; c < r->ncols; c++) {
            if (c > 0) putchar(',');
            const char *v = r->names[c];
            int need = strchr(v, ',') || strchr(v, '"') || strchr(v, '\n');
            if (need) putchar('"');
            for (const char *p = v; *p; p++) {
                if (*p == '"') putchar('"');
                putchar(*p);
            }
            if (need) putchar('"');
        }
        printf("\n");
        for (int i = 0; i < r->nrows; i++) {
            for (int c = 0; c < r->ncols; c++) {
                if (c > 0) putchar(',');
                const char *v = r->cells[i][c] ? r->cells[i][c] : "";
                int need = strchr(v, ',') || strchr(v, '"') || strchr(v, '\n');
                if (need && r->cells[i][c]) putchar('"');
                for (const char *p = v; *p; p++) {
                    if (*p == '"') putchar('"');
                    putchar(*p);
                }
                if (need && r->cells[i][c]) putchar('"');
            }
            printf("\n");
        }
        return;
    }
    if (strcmp(mode, "tuples") == 0) {
        for (int i = 0; i < r->nrows; i++) {
            for (int c = 0; c < r->ncols; c++) {
                if (c > 0) putchar('|');
                if (r->cells[i][c]) printf("%s", r->cells[i][c]);
            }
            printf("\n");
        }
        return;
    }
    if (r->ncols == 0) return;
    if (expanded) {
        for (int i = 0; i < r->nrows; i++) {
            if (i > 0) printf("\n");
            printf("-[ RECORD %d ]-\n", i + 1);
            for (int c = 0; c < r->ncols; c++) {
                printf("%-24s | %s\n", r->names[c], r->cells[i][c] ? r->cells[i][c] : "");
            }
        }
        if (r->nrows > 0) printf("\n");
        return;
    }
    int width[64];
    for (int c = 0; c < r->ncols; c++) width[c] = (int)strlen(r->names[c]);
    for (int i = 0; i < r->nrows; i++) {
        for (int c = 0; c < r->ncols; c++) {
            int l = r->cells[i][c] ? (int)strlen(r->cells[i][c]) : 4;
            if (l > width[c]) width[c] = l;
        }
    }
    /* header */
    for (int c = 0; c < r->ncols; c++) {
        if (c > 0) printf(" | ");
        printf("%-*s", width[c], r->names[c]);
    }
    printf("\n");
    for (int c = 0; c < r->ncols; c++) {
        if (c > 0) printf("-+-");
        for (int k = 0; k < width[c]; k++) putchar('-');
    }
    printf("\n");
    for (int i = 0; i < r->nrows; i++) {
        for (int c = 0; c < r->ncols; c++) {
            if (c > 0) printf(" | ");
            printf("%-*s", width[c], r->cells[i][c] ? r->cells[i][c] : "NULL");
        }
        printf("\n");
    }
}

/* Send a simple query and print all results. Returns 0 if no error. */
static int client_query(Client *c, const char *sql, const char *mode, int expanded, int show_tag, int timing) {
    long long t0 = now_us();
    /* empty query -> EmptyQueryResponse + ReadyForQuery */
    const char *q = sql;
    while (*q && isspace((unsigned char)*q)) q++;
    if (*q == '\0') return 0;
    cl_send(c, 'Q', sql, (int)strlen(sql) + 1);
    if (cl_flush(c) != 0) {
        snprintf(c->last_error, sizeof(c->last_error), "connection lost");
        return -1;
    }
    CliResult cur;
    memset(&cur, 0, sizeof(cur));
    int rc = 0;
    int had_result = 0;
    char tag[128] = "";
    for (;;) {
        char type = 0;
        Buf body;
        buf_init(&body);
        if (cl_read_msg(c, &type, &body) != 0) {
            buf_free(&body);
            snprintf(c->last_error, sizeof(c->last_error), "connection lost while reading response");
            cli_result_free(&cur);
            return -1;
        }
        if (type == 'T') {
            cli_result_free(&cur);
            memset(&cur, 0, sizeof(cur));
            int off = 0;
            int ncols = ((int)(unsigned char)body.data[0] << 8) | (unsigned char)body.data[1];
            off = 2;
            cur.ncols = ncols > 64 ? 64 : ncols;
            for (int i = 0; i < cur.ncols; i++) {
                const char *nm = body.data + off;
                str_copy(cur.names[i], sizeof(cur.names[i]), nm);
                off += (int)strlen(nm) + 1;
                off += 18;
            }
        } else if (type == 'D') {
            int ncols = ((int)(unsigned char)body.data[0] << 8) | (unsigned char)body.data[1];
            int off = 2;
            int nc = ncols > cur.ncols ? cur.ncols : ncols;
            char **row = (char **)calloc((size_t)(nc > 0 ? nc : 1), sizeof(char *));
            for (int i = 0; i < ncols; i++) {
                int len = read_i32((unsigned char *)body.data + off);
                off += 4;
                if (i < nc) {
                    if (len < 0) {
                        row[i] = nullptr;
                    } else {
                        row[i] = (char *)malloc((size_t)len + 1u);
                        memcpy(row[i], body.data + off, (size_t)len);
                        row[i][len] = 0;
                    }
                }
                if (len > 0) off += len;
            }
            cli_result_add(&cur, row);
        } else if (type == 'C') {
            str_copy(tag, sizeof(tag), body.data ? body.data : "");
            if (cur.ncols > 0) {
                cli_result_print(&cur, mode, expanded);
            }
            had_result = 1;
            cli_result_free(&cur);
            memset(&cur, 0, sizeof(cur));
            if (show_tag && tag[0]) {
                printf("%s\n", tag);
            }
            tag[0] = '\0';
        } else if (type == 'E') {
            char code[8];
            char msg[512];
            cl_parse_error(&body, code, sizeof(code), msg, sizeof(msg));
            str_copy(c->last_error, sizeof(c->last_error), msg);
            str_copy(c->last_code, sizeof(c->last_code), code);
            cli_result_free(&cur);
            memset(&cur, 0, sizeof(cur));
            rc = -1;
        } else if (type == 'Z') {
            c->txn_status = body.len > 0 ? (unsigned char)body.data[0] : 'I';
            buf_free(&body);
            break;
        } else if (type == 'I') {
            /* empty query */
        } else if (type == 'N') {
            /* notice */
        }
        buf_free(&body);
    }
    if (cur.ncols > 0) cli_result_print(&cur, mode, expanded);
    cli_result_free(&cur);
    if (timing) {
        long long us = now_us() - t0;
        if (rc == 0) fprintf(stderr, "Time: %.3f ms\n", (double)us / 1000.0);
    }
    (void)had_result;
    return rc;
}

/* Meta-command handling; returns 1 if the line was a meta-command. */
static int handle_meta(Client *c, const char *line, const char *mode, int *expanded, int *timing) {
    if (line[0] != '\\') return 0;
    char cmd[64];
    char arg[128];
    arg[0] = '\0';
    int k = 0;
    const char *p = line + 1;
    while (*p && !isspace((unsigned char)*p) && k < (int)sizeof(cmd) - 1) cmd[k++] = *p++;
    cmd[k] = '\0';
    while (*p && isspace((unsigned char)*p)) p++;
    str_copy(arg, sizeof(arg), p);
    size_t al = strlen(arg);
    while (al > 0 && (arg[al - 1] == '\n' || arg[al - 1] == '\r' || arg[al - 1] == ' ')) arg[--al] = '\0';
    if (strcmp(cmd, "q") == 0 || strcmp(cmd, "quit") == 0) {
        return 2;
    }
    if (strcmp(cmd, "?") == 0 || strcmp(cmd, "h") == 0 || strcmp(cmd, "help") == 0) {
        printf("cpg meta-commands:\n"
               "  \\dt            list tables\n"
               "  \\d [table]     describe a table (or list tables)\n"
               "  \\l             list databases\n"
               "  \\x             toggle expanded output\n"
               "  \\timing        toggle query timing\n"
               "  \\conninfo      show connection info\n"
               "  \\q             quit\n");
        return 1;
    }
    if (strcmp(cmd, "dt") == 0) {
        client_query(c, "SHOW TABLES", mode, *expanded, 0, *timing);
        return 1;
    }
    if (strcmp(cmd, "d") == 0) {
        char sql[256];
        if (arg[0]) snprintf(sql, sizeof(sql), "DESCRIBE %s", arg);
        else snprintf(sql, sizeof(sql), "SHOW TABLES");
        client_query(c, sql, mode, *expanded, 0, *timing);
        return 1;
    }
    if (strcmp(cmd, "l") == 0) {
        printf("  database: %s\n", c->database);
        return 1;
    }
    if (strcmp(cmd, "x") == 0) {
        *expanded = !*expanded;
        printf("Expanded display is %s.\n", *expanded ? "on" : "off");
        return 1;
    }
    if (strcmp(cmd, "timing") == 0) {
        *timing = !*timing;
        printf("Timing is %s.\n", *timing ? "on" : "off");
        return 1;
    }
    if (strcmp(cmd, "conninfo") == 0) {
        printf("You are connected to database \"%s\" as user \"%s\" on host \"%s\" at port %d.\n", c->database, c->user, c->host, c->port);
        return 1;
    }
    if (strcmp(cmd, "echo") == 0) {
        printf("%s\n", arg);
        return 1;
    }
    printf("invalid meta-command: \\%s (try \\? for help)\n", cmd);
    return 1;
}

static int cli_interactive(Client *c, const char *mode) {
    char line[4096];
    Buf stmt;
    buf_init(&stmt);
    int expanded = 0;
    int timing = 0;
    int quit = 0;
    while (!quit) {
        if (stmt.len == 0) {
            if (c->txn_status == 'T') printf("%s=*> ", c->database);
            else if (c->txn_status == 'E') printf("%s=!> ", c->database);
            else printf("%s=> ", c->database);
        } else {
            printf("%s-> ", c->database);
        }
        fflush(stdout);
        if (fgets(line, sizeof(line), stdin) == nullptr) break;
        if (stmt.len == 0) {
            int m = handle_meta(c, line, mode, &expanded, &timing);
            if (m == 2) break;
            if (m == 1) continue;
        }
        buf_adds(&stmt, line);
        /* execute if the buffer ends with a semicolon (ignoring trailing whitespace) */
        const char *q = stmt.data;
        const char *last_semi = nullptr;
        int in_str = 0;
        for (const char *p = q; *p; p++) {
            if (*p == '\'') in_str = !in_str;
            else if (*p == ';' && !in_str) last_semi = p;
        }
        int trailing_ok = 0;
        if (last_semi) {
            trailing_ok = 1;
            for (const char *t = last_semi + 1; *t; t++) {
                if (!isspace((unsigned char)*t)) {
                    trailing_ok = 0;
                    break;
                }
            }
        }
        if (last_semi && trailing_ok) {
            if (client_query(c, q, mode, expanded, 1, timing) != 0) {
                fprintf(stderr, "ERROR: %s\n", c->last_error);
            }
            stmt.len = 0;
            if (stmt.data) stmt.data[0] = '\0';
        }
    }
    buf_free(&stmt);
    return 0;
}

static void print_usage(void) {
    printf("cpg %s — PostgreSQL-inspired client-server database in Modern C+\n"
           "\n"
           "USAGE:\n"
           "  cpg serve [options]            start the database server\n"
           "  cpg initdb <dir>               initialise a data directory\n"
           "  cpg [connection options]       psql-like interactive client\n"
           "  cpg [connection options] -c SQL | -f FILE\n"
           "  cpg --selftest | --version | --help\n"
           "\n"
           "SERVER OPTIONS:\n"
           "  --data DIR                     data directory (default ./cpgdata)\n"
           "  --host ADDR                    listen address (default 127.0.0.1)\n"
           "  --port N                       listen port (default 5432; 0 picks a free port)\n"
           "  --auth trust|md5|scram-sha-256 authentication method (default trust)\n"
           "  --user NAME:PASSWORD           add an authentication user (repeatable)\n"
           "  --max-connections N            connection limit (default 64)\n"
           "  --wal-sync on|off              fsync each commit (default on)\n"
           "  --log FILE                     write server log to FILE\n"
           "\n"
           "CLIENT OPTIONS:\n"
           "  -h, --host ADDR                server host (default 127.0.0.1)\n"
           "  -p, --port N                   server port (default 5432)\n"
           "  -U, --user NAME                user name (default cpg)\n"
           "  -d, --dbname NAME              database name (default cpg)\n"
           "  -W, --password                 force password prompt\n"
           "  -c, --command SQL              run one SQL string and exit\n"
           "  -f, --file FILE                run SQL from FILE and exit\n"
           "  --csv | --json | --tuples-only output formats\n"
           "\n"
           "ENVIRONMENT:\n"
           "  CPGHOST, CPGPORT, CPGUSER, CPGDATABASE, CPGPASSWORD\n",
           CPG_VERSION);
}

/* ================================================================== */
/* Selftest                                                            */
/* ================================================================== */

static int g_st_pass = 0;
static int g_st_fail = 0;

static void st_check(int cond, const char *name) {
    if (cond) {
        g_st_pass++;
        printf("ok %d - %s\n", g_st_pass + g_st_fail, name);
    } else {
        g_st_fail++;
        printf("not ok %d - %s\n", g_st_pass + g_st_fail, name);
    }
}

static void st_eq(const char *got, const char *want, const char *name) {
    int ok = got && want && strcmp(got, want) == 0;
    if (!ok) {
        printf("# got:  '%s'\n# want: '%s'\n", got ? got : "(null)", want ? want : "(null)");
    }
    st_check(ok, name);
}

static void rm_tree_files(const char *dir) {
    char path[1200];
    const char *names[] = {"cpg.wal", "cpg.wal.wtmp", "cpg.snapshot", "cpg.snapshot.tmp", "cpg.wal.tmp", nullptr};
    for (int i = 0; names[i]; i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        unlink(path);
    }
    rmdir(dir);
}

/* Run one statement; render all result rows as "a|b;c|d" into out. Returns 0 ok. */
static int st_run(Session *S, const char *sql, Buf *out) {
    Result res[4];
    int nres = 0;
    int rc = session_exec_sql(S, sql, res, 4, &nres, nullptr);
    if (out) {
        buf_reserve(out, 1);
        out->len = 0;
        out->data[0] = '\0';
        int wrote_any = 0;
        for (int i = 0; i < nres; i++) {
            for (int r = 0; r < res[i].nrows; r++) {
                if (wrote_any) buf_addc(out, ';');
                wrote_any = 1;
                for (int c = 0; c < res[i].ncols; c++) {
                    if (c > 0) buf_addc(out, '|');
                    if (res[i].rows[r][c].type == VAL_NULL) buf_adds(out, "NULL");
                    else val_render(&res[i].rows[r][c], out);
                }
            }
        }
        if (out->data) out->data[out->len] = '\0';
    }
    for (int i = 0; i < nres; i++) result_free(&res[i]);
    return rc;
}

static int run_selftest(void) {
    Buf out;
    buf_init(&out);
    printf("TAP version 13\n");

    /* --- crypto --- */
    char hex[80];
    md5_hex("abc", 3, hex);
    st_eq(hex, "900150983cd24fb0d6963f7d28e17f72", "md5 RFC 1321 vector");
    unsigned char dig[32];
    sha256_buf("abc", 3, dig);
    hex_encode(dig, 32, hex);
    st_eq(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256 FIPS 180-4 vector");
    unsigned char key[20];
    memset(key, 0x0b, 20);
    unsigned char mac[32];
    hmac_sha256(key, 20, (const unsigned char *)"Hi There", 8, mac);
    hex_encode(mac, 32, hex);
    st_eq(hex, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7", "hmac-sha256 RFC 4231 case 1");
    unsigned char dk[32];
    pbkdf2_sha256((const unsigned char *)"password", 8, (const unsigned char *)"salt", 4, 1, dk);
    hex_encode(dk, 32, hex);
    st_eq(hex, "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b", "pbkdf2-hmac-sha256 iteration 1");
    pbkdf2_sha256((const unsigned char *)"password", 8, (const unsigned char *)"salt", 4, 2, dk);
    hex_encode(dk, 32, hex);
    st_eq(hex, "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43", "pbkdf2-hmac-sha256 iteration 2");
    Buf b64;
    buf_init(&b64);
    base64_encode((const unsigned char *)"hello world", 11, &b64);
    st_eq(b64.data, "aGVsbG8gd29ybGQ=", "base64 encode");
    unsigned char dec[64];
    int dl = base64_decode("aGVsbG8gd29ybGQ=", dec, sizeof(dec));
    dec[dl >= 0 ? dl : 0] = '\0';
    st_eq((const char *)dec, "hello world", "base64 decode");
    buf_free(&b64);

    /* --- parser --- */
    ParseResult pr = parse_sql("SELECT a, count(*) FROM t WHERE a = $2 AND b LIKE 'x%' ORDER BY a DESC LIMIT 3");
    st_check(pr.nstmts == 1 && pr.nparams == 2 && pr.error[0] == '\0', "parser handles SELECT with params");
    parse_result_free(&pr);
    pr = parse_sql("SELEC 1");
    st_check(pr.error[0] != '\0' && strcmp(pr.errcode, "42601") == 0, "parser rejects syntax error with 42601");
    parse_result_free(&pr);
    pr = parse_sql("SELECT 'unterminated");
    st_check(pr.error[0] != '\0', "parser rejects unterminated string");
    parse_result_free(&pr);
    pr = parse_sql("INSERT INTO t VALUES (1, 'a'), (2, 'b'); UPDATE t SET x = 1 WHERE id = 1;");
    st_check(pr.nstmts == 2 && pr.error[0] == '\0', "parser splits multiple statements");
    parse_result_free(&pr);

    /* --- engine + SQL --- */
    char dir[256];
    snprintf(dir, sizeof(dir), "/tmp/cpg_selftest_%d", (int)getpid());
    rm_tree_files(dir);
    char err[256];
    Engine *E = engine_open(dir, 0, err, sizeof(err));
    st_check(E != nullptr, "engine opens fresh directory");
    if (!E) return 1;
    Session S;
    session_init(&S, E);
    st_check(st_run(&S, "CREATE TABLE t (id INT PRIMARY KEY, name TEXT NOT NULL, score INT DEFAULT 0)", nullptr) == 0, "CREATE TABLE with constraints");
    st_check(st_run(&S, "INSERT INTO t VALUES (1,'alice',10),(2,'bob',20),(3,'carol',30)", &out) == 0 && strcmp(out.data, "") == 0, "multi-row INSERT");
    st_check(st_run(&S, "SELECT id, name, score FROM t ORDER BY id", &out) == 0, "SELECT ORDER BY");
    st_eq(out.data, "1|alice|10;2|bob|20;3|carol|30", "SELECT returns inserted rows in order");
    st_check(st_run(&S, "SELECT count(*), sum(score), min(score), max(score), avg(score) FROM t", &out) == 0, "aggregate query");
    st_eq(out.data, "3|60|10|30|20.0", "aggregates compute count/sum/min/max/avg");
    st_check(st_run(&S, "SELECT name FROM t WHERE score > 15 AND name LIKE 'b%' ORDER BY name", &out) == 0, "WHERE with LIKE");
    st_eq(out.data, "bob", "LIKE and numeric filter");
    st_check(st_run(&S, "INSERT INTO t VALUES (1,'dup',0)", nullptr) != 0 && strcmp(S.err_code, "23505") == 0, "unique violation reports 23505");
    st_check(st_run(&S, "INSERT INTO t VALUES (4,NULL,0)", nullptr) != 0 && strcmp(S.err_code, "23502") == 0, "not-null violation reports 23502");
    st_check(st_run(&S, "SELECT nope FROM t", nullptr) != 0 && strcmp(S.err_code, "42703") == 0, "unknown column reports 42703");
    st_check(st_run(&S, "SELECT * FROM missing", nullptr) != 0 && strcmp(S.err_code, "42P01") == 0, "unknown table reports 42P01");
    st_check(st_run(&S, "SELECT 1/0", nullptr) != 0 && strcmp(S.err_code, "22012") == 0, "division by zero reports 22012");
    st_check(st_run(&S, "UPDATE t SET score = score + 5 WHERE id = 2", nullptr) == 0, "UPDATE statement");
    st_check(st_run(&S, "SELECT score FROM t WHERE id = 2", &out) == 0, "SELECT after UPDATE");
    st_eq(out.data, "25", "UPDATE applied");
    st_check(st_run(&S, "DELETE FROM t WHERE id = 3", nullptr) == 0, "DELETE statement");
    st_check(st_run(&S, "SELECT count(*) FROM t", &out) == 0 && strcmp(out.data, "2") == 0, "row count after DELETE");
    st_check(st_run(&S, "BEGIN; INSERT INTO t VALUES (9,'x',1); ROLLBACK; SELECT count(*) FROM t", &out) == 0 && strcmp(out.data, "2") == 0, "ROLLBACK undoes insert");
    st_check(st_run(&S, "BEGIN; INSERT INTO t VALUES (9,'x',1); COMMIT; SELECT count(*) FROM t", &out) == 0 && strcmp(out.data, "3") == 0, "COMMIT keeps insert");

    /* --- MVCC snapshot isolation with two sessions --- */
    Session A, B;
    session_init(&A, E);
    session_init(&B, E);
    st_check(st_run(&A, "BEGIN", nullptr) == 0 && st_run(&B, "BEGIN", nullptr) == 0, "two concurrent transactions begin");
    st_check(st_run(&A, "UPDATE t SET score = 99 WHERE id = 1", nullptr) == 0, "txn A updates row");
    st_check(st_run(&B, "SELECT score FROM t WHERE id = 1", &out) == 0 && strcmp(out.data, "10") == 0, "txn B does not see uncommitted A");
    st_check(st_run(&B, "UPDATE t SET score = 77 WHERE id = 1", nullptr) != 0 && strcmp(B.err_code, "40001") == 0, "concurrent update raises serialization failure 40001");
    st_check(st_run(&A, "COMMIT", nullptr) == 0, "txn A commits");
    st_check(st_run(&B, "ROLLBACK", nullptr) == 0, "txn B rolls back");
    st_check(st_run(&B, "SELECT score FROM t WHERE id = 1", &out) == 0 && strcmp(out.data, "99") == 0, "committed value visible to new statement");
    st_run(&B, "DELETE FROM t WHERE id = 9", nullptr);

    /* --- B-tree index + planner --- */
    st_check(st_run(&A, "CREATE TABLE big (id INT PRIMARY KEY, v TEXT, n INT)", nullptr) == 0, "create indexed table");
    st_check(st_run(&A, "CREATE INDEX big_n_idx ON big (n)", nullptr) == 0, "create secondary index");
    for (int batch = 0; batch < 20; batch++) {
        Buf sql;
        buf_init(&sql);
        buf_adds(&sql, "INSERT INTO big VALUES ");
        for (int i = 0; i < 50; i++) {
            int id = batch * 50 + i;
            if (i > 0) buf_addc(&sql, ',');
            buf_addf(&sql, "(%d,'row-%03d',%d)", id, id, (id * 37) % 1000);
        }
        int rc = st_run(&A, sql.data, nullptr);
        buf_free(&sql);
        if (rc != 0) break;
    }
    st_check(st_run(&A, "SELECT count(*) FROM big", &out) == 0 && strcmp(out.data, "1000") == 0, "1000 rows inserted through B-tree indexes");
    st_check(st_run(&A, "SELECT id FROM big WHERE id = 777", &out) == 0 && strcmp(out.data, "777") == 0, "primary key index lookup");
    st_check(st_run(&A, "SELECT count(*) FROM big WHERE n >= 900 AND n < 950", &out) == 0 && strcmp(out.data, "50") == 0, "range scan via secondary index");
    st_check(st_run(&A, "EXPLAIN SELECT id FROM big WHERE id = 5", &out) == 0 && strstr(out.data, "Index Scan using big_pkey") != nullptr, "planner picks Index Scan for key equality");
    st_check(st_run(&A, "EXPLAIN SELECT id FROM big WHERE v = 'row-001'", &out) == 0 && strstr(out.data, "Seq Scan") != nullptr, "planner picks Seq Scan for unindexed column");
    pthread_mutex_lock(&E->mu);
    int verified = engine_verify(E);
    pthread_mutex_unlock(&E->mu);
    st_check(verified == 1, "B-tree invariants and index/heap consistency verify");

    /* --- persistence: WAL replay + checkpoint --- */
    st_check(st_run(&A, "SELECT count(*) FROM big WHERE n = 0", &out) == 0, "query before restart");
    int c_before = atoi(out.data);
    engine_close(E);
    E = engine_open(dir, 0, err, sizeof(err));
    st_check(E != nullptr, "engine reopens from WAL");
    session_init(&A, E);
    st_check(st_run(&A, "SELECT count(*) FROM big", &out) == 0 && strcmp(out.data, "1000") == 0, "WAL replay restores 1000 rows");
    st_check(st_run(&A, "SELECT count(*) FROM big WHERE n = 0", &out) == 0 && atoi(out.data) == c_before, "recovered index returns same range count");
    st_check(st_run(&A, "SELECT id FROM big WHERE id = 777", &out) == 0 && strcmp(out.data, "777") == 0, "recovered B-tree serves key lookup");
    st_check(st_run(&A, "CHECKPOINT", nullptr) == 0, "CHECKPOINT writes snapshot");
    st_check(st_run(&A, "INSERT INTO big VALUES (5000,'after-ckpt',42)", nullptr) == 0, "write after checkpoint");
    engine_close(E);
    E = engine_open(dir, 0, err, sizeof(err));
    session_init(&A, E);
    st_check(st_run(&A, "SELECT v FROM big WHERE id = 5000", &out) == 0 && strcmp(out.data, "after-ckpt") == 0, "snapshot + WAL replay after checkpoint");
    st_check(st_run(&A, "SELECT count(*) FROM big", &out) == 0 && strcmp(out.data, "1001") == 0, "row count after snapshot + WAL replay");
    engine_close(E);
    rm_tree_files(dir);

    buf_free(&out);
    printf("1..%d\n", g_st_pass + g_st_fail);
    printf("# passed %d, failed %d\n", g_st_pass, g_st_fail);
    return g_st_fail == 0 ? 0 : 1;
}

/* ================================================================== */
/* server                                                              */
/* ================================================================== */

typedef struct {
    AuthConfig auth;
    Engine *E;
    FILE *logf;
    long long next_conn_id;
    int active_conns;
} ServerState;

static ServerState g_srv;

static void srv_log(const char *fmt, ...) {
    if (!g_srv.logf) return;
    char ts[32];
    time_t t = time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
    fprintf(g_srv.logf, "%s ", ts);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_srv.logf, fmt, ap);
    va_end(ap);
    fprintf(g_srv.logf, "\n");
    fflush(g_srv.logf);
}

static int cmd_initdb(int argc, char **argv) {
    const char *dir = argc > 2 ? argv[2] : "./cpgdata";
    char err[256];
    mkdir(dir, 0755);
    Engine *E = engine_open(dir, 1, err, sizeof(err));
    if (!E) {
        fprintf(stderr, "cpg initdb: %s\n", err);
        return 1;
    }
    if (engine_checkpoint(E) != 0) {
        fprintf(stderr, "cpg initdb: %s\n", E->err_msg);
        engine_close(E);
        return 1;
    }
    engine_close(E);
    printf("cpg initdb: data directory %s initialised\n", dir);
    return 0;
}

static int cmd_serve(int argc, char **argv) {
    const char *data = "./cpgdata";
    const char *host = "127.0.0.1";
    int port = 5432;
    int max_conns = 64;
    int wal_sync = 1;
    const char *log_path = nullptr;
    memset(&g_srv.auth, 0, sizeof(g_srv.auth));
    g_srv.auth.mode = 0;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--data") == 0 && i + 1 < argc) data = argv[++i];
        else if (strncmp(a, "--data=", 7) == 0) data = a + 7;
        else if (strcmp(a, "--host") == 0 && i + 1 < argc) host = argv[++i];
        else if (strncmp(a, "--host=", 7) == 0) host = a + 7;
        else if (strcmp(a, "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strncmp(a, "--port=", 7) == 0) port = atoi(a + 7);
        else if (strcmp(a, "--max-connections") == 0 && i + 1 < argc) max_conns = atoi(argv[++i]);
        else if (strncmp(a, "--max-connections=", 18) == 0) max_conns = atoi(a + 18);
        else if (strcmp(a, "--log") == 0 && i + 1 < argc) log_path = argv[++i];
        else if (strncmp(a, "--log=", 6) == 0) log_path = a + 6;
        else if (strcmp(a, "--wal-sync") == 0 && i + 1 < argc) wal_sync = strcmp(argv[++i], "off") != 0;
        else if (strncmp(a, "--wal-sync=", 11) == 0) wal_sync = strcmp(a + 11, "off") != 0;
        else if (strcmp(a, "--auth") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "md5") == 0) g_srv.auth.mode = 1;
            else if (strcmp(m, "scram-sha-256") == 0) g_srv.auth.mode = 2;
            else if (strcmp(m, "trust") == 0) g_srv.auth.mode = 0;
            else {
                fprintf(stderr, "cpg serve: unknown auth method \"%s\"\n", m);
                return 2;
            }
        } else if (strncmp(a, "--auth=", 7) == 0) {
            const char *m = a + 7;
            if (strcmp(m, "md5") == 0) g_srv.auth.mode = 1;
            else if (strcmp(m, "scram-sha-256") == 0) g_srv.auth.mode = 2;
            else if (strcmp(m, "trust") == 0) g_srv.auth.mode = 0;
            else {
                fprintf(stderr, "cpg serve: unknown auth method \"%s\"\n", m);
                return 2;
            }
        } else if (strcmp(a, "--user") == 0 && i + 1 < argc) {
            if (auth_add_user(&g_srv.auth, argv[++i]) != 0) {
                fprintf(stderr, "cpg serve: bad --user (expected name:password)\n");
                return 2;
            }
        } else if (strncmp(a, "--user=", 7) == 0) {
            if (auth_add_user(&g_srv.auth, a + 7) != 0) {
                fprintf(stderr, "cpg serve: bad --user (expected name:password)\n");
                return 2;
            }
        } else if (strcmp(a, "--help") == 0) {
            print_usage();
            return 0;
        } else {
            fprintf(stderr, "cpg serve: unknown option \"%s\"\n", a);
            return 2;
        }
    }
    if (g_srv.auth.mode != 0 && g_srv.auth.nusers == 0) {
        fprintf(stderr, "cpg serve: --auth %s requires at least one --user name:password\n", auth_mode_name(g_srv.auth.mode));
        return 2;
    }
    char err[256];
    mkdir(data, 0755);
    Engine *E = engine_open(data, wal_sync, err, sizeof(err));
    if (!E) {
        fprintf(stderr, "cpg serve: %s\n", err);
        return 1;
    }
    E->max_connections = max_conns;
    str_copy(E->auth_method, sizeof(E->auth_method), auth_mode_name(g_srv.auth.mode));
    str_copy(E->listen_host, sizeof(E->listen_host), host);
    E->listen_port = port;
    g_srv.E = E;
    if (log_path) {
        g_srv.logf = fopen(log_path, "a");
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) {
        fprintf(stderr, "cpg serve: socket: %s\n", strerror(errno));
        return 1;
    }
    int yes = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        fprintf(stderr, "cpg serve: invalid listen address \"%s\"\n", host);
        close(lfd);
        return 2;
    }
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "cpg serve: bind %s:%d: %s\n", host, port, strerror(errno));
        close(lfd);
        return 1;
    }
    if (listen(lfd, 128) != 0) {
        fprintf(stderr, "cpg serve: listen: %s\n", strerror(errno));
        close(lfd);
        return 1;
    }
    if (port == 0) {
        socklen_t alen = sizeof(addr);
        getsockname(lfd, (struct sockaddr *)&addr, &alen);
        port = ntohs(addr.sin_port);
        E->listen_port = port;
    }
    printf("cpg server listening on %s:%d (data=%s auth=%s max_connections=%d wal_sync=%s)\n", host, port, data,
           auth_mode_name(g_srv.auth.mode), max_conns, wal_sync ? "on" : "off");
    fflush(stdout);
    srv_log("listening on %s:%d data=%s auth=%s", host, port, data, auth_mode_name(g_srv.auth.mode));
    while (!g_shutdown) {
        struct pollfd pfd;
        pfd.fd = lfd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, 250);
        if (pr <= 0) continue;
        int cfd = accept(lfd, nullptr, nullptr);
        if (cfd < 0) continue;
        if (g_conn_count >= max_conns) {
            close(cfd);
            continue;
        }
        ConnArgs *args = (ConnArgs *)calloc(1, sizeof(ConnArgs));
        args->E = E;
        args->fd = cfd;
        args->auth = &g_srv.auth;
        args->conn_id = ++g_srv.next_conn_id;
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&th, &attr, connection_thread, args) != 0) {
            close(cfd);
            cplus_free_registered(args, __FILE__, __LINE__);
        }
        pthread_attr_destroy(&attr);
    }
    close(lfd);
    /* give in-flight statements a moment, then checkpoint */
    usleep(100000);
    pthread_mutex_lock(&E->mu);
    engine_checkpoint(E);
    pthread_mutex_unlock(&E->mu);
    engine_close(E);
    if (g_srv.logf) fclose(g_srv.logf);
    return 0;
}

static int cmd_client(int argc, char **argv) {
    Client c;
    memset(&c, 0, sizeof(c));
    const char *host = getenv("CPGHOST");
    const char *port_s = getenv("CPGPORT");
    const char *user = getenv("CPGUSER");
    const char *db = getenv("CPGDATABASE");
    const char *pw = getenv("CPGPASSWORD");
    str_copy(c.host, sizeof(c.host), host && host[0] ? host : "127.0.0.1");
    c.port = port_s && port_s[0] ? atoi(port_s) : 5432;
    str_copy(c.user, sizeof(c.user), user && user[0] ? user : "cpg");
    str_copy(c.database, sizeof(c.database), db && db[0] ? db : "cpg");
    if (pw && pw[0]) {
        str_copy(c.password, sizeof(c.password), pw);
        c.has_password = 1;
    }
    const char *commands[32];
    int ncommands = 0;
    const char *file = nullptr;
    const char *mode = "table";
    int timing = 0;
    int force_pw = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--host") == 0) {
            if (i + 1 < argc) str_copy(c.host, sizeof(c.host), argv[++i]);
        } else if (strncmp(a, "--host=", 7) == 0) str_copy(c.host, sizeof(c.host), a + 7);
        else if (strcmp(a, "-p") == 0 || strcmp(a, "--port") == 0) {
            if (i + 1 < argc) c.port = atoi(argv[++i]);
        } else if (strncmp(a, "--port=", 7) == 0) c.port = atoi(a + 7);
        else if (strcmp(a, "-U") == 0 || strcmp(a, "--user") == 0) {
            if (i + 1 < argc) str_copy(c.user, sizeof(c.user), argv[++i]);
        } else if (strncmp(a, "--user=", 7) == 0) str_copy(c.user, sizeof(c.user), a + 7);
        else if (strcmp(a, "-d") == 0 || strcmp(a, "--dbname") == 0) {
            if (i + 1 < argc) str_copy(c.database, sizeof(c.database), argv[++i]);
        } else if (strncmp(a, "--dbname=", 9) == 0) str_copy(c.database, sizeof(c.database), a + 9);
        else if (strcmp(a, "-c") == 0 || strcmp(a, "--command") == 0) {
            if (i + 1 < argc && ncommands < 32) commands[ncommands++] = argv[++i];
        } else if (strcmp(a, "-f") == 0 || strcmp(a, "--file") == 0) {
            if (i + 1 < argc) file = argv[++i];
        } else if (strcmp(a, "--csv") == 0) mode = "csv";
        else if (strcmp(a, "--json") == 0) mode = "json";
        else if (strcmp(a, "--tuples-only") == 0 || strcmp(a, "-t") == 0) mode = "tuples";
        else if (strcmp(a, "--timing") == 0) timing = 1;
        else if (strcmp(a, "-W") == 0 || strcmp(a, "--password") == 0) force_pw = 1;
        else if (strcmp(a, "--help") == 0) {
            print_usage();
            return 0;
        } else if (strcmp(a, "--version") == 0) {
            printf("cpg %s (PostgreSQL 16 wire protocol v3 subset)\n", CPG_VERSION);
            return 0;
        } else if (a[0] == '-') {
            fprintf(stderr, "cpg: unknown option \"%s\" (try --help)\n", a);
            return 2;
        } else {
            str_copy(c.database, sizeof(c.database), a);
        }
    }
    if (force_pw && !c.has_password && isatty(0)) {
        cl_prompt_password(&c, "Password: ");
    }
    if (client_connect(&c) != 0) {
        fprintf(stderr, "cpg: %s\n", c.last_error);
        return 1;
    }
    int rc = 0;
    if (ncommands > 0) {
        for (int i = 0; i < ncommands; i++) {
            if (client_query(&c, commands[i], mode, 0, 0, timing) != 0) {
                fprintf(stderr, "ERROR: %s\n", c.last_error);
                rc = 1;
            }
        }
    } else if (file) {
        FILE *f = fopen(file, "rb");
        if (!f) {
            fprintf(stderr, "cpg: could not open %s: %s\n", file ? file : "", strerror(errno));
            close(c.fd);
            return 1;
        }
        Buf sql;
        buf_init(&sql);
        char chunk[4096];
        size_t n;
        while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) buf_add(&sql, chunk, n);
        fclose(f);
        if (client_query(&c, sql.data ? sql.data : "", mode, 0, 0, timing) != 0) {
            fprintf(stderr, "ERROR: %s\n", c.last_error);
            rc = 1;
        }
        buf_free(&sql);
    } else if (isatty(0)) {
        printf("cpg %s connected to %s:%d as %s (type \\? for help, \\q to quit)\n", CPG_VERSION, c.host, c.port, c.user);
        cli_interactive(&c, mode);
    } else {
        Buf sql;
        buf_init(&sql);
        char chunk[4096];
        size_t n;
        while ((n = fread(chunk, 1, sizeof(chunk), stdin)) > 0) buf_add(&sql, chunk, n);
        if (client_query(&c, sql.data ? sql.data : "", mode, 0, 0, timing) != 0) {
            fprintf(stderr, "ERROR: %s\n", c.last_error);
            rc = 1;
        }
        buf_free(&sql);
    }
    cl_send(&c, 'X', nullptr, 0);
    cl_flush(&c);
    close(c.fd);
    buf_free(&c.out);
    return rc;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage();
        return 0;
    }
    const char *a1 = argv[1];
    if (strcmp(a1, "--help") == 0 || strcmp(a1, "-?") == 0) {
        print_usage();
        return 0;
    }
    if (strcmp(a1, "--version") == 0 || strcmp(a1, "-V") == 0) {
        printf("cpg %s (PostgreSQL 16 wire protocol v3 subset, C+ 0.4.0-alpha)\n", CPG_VERSION);
        return 0;
    }
    if (strcmp(a1, "--selftest") == 0) {
        return run_selftest();
    }
    if (strcmp(a1, "serve") == 0) return cmd_serve(argc, argv);
    if (strcmp(a1, "initdb") == 0) return cmd_initdb(argc, argv);
    return cmd_client(argc, argv);
}
