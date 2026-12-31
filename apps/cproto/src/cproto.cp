/*
 * cproto — Protocol Buffers compiler and runtime for C+ (CLI driver).
 *
 * Commands: compile, descriptor, inspect, encode, decode, json-to-bin,
 * bin-to-json, varint, zigzag, bench, --selftest.
 */
#include "proto_codegen.hp"
#include <limits.h>
#include <time.h>
#include <sys/stat.h>

static const char *g_prog = "cproto";

/* ------------------------------------------------------------------ */
/* schema loading (with imports)                                       */
/* ------------------------------------------------------------------ */

static void path_dirname(const char *path, char *out, size_t cap) {
    const char *slash = strrchr(path, '/');
    if (!slash) {
        snprintf(out, cap, ".");
        return;
    }
    size_t n = (size_t)(slash - path);
    if (n == 0) n = 1;
    if (n >= cap) n = cap - 1;
    memcpy(out, path, n);
    out[n] = '\0';
}

class LoadCtx {
    vector<char*, arena> loaded;
    PbArena *ar;

    LoadCtx() {
        this->ar = nullptr;
    }

    int already_loaded(const char *p) {
        for (size_t i = 0; i < this->loaded.size(); i++) {
            char *s = this->loaded.at(i);
            if (pb_streq(s, p)) return 1;
        }
        return 0;
    }

    void remember(const char *p) {
        this->loaded.push(this->ar->strdup(p));
    }

    int load_rec(PbSchema *s, PbArena *ar, const char *path, int is_root) {
        char rp[PATH_MAX];
        if (!realpath(path, rp)) {
            err_set(0, 0, "cannot open '%s': %s", path, strerror(errno));
            return 0;
        }
        if (this->already_loaded(rp)) return 1;
        this->remember(rp);
        FILE *fp = fopen(rp, "rb");
        if (!fp) {
            err_set(0, 0, "cannot open '%s': %s", rp, strerror(errno));
            return 0;
        }
        int len = 0;
        char *src = read_stream(fp, &len);
        fclose(fp);
        char *saved_pkg = ar->strdup(s->package ? s->package : "");
        int before = s->import_count();
        int ok = schema_parse_unit(s, src, len, rp);
        if (!ok) return 0;
        /* keep the root package; imported files may declare their own package */
        if (!is_root) s->package = saved_pkg;
        char dir[PATH_MAX];
        path_dirname(rp, dir, sizeof(dir));
        for (int i = before; i < s->import_count(); i++) {
            char full[PATH_MAX];
            const char *imp = s->import_at(i);
            if (imp[0] == '/') snprintf(full, sizeof(full), "%s", imp);
            else snprintf(full, sizeof(full), "%s/%s", dir, imp);
            if (!this->load_rec(s, ar, full, 0)) return 0;
        }
        return 1;
    }

    void drop(void) {
        this->loaded.drop();
    }
};

static int load_schema(PbSchema *s, PbArena *ar, const char *path) {
    s->init(ar, path);
    LoadCtx lc = LoadCtx();
    lc.ar = ar;
    int ok = lc.load_rec(s, ar, path, 1);
    lc.drop();
    if (!ok) return 0;
    return s->resolve();
}

static PbMessage *schema_lookup_type(PbSchema *s, const char *type) {
    if (type[0] == '.') {
        PbMessage *m2 = s->find_message(type + 1);
        if (m2) return m2;
    }
    PbMessage *m = s->find_message(type);
    if (m) return m;
    char buf[1024];
    if (s->package && s->package[0]) {
        snprintf(buf, sizeof(buf), "%s.%s", s->package, type);
        m = s->find_message(buf);
        if (m) return m;
    }
    size_t tl = strlen(type);
    for (int i = 0; i < s->message_count(); i++) {
        const char *fn = s->message_at(i)->full_name;
        size_t fl = strlen(fn);
        if (fl > tl && fn[fl - tl - 1] == '.' && strcmp(fn + fl - tl, type) == 0) {
            return s->message_at(i);
        }
    }
    return nullptr;
}

/* ------------------------------------------------------------------ */
/* I/O helpers                                                         */
/* ------------------------------------------------------------------ */

static int write_all(FILE *fp, const char *p, int n) {
    if (n <= 0) return 1;
    size_t w = fwrite(p, 1, (size_t)n, fp);
    return w == (size_t)n;
}

static int output_buf(Buf *b, const char *out_path) {
    if (out_path) {
        FILE *fp = fopen(out_path, "wb");
        if (!fp) {
            fprintf(stderr, "%s: cannot write '%s': %s\n", g_prog, out_path, strerror(errno));
            return 0;
        }
        int ok = write_all(fp, b->p, b->n);
        fclose(fp);
        if (!ok) {
            fprintf(stderr, "%s: write failed on '%s'\n", g_prog, out_path);
            return 0;
        }
        return 1;
    }
    if (!write_all(stdout, b->p, b->n)) {
        fprintf(stderr, "%s: write to stdout failed\n", g_prog);
        return 0;
    }
    return 1;
}

static int read_input(const char *path, PbArena *ar, char **out, int *out_len) {
    FILE *fp = nullptr;
    int opened = 0;
    if (!path || pb_streq(path, "-")) {
        fp = stdin;
    } else {
        fp = fopen(path, "rb");
        if (!fp) {
            err_setf("cannot open '%s': %s", path, strerror(errno));
            return 0;
        }
        opened = 1;
    }
    int n = 0;
    char *data = read_stream(fp, &n);
    if (opened) fclose(fp);
    char *copy = ar->strndup(data, n);
    *out = copy;
    *out_len = n;
    return 1;
}

