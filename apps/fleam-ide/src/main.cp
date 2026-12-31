/* Fleam IDE — a full desktop IDE for C+ (and Blood), in Modern C+ on SDL3.
 *
 *   fleam-ide [folder]          SDL3 window (the IDE)
 *   fleam-ide --headless        line JSON protocol on stdin/stdout (tests)
 *   fleam-ide --exec "..."      run a ";"-separated script of headless commands
 *   fleam-ide --selftest        built-in core self-tests
 *   fleam-ide --lsp             act as the C+ language server (JSON-RPC)
 *   fleam-ide --ui-demo DIR [folder]   render the window panels as BMP files into DIR
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include "fleam_headless.hp"
#include "fleam_selftest.hp"
#include "fleam_demo_ui.hp"

int main(int argc, char **argv) {
    char self[FLEAM_PATH];
    cpyn(self, sizeof(self), "fleam-ide");
    char resolved[PATH_MAX];
    if (realpath(argv[0], resolved) != (char *)0) cpyn(self, sizeof(self), resolved);

    CPLUS_NULLABLE const char *folder = (const char *)0;
    int mode = 0; /* 0 gui, 1 headless, 2 exec, 3 selftest, 4 lsp */
    CPLUS_NULLABLE const char *script = (const char *)0;
    CPLUS_NULLABLE const char *uidir = (const char *)0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("Fleam IDE for C+ — editor, project tree, find/replace, completion, LSP, DAP debugger\n");
            printf("usage: fleam-ide [folder]\n");
            printf("       fleam-ide --headless        JSON lines on stdin/stdout\n");
            printf("       fleam-ide --exec \"cmd; cmd\" run headless commands\n");
            printf("       fleam-ide --selftest        core self-tests\n");
            printf("       fleam-ide --lsp             language server on stdio\n");
            printf("       fleam-ide --version\n");
            return 0;
        } else if (!strcmp(argv[i], "--version")) {
            printf("fleam-ide 1.0.0 (C+ port of anartz/Blood-Ide Fleam)\n");
            return 0;
        } else if (!strcmp(argv[i], "--selftest")) {
            mode = 3;
        } else if (!strcmp(argv[i], "--headless")) {
            mode = 1;
        } else if (!strcmp(argv[i], "--exec") && i + 1 < argc) {
            mode = 2;
            script = argv[++i];
        } else if (!strcmp(argv[i], "--lsp")) {
            mode = 4;
        } else if (!strcmp(argv[i], "--ui-demo") && i + 1 < argc) {
            mode = 5;
            uidir = argv[++i];
        } else if (argv[i][0] != '-') {
            folder = argv[i];
        }
    }
    if (mode == 4) return lsp_serve(self);
    if (mode == 3) return selftest_core();
    if (mode == 5) {
        App *ua = (App *)calloc(1, sizeof(App));
        if (ua == (App *)0) return 1;
        App_init(ua, self);
        char fld[FLEAM_PATH];
        if (folder != (const char *)0) {
            cpyn(fld, sizeof(fld), folder);
        } else {
            char bindir[FLEAM_PATH];
            path_dir(bindir, sizeof(bindir), self);
            char projdir[FLEAM_PATH];
            path_dir(projdir, sizeof(projdir), bindir);
            path_join(fld, sizeof(fld), projdir, "examples/fleam-demo");
        }
        int rc = fleam_ui_demo(ua, uidir != (const char *)0 ? uidir : "/tmp/fleam-ui-demo", fld);
        App_dispose(ua);
        free(ua);
        return rc;
    }

    App *a = (App *)calloc(1, sizeof(App));
    if (a == (App *)0) return 1;
    App_init(a, self);
    if (folder != (const char *)0) App_set_root(a, folder);
    int rc = 0;
    (void)uidir;
    if (mode == 1) {
        rc = headless_run(a, stdin, stdout);
    } else if (mode == 2) {
        rc = headless_exec(a, script != (const char *)0 ? script : "", stdout);
    } else {
        rc = fleam_ui_run(a);
    }
    App_dispose(a);
    free(a);
    return rc;
}
