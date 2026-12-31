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
#include "stdlib/arena.hp"
#include "stdlib/ctl/string.hp"
#include "wasm_format.hp"
#include "wasm_module.hp"
#include "wasm_decode.hp"
#include "wasm_validate.hp"
#include "wasm_encode.hp"
#include "wasm_print.hp"
#include "selftest_fixtures.hp"

#define PROG "cwasm"

/* Input bytes owned by the arena string. */
class ByteBlob {
    ArenaString data;

    ByteBlob(void) { this->data = ArenaString(); }

    const uint8_t *ptr(void) {
        const char *p = this->data.c_str();
        return (const uint8_t *)(p != (const char *)0 ? p : "");
    }

    size_t length(void) { return this->data.length(); }

    void add(const char *p, size_t n) {
        size_t i;
        for (i = 0; i < n; i++)
            this->data.push_back(p[i]);
    }

    int read_stdin(void) {
        char chunk[65536];
        for (;;) {
            size_t n = fread(chunk, 1, sizeof(chunk), stdin);
            this->add(chunk, n);
            if (n == 0)
                break;
        }
        return 0;
    }

    int read_path(const char *path) {
        struct stat st;
        int fd;
        char chunk[65536];
        if (strcmp(path, "-") == 0)
            return this->read_stdin();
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
        for (;;) {
            ssize_t n = read(fd, chunk, sizeof(chunk));
            if (n < 0) {
                close(fd);
                return -1;
            }
            if (n == 0)
                break;
            this->add(chunk, (size_t)n);
        }
        close(fd);
        return 0;
    }

    void drop(void) {
        this->data.drop();
    }
};

class CwasmCli {
    WasmDecoder dec;
    WasmValidator val;
    WasmModule mod;
    WasmError err;

    CwasmCli(void) {
        this->dec = WasmDecoder();
        this->val = WasmValidator();
        this->mod = WasmModule();
        this->err = WasmError();
    }