static int write_output_file(const char *path, const char *data, int n) {
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        fprintf(stderr, "%s: cannot write '%s': %s\n", g_prog, path, strerror(errno));
        return 0;
    }
    int ok = write_all(fp, data, n);
    fclose(fp);
    if (!ok) {
        fprintf(stderr, "%s: write failed on '%s'\n", g_prog, path);
        return 0;
    }
    return 1;
}

static int report_err(void) {
    if (g_err->is_set) {
        if (g_err->line > 0) fprintf(stderr, "%s:%d:%d: error: %s\n", g_prog, g_err->line, g_err->col, g_err->msg);
        else fprintf(stderr, "%s: error: %s\n", g_prog, g_err->msg);
    } else {
        fprintf(stderr, "%s: error: operation failed\n", g_prog);
    }
    return 1;
}

static void usage(FILE *out) {
    fprintf(out,
        "cproto %s - Protocol Buffers (proto3) compiler and runtime for C+\n"
        "\n"
        "usage: cproto <command> [options]\n"
        "\n"
        "schema commands:\n"
        "  compile <schema.proto> [--out DIR]       generate <base>.pb.hp + <base>.pb.cp (C+ encode/decode/accessors)\n"
        "  descriptor <schema.proto> [--pretty]     JSON descriptor of the schema\n"
        "  inspect <schema.proto> [--json] [--pretty]  human summary (or descriptor JSON with --json)\n"
        "\n"
        "message commands (--schema FILE --type MESSAGE):\n"
        "  encode --schema F --type T [-e JSON | --json FILE | FILE] [-o OUT]\n"
        "                                           proto3 JSON -> protobuf binary\n"
        "  decode --schema F --type T [FILE] [-o OUT] [--json] [--pretty] [--preserve-proto-names]\n"
        "                                           protobuf binary -> text format (or JSON with --json)\n"
        "  json-to-bin --schema F --type T [FILE] [-o OUT]   same as encode\n"
        "  bin-to-json --schema F --type T [FILE] [-o OUT] [--pretty] [--preserve-proto-names]\n"
        "                                           protobuf binary -> canonical proto3 JSON\n"
        "  (FILE '-' or omitted reads stdin; binary output goes to stdout unless -o is given)\n"
        "\n"
        "utilities:\n"
        "  varint <n|0xhex>                         show the base-128 varint bytes for an unsigned 64-bit value\n"
        "  zigzag <n>                               show the zigzag varint for a signed 64-bit value\n"
        "  bench --schema F --type T --json FILE [--iters N]\n"
        "                                           in-process encode/decode timing\n"
        "  --selftest                               run the built-in self tests\n"
        "  --version                                print the version\n"
        "  --help                                   show this help\n"
        "\n"
        "options: --ignore-unknown ignore unknown JSON fields; --pretty indented JSON.\n"
        "exit codes: 0 ok, 1 error (schema/JSON/wire/I/O), 2 usage error.\n",
        CPROTO_VERSION);
}

/* ------------------------------------------------------------------ */
/* self tests                                                          */
/* ------------------------------------------------------------------ */

static int g_st_pass = 0;
static int g_st_fail = 0;

static void st_check(int ok, const char *name) {
    if (ok) g_st_pass++;
    else {
        g_st_fail++;
        fprintf(stderr, "selftest FAILED: %s\n", name);
    }
}

static const char *ST_PROTO =
    "syntax = \"proto3\";\n"
    "package st;\n"
    "enum Color { COLOR_UNSPECIFIED = 0; RED = 1; GREEN = 2; BLUE = 3; }\n"
    "message Inner { int32 x = 1; string label = 2; }\n"
    "message Sample {\n"
    "  int32 i32 = 1;\n"
    "  int64 i64 = 2;\n"
    "  uint32 u32 = 3;\n"
    "  uint64 u64 = 4;\n"
    "  sint32 s32 = 5;\n"
    "  sint64 s64 = 6;\n"
    "  fixed32 f32 = 7;\n"
    "  fixed64 f64 = 8;\n"
    "  sfixed32 sf32 = 9;\n"
    "  sfixed64 sf64 = 10;\n"
    "  bool flag = 11;\n"
    "  float fl = 12;\n"
    "  double db = 13;\n"
    "  string name = 14;\n"
    "  bytes blob = 15;\n"
    "  Color color = 16;\n"
    "  Inner inner = 17;\n"
    "  repeated int32 nums = 18;\n"
    "  repeated string tags = 19;\n"
    "  repeated Inner items = 20;\n"
    "  repeated double weights = 21 [packed = false];\n"
    "  oneof contact { string email = 22; int64 phone = 23; }\n"
    "  optional string nickname = 24;\n"
    "}\n";

static int st_parse(PbSchema *sc, PbArena *ar) {
    err_clear();
    sc->init(ar, "selftest.proto");
    if (!schema_parse_unit(sc, ST_PROTO, (int)strlen(ST_PROTO), "selftest.proto")) return 0;
    return sc->resolve();
}

