/*
 * macos-computer-use — macOS Accessibility + CoreGraphics automation CLI in C+.
 *
 * Commands: permissions, windows, screenshot, move, click, type, key, scroll,
 *           clipboard get|set, activate.
 *
 * The CLI, argument parsing, formatting and permission gates live in this .cp
 * file; the Apple framework calls live behind a small Objective-C shim
 * (src/shim.m, plain C ABI). Missing permissions produce a clear error and a
 * dedicated exit code (3 = screen recording, 4 = accessibility).
 *
 * Build: sh build.sh   (compiles shim.m with clang, then links with c+)
 */
#include "shim.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define MCU_VERSION "0.1.0"
#define EXIT_USAGE 2
#define EXIT_SCREEN_PERM 3
#define EXIT_AX_PERM 4

static void print_help(FILE *f) {
    fprintf(f,
        "macos-computer-use " MCU_VERSION " — Accessibility + CoreGraphics automation for macOS\n"
        "\n"
        "usage: macos-computer-use <command> [args]\n"
        "\n"
        "  permissions [--request] [--json]    show (or request) AX + screen-recording grants\n"
        "  windows [--json] [--limit N]        list on-screen windows (id, pid, app, title, bounds)\n"
        "  screenshot <file.png> [--window ID] capture the main display or one window\n"
        "  move <x> <y>                        move the pointer to screen coordinates\n"
        "  click <x> <y> [--right] [--double]  click at screen coordinates\n"
        "  type <text>                         type UTF-8 text via keyboard events\n"
        "  key <combo>                         press a key combo: return, tab, escape, cmd+a, cmd+shift+t, ...\n"
        "  scroll <lines> [--at <x> <y>]       scroll vertical lines (negative = down)\n"
        "  clipboard get                      print the clipboard as UTF-8\n"
        "  clipboard set <text>               replace the clipboard text\n"
        "  activate <app-name|bundle-id|pid>   bring an app to the front (opens it with `open -a` if needed)\n"
        "  version | help\n"
        "\n"
        "exit codes: 0 ok · 1 command failed · 2 usage · 3 screen-recording permission missing · 4 accessibility permission missing\n");
}

static int forced_missing_permissions(void) {
    const char *v = getenv("MCU_FORCE_NO_PERMISSIONS");
    return v && v[0] && strcmp(v, "0") != 0;
}

static int check_screen_permission(void) {
    int ax = 0, screen = 0;
    mc_permissions(0, &ax, &screen);
    if (forced_missing_permissions()) screen = 0;
    if (!screen) {
        fprintf(stderr,
            "error: screen recording permission is missing.\n"
            "  Grant Screen Recording to the app running this command (Terminal, iTerm, ...) in\n"
            "  System Settings -> Privacy & Security -> Screen Recording, then rerun.\n"
            "  Or run `macos-computer-use permissions --request` to trigger the system prompt.\n");
        return EXIT_SCREEN_PERM;
    }
    return 0;
}

static int check_ax_permission(void) {
    int ax = 0, screen = 0;
    mc_permissions(0, &ax, &screen);
    if (forced_missing_permissions()) ax = 0;
    if (!ax) {
        fprintf(stderr,
            "error: accessibility permission is missing.\n"
            "  Grant Accessibility to the app running this command (Terminal, iTerm, ...) in\n"
            "  System Settings -> Privacy & Security -> Accessibility, then rerun.\n"
            "  Or run `macos-computer-use permissions --request` to trigger the system prompt.\n");
        return EXIT_AX_PERM;
    }
    return 0;
}

static int parse_double(const char *s, double *out) {
    if (!s || !s[0]) return -1;
    char *end = nullptr;
    errno = 0;
    double v = strtod(s, &end);
    if (errno != 0 || !end || *end != 0) return -1;
    *out = v;
    return 0;
}

static int parse_int(const char *s, int *out) {
    if (!s || !s[0]) return -1;
    char *end = nullptr;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || !end || *end != 0) return -1;
    *out = (int)v;
    return 0;
}

static void json_print_escaped(const char *s) {
    putchar('"');
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        switch (c) {
        case '"': fputs("\\\"", stdout); break;
        case '\\': fputs("\\\\", stdout); break;
        case '\n': fputs("\\n", stdout); break;
        case '\r': fputs("\\r", stdout); break;
        case '\t': fputs("\\t", stdout); break;
        default:
            if (c < 0x20) printf("\\u%04x", (unsigned)c);
            else putchar((char)c);
        }
    }
    putchar('"');
}

