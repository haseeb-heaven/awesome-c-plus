/* cwasm — WebAssembly binary reader, validator and dissector in Modern C+.
 *
 * Commands: validate, inspect, sections, types, imports, exports, functions,
 * disassemble, names, notes, stats, lookup, recode, selftest.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "cplus/cplus.h"
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "wasm_format.hp"
#include "wasm_module.hp"
#include "wasm_decode.hp"
#include "wasm_validate.hp"
#include "wasm_encode.hp"
#include "wasm_print.hp"
#include "selftest_fixtures.hp"

#define PROG "cwasm"

static void usage(FILE *out) {
    fprintf(out,
            "cwasm %s — WebAssembly binary reader, validator and dissector\n"
            "\n"
            "usage: cwasm <command> [options] <file>\n"
            "\n"
            "inspect:\n"
            "  inspect FILE                       module summary (sections, counts, memory limits)\n"
            "  sections FILE                      list sections with offsets and sizes\n"
            "  types FILE                         print the type section\n"
            "  imports FILE                       list imports\n"
            "  exports FILE                       list exports\n"
            "  functions FILE                     list functions with signatures and body sizes\n"
            "  disassemble FILE [--func N]        WAT-like disassembly (alias: print)\n"
            "  names FILE [--func N]              decoded name section (module/func/local names)\n"
            "  notes FILE [--extract NAME -o OUT] custom sections (producers, target_features, name)\n"
            "  stats FILE                         instruction counts and opcode histogram\n"
            "  lookup FILE NAME                   find an export, function name or import\n"
            "\n"
            "validate:\n"
            "  validate FILE [--json] [--repeat N] decode + validate; exit 1 on malformed/invalid input\n"
            "  check FILE                         alias of validate\n"
            "\n"
            "recode:\n"
            "  recode FILE -o OUT                 write a canonical binary (identical if already canonical)\n"
            "  recode FILE --check                check whether FILE is already canonical\n"
            "\n"
            "other:\n"
            "  --selftest                         run built-in self tests\n"
            "  --version                          print version\n"
            "  --help                             show this help\n"
            "\n"
            "Use '-' as FILE to read from stdin.\n"
            "exit status: 0 ok, 1 malformed/invalid input or failure, 2 usage error\n",
            CWASM_VERSION);
}

/* ------------------------------------------------------------------ */
/* I/O helpers                                                         */
/* ------------------------------------------------------------------ */
static int read_all_stdin(uint8_t **out, size_t *out_len) {
    size_t cap = 65536, len = 0;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (buf == (uint8_t *)0)
        return -1;
    for (;;) {
        size_t n;
        if (len == cap) {
            uint8_t *nb;
            cap *= 2;
            nb = (uint8_t *)realloc(buf, cap);
            if (nb == (uint8_t *)0) {
                free(buf);
                return -1;
            }
            buf = nb;
        }
        n = fread(buf + len, 1, cap - len, stdin);
        len += n;
        if (n == 0)
            break;
    }
    *out = buf;
    *out_len = len;
    return 0;
}

static int read_file(const char *path, uint8_t **out, size_t *out_len) {
    struct stat st;
    int fd;
    uint8_t *buf;
    size_t got = 0;
    if (strcmp(path, "-") == 0)
        return read_all_stdin(out, out_len);
    fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    if (fstat(fd, &st) != 0) {
        close(fd);
        return -1;
    }
    if (st.st_size < 0) {
        close(fd);
        return -1;
    }
    buf = (uint8_t *)malloc((size_t)st.st_size + 1);
    if (buf == (uint8_t *)0) {
        close(fd);
        return -1;
    }
    while (got < (size_t)st.st_size) {
        ssize_t n = read(fd, buf + got, (size_t)st.st_size - got);
        if (n <= 0)
            break;
        got += (size_t)n;
    }
    close(fd);
    *out = buf;
    *out_len = got;
    return 0;
}

static void print_error_line(const char *path, const WasmError *err) {
    char buf[512];
    wasm_error_format(err, path, buf, sizeof(buf));
    fprintf(stderr, "%s\n", buf);
}