static int st_encode(PbArena *ar, PbSchema *sc, const char *type, const char *json, Buf *out) {
    PbMessage *m = schema_lookup_type(sc, type);
    if (!m) return 0;
    PVal *msg = json_to_message(ar, m, json, (int)strlen(json), 0);
    if (!msg) return 0;
    out->clear();
    wire_encode_message(ar, out, msg);
    return 1;
}

static int st_hex_eq(Buf *b, const char *hex) {
    int hl = (int)strlen(hex) / 2;
    if (b->n != hl) return 0;
    for (int i = 0; i < hl; i++) {
        char tmp[3] = { hex[i * 2], hex[i * 2 + 1], 0 };
        unsigned long v = strtoul(tmp, nullptr, 16);
        if ((unsigned char)b->p[i] != (unsigned char)v) return 0;
    }
    return 1;
}

static int selftest(void) {
    g_st_pass = 0;
    g_st_fail = 0;
    /* varint */
    {
        Buf b = Buf();
        wire_put_varint(&b, 0);
        st_check(st_hex_eq(&b, "00"), "varint 0");
        b.clear();
        wire_put_varint(&b, 1);
        st_check(st_hex_eq(&b, "01"), "varint 1");
        b.clear();
        wire_put_varint(&b, 127);
        st_check(st_hex_eq(&b, "7f"), "varint 127");
        b.clear();
        wire_put_varint(&b, 128);
        st_check(st_hex_eq(&b, "8001"), "varint 128");
        b.clear();
        wire_put_varint(&b, 300);
        st_check(st_hex_eq(&b, "ac02"), "varint 300");
        b.clear();
        wire_put_varint(&b, 18446744073709551615ULL);
        st_check(st_hex_eq(&b, "ffffffffffffffffff01"), "varint uint64 max");
        b.drop();
        st_check(wire_varint_size(0) == 1 && wire_varint_size(127) == 1 && wire_varint_size(128) == 2 && wire_varint_size(16384) == 3, "varint size");
        uint8_t neg[10];
        memset(neg, 0xff, sizeof(neg));
        neg[9] = 0x01;
        size_t pos = 0;
        uint64_t u = 0;
        st_check(wire_get_varint(neg, 10, &pos, &u) && u == 18446744073709551615ULL && pos == 10, "varint decode max");
        pos = 0;
        st_check(!wire_get_varint(neg, 9, &pos, &u), "varint decode truncated");
    }
    /* zigzag */
    st_check(zigzag_encode32(0) == 0u && zigzag_encode32(-1) == 1u && zigzag_encode32(1) == 2u && zigzag_encode32(-2) == 3u, "zigzag32 encode");
    st_check(zigzag_encode32(2147483647) == 4294967294u && zigzag_encode32(-2147483647 - 1) == 4294967295u, "zigzag32 extremes");
    st_check(zigzag_decode32(4294967294u) == 2147483647 && zigzag_decode32(4294967295u) == -2147483647 - 1, "zigzag32 decode");
    st_check(zigzag_encode64(0) == 0u && zigzag_encode64(-1) == 1u && zigzag_encode64(1) == 2u, "zigzag64 small");
    st_check(zigzag_decode64(zigzag_encode64(-9223372036854775807LL - 1)) == -9223372036854775807LL - 1, "zigzag64 min");

    PbArena ar = PbArena();
    PbSchema sc = PbSchema();
    st_check(st_parse(&sc, &ar), "schema parse");
    PbMessage *sample = schema_lookup_type(&sc, "Sample");
    st_check(sample != nullptr && sample->nfields == 24, "schema lookup Sample");
    PbField *nums = sample ? sample->field_by_name("nums", 0) : nullptr;
    st_check(nums && nums->repeated && nums->packed && nums->number == 18, "repeated packable defaults packed");
    PbField *weights = sample ? sample->field_by_name("weights", 0) : nullptr;
    st_check(weights && weights->repeated && !weights->packed, "packed=false honoured");
    PbField *namef = sample ? sample->field_by_name("name", 0) : nullptr;
    st_check(namef && pb_streq(namef->json_name, "name"), "json name");
    PbField *i32 = sample ? sample->field_by_name("i32", 0) : nullptr;
    st_check(i32 && pb_streq(i32->json_name, "i32"), "json name digits");

    /* simple wire vectors */
    {
        Buf b = Buf();
        st_check(st_encode(&ar, &sc, "Sample", "{\"i32\":150}", &b), "encode i32 150");
        st_check(st_hex_eq(&b, "089601"), "wire bytes i32 150");
        b.drop();

        st_check(st_encode(&ar, &sc, "Sample", "{\"i32\":-1}", &b), "encode i32 -1");
        st_check(st_hex_eq(&b, "08ffffffffffffffffff01"), "wire bytes i32 -1 (10-byte varint)");
        b.drop();

        st_check(st_encode(&ar, &sc, "Sample", "{\"s32\":-1}", &b), "encode sint32 -1");
        st_check(st_hex_eq(&b, "2801"), "wire bytes sint32 -1");
        b.drop();

        st_check(st_encode(&ar, &sc, "Sample", "{\"name\":\"hi\"}", &b), "encode string");
        st_check(st_hex_eq(&b, "72026869"), "wire bytes string");
        b.drop();

        st_check(st_encode(&ar, &sc, "Sample", "{\"nums\":[1,2,3]}", &b), "encode packed nums");
        st_check(st_hex_eq(&b, "920103010203"), "wire bytes packed nums");
        b.drop();

        st_check(st_encode(&ar, &sc, "Sample", "{\"tags\":[\"a\",\"b\"]}", &b), "encode repeated strings");
        st_check(st_hex_eq(&b, "9a0101619a010162"), "wire bytes repeated strings");
        b.drop();

        st_check(st_encode(&ar, &sc, "Sample", "{\"i32\":0}", &b), "encode implicit default");
        st_check(b.n == 0, "implicit default omitted");
        b.drop();

        st_check(st_encode(&ar, &sc, "Sample", "{\"nickname\":\"\"}", &b), "encode optional empty string");
        st_check(st_hex_eq(&b, "c20100"), "optional empty string emitted");
        b.drop();

        st_check(st_encode(&ar, &sc, "Sample", "{\"email\":\"a@b\"}", &b), "encode oneof");
        st_check(st_hex_eq(&b, "b20103614062"), "wire bytes oneof");
        b.drop();

        st_check(st_encode(&ar, &sc, "Sample", "{\"inner\":{\"x\":7}}", &b), "encode submessage");
        st_check(st_hex_eq(&b, "8a01020807"), "wire bytes submessage");
        b.drop();
    }
    /* JSON round-trip and decode */
    {
        const char *json = "{\"i32\":-5,\"i64\":\"-9007199254740993\",\"u32\":7,\"u64\":\"18446744073709551615\","
                           "\"s32\":-3,\"s64\":\"-1234567890123\",\"f32\":305419896,\"f64\":\"1311768467463790320\","
                           "\"sf32\":-10,\"sf64\":\"-20\",\"flag\":true,\"fl\":1.5,\"db\":-2.25,"
                           "\"name\":\"héllo\",\"blob\":\"AAEC/w==\",\"color\":\"GREEN\","
                           "\"inner\":{\"x\":9,\"label\":\"in\"},\"nums\":[4,5],\"tags\":[\"x\",\"y\"],"
                           "\"items\":[{\"x\":1},{\"x\":2}],\"weights\":[1.5,2.5],\"phone\":\"42\",\"nickname\":\"nick\"}";
        PbMessage *m = sample;
        err_clear();
        PVal *msg = json_to_message(&ar, m, json, (int)strlen(json), 0);
        st_check(msg != nullptr, "selftest JSON parse");
        if (msg) {
            Buf wire = Buf();
            wire_encode_message(&ar, &wire, msg);
            st_check(wire.n > 0, "selftest encode non-empty");
            PbArena ar2 = PbArena();
            PVal *dec = wire_decode_message(&ar2, m, (const uint8_t *)wire.p, (size_t)wire.n);
            st_check(dec != nullptr, "selftest decode");
            if (dec) {
                Buf j2 = Buf();
                pval_to_json_buf(&j2, dec, 0, 0);
                JVal *orig = json_parse(&ar2, json, (int)strlen(json));
                JVal *round = json_parse(&ar2, j2.p, j2.n);
                int equal = 0;
                if (orig && round && orig->count() == round->count()) {
                    equal = 1;
                    for (int i = 0; i < orig->count() && equal; i++) {
                        if (!pb_streq(orig->key_at(i), round->key_at(i))) { equal = 0; break; }
                        /* compare raw JSON text of scalar fields by re-emitting is awkward; compare string values */
                        JVal *ja = orig->item_at(i);
                        JVal *jb = round->item_at(i);
                        if (ja->kind != jb->kind) { equal = 0; break; }
                        if (ja->kind == JV_STR && (ja->slen != jb->slen || memcmp(ja->s, jb->s, (size_t)ja->slen) != 0)) equal = 0;
                    }
                }
                st_check(equal, "selftest JSON round-trip keys");
                j2.drop();
            }
            PbArena ar3 = PbArena();
            PVal *dec3 = wire_decode_message(&ar3, m, (const uint8_t *)wire.p, (size_t)wire.n);
            st_check(dec3 != nullptr, "selftest decode 2");
            if (dec3) {
                PbField *f_i64 = m->field_by_name("i64", 0);
                PbField *f_u64 = m->field_by_name("u64", 0);
                PbField *f_f32 = m->field_by_name("f32", 0);
                PbField *f_f64 = m->field_by_name("f64", 0);
                PbField *f_name = m->field_by_name("name", 0);
                PbField *f_blob = m->field_by_name("blob", 0);
                PbField *f_color = m->field_by_name("color", 0);
                PbField *f_inner = m->field_by_name("inner", 0);
                PVal *v;
                v = dec3->get_value(f_i64);
                st_check(v && v->i == -9007199254740993LL, "roundtrip int64");
                v = dec3->get_value(f_u64);
                st_check(v && v->u == 18446744073709551615ULL, "roundtrip uint64");
                v = dec3->get_value(f_f32);
                st_check(v && v->u == 305419896ULL, "roundtrip fixed32");
                v = dec3->get_value(f_f64);
                st_check(v && v->u == 1311768467463790320ULL, "roundtrip fixed64");
                v = dec3->get_value(f_name);
                st_check(v && v->slen == 6 && memcmp(v->s, "héllo", 6) == 0, "roundtrip UTF-8 string");
                v = dec3->get_value(f_blob);
                st_check(v && v->slen == 4 && (unsigned char)v->s[0] == 0 && (unsigned char)v->s[3] == 0xff, "roundtrip bytes");
                v = dec3->get_value(f_color);
                st_check(v && v->i == 2, "roundtrip enum");
                v = dec3->get_value(f_inner);
                st_check(v && v->kind == PV_MSG, "roundtrip submessage");
                PbField *f_phone = m->field_by_name("phone", 0);
                v = dec3->get_value(f_phone);
                st_check(v && v->i == 42, "roundtrip oneof");
                PbField *f_email = m->field_by_name("email", 0);
                st_check(dec3->get_value(f_email) == nullptr, "oneof other member cleared");
                PbField *f_nick = m->field_by_name("nickname", 0);
                v = dec3->get_value(f_nick);
                st_check(v && v->slen == 4, "roundtrip optional presence");
                PbField *f_nums = m->field_by_name("nums", 0);
                st_check(dec3->slots[f_nums->id].n == 2, "roundtrip repeated packed");
                PbField *f_weights = m->field_by_name("weights", 0);
                st_check(dec3->slots[f_weights->id].n == 2, "roundtrip repeated unpacked");
            }
            PbArena ar4 = PbArena();
            PbMessage *inner = schema_lookup_type(&sc, "Inner");
            /* unknown field 99 varint should be skipped */
            uint8_t unk[] = { 0x08, 0x07, 0x98, 0x06, 0x01 };
            PVal *d4 = wire_decode_message(&ar4, inner, unk, sizeof(unk));
            st_check(d4 != nullptr && d4->get_value(inner->field_by_name("x", 0))->i == 7, "skip unknown field");
            wire.drop();
        }
        /* error cases */
        PbMessage *m2 = sample;
        err_clear();
        st_check(json_to_message(&ar, m2, "{\"nope\":1}", 10, 0) == nullptr && g_err->is_set, "unknown JSON field rejected");
        err_clear();
        st_check(json_to_message(&ar, m2, "{\"email\":\"a\",\"phone\":1}", 24, 0) == nullptr && g_err->is_set, "oneof conflict rejected");
        err_clear();
        uint8_t bad[] = { 0x08 };
        st_check(wire_decode_message(&ar, m2, bad, sizeof(bad)) == nullptr && g_err->is_set, "truncated varint rejected");
        err_clear();
        uint8_t bad2[] = { 0x08, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x02 };
        st_check(wire_decode_message(&ar, m2, bad2, sizeof(bad2)) == nullptr && g_err->is_set, "overlong varint rejected");
    }
    /* schema errors */
    {
        PbArena ar5 = PbArena();
        PbSchema bad = PbSchema();
        err_clear();
        bad.init(&ar5, "bad.proto");
        const char *src = "syntax = \"proto3\"; message M { int32 x = 1; }";
        int ok = schema_parse_unit(&bad, src, (int)strlen(src), "bad.proto") && bad.resolve();
        st_check(ok, "minimal schema parses");
        PbSchema bad2 = PbSchema();
        err_clear();
        bad2.init(&ar5, "bad2.proto");
        const char *src2 = "syntax = \"proto2\"; message M { optional int32 x = 1; }";
        st_check(!schema_parse_unit(&bad2, src2, (int)strlen(src2), "bad2.proto") && g_err->is_set, "proto2 rejected");
        PbSchema bad3 = PbSchema();
        err_clear();
        bad3.init(&ar5, "bad3.proto");
        const char *src3 = "syntax = \"proto3\"; message M { Nope x = 1; }";
        st_check(schema_parse_unit(&bad3, src3, (int)strlen(src3), "bad3.proto") && !bad3.resolve() && g_err->is_set, "unknown type rejected");
        ar5.drop();
    }
    ar.drop();
    printf("selftest: %d passed, %d failed\n", g_st_pass, g_st_fail);
    return g_st_fail == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* command helpers                                                     */
/* ------------------------------------------------------------------ */

static void print_hex(const unsigned char *p, int n) {
    for (int i = 0; i < n; i++) printf("%02x", p[i]);
    printf("\n");
}

static int cmd_compile(int argc, char **argv) {
    const char *schema_path = nullptr;
    const char *out_dir = ".";
    for (int i = 0; i < argc; i++) {
        if (pb_streq(argv[i], "--out") && i + 1 < argc) { out_dir = argv[++i]; }
        else if (argv[i][0] != '-') schema_path = argv[i];
        else { fprintf(stderr, "%s: unknown option '%s'\n", g_prog, argv[i]); return 2; }
    }
    if (!schema_path) { fprintf(stderr, "%s: compile needs a .proto file\n", g_prog); return 2; }
    PbArena ar = PbArena();
    PbSchema sc = PbSchema();
    if (!load_schema(&sc, &ar, schema_path)) return report_err();
    const char *base = strrchr(schema_path, '/');
    base = base ? base + 1 : schema_path;
    char stem[256];
    snprintf(stem, sizeof(stem), "%s", base);
    char *dot = strrchr(stem, '.');
    if (dot) *dot = '\0';
    char hpath[PATH_MAX], cpath[PATH_MAX], hname[300];
    (void)mkdir(out_dir, 0755);
    snprintf(hname, sizeof(hname), "%s.pb.hp", stem);
    snprintf(hpath, sizeof(hpath), "%s/%s", out_dir, hname);
    snprintf(cpath, sizeof(cpath), "%s/%s.pb.cp", out_dir, stem);
    Buf h = Buf();
    Buf c = Buf();
    err_clear();
    cg_generate(&sc, hname, &h, &c);
    int ok = write_output_file(hpath, h.p, h.n) && write_output_file(cpath, c.p, c.n);
    if (ok) {
        printf("%s\n%s\n", hpath, cpath);
    }
    h.drop();
    c.drop();
    ar.drop();
    return ok ? 0 : 1;
}

static int cmd_descriptor(int argc, char **argv) {
    const char *schema_path = nullptr;
    const char *out_path = nullptr;
    int pretty = 0;
    for (int i = 0; i < argc; i++) {
        if (pb_streq(argv[i], "--pretty")) pretty = 1;
        else if (pb_streq(argv[i], "--out") && i + 1 < argc) out_path = argv[++i];
        else if (argv[i][0] != '-') schema_path = argv[i];
        else { fprintf(stderr, "%s: unknown option '%s'\n", g_prog, argv[i]); return 2; }
    }
    if (!schema_path) { fprintf(stderr, "%s: descriptor needs a .proto file\n", g_prog); return 2; }
    PbArena ar = PbArena();
    PbSchema sc = PbSchema();
    if (!load_schema(&sc, &ar, schema_path)) return report_err();
    Buf b = Buf();
    schema_descriptor_json(&sc, &b, pretty);
    int ok = output_buf(&b, out_path);
    b.drop();
    ar.drop();
    return ok ? 0 : 1;
}

static int cmd_inspect(int argc, char **argv) {
    const char *schema_path = nullptr;
    const char *out_path = nullptr;
    int pretty = 0, as_json = 0;
    for (int i = 0; i < argc; i++) {
        if (pb_streq(argv[i], "--pretty")) pretty = 1;
        else if (pb_streq(argv[i], "--json")) as_json = 1;
        else if (pb_streq(argv[i], "--out") && i + 1 < argc) out_path = argv[++i];
        else if (argv[i][0] != '-') schema_path = argv[i];
        else { fprintf(stderr, "%s: unknown option '%s'\n", g_prog, argv[i]); return 2; }
    }
    if (!schema_path) { fprintf(stderr, "%s: inspect needs a .proto file\n", g_prog); return 2; }
    PbArena ar = PbArena();
    PbSchema sc = PbSchema();
    if (!load_schema(&sc, &ar, schema_path)) return report_err();
    Buf b = Buf();
    if (as_json) schema_descriptor_json(&sc, &b, pretty);
    else schema_inspect_text(&sc, &b);
    int ok = output_buf(&b, out_path);
    b.drop();
    ar.drop();
    return ok ? 0 : 1;
}

/* shared message-command argument parsing */
class MsgArgs {
    const char *schema_path;
    const char *type_name;
    const char *in_path;
    const char *out_path;
    const char *json_inline;
    const char *json_file;
    int pretty;
    int preserve_names;
    int ignore_unknown;
    int as_json;
    int iters;

    MsgArgs() {
        this->schema_path = nullptr;
        this->type_name = nullptr;
        this->in_path = nullptr;
        this->out_path = nullptr;
        this->json_inline = nullptr;
        this->json_file = nullptr;
        this->pretty = 0;
        this->preserve_names = 0;
        this->ignore_unknown = 0;
        this->as_json = 0;
        this->iters = 1000;
    }

    int parse(int argc, char **argv, int json_bool) {
        for (int i = 0; i < argc; i++) {
            const char *s = argv[i];
            if (pb_streq(s, "--schema") && i + 1 < argc) this->schema_path = argv[++i];
            else if (pb_streq(s, "--type") && i + 1 < argc) this->type_name = argv[++i];
            else if (pb_streq(s, "-o") && i + 1 < argc) this->out_path = argv[++i];
            else if (pb_streq(s, "--out") && i + 1 < argc) this->out_path = argv[++i];
            else if (pb_streq(s, "-e") && i + 1 < argc) this->json_inline = argv[++i];
            else if (json_bool && pb_streq(s, "--json")) this->as_json = 1;
            else if (pb_streq(s, "--json") && i + 1 < argc) this->json_file = argv[++i];
            else if (pb_streq(s, "--pretty")) this->pretty = 1;
            else if (pb_streq(s, "--preserve-proto-names")) this->preserve_names = 1;
            else if (pb_streq(s, "--ignore-unknown")) this->ignore_unknown = 1;
            else if (pb_streq(s, "--iters") && i + 1 < argc) this->iters = atoi(argv[++i]);
            else if (pb_streq(s, "--raw") || pb_streq(s, "--text")) { /* accepted */ }
            else if (s[0] == '-' && s[1] != '\0' && !pb_streq(s, "-")) {
                fprintf(stderr, "%s: unknown option '%s'\n", g_prog, s);
                return 0;
            } else if (!this->in_path) this->in_path = s;
            else { fprintf(stderr, "%s: unexpected argument '%s'\n", g_prog, s); return 0; }
        }
        if (!this->schema_path || !this->type_name) {
            fprintf(stderr, "%s: --schema FILE and --type MESSAGE are required\n", g_prog);
            return 0;
        }
        return 1;
    }

    int read_json(PbArena *ar, char **out, int *len) {
        if (this->json_inline) {
            *out = ar->strdup(this->json_inline);
            *len = (int)strlen(this->json_inline);
            return 1;
        }
        const char *p = this->json_file ? this->json_file : this->in_path;
        if (!read_input(p, ar, out, len)) return 0;
        return 1;
    }

    int read_bin(PbArena *ar, char **out, int *len) {
        if (!read_input(this->in_path, ar, out, len)) return 0;
        return 1;
    }

    void drop(void) { }
};

static int cmd_encode(int argc, char **argv) {
    MsgArgs a = MsgArgs();
    if (!a.parse(argc, argv, 1)) return 2;
    PbArena ar = PbArena();
    PbSchema sc = PbSchema();
    if (!load_schema(&sc, &ar, a.schema_path)) return report_err();
    PbMessage *m = schema_lookup_type(&sc, a.type_name);
    if (!m) { fprintf(stderr, "%s: error: message type '%s' not found in %s\n", g_prog, a.type_name, a.schema_path); return 1; }
    char *json = nullptr;
    int jlen = 0;
    if (!a.read_json(&ar, &json, &jlen)) return report_err();
    PVal *msg = json_to_message(&ar, m, json, jlen, a.ignore_unknown);
    if (!msg) return report_err();
    Buf b = Buf();
    wire_encode_message(&ar, &b, msg);
    if (g_err->is_set) { b.drop(); return report_err(); }
    int ok = output_buf(&b, a.out_path);
    b.drop();
    ar.drop();
    return ok ? 0 : 1;
}

static int cmd_decode(int argc, char **argv) {
    MsgArgs a = MsgArgs();
    if (!a.parse(argc, argv, 1)) return 2;
    PbArena ar = PbArena();
    PbSchema sc = PbSchema();
    if (!load_schema(&sc, &ar, a.schema_path)) return report_err();
    PbMessage *m = schema_lookup_type(&sc, a.type_name);
    if (!m) { fprintf(stderr, "%s: error: message type '%s' not found in %s\n", g_prog, a.type_name, a.schema_path); return 1; }
    char *bin = nullptr;
    int blen = 0;
    if (!a.read_bin(&ar, &bin, &blen)) return report_err();
    PVal *msg = wire_decode_message(&ar, m, (const uint8_t *)bin, (size_t)blen);
    if (!msg) return report_err();
    Buf b = Buf();
    if (a.as_json) pval_to_json_buf(&b, msg, a.pretty, a.preserve_names);
    else pval_to_text_buf(&b, msg);
    int ok = output_buf(&b, a.out_path);
    b.drop();
    ar.drop();
    return ok ? 0 : 1;
}

static int cmd_json_to_bin(int argc, char **argv) {
    return cmd_encode(argc, argv);
}

static int cmd_bin_to_json(int argc, char **argv) {
    MsgArgs a = MsgArgs();
    /* bin-to-json always emits JSON */
    if (!a.parse(argc, argv, 1)) return 2;
    a.as_json = 1;
    PbArena ar = PbArena();
    PbSchema sc = PbSchema();
    if (!load_schema(&sc, &ar, a.schema_path)) return report_err();
    PbMessage *m = schema_lookup_type(&sc, a.type_name);
    if (!m) { fprintf(stderr, "%s: error: message type '%s' not found in %s\n", g_prog, a.type_name, a.schema_path); return 1; }
    char *bin = nullptr;
    int blen = 0;
    if (!a.read_bin(&ar, &bin, &blen)) return report_err();
    PVal *msg = wire_decode_message(&ar, m, (const uint8_t *)bin, (size_t)blen);
    if (!msg) return report_err();
    Buf b = Buf();
    pval_to_json_buf(&b, msg, a.pretty, a.preserve_names);
    int ok = output_buf(&b, a.out_path);
    b.drop();
    ar.drop();
    return ok ? 0 : 1;
}

static int cmd_varint(int argc, char **argv, int zigzag) {
    if (argc < 1) { fprintf(stderr, "%s: %s needs a value\n", g_prog, zigzag ? "zigzag" : "varint"); return 2; }
    const char *s = argv[0];
    char *end = nullptr;
    errno = 0;
    if (zigzag) {
        long long v = strtoll(s, &end, 0);
        if (errno != 0 || !end || *end != '\0') { fprintf(stderr, "%s: invalid integer '%s'\n", g_prog, s); return 2; }
        uint64_t z = zigzag_encode64((int64_t)v);
        Buf b = Buf();
        wire_put_varint(&b, z);
        printf("%lld -> zigzag %llu -> ", v, (unsigned long long)z);
        print_hex((const unsigned char *)b.p, b.n);
        b.drop();
        return 0;
    }
    unsigned long long v = strtoull(s, &end, 0);
    if (errno != 0 || !end || *end != '\0' || s[0] == '-') { fprintf(stderr, "%s: invalid unsigned integer '%s'\n", g_prog, s); return 2; }
    Buf b = Buf();
    wire_put_varint(&b, (uint64_t)v);
    printf("%llu -> ", v);
    print_hex((const unsigned char *)b.p, b.n);
    b.drop();
    return 0;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static int cmd_bench(int argc, char **argv) {
    MsgArgs a = MsgArgs();
    if (!a.parse(argc, argv, 1)) return 2;
    PbArena ar = PbArena();
    PbSchema sc = PbSchema();
    if (!load_schema(&sc, &ar, a.schema_path)) return report_err();
    PbMessage *m = schema_lookup_type(&sc, a.type_name);
    if (!m) { fprintf(stderr, "%s: error: message type '%s' not found in %s\n", g_prog, a.type_name, a.schema_path); return 1; }
    if (!a.json_file && !a.json_inline && !a.in_path) { fprintf(stderr, "%s: bench needs --json FILE\n", g_prog); return 2; }
    char *json = nullptr;
    int jlen = 0;
    if (!a.read_json(&ar, &json, &jlen)) return report_err();
    double t0 = now_ms();
    PVal *msg = json_to_message(&ar, m, json, jlen, a.ignore_unknown);
    double t1 = now_ms();
    if (!msg) return report_err();
    Buf wire = Buf();
    wire_encode_message(&ar, &wire, msg);
    if (g_err->is_set) return report_err();
    int iters = a.iters > 0 ? a.iters : 1000;
    /* JSON -> message timing (fresh arena per iteration, like a real request) */
    double jm0 = now_ms();
    for (int i = 0; i < iters; i++) {
        PbArena jar = PbArena();
        PVal *jm = json_to_message(&jar, m, json, jlen, a.ignore_unknown);
        if (!jm) { jar.drop(); return report_err(); }
        jar.drop();
    }
    double jm1 = now_ms();
    /* message -> JSON timing */
    Buf jout = Buf();
    double mj0 = now_ms();
    for (int i = 0; i < iters; i++) {
        jout.n = 0;
        pval_to_json_buf(&jout, msg, 0, 0);
    }
    double mj1 = now_ms();
    size_t json_out_len = (size_t)jout.n;
    jout.drop();
    /* encode timing */
    double e0 = now_ms();
    for (int i = 0; i < iters; i++) {
        Buf tmp = Buf();
        wire_encode_message(&ar, &tmp, msg);
        tmp.drop();
    }
    double e1 = now_ms();
    /* decode timing (keep a separate arena so repeated decodes stay valid) */
    PbArena dar = PbArena();
    double d0 = now_ms();
    size_t decoded_bytes = 0;
    for (int i = 0; i < iters; i++) {
        PVal *d = wire_decode_message(&dar, m, (const uint8_t *)wire.p, (size_t)wire.n);
        if (!d) return report_err();
        decoded_bytes += wire_message_size(d);
    }
    double d1 = now_ms();
    double enc_us = (e1 - e0) * 1000.0 / (double)iters;
    double dec_us = (d1 - d0) * 1000.0 / (double)iters;
    double jm_us = (jm1 - jm0) * 1000.0 / (double)iters;
    double mj_us = (mj1 - mj0) * 1000.0 / (double)iters;
    printf("bench: schema=%s type=%s bytes=%d iters=%d json_bytes=%d json_out_bytes=%zu\n",
           a.schema_path, a.type_name, wire.n, iters, jlen, json_out_len);
    printf("json_to_tree_ms: %.4f\n", t1 - t0);
    printf("json_to_msg_us_per_op: %.4f\n", jm_us);
    printf("msg_to_json_us_per_op: %.4f\n", mj_us);
    printf("encode_us_per_op: %.4f\n", enc_us);
    printf("decode_us_per_op: %.4f\n", dec_us);
    printf("json_to_bin_us_per_op: %.4f\n", jm_us + enc_us);
    printf("bin_to_json_us_per_op: %.4f\n", dec_us + mj_us);
    printf("encode_ns_per_op: %.1f\n", enc_us * 1000.0);
    printf("decode_ns_per_op: %.1f\n", dec_us * 1000.0);
    printf("encode_mb_per_s: %.2f\n", wire.n > 0 ? (double)wire.n * (double)iters / ((e1 - e0) / 1000.0) / 1048576.0 : 0.0);
    printf("decode_mb_per_s: %.2f\n", wire.n > 0 ? (double)wire.n * (double)iters / ((d1 - d0) / 1000.0) / 1048576.0 : 0.0);
    printf("decoded_bytes_total: %zu\n", decoded_bytes);
    wire.drop();
    dar.drop();
    ar.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv) {
    if (argc < 2) {
        usage(stderr);
        return 2;
    }
    const char *cmd = argv[1];
    if (pb_streq(cmd, "--help") || pb_streq(cmd, "-h") || pb_streq(cmd, "help")) {
        usage(stdout);
        return 0;
    }
    if (pb_streq(cmd, "--version") || pb_streq(cmd, "-V")) {
        printf("cproto %s\n", CPROTO_VERSION);
        return 0;
    }
    if (pb_streq(cmd, "--selftest")) return selftest();
    int rc = 2;
    if (pb_streq(cmd, "compile")) rc = cmd_compile(argc - 2, argv + 2);
    else if (pb_streq(cmd, "descriptor")) rc = cmd_descriptor(argc - 2, argv + 2);
    else if (pb_streq(cmd, "inspect")) rc = cmd_inspect(argc - 2, argv + 2);
    else if (pb_streq(cmd, "encode")) rc = cmd_encode(argc - 2, argv + 2);
    else if (pb_streq(cmd, "decode")) rc = cmd_decode(argc - 2, argv + 2);
    else if (pb_streq(cmd, "json-to-bin")) rc = cmd_json_to_bin(argc - 2, argv + 2);
    else if (pb_streq(cmd, "bin-to-json")) rc = cmd_bin_to_json(argc - 2, argv + 2);
    else if (pb_streq(cmd, "varint")) rc = cmd_varint(argc - 2, argv + 2, 0);
    else if (pb_streq(cmd, "zigzag")) rc = cmd_varint(argc - 2, argv + 2, 1);
    else if (pb_streq(cmd, "bench")) rc = cmd_bench(argc - 2, argv + 2);
    else {
        fprintf(stderr, "%s: unknown command '%s' (try --help)\n", g_prog, cmd);
        return 2;
    }
    return rc;
}