static int cmd_permissions(int argc, char **argv) {
    int request = 0, json = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--request") == 0) request = 1;
        else if (strcmp(argv[i], "--json") == 0) json = 1;
        else {
            fprintf(stderr, "permissions: unknown option '%s'\n", argv[i]);
            return EXIT_USAGE;
        }
    }
    int ax = 0, screen = 0;
    mc_permissions(request, &ax, &screen);
    if (forced_missing_permissions()) {
        ax = 0;
        screen = 0;
    }
    if (json) {
        printf("{\"accessibility\":%s,\"screen_recording\":%s}\n", ax ? "true" : "false", screen ? "true" : "false");
    } else {
        printf("accessibility:     %s\n", ax ? "granted" : "missing");
        printf("screen-recording:  %s\n", screen ? "granted" : "missing");
    }
    return (ax && screen) ? 0 : 1;
}

static int cmd_windows(int argc, char **argv) {
    int json = 0;
    int limit = 200;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) json = 1;
        else if (strcmp(argv[i], "--limit") == 0 && i + 1 < argc) {
            if (parse_int(argv[++i], &limit) != 0 || limit <= 0 || limit > 4000) {
                fprintf(stderr, "windows: --limit expects 1..4000\n");
                return EXIT_USAGE;
            }
        } else {
            fprintf(stderr, "windows: unknown option '%s'\n", argv[i]);
            return EXIT_USAGE;
        }
    }
    int perm = check_screen_permission();
    if (perm) return perm;
    int cap = limit;
    mc_window *wins = (mc_window *)calloc((size_t)cap, sizeof(mc_window));
    if (!wins) {
        fprintf(stderr, "windows: out of memory\n");
        return 1;
    }
    char err[512];
    err[0] = 0;
    int n = mc_list_windows(wins, cap, err, (int)sizeof err);
    if (n < 0) {
        fprintf(stderr, "windows: %s\n", err[0] ? err : "failed to list windows");
        free(wins);
        return 1;
    }
    if (json) {
        putchar('[');
        for (int i = 0; i < n; i++) {
            mc_window *w = &wins[i];
            if (i) putchar(',');
            printf("{\"id\":%d,\"pid\":%d,\"layer\":%d,\"app\":", w->window_id, w->pid, w->layer);
            json_print_escaped(w->app);
            fputs(",\"title\":", stdout);
            json_print_escaped(w->title);
            printf(",\"x\":%.0f,\"y\":%.0f,\"w\":%.0f,\"h\":%.0f}", w->x, w->y, w->w, w->h);
        }
        puts("]");
    } else {
        printf("%8s %7s %5s  %-22s %5s %5s %6s %6s  %s\n", "id", "pid", "layer", "app", "x", "y", "w", "h", "title");
        for (int i = 0; i < n; i++) {
            mc_window *w = &wins[i];
            printf("%8d %7d %5d  %-22.22s %5.0f %5.0f %6.0f %6.0f  %s\n",
                   w->window_id, w->pid, w->layer, w->app, w->x, w->y, w->w, w->h, w->title);
        }
        fprintf(stderr, "(%d windows)\n", n);
    }
    free(wins);
    return 0;
}

static int cmd_screenshot(int argc, char **argv) {
    const char *path = nullptr;
    int window_id = -1;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--window") == 0) {
            if (i + 1 >= argc || parse_int(argv[i + 1], &window_id) != 0) {
                fprintf(stderr, "screenshot: --window expects a numeric window id\n");
                return EXIT_USAGE;
            }
            i++;
        } else if (!path) {
            path = argv[i];
        } else {
            fprintf(stderr, "screenshot: unexpected argument '%s'\n", argv[i]);
            return EXIT_USAGE;
        }
    }
    if (!path) {
        fprintf(stderr, "usage: macos-computer-use screenshot <file.png> [--window ID]\n");
        return EXIT_USAGE;
    }
    int perm = check_screen_permission();
    if (perm) return perm;
    char err[512];
    err[0] = 0;
    if (mc_screenshot(path, window_id, err, (int)sizeof err) != 0) {
        fprintf(stderr, "screenshot: %s\n", err[0] ? err : "capture failed");
        return 1;
    }
    printf("saved %s\n", path);
    return 0;
}

