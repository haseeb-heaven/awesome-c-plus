/* cssh - SSH-2 client in Modern C+.
 *
 * Transport : curve25519-sha256, ssh-ed25519 host keys, aes256/aes128-gcm@openssh.com
 * Auth      : publickey (ed25519), keyboard-interactive, password
 * Session   : interactive PTY shell, exec, window-change, exit status
 * Files     : SFTP v3 lite (ls, stat, get, put, mkdir, rm, rmdir, rename)
 * Hosts     : known_hosts (plain, wildcard, hashed |1|), accept-new / yes / no
 * Config    : ~/.ssh/config subset, ProxyJump (direct-tcpip), -o options
 */
#include "cssh_selftest.hp"

static const char *CSSH_VERSION_TEXT = "cssh 0.1.0\n";

static const char *CSSH_HELP =
    "cssh 0.1.0 - SSH-2 client in Modern C+\n"
    "\n"
    "Usage:\n"
    "  cssh [options] [user@]host [command...]     interactive shell, or run command\n"
    "  cssh [options] [user@]host sftp-ls [path]\n"
    "  cssh [options] [user@]host sftp-stat <path>\n"
    "  cssh [options] [user@]host sftp-get <remote> [local]\n"
    "  cssh [options] [user@]host sftp-put <local> [remote]\n"
    "  cssh [options] [user@]host sftp-mkdir <path>\n"
    "  cssh [options] [user@]host sftp-rm <path>\n"
    "  cssh [options] [user@]host sftp-rmdir <path>\n"
    "  cssh [options] [user@]host sftp-rename <old> <new>\n"
    "  cssh --selftest [--quiet]                   offline crypto/wire/config checks\n"
    "\n"
    "Options:\n"
    "  -p, --port N              connect to port N (default 22, or Port from config)\n"
    "  -l, --login USER          log in as USER (default: current user)\n"
    "  -i, --identity FILE       ed25519 private key (repeatable; default ~/.ssh/id_ed25519)\n"
    "  -F, --config FILE         ssh_config file (default ~/.ssh/config)\n"
    "  -o, --option KEY=VALUE    set one ssh_config option (repeatable)\n"
    "  -J, --proxy-jump [u@]h[:p]  connect through a jump host (ProxyJump; comma chain)\n"
    "  -t                        force pseudo-terminal allocation\n"
    "  -T                        disable pseudo-terminal allocation\n"
    "  -q, --quiet               suppress warnings\n"
    "  -v, --verbose             print protocol diagnostics to stderr\n"
    "      --host HOST           destination host without a positional argument\n"
    "      --timeout SECS        TCP connect timeout (default 15)\n"
    "      --known-hosts FILE    known_hosts file to use\n"
    "  -V, --version             print the version\n"
    "  -h, --help                this text\n"
    "\n"
    "Password authentication reads CSSH_PASSWORD from the environment, or prompts\n"
    "on /dev/tty when stdin is a terminal and BatchMode is off.\n"
    "\n"
    "Supported algorithms: kex curve25519-sha256 (+@libssh.org alias), host key\n"
    "ssh-ed25519, cipher aes256-gcm@openssh.com / aes128-gcm@openssh.com,\n"
    "identity keys ed25519 (unencrypted openssh-key-v1). Compression, rekeying,\n"
    "ssh-agent, certificates, ecdsa/rsa keys and DSA are not supported.\n";

static volatile sig_atomic_t g_winch = 0;
static volatile sig_atomic_t g_terminate = 0;

static void on_sigwinch(int sig) {
    (void)sig;
    g_winch = 1;
}

static void on_sigterm(int sig) {
    (void)sig;
    g_terminate = 1;
}

static int write_all_fd(int fd, const void *data, size_t n) {
    const unsigned char *p = (const unsigned char *)data;
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, p + off, n - off);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            return -1;
        }
        off += (size_t)w;
    }
    return 0;
}