    void usage(FILE *out) {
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

    void print_error_line(const char *path, WasmError *err) {
        char buf[512];
        err->format(path, buf, sizeof(buf));
        fprintf(stderr, "%s\n", buf);
    }

    int json_str(FILE *out, const char *s) {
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
    int load_module(WasmError *err, const uint8_t *bytes, size_t len, WasmModule *m) {
        err->clear();
        if (this->dec.decode_module(m, bytes, len, err) != 0)
            return -1;
        if (this->val.validate_module(m, err) != 0)
            return -1;
        return 0;
    }

    /* Decode-only helper for inspection commands that still work on invalid modules. */
    int decode_only(WasmError *err, const uint8_t *bytes, size_t len, WasmModule *m) {
        err->clear();
        return this->dec.decode_module(m, bytes, len, err);
    }

    /* ------------------------------------------------------------------ */
    /* validate                                                            */
    /* ------------------------------------------------------------------ */
    int cmd_validate(const char *path, int json, int repeat) {
        ByteBlob blob = ByteBlob();
        WasmModule *m = &this->mod;
        WasmError *err = &this->err;
        int rc;

        if (blob.read_path(path) != 0) {
            if (json) {
                fprintf(stdout, "{\"file\":");
                this->json_str(stdout, path);
                fprintf(stdout, ",\"valid\":false,\"kind\":\"io\",\"section\":\"file\",\"offset\":0,\"message\":\"cannot read file\"}\n");
            } else {
                fprintf(stderr, "%s: cannot read file: %s\n", path, strerror(errno));
            }
            return 1;
        }
        rc = this->load_module(err, blob.ptr(), blob.length(), m);
        if (repeat > 1) {
            int k;
            for (k = 1; k < repeat; k++) {
                rc = this->load_module(err, blob.ptr(), blob.length(), m);
            }
        }
        if (json) {
            fprintf(stdout, "{\"file\":");
            this->json_str(stdout, path);
            if (rc == 0) {
                fprintf(stdout, ",\"valid\":true,\"kind\":null,\"errors\":[],\"summary\":{\"bytes\":%zu,\"types\":%u,\"imports\":%u,"
                                "\"functions\":%u,\"exports\":%u,\"globals\":%u,\"tables\":%u,\"memories\":%u,\"elements\":%u,"
                                "\"data\":%u,\"code\":%u}}\n",
                        blob.length(), (uint32_t)m->type_count(), (uint32_t)m->import_count(),
                        (uint32_t)m->func_count(), (uint32_t)m->export_count(), (uint32_t)m->global_count(),
                        (uint32_t)m->table_count(), (uint32_t)m->mem_count(), (uint32_t)m->elem_count(),
                        (uint32_t)m->data_count(), (uint32_t)m->code_count());
            } else {
                fprintf(stdout, ",\"valid\":false,\"kind\":\"%s\",\"section\":", err->kind == WASM_ERR_MALFORMED ? "malformed" : "invalid");
                this->json_str(stdout, err->section);
                fprintf(stdout, ",\"offset\":%u,", err->offset);
                if (err->func_index != 0xffffffffu)
                    fprintf(stdout, "\"function\":%u,", err->func_index);
                else
                    fprintf(stdout, "\"function\":null,");
                fprintf(stdout, "\"message\":");
                this->json_str(stdout, err->detail);
                fprintf(stdout, "}\n");
            }
        } else if (rc == 0) {
            printf("%s: valid WebAssembly module (%u type(s), %u function(s), %u export(s), %zu bytes)\n",
                   path, (uint32_t)m->type_count(), (uint32_t)m->func_count(), (uint32_t)m->export_count(), blob.length());
        } else {
            this->print_error_line(path, err);
            fprintf(stderr, "%s: validation failed (%s)\n", path, err->kind == WASM_ERR_MALFORMED ? "malformed" : "invalid");
        }
        return rc == 0 ? 0 : 1;
    }

    /* ------------------------------------------------------------------ */
    /* recode                                                              */
    /* ------------------------------------------------------------------ */
    int cmd_recode(const char *path, const char *out_path, int check_only) {
        ByteBlob blob = ByteBlob();
        WasmModule *m = &this->mod;
        WasmError *err = &this->err;
        WasmBuf out = WasmBuf();
        WasmEncoder enc = WasmEncoder(m);
        int rc = 0;

        if (blob.read_path(path) != 0) {
            fprintf(stderr, "%s: cannot read file: %s\n", path, strerror(errno));
            return 1;
        }
        if (this->decode_only(err, blob.ptr(), blob.length(), m) != 0) {
            this->print_error_line(path, err);
            return 1;
        }
        if (m->names.present && !m->names.valid) {
            fprintf(stderr, "%s: warning: name section is malformed and will not be rewritten cleanly: %s\n", path, m->names.error);
        }
        if (enc.recode_module(&out) != 0) {
            fprintf(stderr, "%s: recode failed\n", path);
            rc = 1;
        } else if (check_only) {
            const uint8_t *odata = out.ptr();
            if (odata == (const uint8_t *)0) {
                fprintf(stderr, "%s: recode failed\n", path);
                rc = 1;
            } else {
                int same = 0;
                if (out.length() == blob.length()) {
                    if (memcmp(odata, blob.ptr(), blob.length()) == 0) same = 1;
                }
                if (same) {
                    printf("%s: canonical (identical recode, %zu bytes)\n", path, blob.length());
                } else {
                    size_t k, lim = out.length() < blob.length() ? out.length() : blob.length();
                    size_t first = lim;
                    for (k = 0; k < lim; k++) {
                        if (odata[k] != blob.ptr()[k]) {
                            first = k;
                            break;
                        }
                    }
                    printf("%s: not canonical (input %zu bytes, canonical %zu bytes, first difference at offset %zu)\n",
                           path, blob.length(), out.length(), first);
                    rc = 1;
                }
            }
        } else if (out_path != (const char *)0) {
            FILE *f = fopen(out_path, "wb");
            if (f == (FILE *)0) {
                fprintf(stderr, "%s: cannot write %s: %s\n", path, out_path, strerror(errno));
                rc = 1;
            } else {
                size_t wrote = fwrite(out.ptr(), 1, out.length(), f);
                fclose(f);
                if (wrote != out.length()) {
                    fprintf(stderr, "%s: short write to %s\n", path, out_path);
                    rc = 1;
                } else {
                    const uint8_t *odata2 = out.ptr();
                    if (odata2 == (const uint8_t *)0) {
                        fprintf(stderr, "%s: recode failed\n", path);
                        rc = 1;
                    } else {
                        int same2 = 0;
                        if (out.length() == blob.length()) {
                            if (memcmp(odata2, blob.ptr(), blob.length()) == 0) same2 = 1;
                        }
                        printf("wrote %s (%zu bytes%s)\n", out_path, out.length(),
                               same2 ? ", identical to input" : "");
                    }
                }
            }
        } else {
            fprintf(stderr, "recode: specify -o OUT or --check\n");
            rc = 2;
        }
        return rc;
    }
};

/* ------------------------------------------------------------------ */
/* selftest                                                            */
/* ------------------------------------------------------------------ */
class SelfTest {
    int checks;
    int failures;
    CwasmCli *cli;
    WasmModule *curm;

    SelfTest(CwasmCli *cli) {
        this->checks = 0;
        this->failures = 0;
        this->cli = cli;
        this->curm = (WasmModule *)0;
    }

    void check(int cond, const char *what) {
        this->checks++;
        if (!cond) {
            this->failures++;
            printf("  FAIL: %s\n", what);
        }
    }

    int str_has(const char *hay, const char *needle) {
        return hay != (const char *)0 && strstr(hay, needle) != (const char *)0;
    }

    /* Capture output of a print command into buf. */
    void capture_disasm(int func_filter, char *buf, size_t cap) {
        FILE *tmp = tmpfile();
        buf[0] = '\0';
        if (tmp == (FILE *)0)
            return;
        WasmPrinter pr = WasmPrinter(this->curm, tmp);
        pr.cmd_disassemble(func_filter);
        fflush(tmp);
        rewind(tmp);
        {
            size_t n = fread(buf, 1, cap - 1, tmp);
            buf[n] = '\0';
        }
        fclose(tmp);
    }

    int selftest_expect(const char *bytes, size_t len, int expect_ok, const char *expect_substr,
                        const char *label) {
        WasmModule *m = &this->cli->mod;
        WasmError *err = &this->cli->err;
        int rc;
        char msg[600];
        rc = this->cli->load_module(err, (const uint8_t *)bytes, len, m);
        if (expect_ok) {
            char what[160];
            snprintf(what, sizeof(what), "%s validates", label);
            this->check(rc == 0, what);
            if (rc != 0) {
                printf("    error: %s:%s:%u: %s\n", "selftest", err->section, err->offset, err->detail);
            }
        } else {
            char what[160];
            snprintf(what, sizeof(what), "%s is rejected", label);
            this->check(rc != 0, what);
            err->format("selftest", msg, sizeof(msg));
            snprintf(what, sizeof(what), "%s diagnostic mentions '%s' (%s)", label, expect_substr, msg);
            this->check(rc != 0 && this->str_has(err->detail, expect_substr), what);
        }
        return rc;
    }

    int run(void) {
        WasmModule *m = &this->cli->mod;
        WasmError *err = &this->cli->err;
        WasmBuf out = WasmBuf();
        WasmBuf out2 = WasmBuf();
        WasmEncoder enc = WasmEncoder(m);
        char buf[16384];

        /* valid module: counts, names, disassembly, recode */
        this->check(this->cli->load_module(err, m_add, sizeof(m_add), m) == 0, "add module decodes and validates");
        this->check(m->type_count() == 1 && m->func_count() == 1 && m->export_count() == 1, "add module counts");
        this->check(strcmp(m->str(m->export_at(0).name_off), "add") == 0, "export name is add");
        {
            WasmCode c = m->code_at(0);
            this->check(c.code_len == 6 && c.body_len == 7 && c.total_locals == 0, "code body size and locals");
        }
        this->curm = m;
        this->capture_disasm(-1, buf, sizeof(buf));
        this->check(this->str_has(buf, "i32.add"), "disassembly shows i32.add");
        this->check(this->str_has(buf, "(export \"add\" (func 0))"), "disassembly shows export");
        {
            out.clear();
            this->check(enc.recode_module(&out) == 0, "recode of add module succeeds");
            this->check(out.length() == sizeof(m_add) && memcmp(out.ptr(), m_add, sizeof(m_add)) == 0, "recode is byte-identical");
        }

        /* name section */
        this->check(this->cli->load_module(err, m_named, sizeof(m_named), m) == 0, "named module validates");
        this->check(m->names.present && m->names.valid, "name section decodes");
        this->check(m->names.has_module_name && strcmp(m->str(m->names.module_name_off), "demo") == 0, "module name is demo");
        this->check(m->func_name(0) != (const char *)0 && strcmp(m->func_name(0), "add") == 0, "function name is add");
        this->check(m->local_name(0, 1) != (const char *)0 && strcmp(m->local_name(0, 1), "b") == 0, "local name is b");
        this->curm = m;
        this->capture_disasm(-1, buf, sizeof(buf));
        this->check(this->str_has(buf, "(func $add"), "disassembly uses function name");

        /* non-canonical LEB input: validates, recode differs and re-recode is stable */
        this->check(this->cli->load_module(err, m_padded, sizeof(m_padded), m) == 0, "padded LEB module validates");
        {
            out.clear();
            out2.clear();
            this->check(enc.recode_module(&out) == 0, "recode of padded LEB module succeeds");
            this->check(!(out.length() == sizeof(m_padded) && memcmp(out.ptr(), m_padded, sizeof(m_padded)) == 0),
                        "recode canonicalises padded LEB");
            this->check(this->cli->load_module(err, out.ptr(), out.length(), m) == 0, "canonical recode validates");
            this->check(enc.recode_module(&out2) == 0 && out2.length() == out.length() &&
                        memcmp(out2.ptr(), out.ptr(), out.length()) == 0, "recode is idempotent");
        }

        /* other valid feature modules */
        this->check(this->cli->load_module(err, m_simd, sizeof(m_simd), m) == 0, "SIMD v128.const module validates");
        this->curm = m;
        this->capture_disasm(-1, buf, sizeof(buf));
        this->check(this->str_has(buf, "v128.const i8x16"), "disassembly shows v128.const");
        this->selftest_expect((const char *)m_if_else, sizeof(m_if_else), 1, "", "if/else");
        this->selftest_expect((const char *)m_unreachable, sizeof(m_unreachable), 1, "", "unreachable polymorphism");
        this->selftest_expect((const char *)m_bulk, sizeof(m_bulk), 1, "", "bulk memory");
        this->check(this->cli->load_module(err, m_bulk, sizeof(m_bulk), m) == 0, "bulk memory module validates");
        this->curm = m;
        this->capture_disasm(-1, buf, sizeof(buf));
        this->check(this->str_has(buf, "memory.init") && this->str_has(buf, "data.drop"), "disassembly shows bulk memory ops");
        this->check(this->cli->load_module(err, m_ref, sizeof(m_ref), m) == 0, "reference types module validates");
        this->curm = m;
        this->capture_disasm(-1, buf, sizeof(buf));
        this->check(this->str_has(buf, "ref.null func"), "disassembly shows ref.null func");

        /* malformed inputs */
        this->selftest_expect((const char *)m_bad_magic, sizeof(m_bad_magic), 0, "magic", "bad magic");
        this->selftest_expect((const char *)m_add, 20, 0, "unexpected end", "truncated module");
        this->selftest_expect((const char *)m_out_of_order, sizeof(m_out_of_order), 0, "out of order", "out of order section");
        this->selftest_expect((const char *)m_dup_section, sizeof(m_dup_section), 0, "duplicate", "duplicate section");
        this->selftest_expect((const char *)m_leb_bad, sizeof(m_leb_bad), 0, "integer representation too long", "overlong LEB");
        this->selftest_expect((const char *)m_illegal, sizeof(m_illegal), 0, "illegal opcode", "illegal opcode");
        this->selftest_expect((const char *)m_missing_end, sizeof(m_missing_end), 0, "", "missing end opcode");

        /* invalid modules */
        this->selftest_expect((const char *)m_bad_type, sizeof(m_bad_type), 0, "type mismatch", "type mismatch");
        this->selftest_expect((const char *)m_br_bad, sizeof(m_br_bad), 0, "unknown label", "unknown label");
        this->selftest_expect((const char *)m_dup_export, sizeof(m_dup_export), 0, "duplicate export", "duplicate export");
        this->selftest_expect((const char *)m_start_bad, sizeof(m_start_bad), 0, "start function", "bad start function");
        this->selftest_expect((const char *)m_unknown_func, sizeof(m_unknown_func), 0, "unknown function", "unknown call target");
        this->selftest_expect((const char *)m_if_no_else, sizeof(m_if_no_else), 0, "if without else", "if without else");
        this->selftest_expect((const char *)m_select_bad, sizeof(m_select_bad), 0, "select", "select type mismatch");

        /* error metadata for diagnostics */
        this->check(this->cli->load_module(err, m_bad_type, sizeof(m_bad_type), m) != 0, "bad type rejected");
        this->check(err->kind == WASM_ERR_INVALID, "bad type classified as invalid");
        this->check(strcmp(err->section, "code") == 0, "bad type error section is code");
        this->check(err->func_index == 0, "bad type error names function 0");
        this->check(err->offset >= 31, "bad type error offset is inside the code section");
        {
            char msg[512];
            err->format("x.wasm", msg, sizeof(msg));
            this->check(this->str_has(msg, "x.wasm:code:"), "error format starts with file:section:offset");
        }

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
                WasmModule tm = WasmModule();
                WasmError te = WasmError();
                if (this->cli->load_module(&te, m_named, cuts[k], &tm) == 0)
                    safe = 0;
            }
            for (k = 0; k < sizeof(m_named); k++) {
                WasmModule tm = WasmModule();
                WasmError te = WasmError();
                (void)this->cli->load_module(&te, m_named, k, &tm);
            }
            this->check(safe, "truncated modules are rejected without crashing");
        }

        printf("cwasm selftest: %d checks, %d failed\n", this->checks, this->failures);
        return this->failures == 0 ? 0 : 1;
    }
};

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */
int main(int argc, char **argv) {
    CwasmCli cli = CwasmCli();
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
        cli.usage(stderr);
        return 2;
    }
    cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        cli.usage(stdout);
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0 || strcmp(cmd, "version") == 0) {
        printf("cwasm %s\n", CWASM_VERSION);
        return 0;
    }
    if (strcmp(cmd, "--selftest") == 0 || strcmp(cmd, "selftest") == 0) {
        SelfTest st = SelfTest(&cli);
        return st.run();
    }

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
        cli.usage(stderr);
        return 2;
    }
    if (strcmp(cmd, "validate") == 0 || strcmp(cmd, "check") == 0)
        return cli.cmd_validate(file, json, repeat);

    {
        ByteBlob blob = ByteBlob();
        WasmModule *m = &cli.mod;
        WasmError *err = &cli.err;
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
            cli.usage(stderr);
            return 2;
        }
        if (strcmp(cmd_name, "recode") == 0)
            return cli.cmd_recode(file, out_path, check_only);
        if (strcmp(cmd_name, "lookup") == 0 && extra == (const char *)0) {
            fprintf(stderr, "%s: lookup needs a NAME\n", PROG);
            return 2;
        }
        if (blob.read_path(file) != 0) {
            fprintf(stderr, "%s: cannot read file: %s\n", file, strerror(errno));
            return 1;
        }
        decode_rc = cli.decode_only(err, blob.ptr(), blob.length(), m);
        if (decode_rc != 0) {
            if (out_path != (const char *)0 || extract != (const char *)0) {
                /* fall through to error */
            }
            cli.print_error_line(file, err);
            return 1;
        }
        if (strcmp(cmd_name, "inspect") == 0) {
            WasmPrinter pr = WasmPrinter(m, stdout);
            pr.cmd_inspect();
        } else if (strcmp(cmd_name, "sections") == 0) {
            WasmPrinter pr = WasmPrinter(m, stdout);
            pr.cmd_sections();
        } else if (strcmp(cmd_name, "types") == 0) {
            WasmPrinter pr = WasmPrinter(m, stdout);
            pr.cmd_types();
        } else if (strcmp(cmd_name, "imports") == 0) {
            WasmPrinter pr = WasmPrinter(m, stdout);
            pr.cmd_imports();
        } else if (strcmp(cmd_name, "exports") == 0) {
            WasmPrinter pr = WasmPrinter(m, stdout);
            pr.cmd_exports();
        } else if (strcmp(cmd_name, "functions") == 0) {
            WasmPrinter pr = WasmPrinter(m, stdout);
            pr.cmd_functions();
        } else if (strcmp(cmd_name, "disassemble") == 0) {
            if (func_filter >= (int)m->func_count()) {
                fprintf(stderr, "%s: function index %d out of range (module has %u functions)\n", PROG, func_filter, (uint32_t)m->func_count());
                rc = 1;
            } else {
                WasmPrinter pr = WasmPrinter(m, stdout);
                pr.cmd_disassemble(func_filter);
            }
        } else if (strcmp(cmd_name, "names") == 0) {
            WasmPrinter pr = WasmPrinter(m, stdout);
            pr.cmd_names(func_filter);
        } else if (strcmp(cmd_name, "notes") == 0) {
            if (extract != (const char *)0) {
                uint32_t k;
                int found = 0;
                for (k = 0; k < m->custom_count(); k++) {
                    WasmCustom c = m->custom_at(k);
                    if (strcmp(m->str(c.name_off), extract) == 0) {
                        found = 1;
                        if (out_path != (const char *)0) {
                            FILE *f = fopen(out_path, "wb");
                            if (f == (FILE *)0) {
                                fprintf(stderr, "%s: cannot write %s: %s\n", PROG, out_path, strerror(errno));
                                rc = 1;
                            } else {
                                size_t wrote = fwrite(blob.ptr() + c.payload_off, 1, c.payload_len, f);
                                fclose(f);
                                if (wrote != c.payload_len) {
                                    fprintf(stderr, "%s: short write to %s\n", PROG, out_path);
                                    rc = 1;
                                } else {
                                    printf("extracted custom section \"%s\" (%u bytes) to %s\n", extract, c.payload_len, out_path);
                                }
                            }
                        } else {
                            size_t wrote = fwrite(blob.ptr() + c.payload_off, 1, c.payload_len, stdout);
                            if (wrote != c.payload_len)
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
                WasmPrinter pr = WasmPrinter(m, stdout);
                pr.cmd_notes();
            }
        } else if (strcmp(cmd_name, "stats") == 0) {
            WasmPrinter pr = WasmPrinter(m, stdout);
            pr.cmd_stats();
        } else if (strcmp(cmd_name, "lookup") == 0) {
            WasmPrinter pr = WasmPrinter(m, stdout);
            pr.cmd_lookup(extra);
        }
        return rc;
    }
}