static int cmd_move(int argc, char **argv) {
    double x = 0, y = 0;
    if (argc != 2 || parse_double(argv[0], &x) != 0 || parse_double(argv[1], &y) != 0) {
        fprintf(stderr, "usage: macos-computer-use move <x> <y>\n");
        return EXIT_USAGE;
    }
    int perm = check_ax_permission();
    if (perm) return perm;
    char err[512];
    err[0] = 0;
    if (mc_mouse_move(x, y, err, (int)sizeof err) != 0) {
        fprintf(stderr, "move: %s\n", err[0] ? err : "failed");
        return 1;
    }
    printf("moved to %.0f,%.0f\n", x, y);
    return 0;
}

static int cmd_click(int argc, char **argv) {
    double x = 0, y = 0;
    int right = 0, dbl = 0;
    int positional = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--right") == 0) right = 1;
        else if (strcmp(argv[i], "--double") == 0) dbl = 1;
        else if (positional == 0 && parse_double(argv[i], &x) == 0) positional++;
        else if (positional == 1 && parse_double(argv[i], &y) == 0) positional++;
        else {
            fprintf(stderr, "click: unexpected argument '%s'\n", argv[i]);
            return EXIT_USAGE;
        }
    }
    if (positional != 2) {
        fprintf(stderr, "usage: macos-computer-use click <x> <y> [--right] [--double]\n");
        return EXIT_USAGE;
    }
    int perm = check_ax_permission();
    if (perm) return perm;
    char err[512];
    err[0] = 0;
    if (mc_click(x, y, right, dbl, err, (int)sizeof err) != 0) {
        fprintf(stderr, "click: %s\n", err[0] ? err : "failed");
        return 1;
    }
    printf("clicked %s%.0f,%.0f\n", dbl ? "double " : (right ? "right " : ""), x, y);
    return 0;
}

static int cmd_type(int argc, char **argv) {
    if (argc < 1) {
        fprintf(stderr, "usage: macos-computer-use type <text>\n");
        return EXIT_USAGE;
    }
    int perm = check_ax_permission();
    if (perm) return perm;
    int total = 0;
    for (int i = 0; i < argc; i++) {
        if (i > 0) total += 1;
        total += (int)strlen(argv[i]);
    }
    char *text = (char *)malloc((size_t)total + 1);
    if (!text) return 1;
    text[0] = 0;
    for (int i = 0; i < argc; i++) {
        if (i > 0) strcat(text, " ");
        strcat(text, argv[i]);
    }
    char err[512];
    err[0] = 0;
    int rc = mc_type_text(text, err, (int)sizeof err);
    free(text);
    if (rc != 0) {
        fprintf(stderr, "type: %s\n", err[0] ? err : "failed");
        return 1;
    }
    printf("typed %d chars\n", total);
    return 0;
}

static int cmd_key(int argc, char **argv) {
    if (argc != 1) {
        fprintf(stderr, "usage: macos-computer-use key <combo>   (e.g. return, cmd+a, cmd+shift+t)\n");
        return EXIT_USAGE;
    }
    int perm = check_ax_permission();
    if (perm) return perm;
    char err[512];
    err[0] = 0;
    if (mc_key(argv[0], err, (int)sizeof err) != 0) {
        fprintf(stderr, "key: %s\n", err[0] ? err : "failed");
        return 1;
    }
    printf("pressed %s\n", argv[0]);
    return 0;
}

static int cmd_scroll(int argc, char **argv) {
    int lines = 0;
    double x = 0, y = 0;
    int has_xy = 0;
    if (argc < 1 || parse_int(argv[0], &lines) != 0) {
        fprintf(stderr, "usage: macos-computer-use scroll <lines> [--at <x> <y>]\n");
        return EXIT_USAGE;
    }
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--at") == 0 && i + 2 < argc) {
            if (parse_double(argv[i + 1], &x) != 0 || parse_double(argv[i + 2], &y) != 0) {
                fprintf(stderr, "scroll: --at expects two numbers\n");
                return EXIT_USAGE;
            }
            has_xy = 1;
            i += 2;
        } else {
            fprintf(stderr, "scroll: unexpected argument '%s'\n", argv[i]);
            return EXIT_USAGE;
        }
    }
    int perm = check_ax_permission();
    if (perm) return perm;
    char err[512];
    err[0] = 0;
    if (mc_scroll(lines, x, y, has_xy, err, (int)sizeof err) != 0) {
        fprintf(stderr, "scroll: %s\n", err[0] ? err : "failed");
        return 1;
    }
    printf("scrolled %d lines\n", lines);
    return 0;
}