static int json_str(FILE *out, const char *s) {
    fputc('"', out);
    for (; s != (const char *)0 && *s != '\0'; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            fputc('\\', out);
            fputc((int)c, out);
        } else if (c == '\n') {
            fputs("\\n", out);
        } else if (c == '\t') {
            fputs("\\t", out);
        } else if (c < 0x20) {
            fprintf(out, "\\u%04x", c);
        } else {
            fputc((int)c, out);
        }
    }
    fputc('"', out);
    return 0;
}

/* Decode + validate the bytes; fills err on failure. Returns 0 ok, -1 error. */
static int load_module(const uint8_t *bytes, size_t len, WasmModule *m, WasmError *err) {
    wasm_error_clear(err);
    if (wasm_decode_module(m, bytes, len, err) != 0)
        return -1;
    if (wasm_validate_module(m, err) != 0)
        return -1;
    return 0;
}

/* Decode-only helper for inspection commands that still work on invalid modules. */
static int decode_only(const uint8_t *bytes, size_t len, WasmModule *m, WasmError *err) {
    wasm_error_clear(err);
    return wasm_decode_module(m, bytes, len, err);
}

/* ------------------------------------------------------------------ */
/* validate                                                            */
/* ------------------------------------------------------------------ */
static int cmd_validate(const char *path, int json, int repeat) {
    uint8_t *bytes = (uint8_t *)0;
    size_t len = 0;
    WasmModule m;
    WasmError err;
    int rc;

    if (read_file(path, &bytes, &len) != 0) {
        if (json) {
            fprintf(stdout, "{\"file\":");
            json_str(stdout, path);
            fprintf(stdout, ",\"valid\":false,\"kind\":\"io\",\"section\":\"file\",\"offset\":0,\"message\":\"cannot read file\"}\n");
        } else {
            fprintf(stderr, "%s: cannot read file: %s\n", path, strerror(errno));
        }
        return 1;
    }
    memset((void *)&m, 0, sizeof(m));
    rc = load_module(bytes, len, &m, &err);
    if (repeat > 1) {
        int k;
        for (k = 1; k < repeat; k++) {
            wasm_module_free(&m);
            memset((void *)&m, 0, sizeof(m));
            rc = load_module(bytes, len, &m, &err);
        }
    }
    if (json) {
        fprintf(stdout, "{\"file\":");
        json_str(stdout, path);
        if (rc == 0) {
            fprintf(stdout, ",\"valid\":true,\"kind\":null,\"errors\":[],\"summary\":{\"bytes\":%zu,\"types\":%u,\"imports\":%u,"
                            "\"functions\":%u,\"exports\":%u,\"globals\":%u,\"tables\":%u,\"memories\":%u,\"elements\":%u,"
                            "\"data\":%u,\"code\":%u}}\n",
                    len, m.ntypes, m.nimports, m.nfuncs, m.nexports, m.nglobals, m.ntables, m.nmems, m.nelems, m.ndatas,
                    m.ncodes);
        } else {
            fprintf(stdout, ",\"valid\":false,\"kind\":\"%s\",\"section\":", err.kind == WASM_ERR_MALFORMED ? "malformed" : "invalid");
            json_str(stdout, err.section);
            fprintf(stdout, ",\"offset\":%u,", err.offset);
            if (err.func_index != 0xffffffffu)
                fprintf(stdout, "\"function\":%u,", err.func_index);
            else
                fprintf(stdout, "\"function\":null,");
            fprintf(stdout, "\"message\":");
            json_str(stdout, err.detail);
            fprintf(stdout, "}\n");
        }
    } else if (rc == 0) {
        printf("%s: valid WebAssembly module (%u type(s), %u function(s), %u export(s), %zu bytes)\n",
               path, m.ntypes, m.nfuncs, m.nexports, len);
    } else {
        print_error_line(path, &err);
        fprintf(stderr, "%s: validation failed (%s)\n", path, err.kind == WASM_ERR_MALFORMED ? "malformed" : "invalid");
    }
    wasm_module_free(&m);
    free(bytes);
    return rc == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* recode                                                              */
/* ------------------------------------------------------------------ */
static int cmd_recode(const char *path, const char *out_path, int check_only) {
    uint8_t *bytes = (uint8_t *)0;
    size_t len = 0;
    WasmModule m;
    WasmError err;
    WasmBuf out;
    int rc = 0;

    if (read_file(path, &bytes, &len) != 0) {
        fprintf(stderr, "%s: cannot read file: %s\n", path, strerror(errno));
        return 1;
    }
    if (bytes == (uint8_t *)0) {
        fprintf(stderr, "%s: cannot read file: %s\n", path, strerror(errno));
        return 1;
    }
    memset((void *)&m, 0, sizeof(m));
    if (decode_only(bytes, len, &m, &err) != 0) {
        print_error_line(path, &err);
        wasm_module_free(&m);
        free(bytes);
        return 1;
    }
    if (m.names.present && !m.names.valid) {
        fprintf(stderr, "%s: warning: name section is malformed and will not be rewritten cleanly: %s\n", path, m.names.error);
    }
    memset((void *)&out, 0, sizeof(WasmBuf));
    if (wasm_recode_module(&m, &out) != 0) {
        fprintf(stderr, "%s: recode failed\n", path);
        rc = 1;
    } else if (check_only) {
        uint8_t *odata = out.data;
        if (odata == (uint8_t *)0) {
            fprintf(stderr, "%s: recode failed\n", path);
            rc = 1;
        } else {
            int same = 0;
            if (out.len == len) {
                if (memcmp(odata, bytes, len) == 0) same = 1;
            }
            if (same) {
                printf("%s: canonical (identical recode, %zu bytes)\n", path, len);
            } else {
                size_t k, lim = out.len < len ? out.len : len;
                size_t first = lim;
                for (k = 0; k < lim; k++) {
                    if (odata[k] != bytes[k]) {
                        first = k;
                        break;
                    }
                }
                printf("%s: not canonical (input %zu bytes, canonical %zu bytes, first difference at offset %zu)\n",
                       path, len, out.len, first);
                rc = 1;
            }
        }
    } else if (out_path != (const char *)0) {
        FILE *f = fopen(out_path, "wb");
        if (f == (FILE *)0) {
            fprintf(stderr, "%s: cannot write %s: %s\n", path, out_path, strerror(errno));
            rc = 1;
        } else {
            size_t wrote = fwrite(out.data, 1, out.len, f);
            fclose(f);
            if (wrote != out.len) {
                fprintf(stderr, "%s: short write to %s\n", path, out_path);
                rc = 1;
            } else {
                uint8_t *odata2 = out.data;
                if (odata2 == (uint8_t *)0) {
                    fprintf(stderr, "%s: recode failed\n", path);
                    rc = 1;
                } else {
                    int same2 = 0;
                    if (out.len == len) {
                        if (memcmp(odata2, bytes, len) == 0) same2 = 1;
                    }
                    printf("wrote %s (%zu bytes%s)\n", out_path, out.len,
                           same2 ? ", identical to input" : "");
                }
            }
        }
    } else {
        fprintf(stderr, "recode: specify -o OUT or --check\n");
        rc = 2;
    }
    wb_free(&out);
    wasm_module_free(&m);
    free(bytes);
    return rc;
}

/* ------------------------------------------------------------------ */
/* selftest                                                            */
/* ------------------------------------------------------------------ */
typedef struct {
    int checks;
    int failures;
} TestCtx;

static void check(TestCtx *t, int cond, const char *what) {
    t->checks++;
    if (!cond) {
        t->failures++;
        printf("  FAIL: %s\n", what);
    }
}

static int str_has(const char *hay, const char *needle) {
    return hay != (const char *)0 && strstr(hay, needle) != (const char *)0;
}

/* Capture output of a print command into buf. */
static void capture_disasm(const WasmModule *m, int func_filter, char *buf, size_t cap) {
    FILE *tmp = tmpfile();
    buf[0] = '\0';
    if (tmp == (FILE *)0)
        return;
    wasm_cmd_disassemble(m, func_filter, tmp);
    fflush(tmp);
    rewind(tmp);
    {
        size_t n = fread(buf, 1, cap - 1, tmp);
        buf[n] = '\0';
    }
    fclose(tmp);
}

static int selftest_expect(const char *bytes, size_t len, int expect_ok, const char *expect_substr, TestCtx *t,
                           const char *label) {
    WasmModule m;
    WasmError err;
    int rc;
    char msg[600];
    memset((void *)&m, 0, sizeof(m));
    rc = load_module((const uint8_t *)bytes, len, &m, &err);
    if (expect_ok) {
        char what[160];
        snprintf(what, sizeof(what), "%s validates", label);
        check(t, rc == 0, what);
        if (rc != 0) {
            printf("    error: %s:%s:%u: %s\n", "selftest", err.section, err.offset, err.detail);
        }
    } else {
        char what[160];
        snprintf(what, sizeof(what), "%s is rejected", label);
        check(t, rc != 0, what);
        wasm_error_format(&err, "selftest", msg, sizeof(msg));
        snprintf(what, sizeof(what), "%s diagnostic mentions '%s' (%s)", label, expect_substr, msg);
        check(t, rc != 0 && str_has(err.detail, expect_substr), what);
    }
    wasm_module_free(&m);
    return rc;
}

static int run_selftest(void) {
    TestCtx t;
    WasmModule m;
    WasmError err;
    char buf[16384];
    memset((void *)&t, 0, sizeof(TestCtx));

    /* valid module: counts, names, disassembly, recode */
    memset((void *)&m, 0, sizeof(m));
    check(&t, load_module(m_add, sizeof(m_add), &m, &err) == 0, "add module decodes and validates");
    check(&t, m.ntypes == 1 && m.nfuncs == 1 && m.nexports == 1, "add module counts");
    check(&t, m.exports[0].name != (char *)0 && strcmp(m.exports[0].name, "add") == 0, "export name is add");
    check(&t, m.codes[0].code_len == 6 && m.codes[0].body_len == 7 && m.codes[0].total_locals == 0, "code body size and locals");
    capture_disasm(&m, -1, buf, sizeof(buf));
    check(&t, str_has(buf, "i32.add"), "disassembly shows i32.add");
    check(&t, str_has(buf, "(export \"add\" (func 0))"), "disassembly shows export");
    {
        WasmBuf out;
        memset((void *)&out, 0, sizeof(WasmBuf));
        check(&t, wasm_recode_module(&m, &out) == 0, "recode of add module succeeds");
        check(&t, out.len == sizeof(m_add) && memcmp(out.data, m_add, sizeof(m_add)) == 0, "recode is byte-identical");
        wb_free(&out);
    }
    wasm_module_free(&m);

    /* name section */
    memset((void *)&m, 0, sizeof(m));
    check(&t, load_module(m_named, sizeof(m_named), &m, &err) == 0, "named module validates");
    check(&t, m.names.present && m.names.valid, "name section decodes");
    check(&t, m.names.module_name != (char *)0 && strcmp(m.names.module_name, "demo") == 0, "module name is demo");
    check(&t, wasm_func_name(&m, 0) != (const char *)0 && strcmp(wasm_func_name(&m, 0), "add") == 0, "function name is add");
    check(&t, wasm_local_name(&m, 0, 1) != (const char *)0 && strcmp(wasm_local_name(&m, 0, 1), "b") == 0, "local name is b");
    capture_disasm(&m, -1, buf, sizeof(buf));
    check(&t, str_has(buf, "(func $add"), "disassembly uses function name");
    wasm_module_free(&m);

    /* non-canonical LEB input: validates, recode differs and re-recode is stable */
    memset((void *)&m, 0, sizeof(m));
    check(&t, load_module(m_padded, sizeof(m_padded), &m, &err) == 0, "padded LEB module validates");
    {
        WasmBuf out, out2;
        char msg[64];
        memset((void *)&out, 0, sizeof(WasmBuf));
        memset((void *)&out2, 0, sizeof(WasmBuf));
        check(&t, wasm_recode_module(&m, &out) == 0, "recode of padded LEB module succeeds");
        check(&t, !(out.len == sizeof(m_padded) && memcmp(out.data, m_padded, sizeof(m_padded)) == 0),
              "recode canonicalises padded LEB");
        {
            WasmModule m2;
            memset((void *)&m2, 0, sizeof(m2));
            check(&t, load_module(out.data, out.len, &m2, &err) == 0, "canonical recode validates");
            check(&t, wasm_recode_module(&m2, &out2) == 0 && out2.len == out.len &&
                         memcmp(out2.data, out.data, out.len) == 0, "recode is idempotent");
            wasm_module_free(&m2);
        }
        (void)msg;
        wb_free(&out);
        wb_free(&out2);
    }
    wasm_module_free(&m);

    /* other valid feature modules */
    memset((void *)&m, 0, sizeof(m));
    check(&t, load_module(m_simd, sizeof(m_simd), &m, &err) == 0, "SIMD v128.const module validates");
    capture_disasm(&m, -1, buf, sizeof(buf));
    check(&t, str_has(buf, "v128.const i8x16"), "disassembly shows v128.const");
    wasm_module_free(&m);
    selftest_expect((const char *)m_if_else, sizeof(m_if_else), 1, "", &t, "if/else");
    selftest_expect((const char *)m_unreachable, sizeof(m_unreachable), 1, "", &t, "unreachable polymorphism");
    selftest_expect((const char *)m_bulk, sizeof(m_bulk), 1, "", &t, "bulk memory");
    memset((void *)&m, 0, sizeof(m));
    check(&t, load_module(m_bulk, sizeof(m_bulk), &m, &err) == 0, "bulk memory module validates");
    capture_disasm(&m, -1, buf, sizeof(buf));
    check(&t, str_has(buf, "memory.init") && str_has(buf, "data.drop"), "disassembly shows bulk memory ops");
    wasm_module_free(&m);
    memset((void *)&m, 0, sizeof(m));
    check(&t, load_module(m_ref, sizeof(m_ref), &m, &err) == 0, "reference types module validates");
    capture_disasm(&m, -1, buf, sizeof(buf));
    check(&t, str_has(buf, "ref.null func"), "disassembly shows ref.null func");
    wasm_module_free(&m);

    /* malformed inputs */
    selftest_expect((const char *)m_bad_magic, sizeof(m_bad_magic), 0, "magic", &t, "bad magic");
    selftest_expect((const char *)m_add, 20, 0, "unexpected end", &t, "truncated module");
    selftest_expect((const char *)m_out_of_order, sizeof(m_out_of_order), 0, "out of order", &t, "out of order section");
    selftest_expect((const char *)m_dup_section, sizeof(m_dup_section), 0, "duplicate", &t, "duplicate section");
    selftest_expect((const char *)m_leb_bad, sizeof(m_leb_bad), 0, "integer representation too long", &t, "overlong LEB");
    selftest_expect((const char *)m_illegal, sizeof(m_illegal), 0, "illegal opcode", &t, "illegal opcode");
    selftest_expect((const char *)m_missing_end, sizeof(m_missing_end), 0, "", &t, "missing end opcode");

    /* invalid modules */
    selftest_expect((const char *)m_bad_type, sizeof(m_bad_type), 0, "type mismatch", &t, "type mismatch");
    selftest_expect((const char *)m_br_bad, sizeof(m_br_bad), 0, "unknown label", &t, "unknown label");
    selftest_expect((const char *)m_dup_export, sizeof(m_dup_export), 0, "duplicate export", &t, "duplicate export");
    selftest_expect((const char *)m_start_bad, sizeof(m_start_bad), 0, "start function", &t, "bad start function");
    selftest_expect((const char *)m_unknown_func, sizeof(m_unknown_func), 0, "unknown function", &t, "unknown call target");
    selftest_expect((const char *)m_if_no_else, sizeof(m_if_no_else), 0, "if without else", &t, "if without else");
    selftest_expect((const char *)m_select_bad, sizeof(m_select_bad), 0, "select", &t, "select type mismatch");

    /* error metadata for diagnostics */
    memset((void *)&m, 0, sizeof(m));
    check(&t, load_module(m_bad_type, sizeof(m_bad_type), &m, &err) != 0, "bad type rejected");
    check(&t, err.kind == WASM_ERR_INVALID, "bad type classified as invalid");
    check(&t, strcmp(err.section, "code") == 0, "bad type error section is code");
    check(&t, err.func_index == 0, "bad type error names function 0");
    check(&t, err.offset >= 31, "bad type error offset is inside the code section");
    {
        char msg[512];
        wasm_error_format(&err, "x.wasm", msg, sizeof(msg));
        check(&t, str_has(msg, "x.wasm:code:"), "error format starts with file:section:offset");
    }
    wasm_module_free(&m);

    /* truncation inside a section is rejected; arbitrary prefixes never crash */
    {
        size_t k;
        int safe = 1;
        size_t cuts[6];
        cuts[0] = 0;
        cuts[1] = 4;
        cuts[2] = 12;
        cuts[3] = 24;
        cuts[4] = sizeof(m_named) - 1;
        cuts[5] = sizeof(m_named) - 5;
        for (k = 0; k < 6; k++) {
            WasmModule tm;
            WasmError te;
            memset((void *)&tm, 0, sizeof(tm));
            if (load_module(m_named, cuts[k], &tm, &te) == 0)
                safe = 0;
            wasm_module_free(&tm);
        }
        for (k = 0; k < sizeof(m_named); k++) {
            WasmModule tm;
            WasmError te;
            memset((void *)&tm, 0, sizeof(tm));
            (void)load_module(m_named, k, &tm, &te);
            wasm_module_free(&tm);
        }
        check(&t, safe, "truncated modules are rejected without crashing");
    }

    printf("cwasm selftest: %d checks, %d failed\n", t.checks, t.failures);
    return t.failures == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */
int main(int argc, char **argv) {
    const char *cmd;
    const char * CPLUS_NULLABLE file = (const char *)0;
    const char * CPLUS_NULLABLE extra = (const char *)0;
    const char * CPLUS_NULLABLE out_path = (const char *)0;
    const char * CPLUS_NULLABLE extract = (const char *)0;
    int repeat = 1;
    int json = 0;
    int func_filter = -1;
    int check_only = 0;
    int i;

    if (argc < 2) {
        usage(stderr);
        return 2;
    }
    cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        usage(stdout);
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0 || strcmp(cmd, "version") == 0) {
        printf("cwasm %s\n", CWASM_VERSION);
        return 0;
    }
    if (strcmp(cmd, "--selftest") == 0 || strcmp(cmd, "selftest") == 0)
        return run_selftest();

    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            json = 1;
        } else if (strcmp(argv[i], "--func") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "%s: --func needs an index\n", PROG);
                return 2;
            }
            func_filter = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--output") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "%s: -o needs a path\n", PROG);
                return 2;
            }
            out_path = argv[++i];
        } else if (strcmp(argv[i], "--extract") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "%s: --extract needs a section name\n", PROG);
                return 2;
            }
            extract = argv[++i];
        } else if (strcmp(argv[i], "--check") == 0) {
            check_only = 1;
        } else if (strcmp(argv[i], "--repeat") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "%s: --repeat needs a count\n", PROG);
                return 2;
            }
            repeat = atoi(argv[++i]);
            if (repeat < 1)
                repeat = 1;
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "%s: unknown option %s\n", PROG, argv[i]);
            return 2;
        } else if (file == (const char *)0) {
            file = argv[i];
        } else if (extra == (const char *)0) {
            extra = argv[i];
        } else {
            fprintf(stderr, "%s: unexpected argument %s\n", PROG, argv[i]);
            return 2;
        }
    }
    if (file == (const char *)0) {
        fprintf(stderr, "%s: missing input file\n", PROG);
        usage(stderr);
        return 2;
    }
    if (strcmp(cmd, "validate") == 0 || strcmp(cmd, "check") == 0)
        return cmd_validate(file, json, repeat);

    {
        uint8_t *bytes = (uint8_t *)0;
        size_t len = 0;
        WasmModule m;
        WasmError err;
        int decode_rc;
        int rc = 0;
        const char *cmd_name = strcmp(cmd, "print") == 0 ? "disassemble" : cmd;
        int is_print = strcmp(cmd_name, "inspect") == 0 || strcmp(cmd_name, "sections") == 0 ||
                       strcmp(cmd_name, "types") == 0 || strcmp(cmd_name, "imports") == 0 ||
                       strcmp(cmd_name, "exports") == 0 || strcmp(cmd_name, "functions") == 0 ||
                       strcmp(cmd_name, "disassemble") == 0 || strcmp(cmd_name, "names") == 0 ||
                       strcmp(cmd_name, "notes") == 0 || strcmp(cmd_name, "stats") == 0 ||
                       strcmp(cmd_name, "lookup") == 0;

        if (!is_print && strcmp(cmd_name, "recode") != 0) {
            fprintf(stderr, "%s: unknown command %s\n", PROG, cmd);
            usage(stderr);
            return 2;
        }
        if (strcmp(cmd_name, "recode") == 0)
            return cmd_recode(file, out_path, check_only);
        if (strcmp(cmd_name, "lookup") == 0 && extra == (const char *)0) {
            fprintf(stderr, "%s: lookup needs a NAME\n", PROG);
            return 2;
        }
        if (read_file(file, &bytes, &len) != 0) {
            fprintf(stderr, "%s: cannot read file: %s\n", file, strerror(errno));
            return 1;
        }
        memset((void *)&m, 0, sizeof(m));
        decode_rc = decode_only(bytes, len, &m, &err);
        if (decode_rc != 0) {
            if (out_path != (const char *)0 || extract != (const char *)0) {
                /* fall through to error */
            }
            print_error_line(file, &err);
            wasm_module_free(&m);
            free(bytes);
            return 1;
        }
        if (strcmp(cmd_name, "inspect") == 0) {
            wasm_cmd_inspect(&m, stdout);
        } else if (strcmp(cmd_name, "sections") == 0) {
            wasm_cmd_sections(&m, stdout);
        } else if (strcmp(cmd_name, "types") == 0) {
            wasm_cmd_types(&m, stdout);
        } else if (strcmp(cmd_name, "imports") == 0) {
            wasm_cmd_imports(&m, stdout);
        } else if (strcmp(cmd_name, "exports") == 0) {
            wasm_cmd_exports(&m, stdout);
        } else if (strcmp(cmd_name, "functions") == 0) {
            wasm_cmd_functions(&m, stdout);
        } else if (strcmp(cmd_name, "disassemble") == 0) {
            if (func_filter >= (int)m.nfuncs) {
                fprintf(stderr, "%s: function index %d out of range (module has %u functions)\n", PROG, func_filter, m.nfuncs);
                rc = 1;
            } else {
                wasm_cmd_disassemble(&m, func_filter, stdout);
            }
        } else if (strcmp(cmd_name, "names") == 0) {
            wasm_cmd_names(&m, func_filter, stdout);
        } else if (strcmp(cmd_name, "notes") == 0) {
            if (extract != (const char *)0) {
                uint32_t k;
                int found = 0;
                for (k = 0; k < m.ncustoms; k++) {
                    if (strcmp(m.customs[k].name, extract) == 0) {
                        found = 1;
                        if (out_path != (const char *)0) {
                            FILE *f = fopen(out_path, "wb");
                            if (f == (FILE *)0) {
                                fprintf(stderr, "%s: cannot write %s: %s\n", PROG, out_path, strerror(errno));
                                rc = 1;
                            } else {
                                size_t wrote = fwrite(bytes + m.customs[k].payload_off, 1, m.customs[k].payload_len, f);
                                fclose(f);
                                if (wrote != m.customs[k].payload_len) {
                                    fprintf(stderr, "%s: short write to %s\n", PROG, out_path);
                                    rc = 1;
                                } else {
                                    printf("extracted custom section \"%s\" (%u bytes) to %s\n", extract, m.customs[k].payload_len, out_path);
                                }
                            }
                        } else {
                            size_t wrote = fwrite(bytes + m.customs[k].payload_off, 1, m.customs[k].payload_len, stdout);
                            if (wrote != m.customs[k].payload_len)
                                rc = 1;
                        }
                        break;
                    }
                }
                if (!found) {
                    fprintf(stderr, "%s: no custom section named \"%s\"\n", PROG, extract);
                    rc = 1;
                }
            } else {
                wasm_cmd_notes(&m, stdout);
            }
        } else if (strcmp(cmd_name, "stats") == 0) {
            wasm_cmd_stats(&m, stdout);
        } else if (strcmp(cmd_name, "lookup") == 0) {
            wasm_cmd_lookup(&m, extra, stdout);
        }
        wasm_module_free(&m);
        free(bytes);
        return rc;
    }
}
