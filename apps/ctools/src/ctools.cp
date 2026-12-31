/* blood-tools: PATH shims and aliases for Blood drop-in tools in C+.
 *
 * Modern C+: every type is a class with member functions, the generated
 * script text is a stdlib `string`, and the tool table owns its records.
 */
#include "stdlib/string.hp"
#include "shim_template.hp"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static const char *BT_HELP =
"blood-tools - swap everyday Unix tools to pure-Blood drop-ins\n\nusage: blood-tools <command> [options]\n\ncommands:\n  init <zsh|bash|fish> [--only rg,fd,du] [--all]   print a shell snippet to eval/source\n  shim [tool...] [--all] [--no-fallback] [--dir DIR]  install PATH shims\n  unshim [tool...] [--all] [--dir DIR]               remove blood-tools shims\n  status [--json] [--dir DIR] [--log FILE]           what is installed, shimmed and failing over\n\nWith no --only/--all, init and shim use the drop-in ready set: rg fd du.\n--all covers: rg fd du jq awk (or bgrep bfd bdu bjq bawk).\n\nShims run the Blood tool and fall back to the real one on exit 2 (jq also on exit 3) or a\nmissing binary, and keep Blood's stderr out of a run the real tool answered; set\nBLOOD_SHIM_OFF=1 to bypass and BLOOD_SHIM_LOG to move the fallback log.\n\nVersion 0.2.1.\n";

static const char *BT_VERSION = "blood-tools 0.2.1\n";

static const char *BT_EXTRA = "elif [ \"$rc\" -eq 3 ]; then\n    fb='exit3'\n";

#define BT_TOOLS 5

class ToolInfo {
    const char *standard;
    const char *blood;
    const char *tier;

    ToolInfo(const char *standard, const char *blood, const char *tier) {
        this->standard = standard;
        this->blood = blood;
        this->tier = tier;
    }

    int matches(const char *name) {
        return strcmp(name, this->standard) == 0 ||
               strcmp(name, this->blood) == 0;
    }

    int is_jq(void) { return strcmp(this->standard, "jq") == 0; }
};

class ToolTable {
    ToolInfo tools[BT_TOOLS];

    ToolTable() {
        this->tools[0] = ToolInfo("rg", "bgrep", "ready");
        this->tools[1] = ToolInfo("fd", "bfd", "ready");
        this->tools[2] = ToolInfo("du", "bdu", "ready");
        this->tools[3] = ToolInfo("jq", "bjq", "preview");
        this->tools[4] = ToolInfo("awk", "bawk", "preview");
    }

    int count(void) { return BT_TOOLS; }

    ToolInfo *at(int i) { return &this->tools[i]; }

    int index_of(const char *name) {
        for (int i = 0; i < BT_TOOLS; i++) {
            if (this->tools[i].matches(name))
                return i;
        }
        return -1;
    }
};

/* Selected tools as a bit mask over the fixed table. */
class ToolSelection {
    unsigned int mask;

    ToolSelection() {
        this->mask = 0u;
    }

    void pick(int idx) { this->mask |= (1u << (unsigned)idx); }

    int has(int idx) { return ((this->mask >> (unsigned)idx) & 1u) != 0u; }

    int any(void) { return this->mask != 0u; }

    void choose_default(void) {
        this->pick(0);
        this->pick(1);
        this->pick(2);
    }

    void choose_all(void) {
        for (int i = 0; i < BT_TOOLS; i++) this->pick(i);
    }
};

class BloodTools {
    ToolTable table;

    BloodTools() {
        this->table = ToolTable();
    }