static int cmd_clipboard(int argc, char **argv) {
    if (argc < 1) {
        fprintf(stderr, "usage: macos-computer-use clipboard get | clipboard set <text>\n");
        return EXIT_USAGE;
    }
    char err[512];
    err[0] = 0;
    if (strcmp(argv[0], "get") == 0) {
        if (argc != 1) {
            fprintf(stderr, "clipboard get takes no arguments\n");
            return EXIT_USAGE;
        }
        size_t cap = 1 << 20;
        char *buf = (char *)malloc(cap);
        if (!buf) return 1;
        buf[0] = 0;
        if (mc_clipboard_get(buf, (int)cap, err, (int)sizeof err) != 0) {
            fprintf(stderr, "clipboard: %s\n", err[0] ? err : "failed");
            free(buf);
            return 1;
        }
        fputs(buf, stdout);
        if (buf[0] && buf[strlen(buf) - 1] != '\n') putchar('\n');
        free(buf);
        return 0;
    }
    if (strcmp(argv[0], "set") == 0) {
        if (argc < 2) {
            fprintf(stderr, "usage: macos-computer-use clipboard set <text>\n");
            return EXIT_USAGE;
        }
        int total = 0;
        for (int i = 1; i < argc; i++) {
            if (i > 1) total += 1;
            total += (int)strlen(argv[i]);
        }
        char *text = (char *)malloc((size_t)total + 1);
        if (!text) return 1;
        text[0] = 0;
        for (int i = 1; i < argc; i++) {
            if (i > 1) strcat(text, " ");
            strcat(text, argv[i]);
        }
        int rc = mc_clipboard_set(text, err, (int)sizeof err);
        free(text);
        if (rc != 0) {
            fprintf(stderr, "clipboard: %s\n", err[0] ? err : "failed");
            return 1;
        }
        printf("clipboard set (%d bytes)\n", total);
        return 0;
    }
    fprintf(stderr, "clipboard: unknown subcommand '%s'\n", argv[0]);
    return EXIT_USAGE;
}

static int cmd_activate(int argc, char **argv) {
    if (argc != 1) {
        fprintf(stderr, "usage: macos-computer-use activate <app-name|bundle-id|pid>\n");
        return EXIT_USAGE;
    }
    char err[512];
    err[0] = 0;
    if (mc_activate(argv[0], err, (int)sizeof err) != 0) {
        fprintf(stderr, "activate: %s\n", err[0] ? err : "failed");
        return 1;
    }
    printf("activated %s\n", argv[0]);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_help(stderr);
        return EXIT_USAGE;
    }
    const char *cmd = argv[1];
    int rest = argc - 2;
    char **args = argv + 2;
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        print_help(stdout);
        return 0;
    }
    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        printf("macos-computer-use %s\n", MCU_VERSION);
        return 0;
    }
    if (strcmp(cmd, "permissions") == 0) return cmd_permissions(rest, args);
    if (strcmp(cmd, "windows") == 0) return cmd_windows(rest, args);
    if (strcmp(cmd, "screenshot") == 0) return cmd_screenshot(rest, args);
    if (strcmp(cmd, "move") == 0) return cmd_move(rest, args);
    if (strcmp(cmd, "click") == 0) return cmd_click(rest, args);
    if (strcmp(cmd, "type") == 0) return cmd_type(rest, args);
    if (strcmp(cmd, "key") == 0) return cmd_key(rest, args);
    if (strcmp(cmd, "scroll") == 0) return cmd_scroll(rest, args);
    if (strcmp(cmd, "clipboard") == 0) return cmd_clipboard(rest, args);
    if (strcmp(cmd, "activate") == 0) return cmd_activate(rest, args);
    fprintf(stderr, "macos-computer-use: unknown command '%s' (try --help)\n", cmd);
    return EXIT_USAGE;
}