static void tty_get_size(int fd, int *cols, int *rows) {
    struct winsize ws;
    if (ioctl(fd, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *cols = (int)ws.ws_col;
        *rows = (int)ws.ws_row;
    } else {
        *cols = 80;
        *rows = 24;
    }
}

static int tty_enter_raw(int fd, struct termios *saved) {
    if (tcgetattr(fd, saved) != 0)
        return -1;
    struct termios raw = *saved;
    raw.c_iflag &= (unsigned int)~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= (unsigned int)~(OPOST);
    raw.c_cflag |= (unsigned int)(CS8);
    raw.c_lflag &= (unsigned int)~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    return tcsetattr(fd, TCSAFLUSH, &raw);
}

struct CsCli {
    struct CsOptions o;
    int help;
    int version;
    int selftest;
    int quiet;
    char dest[512];
    int have_dest;
    char user_part[64];
    int have_user_part;
    char command[4096];
    int have_command;
    char sftp_op[32];
    char sftp_a1[1024];
    char sftp_a2[1024];
};

static int parse_dest(struct CsCli *cli) {
    char tmp[512];
    cssh_strlcpy(tmp, cli->dest, sizeof(tmp));
    char *at = strchr(tmp, '@');
    if (at != NULL) {
        *at = 0;
        cssh_strlcpy(cli->user_part, tmp, sizeof(cli->user_part));
        cli->have_user_part = 1;
        cssh_strlcpy(cli->o.host_arg, at + 1, sizeof(cli->o.host_arg));
    } else {
        cssh_strlcpy(cli->o.host_arg, tmp, sizeof(cli->o.host_arg));
    }
    if (cli->o.host_arg[0] == 0)
        return -1;
    return 0;
}

/* Splits a ProxyJump spec "[user@]host[:port]". */
static int parse_jump(const char *spec, char *user, size_t ucap, char *host, size_t hcap, int *port) {
    char tmp[512];
    cssh_strlcpy(tmp, spec, sizeof(tmp));
    user[0] = 0;
    *port = 22;
    char *at = strchr(tmp, '@');
    char *h = tmp;
    if (at != NULL) {
        *at = 0;
        cssh_strlcpy(user, tmp, ucap);
        h = at + 1;
    }
    /* host[:port], but keep bracketed [v6]:port intact */
    if (h[0] == '[') {
        char *close = strchr(h, ']');
        if (close == NULL)
            return -1;
        *close = 0;
        cssh_strlcpy(host, h + 1, hcap);
        if (close[1] == ':')
            *port = atoi(close + 2);
        return 0;
    }
    char *colon = strchr(h, ':');
    if (colon != NULL) {
        *colon = 0;
        *port = atoi(colon + 1);
    }
    cssh_strlcpy(host, h, hcap);
    if (host[0] == 0 || *port <= 0 || *port > 65535)
        return -1;
    return 0;
}

static int open_transport_chain(struct CsOptions *o, const char *password, int have_password,
                                struct CsTransport **out_tr, struct CsTransport **out_proxy, char *method,
                                size_t method_cap) {
    *out_proxy = NULL;
    struct CsVerifyCtx verify;
    memset(&verify, 0, sizeof(verify));
    verify.host = o->hostname;
    verify.port = o->port;
    verify.known_hosts = o->known_hosts;
    verify.strict = o->strict;
    verify.hash_known_hosts = o->hash_known_hosts;

    if (!o->has_proxy_jump) {
        struct CsTransport *tr = (struct CsTransport *)cssh_xmalloc(sizeof(struct CsTransport));
        tr_init(tr, o->verbose);
        if (cs_connect_transport(tr, o->hostname, o->port, o->connect_timeout, &verify) != 0) {
            fprintf(stderr, "cssh: %s\n", tr->err);
            tr_free(tr);
            free(tr);
            return 255;
        }
        if (verify.key_added && !o->quiet)
            fprintf(stderr, "Warning: Permanently added host key for %s:%d to %s\n", o->hostname, o->port, o->known_hosts);
        if (verify.key_nosave && !o->quiet)
            fprintf(stderr, "Warning: host key for %s:%d accepted without recording (StrictHostKeyChecking=no)\n", o->hostname, o->port);
        if (cs_userauth(tr, o, password, have_password, method, method_cap) != 0) {
            fprintf(stderr, "cssh: %s\n", tr->err);
            tr_free(tr);
            free(tr);
            return 255;
        }
        *out_tr = tr;
        return 0;
    }

    /* ProxyJump chain: each hop is authenticated, then a direct-tcpip channel
     * carries the next connection. */
    char hops[8][256];
    int nhops = 0;
    {
        char tmp[512];
        cssh_strlcpy(tmp, o->proxy_jump, sizeof(tmp));
        char *p = tmp;
        while (*p && nhops < 8) {
            char *comma = strchr(p, ',');
            if (comma != NULL)
                *comma = 0;
            char *s = cssh_trim(p);
            if (s[0] != 0) {
                cssh_strlcpy(hops[nhops], s, sizeof(hops[nhops]));
                nhops++;
            }
            if (comma == NULL)
                break;
            p = comma + 1;
        }
    }
    if (nhops == 0) {
        fprintf(stderr, "cssh: empty ProxyJump specification\n");
        return 255;
    }
    struct CsTransport *CPLUS_NULLABLE prev = NULL;
    uint32_t prev_chan = 0;
    struct CsTransport *CPLUS_NULLABLE first = NULL;
    for (int i = 0; i < nhops; i++) {
        char juser[64];
        char jhost[256];
        int jport = 22;
        if (parse_jump(hops[i], juser, sizeof(juser), jhost, sizeof(jhost), &jport) != 0) {
            fprintf(stderr, "cssh: invalid ProxyJump hop: %s\n", hops[i]);
            return 255;
        }
        struct CsVerifyCtx jv;
        memset(&jv, 0, sizeof(jv));
        jv.host = jhost;
        jv.port = jport;
        jv.known_hosts = o->known_hosts;
        jv.strict = o->strict;
        jv.hash_known_hosts = o->hash_known_hosts;
        struct CsOptions jo = *o;
        if (juser[0] != 0)
            cssh_strlcpy(jo.user, juser, sizeof(jo.user));
        if (i == 0) {
            struct CsTransport *tr = (struct CsTransport *)cssh_xmalloc(sizeof(struct CsTransport));
            tr_init(tr, o->verbose);
            if (cs_connect_transport(tr, jhost, jport, o->connect_timeout, &jv) != 0) {
                fprintf(stderr, "cssh: %s\n", tr->err);
                tr_free(tr);
                free(tr);
                return 255;
            }
            if (jv.key_added)
                fprintf(stderr, "Warning: Permanently added host key for %s:%d to %s\n", jhost, jport, o->known_hosts);
            if (cs_userauth(tr, &jo, password, have_password, method, method_cap) != 0) {
                fprintf(stderr, "cssh: jump host: %s\n", tr->err);
                tr_free(tr);
                free(tr);
                return 255;
            }
            first = tr;
            prev = tr;
        } else {
            if (prev == NULL) {
                fprintf(stderr, "cssh: proxy chain is broken\n");
                return 255;
            }
            struct CsTransport *tr = (struct CsTransport *)cssh_xmalloc(sizeof(struct CsTransport));
            tr_init(tr, o->verbose);
            tr->st.kind = CS_STREAM_CHANNEL;
            tr->st.outer = prev;
            tr->st.chan = prev_chan;
            tr->st.fd = -1;
            uint32_t next_chan = 0;
            if (cs_open_direct_tcpip(prev, jhost, jport, &next_chan) != 0) {
                fprintf(stderr, "cssh: proxy jump: %s\n", prev->err);
                tr_free(tr);
                free(tr);
                return 255;
            }
            if (tr_version_exchange(tr) != 0 || tr_kex(tr, &jv) != 0) {
                fprintf(stderr, "cssh: %s\n", tr->err);
                return 255;
            }
            if (cs_userauth(tr, &jo, password, have_password, method, method_cap) != 0) {
                fprintf(stderr, "cssh: jump host: %s\n", tr->err);
                return 255;
            }
            prev = tr;
            prev_chan = 0;
        }
    }
    /* final hop: the destination itself, carried over prev's direct-tcpip channel */
    if (prev == NULL) {
        fprintf(stderr, "cssh: proxy chain is broken\n");
        return 255;
    }
    struct CsTransport *tr = (struct CsTransport *)cssh_xmalloc(sizeof(struct CsTransport));
    tr_init(tr, o->verbose);
    uint32_t fchan = 0;
    if (cs_open_direct_tcpip(prev, o->hostname, o->port, &fchan) != 0) {
        fprintf(stderr, "cssh: proxy jump: %s\n", prev->err);
        tr_free(tr);
        free(tr);
        return 255;
    }
    tr->st.kind = CS_STREAM_CHANNEL;
    tr->st.outer = prev;
    tr->st.chan = fchan;
    tr->st.fd = -1;
    if (tr_version_exchange(tr) != 0 || tr_kex(tr, &verify) != 0) {
        fprintf(stderr, "cssh: %s\n", tr->err);
        return 255;
    }
    if (verify.key_added)
        fprintf(stderr, "Warning: Permanently added host key for %s:%d to %s\n", o->hostname, o->port, o->known_hosts);
    if (cs_userauth(tr, o, password, have_password, method, method_cap) != 0) {
        fprintf(stderr, "cssh: %s\n", tr->err);
        return 255;
    }
    *out_tr = tr;
    *out_proxy = first;
    return 0;
}

/* Runs an interactive shell or a remote command on an open channel. */
static int run_session(struct CsTransport *tr, struct CsOptions *o, const char *command, int have_cmd) {
    uint32_t chan = 0;
    if (cs_open_session(tr, &chan) != 0) {
        fprintf(stderr, "cssh: %s\n", tr->err);
        return 255;
    }
    struct CsChan *c = &tr->chans[chan];
    int use_pty = 0;
    if (o->tty_mode == 1)
        use_pty = 1;
    else if (o->tty_mode == 2)
        use_pty = 0;
    else
        use_pty = isatty(0) && isatty(1) && !have_cmd;
    int cols = 80;
    int rows = 24;
    if (use_pty) {
        tty_get_size(0, &cols, &rows);
        const char *term = getenv("TERM");
        if (term == NULL || term[0] == 0)
            term = "xterm-256color";
        int rc = cs_request_pty(tr, chan, term, cols, rows);
        if (rc != 1) {
            fprintf(stderr, "cssh: pty request failed%s%s\n", rc < 0 ? ": " : "", rc < 0 ? tr->err : "");
            return 255;
        }
    }
    int rc = have_cmd ? cs_request_exec(tr, chan, command) : cs_request_shell(tr, chan);
    if (rc < 0) {
        fprintf(stderr, "cssh: %s\n", tr->err);
        return 255;
    }
    if (rc == 0) {
        fprintf(stderr, "cssh: server refused %s request\n", have_cmd ? "exec" : "shell");
        return 255;
    }

    struct termios saved;
    int raw = 0;
    if (use_pty && isatty(0) && tty_enter_raw(0, &saved) == 0)
        raw = 1;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigwinch;
    sigaction(SIGWINCH, &sa, NULL);
    sa.sa_handler = on_sigterm;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    int stdin_open = 1;
    int code = 0;
    while (1) {
        if (c->rx.len > 0) {
            write_all_fd(1, c->rx.data, c->rx.len);
            buf_reset(&c->rx);
        }
        if (c->rx_err.len > 0) {
            write_all_fd(2, c->rx_err.data, c->rx_err.len);
            buf_reset(&c->rx_err);
        }
        if (c->got_close)
            break;
        if (tr_stream_has_buffered(tr)) {
            int bprc = tr_pump_once(tr, 0);
            if (bprc < 0) {
                fprintf(stderr, "cssh: %s\n", tr->err);
                code = 255;
                break;
            }
            continue;
        }
        if (g_winch) {
            g_winch = 0;
            if (use_pty) {
                tty_get_size(0, &cols, &rows);
                cs_window_change(tr, chan, cols, rows);
            }
        }
        if (g_terminate)
            break;
        struct pollfd pfds[2];
        int nfds = 0;
        int in_idx = -1;
        if (stdin_open) {
            in_idx = nfds;
            pfds[nfds].fd = 0;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }
        int sock_idx = nfds;
        pfds[nfds].fd = tr_poll_fd(tr);
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;
        int pr = poll(pfds, (nfds_t)nfds, 250);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            fprintf(stderr, "cssh: poll: %s\n", strerror(errno));
            code = 255;
            break;
        }
        if (pfds[sock_idx].revents & (POLLIN | POLLHUP | POLLERR)) {
            int prc = tr_pump_once(tr, 0);
            if (prc < 0) {
                fprintf(stderr, "cssh: %s\n", tr->err);
                code = 255;
                break;
            }
        }
        if (in_idx >= 0 && (pfds[in_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
            unsigned char buf[16384];
            ssize_t n = read(0, buf, sizeof(buf));
            if (n > 0) {
                if (chan_send_data(tr, chan, buf, (size_t)n) != 0) {
                    fprintf(stderr, "cssh: %s\n", tr->err);
                    code = 255;
                    break;
                }
            } else if (n == 0) {
                chan_send_eof(tr, chan);
                stdin_open = 0;
            } else if (errno != EINTR && errno != EAGAIN) {
                chan_send_eof(tr, chan);
                stdin_open = 0;
            }
        }
    }
    if (c->rx.len > 0) {
        write_all_fd(1, c->rx.data, c->rx.len);
        buf_reset(&c->rx);
    }
    if (c->rx_err.len > 0) {
        write_all_fd(2, c->rx_err.data, c->rx_err.len);
        buf_reset(&c->rx_err);
    }
    if (raw)
        tcsetattr(0, TCSAFLUSH, &saved);
    if (code != 0)
        return code;
    if (c->have_signal)
        return 255;
    if (c->have_exit)
        return c->exit_status & 0xff;
    return 0;
}

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static int sftp_download(struct CsSftp *s, const char *remote, const char *local, int quiet) {
    struct Buf handle;
    buf_init(&handle);
    if (sftp_open(s, remote, SFTP_FXF_READ, &handle) != 0) {
        buf_free(&handle);
        return -1;
    }
    struct Buf data;
    buf_init(&data);
    int rc = sftp_read_all(s, &handle, &data);
    sftp_close_handle(s, &handle);
    buf_free(&handle);
    if (rc != 0) {
        buf_free(&data);
        return -1;
    }
    char local_path[1024];
    if (local == NULL || local[0] == 0)
        local_path[0] = 0;
    else
        cssh_strlcpy(local_path, local, sizeof(local_path));
    if (local_path[0] == 0)
        cssh_strlcpy(local_path, base_name(remote), sizeof(local_path));
    struct stat stbuf;
    if (stat(local_path, &stbuf) == 0 && S_ISDIR(stbuf.st_mode)) {
        size_t l = strlen(local_path);
        snprintf(local_path + l, sizeof(local_path) - l, "/%s", base_name(remote));
    }
    FILE *f = fopen(local_path, "wb");
    if (f == NULL) {
        fprintf(stderr, "cssh: cannot create %s: %s\n", local_path, strerror(errno));
        buf_free(&data);
        return -1;
    }
    size_t wrote = data.len > 0 ? fwrite(data.data, 1, data.len, f) : 0;
    int bad = fclose(f) != 0 || wrote != data.len;
    if (bad) {
        fprintf(stderr, "cssh: failed writing %s: %s\n", local_path, strerror(errno));
        buf_free(&data);
        return -1;
    }
    if (!quiet)
        fprintf(stderr, "%s -> %s (%zu bytes)\n", remote, local_path, data.len);
    buf_free(&data);
    return 0;
}

static int sftp_upload(struct CsSftp *s, const char *local, const char *remote, int quiet) {
    struct Buf data;
    buf_init(&data);
    if (cssh_read_file(local, &data) != 0) {
        fprintf(stderr, "cssh: cannot read %s: %s\n", local, strerror(errno));
        buf_free(&data);
        return -1;
    }
    char remote_path[1024];
    if (remote == NULL || remote[0] == 0)
        cssh_strlcpy(remote_path, base_name(local), sizeof(remote_path));
    else
        cssh_strlcpy(remote_path, remote, sizeof(remote_path));
    struct Buf handle;
    buf_init(&handle);
    if (sftp_open(s, remote_path, SFTP_FXF_WRITE | SFTP_FXF_CREAT | SFTP_FXF_TRUNC, &handle) != 0) {
        buf_free(&handle);
        buf_free(&data);
        return -1;
    }
    int rc = sftp_write_all(s, &handle, data.data, data.len);
    sftp_close_handle(s, &handle);
    buf_free(&handle);
    if (rc != 0) {
        buf_free(&data);
        return -1;
    }
    if (!quiet)
        fprintf(stderr, "%s -> %s (%zu bytes)\n", local, remote_path, data.len);
    buf_free(&data);
    return 0;
}

static int run_sftp(struct CsTransport *tr, const struct CsCli *cli) {
    uint32_t chan = 0;
    if (cs_open_session(tr, &chan) != 0) {
        fprintf(stderr, "cssh: %s\n", tr->err);
        return 255;
    }
    int rc = cs_request_subsystem(tr, chan, "sftp");
    if (rc < 0) {
        fprintf(stderr, "cssh: %s\n", tr->err);
        return 255;
    }
    if (rc == 0) {
        fprintf(stderr, "cssh: server refused sftp subsystem\n");
        return 255;
    }
    struct CsSftp s;
    s.tr = tr;
    s.chan = chan;
    s.next_id = 1;
    if (sftp_init(&s) != 0) {
        fprintf(stderr, "cssh: %s\n", tr->err);
        return 1;
    }
    const char *op = cli->sftp_op;
    const char *a1 = cli->sftp_a1;
    const char *a2 = cli->sftp_a2;
    int quiet = cli->quiet || cli->o.verbose;
    int failed = 0;
    if (strcmp(op, "ls") == 0) {
        const char *path = a1[0] ? a1 : ".";
        struct Buf text;
        buf_init(&text);
        int count = 0;
        if (sftp_list_dir(&s, path, &text, &count) != 0) {
            fprintf(stderr, "cssh: %s\n", tr->err);
            buf_free(&text);
            return 1;
        }
        if (text.len > 0)
            write_all_fd(1, text.data, text.len);
        buf_free(&text);
    } else if (strcmp(op, "stat") == 0) {
        if (a1[0] == 0) {
            fprintf(stderr, "cssh: sftp-stat needs a path\n");
            return 2;
        }
        struct CsSftpStat st;
        if (sftp_stat_path(&s, a1, 1, &st) != 0) {
            fprintf(stderr, "cssh: %s\n", tr->err);
            return 1;
        }
        printf("%s size=%llu mode=%s%04o mtime=%u\n", a1, (unsigned long long)st.size,
               st.have_perms ? "" : "(unknown) ", st.have_perms ? (unsigned int)(st.perms & 07777u) : 0u,
               st.have_mtime ? (unsigned int)st.mtime : 0u);
    } else if (strcmp(op, "get") == 0) {
        if (a1[0] == 0) {
            fprintf(stderr, "cssh: sftp-get needs a remote path\n");
            return 2;
        }
        if (sftp_download(&s, a1, a2, quiet) != 0) {
            fprintf(stderr, "cssh: %s\n", tr->err);
            failed = 1;
        }
    } else if (strcmp(op, "put") == 0) {
        if (a1[0] == 0) {
            fprintf(stderr, "cssh: sftp-put needs a local path\n");
            return 2;
        }
        if (sftp_upload(&s, a1, a2, quiet) != 0) {
            fprintf(stderr, "cssh: %s\n", tr->err);
            failed = 1;
        }
    } else if (strcmp(op, "mkdir") == 0 || strcmp(op, "rm") == 0 || strcmp(op, "rmdir") == 0) {
        if (a1[0] == 0) {
            fprintf(stderr, "cssh: sftp-%s needs a path\n", op);
            return 2;
        }
        int code = strcmp(op, "mkdir") == 0 ? SFTP_FXP_MKDIR : (strcmp(op, "rm") == 0 ? SFTP_FXP_REMOVE : SFTP_FXP_RMDIR);
        if (sftp_simple_op(&s, code, a1, NULL, op) != 0) {
            fprintf(stderr, "cssh: %s\n", tr->err);
            failed = 1;
        }
    } else if (strcmp(op, "rename") == 0) {
        if (a1[0] == 0 || a2[0] == 0) {
            fprintf(stderr, "cssh: sftp-rename needs <old> <new>\n");
            return 2;
        }
        if (sftp_simple_op(&s, SFTP_FXP_RENAME, a1, a2, "rename") != 0) {
            fprintf(stderr, "cssh: %s\n", tr->err);
            failed = 1;
        }
    } else {
        fprintf(stderr, "cssh: unknown sftp operation: %s\n", op);
        return 2;
    }
    chan_send_close(tr, chan);
    return failed ? 1 : 0;
}

static int cssh_main(int argc, char **argv) {
    struct CsCli cli;
    memset(&cli, 0, sizeof(cli));
    opts_defaults(&cli.o);
    int i = 1;
    while (i < argc) {
        const char *a = argv[i];
        if (strcmp(a, "--") == 0) {
            i++;
            break;
        }
        if (a[0] != '-' || a[1] == 0)
            break;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            cli.help = 1;
        } else if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            cli.version = 1;
        } else if (strcmp(a, "--selftest") == 0) {
            cli.selftest = 1;
        } else if (strcmp(a, "--quiet") == 0) {
            cli.quiet = 1;
            cli.o.quiet = 1;
        } else if (strcmp(a, "-q") == 0) {
            cli.quiet = 1;
            cli.o.quiet = 1;
        } else if (strcmp(a, "-v") == 0 || strcmp(a, "--verbose") == 0) {
            cli.o.verbose = 1;
        } else if (strcmp(a, "-t") == 0) {
            cli.o.tty_mode = 1;
        } else if (strcmp(a, "-T") == 0) {
            cli.o.tty_mode = 2;
        } else if (strcmp(a, "-p") == 0 || strcmp(a, "--port") == 0 || strcmp(a, "-l") == 0 ||
                   strcmp(a, "--login") == 0 || strcmp(a, "-i") == 0 || strcmp(a, "--identity") == 0 ||
                   strcmp(a, "-F") == 0 || strcmp(a, "--config") == 0 || strcmp(a, "-o") == 0 ||
                   strcmp(a, "--option") == 0 || strcmp(a, "-J") == 0 || strcmp(a, "--proxy-jump") == 0 ||
                   strcmp(a, "--host") == 0 || strcmp(a, "--timeout") == 0 || strcmp(a, "--known-hosts") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cssh: option %s requires an argument\n", a);
                return 2;
            }
            const char *v = argv[++i];
            if (strcmp(a, "-p") == 0 || strcmp(a, "--port") == 0) {
                opts_apply(&cli.o, "Port", v, 1);
            } else if (strcmp(a, "-l") == 0 || strcmp(a, "--login") == 0) {
                opts_apply(&cli.o, "User", v, 1);
            } else if (strcmp(a, "-i") == 0 || strcmp(a, "--identity") == 0) {
                opts_add_identity(&cli.o, v);
            } else if (strcmp(a, "-F") == 0 || strcmp(a, "--config") == 0) {
                char exp[512];
                cssh_expand_tilde(v, exp, sizeof(exp));
                cssh_strlcpy(cli.o.config_file, exp, sizeof(cli.o.config_file));
                cli.o.config_file_set = 1;
            } else if (strcmp(a, "-o") == 0 || strcmp(a, "--option") == 0) {
                if (opts_apply_o(&cli.o, v) != 0) {
                    fprintf(stderr, "cssh: invalid -o option: %s\n", v);
                    return 2;
                }
            } else if (strcmp(a, "-J") == 0 || strcmp(a, "--proxy-jump") == 0) {
                opts_apply(&cli.o, "ProxyJump", v, 1);
            } else if (strcmp(a, "--host") == 0) {
                cssh_strlcpy(cli.dest, v, sizeof(cli.dest));
                cli.have_dest = 1;
            } else if (strcmp(a, "--timeout") == 0) {
                opts_apply(&cli.o, "ConnectTimeout", v, 1);
            } else if (strcmp(a, "--known-hosts") == 0) {
                opts_apply(&cli.o, "UserKnownHostsFile", v, 1);
            }
        } else {
            fprintf(stderr, "cssh: unknown option %s (try --help)\n", a);
            return 2;
        }
        i++;
    }
    if (cli.help) {
        fputs(CSSH_HELP, stdout);
        return 0;
    }
    if (cli.version) {
        fputs(CSSH_VERSION_TEXT, stdout);
        return 0;
    }
    if (cli.selftest)
        return cssh_run_selftest(cli.quiet);

    /* positionals */
    if (!cli.have_dest) {
        if (i >= argc) {
            fprintf(stderr, "cssh: no destination host given (try --help)\n");
            return 2;
        }
        cssh_strlcpy(cli.dest, argv[i], sizeof(cli.dest));
        cli.have_dest = 1;
        i++;
    }
    if (parse_dest(&cli) != 0) {
        fprintf(stderr, "cssh: invalid destination: %s\n", cli.dest);
        return 2;
    }
    if (i < argc) {
        const char *first = argv[i];
        int is_sftp = 0;
        if (cssh_starts_with(first, "sftp-")) {
            is_sftp = 1;
            cssh_strlcpy(cli.sftp_op, first + 5, sizeof(cli.sftp_op));
            int remaining = argc - i - 1;
            if (remaining > 0)
                cssh_strlcpy(cli.sftp_a1, argv[i + 1], sizeof(cli.sftp_a1));
            if (remaining > 1)
                cssh_strlcpy(cli.sftp_a2, argv[i + 2], sizeof(cli.sftp_a2));
            if (strcmp(cli.sftp_op, "ls") != 0 && strcmp(cli.sftp_op, "stat") != 0 && strcmp(cli.sftp_op, "get") != 0 &&
                strcmp(cli.sftp_op, "put") != 0 && strcmp(cli.sftp_op, "mkdir") != 0 && strcmp(cli.sftp_op, "rm") != 0 &&
                strcmp(cli.sftp_op, "rmdir") != 0 && strcmp(cli.sftp_op, "rename") != 0) {
                fprintf(stderr, "cssh: unknown sftp operation: %s\n", first);
                return 2;
            }
        }
        if (!is_sftp) {
            size_t off = 0;
            cli.command[0] = 0;
            for (int k = i; k < argc; k++) {
                size_t l = strlen(argv[k]);
                if (off + l + 2 >= sizeof(cli.command))
                    break;
                if (off > 0)
                    cli.command[off++] = ' ';
                memcpy(cli.command + off, argv[k], l);
                off += l;
                cli.command[off] = 0;
            }
            cli.have_command = 1;
        }
    }

    /* apply config file for this destination */
    {
        char cfgpath[512];
        if (cli.o.config_file_set)
            cssh_strlcpy(cfgpath, cli.o.config_file, sizeof(cfgpath));
        else
            snprintf(cfgpath, sizeof(cfgpath), "%s/.ssh/config", cssh_home());
        config_load(&cli.o, cfgpath, cli.o.host_arg);
    }
    if (cli.have_user_part) {
        /* an explicit user@host always beats User from the config */
        cssh_strlcpy(cli.o.user, cli.user_part, sizeof(cli.o.user));
    }
    if (!(cli.o.set & CS_SET_HOSTNAME))
        cssh_strlcpy(cli.o.hostname, cli.o.host_arg, sizeof(cli.o.hostname));
    if (cli.o.n_identities == 0 && !cli.o.identities_only) {
        char defid[512];
        snprintf(defid, sizeof(defid), "%s/.ssh/id_ed25519", cssh_home());
        opts_add_identity(&cli.o, defid);
    }

    /* password sources: --password flag handled below, CSSH_PASSWORD env */
    const char *envpw = getenv("CSSH_PASSWORD");
    if (envpw != NULL && envpw[0] != 0) {
        cssh_strlcpy(cli.o.user_password, envpw, sizeof(cli.o.user_password));
        cli.o.have_password = 1;
    }
    for (int k = 0; k < argc - 1; k++) {
        if (strcmp(argv[k], "--password") == 0) {
            cssh_strlcpy(cli.o.user_password, argv[k + 1], sizeof(cli.o.user_password));
            cli.o.have_password = 1;
        }
    }

    struct CsTransport *CPLUS_NULLABLE tr = NULL;
    struct CsTransport *CPLUS_NULLABLE proxy = NULL;
    char method[32];
    method[0] = 0;
    int rc = open_transport_chain(&cli.o, cli.o.have_password ? cli.o.user_password : NULL, cli.o.have_password, &tr, &proxy,
                                  method, sizeof(method));
    if (rc != 0)
        return rc;
    if (cli.o.verbose)
        fprintf(stderr, "debug: authenticated as %s@%s:%d via %s\n", cli.o.user, cli.o.hostname, cli.o.port, method);
    int exit_code = 0;
    if (cli.sftp_op[0] != 0)
        exit_code = run_sftp(tr, &cli);
    else
        exit_code = run_session(tr, &cli.o, cli.have_command ? cli.command : NULL, cli.have_command);
    if (cli.o.verbose)
        fprintf(stderr, "debug: exit status %d\n", exit_code);
    chan_send_close(tr, 0);
    tr_free(tr);
    free(tr);
    if (proxy != NULL) {
        tr_free(proxy);
        free(proxy);
    }
    return exit_code;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    return cssh_main(argc, argv);
}