    int select_only(const char *list, ToolSelection *sel) {
        int any = 0;
        size_t base = 0;
        size_t list_len = strlen(list);
        while (base < list_len) {
            size_t n = 0;
            while (base + n < list_len && list[base + n] != ',')
                n++;
            if (n > 0u) {
                string buf = string("");
                for (size_t k = 0; k < n && k < 63u; k++) buf.push_back(list[base + k]);
                if (n >= 64u) {
                    buf.drop();
                    this->print_unknown_tool_len(list + base, n);
                    return -1;
                }
                int idx = this->table.index_of(buf.c_str());
                if (idx < 0) {
                    this->print_unknown_tool(buf.c_str());
                    buf.drop();
                    return -1;
                }
                buf.drop();
                sel->pick(idx);
                any = 1;
            }
            base += n;
            if (base < list_len && list[base] == ',')
                base++;
        }
        return any;
    }

    void print_unknown_tool(const char *name) {
        fprintf(stderr, "blood-tools: unknown tool '%s'\n", name);
        fprintf(stderr, "  known: rg fd du jq awk (or bgrep bfd bdu bjq bawk)\n");
    }

    void print_unknown_tool_len(const char *name, size_t len) {
        fprintf(stderr, "blood-tools: unknown tool '%.*s'\n", (int)len, name);
        fprintf(stderr, "  known: rg fd du jq awk (or bgrep bfd bdu bjq bawk)\n");
    }

    void print_json_str(const char *s) {
        fputc('"', stdout);
        for (size_t i = 0; s[i] != 0; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c == '"')
                fputs("\\\"", stdout);
            else if (c == '\\')
                fputs("\\\\", stdout);
            else if (c == '\b')
                fputs("\\b", stdout);
            else if (c == '\f')
                fputs("\\f", stdout);
            else if (c == '\n')
                fputs("\\n", stdout);
            else if (c == '\r')
                fputs("\\r", stdout);
            else if (c == '\t')
                fputs("\\t", stdout);
            else if (c < 0x20u)
                printf("\\u%04x", (unsigned)c);
            else
                fputc((int)c, stdout);
        }
        fputc('"', stdout);
    }

    int ensure_dir(const char *path) {
        char tmp[PATH_MAX];
        size_t len = strlen(path);
        if (len == 0u || len >= sizeof(tmp))
            return -1;
        memcpy(tmp, path, len + 1u);
        if (tmp[len - 1u] == '/' && len > 1u)
            tmp[len - 1u] = 0;
        size_t i;
        for (i = 1; i < strlen(tmp); i++) {
            if (tmp[i] == '/') {
                tmp[i] = 0;
                if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
                    return -1;
                tmp[i] = '/';
            }
        }
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
            return -1;
        return 0;
    }

    void canonical_dir(const char *dir, char *out, size_t cap) {
        char resolved[PATH_MAX];
        if (realpath(dir, resolved) != (char *)0) {
            snprintf(out, cap, "%s", resolved);
            return;
        }
        char parent[PATH_MAX];
        snprintf(parent, sizeof(parent), "%s", dir);
        char *slash = strrchr(parent, '/');
        if (slash != (char *)0 && slash != parent) {
            *slash = 0;
            if (realpath(parent, resolved) != (char *)0) {
                snprintf(out, cap, "%s/%s", resolved, slash + 1);
                return;
            }
        }
        snprintf(out, cap, "%s", dir);
    }

    void build_script(string *out, const char *tpl, const char *tool,
                        const char *blood, const char *dir) {
        size_t tlen = strlen(tpl);
        size_t tool_len = strlen(tool);
        size_t blood_len = strlen(blood);
        size_t dir_len = strlen(dir);
        size_t extra_len = strlen(BT_EXTRA);
        out->clear();
        size_t i = 0;
        while (i < tlen) {
            if (tpl[i] != '@') {
                out->push_back(tpl[i]);
                i++;
                continue;
            }
            if (i + 6u <= tlen && memcmp(tpl + i, "@TOOL@", 6u) == 0) {
                for (size_t k = 0; k < tool_len; k++) out->push_back(tool[k]);
                i += 6u;
            } else if (i + 7u <= tlen && memcmp(tpl + i, "@BLOOD@", 7u) == 0) {
                for (size_t k = 0; k < blood_len; k++) out->push_back(blood[k]);
                i += 7u;
            } else if (i + 5u <= tlen && memcmp(tpl + i, "@DIR@", 5u) == 0) {
                for (size_t k = 0; k < dir_len; k++) out->push_back(dir[k]);
                i += 5u;
            } else if (i + 7u <= tlen && memcmp(tpl + i, "@EXTRA@", 7u) == 0) {
                for (size_t k = 0; k < extra_len; k++) out->push_back(BT_EXTRA[k]);
                i += 7u;
            } else {
                out->push_back(tpl[i]);
                i++;
            }
        }
    }

    int shim_write_fail(const char *path) {
        fprintf(stderr, "blood-tools: cannot write %s: %s\n", path,
                strerror(errno));
        return -1;
    }

    int write_shim(const char *dir, int idx, int no_fallback) {
        ToolInfo *ti = this->table.at(idx);
        char path[PATH_MAX];
        if (snprintf(path, sizeof(path), "%s/%s", dir, ti->standard) >=
            (int)sizeof(path)) {
            errno = ENAMETOOLONG;
            return this->shim_write_fail(path);
        }
        struct stat lst;
        if (lstat(path, &lst) == 0 && S_ISLNK(lst.st_mode))
            unlink(path);
        const char *tpl;
        if (no_fallback)
            tpl = SHIM_NOFALLBACK_TPL;
        else if (ti->is_jq())
            tpl = SHIM_FALLBACK_JQ_TPL;
        else
            tpl = SHIM_FALLBACK_TPL;
        string out = string("");
        this->build_script(&out, tpl, ti->standard, ti->blood, dir);
        size_t out_len = out.size();
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0755);
        if (fd < 0) {
            out.drop();
            return this->shim_write_fail(path);
        }
        size_t pos = 0u;
        int werr = 0;
        const char *data = out.c_str();
        while (pos < out_len) {
            ssize_t w = write(fd, data + pos, out_len - pos);
            if (w < 0) {
                if (errno == EINTR)
                    continue;
                werr = 1;
                break;
            }
            pos += (size_t)w;
        }
        int chmod_rc = fchmod(fd, 0755);
        int close_rc = close(fd);
        out.drop();
        if (werr || pos != out_len || chmod_rc != 0 || close_rc != 0)
            return this->shim_write_fail(path);
        return 0;
    }

    int cmd_init(int argc, char **argv) {
        const char *shell = nullptr;
        const char *only = nullptr;
        int all = 0;
        int i;
        for (i = 2; i < argc; i++) {
            const char *arg = argv[i];
            if (strcmp(arg, "--all") == 0) {
                all = 1;
            } else if (strcmp(arg, "--only") == 0) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "blood-tools: init: --only needs a value\n");
                    fprintf(stderr, "try: blood-tools --help\n");
                    return 2;
                }
                only = argv[++i];
            } else if (strncmp(arg, "--only=", 7) == 0) {
                only = arg + 7;
            } else if (arg[0] == '-') {
                fprintf(stderr, "blood-tools: init: unknown option '%s'\n", arg);
                fprintf(stderr, "try: blood-tools --help\n");
                return 2;
            } else if (shell == nullptr) {
                shell = arg;
            } else {
                fprintf(stderr, "blood-tools: init: unexpected argument '%s'\n", arg);
                fprintf(stderr, "try: blood-tools --help\n");
                return 2;
            }
        }
        if (shell == nullptr) {
            fprintf(stderr, "blood-tools: init: missing shell; usage: blood-tools init <zsh|bash|fish>\n");
            fprintf(stderr, "try: blood-tools --help\n");
            return 2;
        }
        if (strcmp(shell, "zsh") != 0 && strcmp(shell, "bash") != 0 &&
            strcmp(shell, "fish") != 0) {
            fprintf(stderr, "blood-tools: init: unsupported shell '%s' (want zsh, bash or fish)\n", shell);
            fprintf(stderr, "try: blood-tools --help\n");
            return 2;
        }
        if (all && only != nullptr) {
            fprintf(stderr, "blood-tools: init: cannot combine --all and --only\n");
            fprintf(stderr, "try: blood-tools --help\n");
            return 2;
        }
        ToolSelection sel = ToolSelection();
        if (all) {
            sel.choose_all();
        } else if (only != nullptr) {
            int r = this->select_only(only, &sel);
            if (r < 0)
                return 2;
            if (r == 0) {
                fprintf(stderr, "blood-tools: init: --only needs at least one tool\n");
                fprintf(stderr, "try: blood-tools --help\n");
                return 2;
            }
        } else {
            sel.choose_default();
        }
        printf("# blood-tools init %s - pure-Blood drop-in tools (interactive shells only)\n", shell);
        if (strcmp(shell, "bash") == 0) {
            printf("case $- in\n  *i*)\n");
            for (i = 0; i < BT_TOOLS; i++) {
                if (sel.has(i)) {
                    ToolInfo *ti = this->table.at(i);
                    printf("    command -v %s >/dev/null 2>&1 && alias %s='%s'\n",
                           ti->blood, ti->standard, ti->blood);
                }
            }
            printf("    ;;\nesac\n");
        } else if (strcmp(shell, "zsh") == 0) {
            printf("if [[ -o interactive ]]; then\n");
            for (i = 0; i < BT_TOOLS; i++) {
                if (sel.has(i)) {
                    ToolInfo *ti = this->table.at(i);
                    printf("  command -v %s >/dev/null 2>&1 && alias %s='%s'\n",
                           ti->blood, ti->standard, ti->blood);
                }
            }
            printf("fi\n");
        } else {
            printf("if status is-interactive\n");
            for (i = 0; i < BT_TOOLS; i++) {
                if (sel.has(i)) {
                    ToolInfo *ti = this->table.at(i);
                    printf("    command -v %s >/dev/null 2>&1; and alias %s %s\n",
                           ti->blood, ti->standard, ti->blood);
                }
            }
            printf("end\n");
        }
        return 0;
    }

    int cmd_shim(int argc, char **argv) {
        int all = 0;
        int no_fallback = 0;
        const char *dir_arg = nullptr;
        ToolSelection sel = ToolSelection();
        int explicit_count = 0;
        int i;
        for (i = 2; i < argc; i++) {
            const char *arg = argv[i];
            if (strcmp(arg, "--all") == 0) {
                all = 1;
            } else if (strcmp(arg, "--no-fallback") == 0) {
                no_fallback = 1;
            } else if (strcmp(arg, "--dir") == 0) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "blood-tools: shim: --dir needs a path\n");
                    fprintf(stderr, "try: blood-tools --help\n");
                    return 2;
                }
                dir_arg = argv[++i];
            } else if (strncmp(arg, "--dir=", 6) == 0) {
                dir_arg = arg + 6;
            } else if (arg[0] == '-') {
                fprintf(stderr, "blood-tools: shim: unknown option '%s'\n", arg);
                fprintf(stderr, "try: blood-tools --help\n");
                return 2;
            } else {
                int idx = this->table.index_of(arg);
                if (idx < 0) {
                    this->print_unknown_tool(arg);
                    return 2;
                }
                sel.pick(idx);
                explicit_count++;
            }
        }
        if (all)
            sel.choose_all();
        else if (explicit_count == 0)
            sel.choose_default();
        char home_dir[PATH_MAX];
        char default_dir[PATH_MAX];
        if (dir_arg == nullptr) {
            const char *home = getenv("HOME");
            if (home == nullptr || home[0] == 0) {
                fprintf(stderr, "blood-tools: shim: no shim dir; set HOME or pass --dir\n");
                fprintf(stderr, "try: blood-tools --help\n");
                return 2;
            }
            snprintf(home_dir, sizeof(home_dir), "%s", home);
            snprintf(default_dir, sizeof(default_dir), "%s/.blood/shims", home_dir);
            dir_arg = default_dir;
        } else if (dir_arg[0] == 0) {
            fprintf(stderr, "blood-tools: shim: no shim dir; set HOME or pass --dir\n");
            fprintf(stderr, "try: blood-tools --help\n");
            return 2;
        }
        if (this->ensure_dir(dir_arg) != 0) {
            char fail_dir[PATH_MAX];
            this->canonical_dir(dir_arg, fail_dir, sizeof(fail_dir));
            int failed = 0;
            for (i = 0; i < BT_TOOLS; i++) {
                if (sel.has(i)) {
                    char path[PATH_MAX];
                    ToolInfo *ti = this->table.at(i);
                    snprintf(path, sizeof(path), "%s/%s", fail_dir, ti->standard);
                    fprintf(stderr, "blood-tools: cannot write %s: %s\n", path,
                            strerror(errno));
                    failed++;
                }
            }
            return failed > 0 ? 1 : 0;
        }
        char dir[PATH_MAX];
        this->canonical_dir(dir_arg, dir, sizeof(dir));
        int installed = 0;
        int failed = 0;
        for (i = 0; i < BT_TOOLS; i++) {
            if (!sel.has(i))
                continue;
            if (this->write_shim(dir, i, no_fallback) == 0)
                installed++;
            else
                failed++;
        }
        if (failed > 0)
            return 1;
        printf("installed %d shim(s) in %s\n", installed, dir);
        printf("hint: put %s first on PATH for these to take effect, e.g.:\n", dir);
        printf("  export PATH='%s':\"$PATH\"\n", dir);
        return 0;
    }

    int cmd_unshim(int argc, char **argv) {
        int all = 0;
        const char *dir_arg = nullptr;
        ToolSelection sel = ToolSelection();
        int explicit_count = 0;
        int i;
        for (i = 2; i < argc; i++) {
            const char *arg = argv[i];
            if (strcmp(arg, "--all") == 0) {
                all = 1;
            } else if (strcmp(arg, "--dir") == 0) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "blood-tools: unshim: --dir needs a path\n");
                    fprintf(stderr, "try: blood-tools --help\n");
                    return 2;
                }
                dir_arg = argv[++i];
            } else if (strncmp(arg, "--dir=", 6) == 0) {
                dir_arg = arg + 6;
            } else if (arg[0] == '-') {
                fprintf(stderr, "blood-tools: unshim: unknown option '%s'\n", arg);
                fprintf(stderr, "try: blood-tools --help\n");
                return 2;
            } else {
                int idx = this->table.index_of(arg);
                if (idx < 0) {
                    this->print_unknown_tool(arg);
                    return 2;
                }
                sel.pick(idx);
                explicit_count++;
            }
        }
        if (all)
            sel.choose_all();
        else if (explicit_count == 0)
            sel.choose_default();
        char default_dir[PATH_MAX];
        if (dir_arg == nullptr) {
            const char *home = getenv("HOME");
            if (home == nullptr || home[0] == 0) {
                fprintf(stderr, "blood-tools: unshim: no shim dir; set HOME or pass --dir\n");
                fprintf(stderr, "try: blood-tools --help\n");
                return 2;
            }
            snprintf(default_dir, sizeof(default_dir), "%s/.blood/shims", home);
            dir_arg = default_dir;
        } else if (dir_arg[0] == 0) {
            fprintf(stderr, "blood-tools: unshim: no shim dir; set HOME or pass --dir\n");
            fprintf(stderr, "try: blood-tools --help\n");
            return 2;
        }
        struct stat st;
        char dir[PATH_MAX];
        this->canonical_dir(dir_arg, dir, sizeof(dir));
        if (stat(dir, &st) != 0) {
            fprintf(stderr, "blood-tools: no shim dir %s (%s)\n", dir,
                    strerror(errno));
            return 0;
        }
        if (!S_ISDIR(st.st_mode)) {
            fprintf(stderr, "blood-tools: no shim dir %s (%s)\n", dir,
                    strerror(ENOTDIR));
            return 0;
        }
        int removed = 0;
        for (i = 0; i < BT_TOOLS; i++) {
            if (!sel.has(i))
                continue;
            char path[PATH_MAX];
            ToolInfo *ti = this->table.at(i);
            snprintf(path, sizeof(path), "%s/%s", dir, ti->standard);
            if (access(path, F_OK) == 0) {
                unlink(path);
                removed++;
            }
        }
        printf("removed %d shim(s) from %s\n", removed, dir);
        return 0;
    }

    int executable_in_path(const char *name, const char *skip_dir) {
        const char *path = getenv("PATH");
        if (path == nullptr) return 0;
        size_t base = 0;
        size_t path_len = strlen(path);
        while (base < path_len) {
            size_t n = 0;
            while (base + n < path_len && path[base + n] != ':')
                n++;
            if (n > 0u && n < PATH_MAX) {
                char dir[PATH_MAX];
                memcpy(dir, path + base, n);
                dir[n] = 0;
                if (skip_dir == nullptr || strcmp(dir, skip_dir) != 0) {
                    char full[PATH_MAX];
                    snprintf(full, sizeof(full), "%s/%s", dir, name);
                    if (access(full, X_OK) == 0) {
                        struct stat st;
                        if (stat(full, &st) == 0 && S_ISREG(st.st_mode))
                            return 1;
                    }
                }
            }
            base += n;
            if (base < path_len)
                base++;
        }
        return 0;
    }

    int count_fallbacks(const char *logpath, const char *tool) {
        FILE *fp = fopen(logpath, "r");
        if (fp == (FILE *)0)
            return 0;
        char line[1024];
        char needle[64];
        snprintf(needle, sizeof(needle), "tool=%s ", tool);
        int count = 0;
        while (fgets(line, sizeof(line), fp) != (char *)0) {
            if (strstr(line, needle) != (char *)0)
                count++;
        }
        fclose(fp);
        return count;
    }

    int cmd_status(int argc, char **argv) {
        int json = 0;
        const char *dir_arg = nullptr;
        const char *log_arg = nullptr;
        int i;
        for (i = 2; i < argc; i++) {
            const char *arg = argv[i];
            if (strcmp(arg, "--json") == 0) {
                json = 1;
            } else if (strcmp(arg, "--dir") == 0) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "blood-tools: status: --dir needs a path\n");
                    fprintf(stderr, "try: blood-tools --help\n");
                    return 2;
                }
                dir_arg = argv[++i];
            } else if (strncmp(arg, "--dir=", 6) == 0) {
                dir_arg = arg + 6;
            } else if (strcmp(arg, "--log") == 0) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "blood-tools: status: --log needs a path\n");
                    fprintf(stderr, "try: blood-tools --help\n");
                    return 2;
                }
                log_arg = argv[++i];
            } else if (strncmp(arg, "--log=", 6) == 0) {
                log_arg = arg + 6;
            } else {
                fprintf(stderr, "blood-tools: status: unexpected argument '%s'\n", arg);
                fprintf(stderr, "try: blood-tools --help\n");
                return 2;
            }
        }
        char home_dir[PATH_MAX];
        const char *home = getenv("HOME");
        if (home == nullptr || home[0] == 0) home = "";
        snprintf(home_dir, sizeof(home_dir), "%s", home);
        char default_dir[PATH_MAX];
        char default_log[PATH_MAX];
        if (dir_arg == nullptr) {
            if (home_dir[0] == 0)
                dir_arg = "";
            else {
                snprintf(default_dir, sizeof(default_dir), "%s/.blood/shims",
                         home_dir);
                dir_arg = default_dir;
            }
        }
        if (log_arg == nullptr) {
            if (home_dir[0] == 0)
                log_arg = "";
            else {
                snprintf(default_log, sizeof(default_log),
                         "%s/.local/state/blood/shim-fallback.log", home_dir);
                log_arg = default_log;
            }
        }
        char dir[PATH_MAX];
        this->canonical_dir(dir_arg, dir, sizeof(dir));
        int installed[5];
        int shimmed[5];
        int fallbacks[5];
        for (i = 0; i < BT_TOOLS; i++) {
            ToolInfo *ti = this->table.at(i);
            installed[i] = this->executable_in_path(ti->blood, dir);
            char path[PATH_MAX];
            int wrote = snprintf(path, sizeof(path), "%s/%s", dir,
                                 ti->standard);
            shimmed[i] = (dir[0] != 0 && wrote >= 0 &&
                          (size_t)wrote < sizeof(path) &&
                          access(path, F_OK) == 0)
                             ? 1
                             : 0;
            fallbacks[i] = this->count_fallbacks(log_arg, ti->standard);
        }
        if (json) {
            printf("{\n");
            printf("  \"version\": \"0.2.1\",\n");
            printf("  \"dir\": ");
            this->print_json_str(dir);
            printf(",\n");
            printf("  \"log\": ");
            this->print_json_str(log_arg);
            printf(",\n");
            printf("  \"tools\": [\n");
            for (i = 0; i < BT_TOOLS; i++) {
                ToolInfo *ti = this->table.at(i);
                printf("    { \"standard\": \"%s\", \"blood\": \"%s\", \"tier\": \"%s\", \"installed\": %s, \"shimmed\": %s, \"fallbacks\": %d }%s\n",
                       ti->standard, ti->blood, ti->tier,
                       installed[i] ? "true" : "false",
                       shimmed[i] ? "true" : "false", fallbacks[i],
                       i < BT_TOOLS - 1 ? "," : "");
            }
            printf("  ]\n}\n");
        } else {
            printf("TOOL  BLOOD  TIER     INSTALLED  SHIMMED  FALLBACKS\n");
            for (i = 0; i < BT_TOOLS; i++) {
                ToolInfo *ti = this->table.at(i);
                printf("%-5s %-6s %-8s %-10s %-8s %9d\n",
                       ti->standard, ti->blood, ti->tier,
                       installed[i] ? "yes" : "no",
                       shimmed[i] ? "yes" : "no", fallbacks[i]);
            }
        }
        return 0;
    }

    int run(int argc, char **argv) {
        if (argc < 2) {
            fprintf(stderr, "blood-tools: missing command; usage: blood-tools <init|shim|unshim|status>\n");
            fprintf(stderr, "try: blood-tools --help\n");
            return 2;
        }
        const char *cmd = argv[1];
        if (strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0) {
            fputs(BT_HELP, stdout);
            return 0;
        }
        if (strcmp(cmd, "-V") == 0 || strcmp(cmd, "--version") == 0) {
            fputs(BT_VERSION, stdout);
            return 0;
        }
        if (strcmp(cmd, "init") == 0)
            return this->cmd_init(argc, argv);
        if (strcmp(cmd, "shim") == 0)
            return this->cmd_shim(argc, argv);
        if (strcmp(cmd, "unshim") == 0)
            return this->cmd_unshim(argc, argv);
        if (strcmp(cmd, "status") == 0)
            return this->cmd_status(argc, argv);
        fprintf(stderr, "blood-tools: unknown command '%s'; try: blood-tools --help\n", cmd);
        fprintf(stderr, "try: blood-tools --help\n");
        return 2;
    }
};

int main(int argc, char **argv) {
    BloodTools bt = BloodTools();
    int rc = bt.run(argc, argv);
    if (fflush(stdout) != 0 || ferror(stdout))
        return 1;
    return rc;
}
