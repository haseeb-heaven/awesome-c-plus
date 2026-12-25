/* cpip — a fast, offline pip-like installer in C+ (subset).
 *
 * Reads real Python wheels (.whl = zip with <dist>-<ver>.dist-info/METADATA and
 * RECORD), verifies the SHA-256 hashes recorded in RECORD, extracts the files
 * into a target directory and maintains an installed manifest.
 *
 * Commands:
 *   cpip install <wheel-or-name> [--wheelhouse DIR] [--target DIR] [--force]
 *   cpip list [--target DIR] [--json]
 *   cpip uninstall <name> [--target DIR]
 *   cpip verify [--target DIR]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <errno.h>
#include "cplus/cplus.h"
#include "stdlib/arena.hp"
/* Vector element types are declared before the CTL include: the compiler
 * emits the vector<...> specialisations right after it. */
typedef struct {
    char name[512];
    uint16_t method;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint32_t local_off;
    size_t data_off;
    size_t cd_pos;
} ZipEntry;

typedef struct {
    char path[512];
    char sha_b64[128];
    int has_hash;
} RecordRow;

typedef struct {
    char path[512];
    uint8_t *data;
    size_t size;
    char sha_hex[65];
} StagedFile;

#include "stdlib/ctl/vector.hp"

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <io.h>
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#define rmdir _rmdir
#define remove _unlink
#define open _open
#define close _close
#define read _read
#define CPIP_MKDIR(p) _mkdir(p)
#define CPIP_SEP '\\'
#else
#include <dirent.h>
#include <unistd.h>
#define CPIP_MKDIR(p) mkdir(p, 0755)
#define CPIP_SEP '/'
#endif

#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & 0170000) == 0040000)
#endif

#define CPIP_VERSION "0.1.0"
#define CPIP_MANIFEST "cpip-manifest.json"

static const char *CPIP_USAGE =
    "cpip - offline wheel installer (pip subset) in C+\n"
    "\n"
    "Usage:\n"
    "  cpip install <wheel-file|name> [--wheelhouse DIR] [--target DIR] [--force]\n"
    "  cpip list [--target DIR] [--json]\n"
    "  cpip uninstall <name> [--target DIR]\n"
    "  cpip verify [--target DIR]\n"
    "  cpip --version | --help\n"
    "\n"
    "Defaults: --wheelhouse $CPIP_WHEELHOUSE or ./wheelhouse, --target $CPIP_TARGET or ./.cpip\n";

/* ------------------------------------------------------------------ */
/* Growable byte buffer                                                */
/* ------------------------------------------------------------------ */

/* Growable byte buffer backed by the C+ arena/datastack allocator: the bytes
 * come from a compiler-managed VM reservation (no malloc/free), growth is a
 * bump in place, and drop() unmaps the whole region deterministically. */
class Buf {
    stdlib_datastack stack;
    char *data;
    size_t len;
    size_t cap;
    int active;

    Buf() {
        error e = error();
        this->data = (char *)0;
        this->len = 0;
        this->cap = 0;
        this->active = 0;
        if (stdlib_datastack_init_vm(&this->stack, 64u * 1024u * 1024u, &e) == STDLIB_OK)
            this->active = 1;
    }

    void drop(void) {
        error e = error();
        if (this->active) stdlib_datastack_destroy(&this->stack, &e);
        this->active = 0;
        this->data = (char *)0;
        this->len = 0;
        this->cap = 0;
    }

    void reset(void) {
        this->len = 0;
        if (this->data != (char *)0) this->data[0] = 0;
    }

    int reserve(size_t extra) {
        size_t need = this->len + extra + 1u;
        if (need <= this->cap) return 0;
        size_t ncap = this->cap == 0u ? 256u : this->cap;
        while (ncap < need) ncap *= 2u;
        error e = error();
        size_t old_bytes = this->data == (char *)0 ? 0u : this->cap + 1u;
        void *next = stdlib_datastack_realloc(&this->stack, this->data, old_bytes, ncap + 1u, 16u, &e);
        if (next == (void *)0) return -1;
        this->data = (char *)next;
        this->cap = ncap;
        this->data[this->len] = 0;
        return 0;
    }

    void append_n(const char *p, size_t n) {
        if (this->reserve(n) != 0) abort();
        if (n > 0u) memcpy(this->data + this->len, p, n);
        this->len += n;
        this->data[this->len] = 0;
    }

    void append(const char *s) {
        this->append_n(s, strlen(s));
    }

    void append_ch(char c) {
        this->append_n(&c, 1u);
    }

    void printf(const char *fmt, ...) {
        char tmp[1024];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
        va_end(ap);
        if (n < 0) return;
        size_t len = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1u;
        this->append_n(tmp, len);
    }

    const char *cstr(void) {
        return this->data == (char *)0 ? "" : this->data;
    }

    uint8_t *bytes(void) {
        return (uint8_t *)this->data;
    }

    char *data_ptr(void) {
        return this->data;
    }

    size_t size(void) {
        return this->len;
    }

    size_t capacity(void) {
        return this->cap;
    }

    void set_len(size_t n) {
        this->len = n;
        if (this->data != (char *)0 && n <= this->cap) this->data[n] = 0;
    }
};

/* Free-function accessors: a class pointer stored in a plain struct cannot be
 * dereferenced with C+ member-call syntax, so inflate goes through these. */
static size_t buf_size(Buf *b) { return b->size(); }
static size_t buf_capacity(Buf *b) { return b->capacity(); }
static uint8_t *buf_bytes(Buf *b) { return b->bytes(); }
static int buf_reserve(Buf *b, size_t extra) { return b->reserve(extra); }
static void buf_set_len(Buf *b, size_t n) { b->set_len(n); }

static void buf_json_str(Buf *b, const char *s) {
    b->append_ch('"');
    for (const char *p = s; *p != 0; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"') b->append("\\\"");
        else if (c == '\\') b->append("\\\\");
        else if (c == '\n') b->append("\\n");
        else if (c == '\r') b->append("\\r");
        else if (c == '\t') b->append("\\t");
        else if (c < 0x20u) b->printf("\\u%04x", (unsigned)c);
        else b->append_ch((char)c);
    }
    b->append_ch('"');
}

/* ------------------------------------------------------------------ */
/* SHA-256                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t h[8];
    uint64_t total;
    uint8_t block[64];
    size_t blen;
} Sha256;

static const uint32_t SHA_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static uint32_t rotr32(uint32_t x, int n) {
    return (x >> n) | (x << (32 - n));
}

static void sha256_compress(Sha256 *s, const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3];
    uint32_t e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + SHA_K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha256_init(Sha256 *s) {
    s->h[0] = 0x6a09e667u; s->h[1] = 0xbb67ae85u; s->h[2] = 0x3c6ef372u; s->h[3] = 0xa54ff53au;
    s->h[4] = 0x510e527fu; s->h[5] = 0x9b05688cu; s->h[6] = 0x1f83d9abu; s->h[7] = 0x5be0cd19u;
    s->total = 0;
    s->blen = 0;
}

static void sha256_update(Sha256 *s, const uint8_t *data, size_t len) {
    s->total += (uint64_t)len;
    if (s->blen > 0) {
        size_t take = 64u - s->blen;
        if (take > len) take = len;
        memcpy(s->block + s->blen, data, take);
        s->blen += take;
        data += take;
        len -= take;
        if (s->blen == 64u) {
            sha256_compress(s, s->block);
            s->blen = 0;
        }
    }
    while (len >= 64u) {
        sha256_compress(s, data);
        data += 64;
        len -= 64u;
    }
    if (len > 0u) {
        memcpy(s->block, data, len);
        s->blen = len;
    }
}

static void sha256_final(Sha256 *s, uint8_t out[32]) {
    uint64_t bits = s->total * 8u;
    uint8_t pad = 0x80u;
    sha256_update(s, &pad, 1u);
    uint8_t zero = 0;
    while (s->blen != 56u) sha256_update(s, &zero, 1u);
    uint8_t lenb[8];
    for (int i = 0; i < 8; i++) lenb[i] = (uint8_t)(bits >> (56 - i * 8));
    sha256_update(s, lenb, 8u);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(s->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(s->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(s->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(s->h[i]);
    }
}

static void sha256_hex(const uint8_t *data, size_t len, char out[65]) {
    static const char *hex = "0123456789abcdef";
    Sha256 s;
    sha256_init(&s);
    sha256_update(&s, data, len);
    uint8_t d[32];
    sha256_final(&s, d);
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hex[(d[i] >> 4) & 15];
        out[i * 2 + 1] = hex[d[i] & 15];
    }
    out[64] = 0;
}

/* ------------------------------------------------------------------ */
/* Base64 (urlsafe, unpadded — wheel RECORD digest format)             */
/* ------------------------------------------------------------------ */

static int b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-' || c == '+') return 62;
    if (c == '_' || c == '/') return 63;
    return -1;
}

static int b64_decode(const char *s, uint8_t *out, size_t outcap) {
    uint32_t acc = 0;
    int nbits = 0;
    size_t n = 0;
    for (const char *p = s; *p != 0; p++) {
        if (*p == '=') break;
        int v = b64_val(*p);
        if (v < 0) return -1;
        acc = (acc << 6) | (uint32_t)v;
        nbits += 6;
        if (nbits >= 8) {
            nbits -= 8;
            if (n >= outcap) return -1;
            out[n++] = (uint8_t)((acc >> nbits) & 0xFFu);
        }
    }
    return (int)n;
}

/* ------------------------------------------------------------------ */
/* DEFLATE inflater (RFC 1951)                                         */
/* ------------------------------------------------------------------ */

#define INFL_MAXBITS 15
#define INFL_FASTBITS 9
#define INFL_FASTSIZE (1 << INFL_FASTBITS)

typedef struct {
    uint16_t count[16];
    uint16_t symbol[320];
    uint16_t fast[INFL_FASTSIZE];
} Huff;

typedef struct {
    const uint8_t *in;
    size_t inlen;
    size_t inpos;
    uint64_t bitbuf;
    int bitcnt;
    Buf *buf;
    int err;
    const char *msg;
} Infl;

static void infl_refill(Infl *z) {
    while (z->bitcnt <= 56 && z->inpos < z->inlen) {
        z->bitbuf |= (uint64_t)z->in[z->inpos++] << z->bitcnt;
        z->bitcnt += 8;
    }
}

static int infl_bits(Infl *z, int n) {
    if (n == 0) return 0;
    if (z->bitcnt < n) infl_refill(z);
    if (z->bitcnt < n) {
        z->err = 1;
        z->msg = "unexpected end of deflate stream";
        return 0;
    }
    int v = (int)(z->bitbuf & ((1u << n) - 1u));
    z->bitbuf >>= n;
    z->bitcnt -= n;
    return v;
}

static int infl_grow(Infl *z, size_t extra) {
    size_t need = buf_size(z->buf) + extra;
    if (need <= buf_capacity(z->buf)) return 0;
    if (buf_reserve(z->buf, extra) != 0) {
        z->err = 1;
        z->msg = "out of memory";
        return -1;
    }
    return 0;
}

static uint16_t bit_reverse(uint16_t v, int len) {
    uint16_t r = 0;
    for (int i = 0; i < len; i++) {
        r = (uint16_t)((r << 1) | (v & 1u));
        v >>= 1;
    }
    return r;
}

static int huff_build(Huff *h, const uint8_t *lens, int n) {
    for (int i = 0; i <= INFL_MAXBITS; i++) h->count[i] = 0;
    for (int i = 0; i < n; i++) {
        if (lens[i] > INFL_MAXBITS) return -1;
        h->count[lens[i]]++;
    }
    h->count[0] = 0;
    uint16_t offs[16];
    offs[0] = 0;
    offs[1] = 0;
    for (int len = 1; len < INFL_MAXBITS; len++) offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
    for (int i = 0; i < n; i++) {
        if (lens[i] != 0) {
            if (offs[lens[i]] >= 320) return -1;
            h->symbol[offs[lens[i]]++] = (uint16_t)i;
        }
    }
    for (int i = 0; i < INFL_FASTSIZE; i++) h->fast[i] = 0;
    uint32_t code = 0;
    uint16_t next_code[16];
    for (int bits = 1; bits <= INFL_MAXBITS; bits++) {
        code = (code + h->count[bits - 1]) << 1;
        next_code[bits] = (uint16_t)code;
    }
    int idx_sym = 0;
    for (int sym = 0; sym < n; sym++) {
        int len = lens[sym];
        if (len == 0) continue;
        uint16_t c = next_code[len]++;
        idx_sym++;
        if (len <= INFL_FASTBITS) {
            uint16_t rev = bit_reverse(c, len);
            uint16_t entry = (uint16_t)((sym << 4) | len);
            int step = 1 << len;
            for (int j = (int)rev; j < INFL_FASTSIZE; j += step) h->fast[j] = entry;
        }
    }
    (void)idx_sym;
    return 0;
}

static int huff_decode(Infl *z, const Huff *h) {
    if (z->bitcnt < INFL_FASTBITS) infl_refill(z);
    uint16_t e = h->fast[z->bitbuf & (INFL_FASTSIZE - 1u)];
    if (e != 0) {
        int len = e & 15;
        if (len <= z->bitcnt) {
            z->bitbuf >>= len;
            z->bitcnt -= len;
            return (int)(e >> 4);
        }
    }
    if (z->bitcnt < INFL_FASTBITS && z->inpos >= z->inlen) {
        /* near end of stream: slow path handles short codes and errors */
    }
    int code = 0;
    int first = 0;
    int index = 0;
    for (int len = 1; len <= INFL_MAXBITS; len++) {
        if (z->bitcnt < 1) infl_refill(z);
        if (z->bitcnt < 1) {
            z->err = 1;
            z->msg = "unexpected end of deflate stream";
            return -1;
        }
        int b = (int)(z->bitbuf & 1u);
        z->bitbuf >>= 1;
        z->bitcnt -= 1;
        code = (code << 1) | b;
        /* canonical codes are read MSB-first */
        int count = h->count[len];
        if (code - first < count) {
            int idx = index + (code - first);
            if (idx < 0 || idx >= 320) {
                z->err = 1;
                z->msg = "invalid huffman symbol";
                return -1;
            }
            return h->symbol[idx];
        }
        index += count;
        first += count;
        first <<= 1;
    }
    z->err = 1;
    z->msg = "invalid huffman code";
    return -1;
}

static const uint16_t INFL_LEN_BASE[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const uint8_t INFL_LEN_EXTRA[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const uint16_t INFL_DIST_BASE[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
static const uint8_t INFL_DIST_EXTRA[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

static int infl_codes(Infl *z, const Huff *lit, const Huff *dist) {
    for (;;) {
        size_t outlen = buf_size(z->buf);
        int sym = huff_decode(z, lit);
        if (z->err) return -1;
        if (sym < 256) {
            if (outlen + 1u > buf_capacity(z->buf)) {
                if (infl_grow(z, 1024u) != 0) return -1;
            }
            uint8_t *o = buf_bytes(z->buf);
            o[outlen] = (uint8_t)sym;
            buf_set_len(z->buf, outlen + 1u);
        } else if (sym == 256) {
            return 0;
        } else {
            int li = sym - 257;
            if (li < 0 || li >= 29) {
                z->err = 1;
                z->msg = "invalid length symbol";
                return -1;
            }
            int length = (int)INFL_LEN_BASE[li] + infl_bits(z, INFL_LEN_EXTRA[li]);
            if (z->err) return -1;
            int dsym = huff_decode(z, dist);
            if (z->err) return -1;
            if (dsym < 0 || dsym >= 30) {
                z->err = 1;
                z->msg = "invalid distance symbol";
                return -1;
            }
            int distance = (int)INFL_DIST_BASE[dsym] + infl_bits(z, INFL_DIST_EXTRA[dsym]);
            if (z->err) return -1;
            if (distance <= 0 || (size_t)distance > outlen) {
                z->err = 1;
                z->msg = "distance too far back";
                return -1;
            }
            if (outlen + (size_t)length > buf_capacity(z->buf)) {
                if (infl_grow(z, (size_t)length) != 0) return -1;
            }
            uint8_t *dst = buf_bytes(z->buf) + outlen;
            if (distance == 1) {
                uint8_t b = dst[-1];
                memset(dst, b, (size_t)length);
            } else if (distance >= length) {
                memcpy(dst, dst - distance, (size_t)length);
            } else {
                for (int i = 0; i < length; i++) dst[i] = dst[i - distance];
            }
            buf_set_len(z->buf, outlen + (size_t)length);
        }
    }
}

static int infl_stored(Infl *z) {
    z->bitbuf = 0;
    z->bitcnt = 0;
    if (z->inpos + 4u > z->inlen) {
        z->err = 1;
        z->msg = "truncated stored block";
        return -1;
    }
    unsigned len = (unsigned)z->in[z->inpos] | ((unsigned)z->in[z->inpos + 1] << 8);
    unsigned nlen = (unsigned)z->in[z->inpos + 2] | ((unsigned)z->in[z->inpos + 3] << 8);
    z->inpos += 4u;
    if (((~len) & 0xFFFFu) != nlen) {
        z->err = 1;
        z->msg = "stored block length mismatch";
        return -1;
    }
    if (z->inpos + len > z->inlen) {
        z->err = 1;
        z->msg = "truncated stored block data";
        return -1;
    }
    if (infl_grow(z, len) != 0) return -1;
    size_t outlen = buf_size(z->buf);
    memcpy(buf_bytes(z->buf) + outlen, z->in + z->inpos, len);
    buf_set_len(z->buf, outlen + len);
    z->inpos += len;
    return 0;
}

static int infl_fixed(Infl *z, Huff *lit, Huff *dist) {
    uint8_t ll[288];
    for (int i = 0; i < 144; i++) ll[i] = 8;
    for (int i = 144; i < 256; i++) ll[i] = 9;
    for (int i = 256; i < 280; i++) ll[i] = 7;
    for (int i = 280; i < 288; i++) ll[i] = 8;
    uint8_t dl[32];
    for (int i = 0; i < 32; i++) dl[i] = 5;
    if (huff_build(lit, ll, 288) != 0 || huff_build(dist, dl, 32) != 0) {
        z->err = 1;
        z->msg = "bad fixed huffman table";
        return -1;
    }
    return infl_codes(z, lit, dist);
}

static int infl_dynamic(Infl *z, Huff *lit, Huff *dist) {
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    int nlit = infl_bits(z, 5) + 257;
    int ndist = infl_bits(z, 5) + 1;
    int nclen = infl_bits(z, 4) + 4;
    if (z->err) return -1;
    if (nlit > 286 || ndist > 30) {
        z->err = 1;
        z->msg = "bad dynamic table sizes";
        return -1;
    }
    uint8_t cl[19];
    for (int i = 0; i < 19; i++) cl[i] = 0;
    for (int i = 0; i < nclen; i++) cl[order[i]] = (uint8_t)infl_bits(z, 3);
    if (z->err) return -1;
    Huff clh;
    if (huff_build(&clh, cl, 19) != 0) {
        z->err = 1;
        z->msg = "bad code-length table";
        return -1;
    }
    uint8_t lens[320];
    int total = nlit + ndist;
    int i = 0;
    while (i < total) {
        int sym = huff_decode(z, &clh);
        if (z->err) return -1;
        if (sym < 16) {
            lens[i++] = (uint8_t)sym;
        } else {
            uint8_t val = 0;
            int rep = 0;
            if (sym == 16) {
                if (i == 0) {
                    z->err = 1;
                    z->msg = "repeat with no previous length";
                    return -1;
                }
                val = lens[i - 1];
                rep = 3 + infl_bits(z, 2);
            } else if (sym == 17) {
                val = 0;
                rep = 3 + infl_bits(z, 3);
            } else {
                val = 0;
                rep = 11 + infl_bits(z, 7);
            }
            if (z->err) return -1;
            if (i + rep > total) {
                z->err = 1;
                z->msg = "code length repeat overflow";
                return -1;
            }
            while (rep-- > 0) lens[i++] = val;
        }
    }
    if (lens[256] == 0) {
        z->err = 1;
        z->msg = "missing end-of-block code";
        return -1;
    }
    if (huff_build(lit, lens, nlit) != 0 || huff_build(dist, lens + nlit, ndist) != 0) {
        z->err = 1;
        z->msg = "bad dynamic huffman table";
        return -1;
    }
    return infl_codes(z, lit, dist);
}

/* Inflate a raw DEFLATE stream into `out` (reset first). Returns 0 on success. */
static int inflate_raw(const uint8_t *src, size_t srclen, Buf *out, const char **errmsg) {
    Infl z;
    z.in = src;
    z.inlen = srclen;
    z.inpos = 0;
    z.bitbuf = 0;
    z.bitcnt = 0;
    z.buf = out;
    z.err = 0;
    z.msg = "";
    out->reset();
    Huff lit;
    Huff dist;
    for (;;) {
        int bfinal = infl_bits(&z, 1);
        int btype = infl_bits(&z, 2);
        if (z.err) break;
        if (btype == 0) {
            if (infl_stored(&z) != 0) break;
        } else if (btype == 1) {
            if (infl_fixed(&z, &lit, &dist) != 0) break;
        } else if (btype == 2) {
            if (infl_dynamic(&z, &lit, &dist) != 0) break;
        } else {
            z.err = 1;
            z.msg = "invalid block type";
            break;
        }
        if (bfinal) break;
    }
    if (z.err) {
        out->reset();
        *errmsg = z.msg;
        return -1;
    }
    *errmsg = "";
    return 0;
}

static int read_file(const char *path, Buf *out);

/* ------------------------------------------------------------------ */
/* ZIP reader                                                          */
/* ------------------------------------------------------------------ */

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)((unsigned)p[0] | ((unsigned)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* An open archive: the file bytes live in the arena-backed Buf and the central
 * directory is a `vector<ZipEntry, arena>`. drop() releases both. */
class Zip {
    Buf data;
    vector<ZipEntry, arena> entries;
    size_t cd_off;
    size_t cd_end;
    int count;

    Zip() {
        this->data = Buf();
        this->cd_off = 0;
        this->cd_end = 0;
        this->count = 0;
    }

    void drop(void) {
        this->entries.drop();
        this->data.drop();
        this->cd_off = 0;
        this->cd_end = 0;
        this->count = 0;
    }
};

static int zip_open(Zip *z, const char *path, const char **err) {
    z->cd_off = 0;
    z->cd_end = 0;
    z->count = 0;
    *err = "";
    z->data.reset();
    if (read_file(path, &z->data) != 0) {
        *err = "cannot read file";
        return -1;
    }
    size_t sz = z->data.size();
    if (sz < 22u) {
        *err = "not a zip archive (too small)";
        return -1;
    }
    const uint8_t *data = z->data.bytes();
    /* find end-of-central-directory record */
    size_t scan_from = sz > 65557u ? sz - 65557u : 0u;
    size_t eocd = 0;
    int found = 0;
    for (size_t i = sz - 22u + 1u; i > scan_from; i--) {
        size_t pos = i - 1u;
        if (rd32(data + pos) == 0x06054b50u) {
            eocd = pos;
            found = 1;
            break;
        }
    }
    if (!found) {
        z->data.reset();
        *err = "not a zip archive (no end-of-central-directory)";
        return -1;
    }
    int entries = (int)rd16(data + eocd + 10);
    size_t cd_size = rd32(data + eocd + 12);
    size_t cd_off = rd32(data + eocd + 16);
    if (cd_off + cd_size > sz) {
        z->data.reset();
        *err = "corrupt central directory";
        return -1;
    }
    z->cd_off = cd_off;
    z->cd_end = cd_off + cd_size;
    /* parse the central directory once into the entry vector */
    z->entries.clear();
    size_t p = cd_off;
    for (int i = 0; i < entries; i++) {
        if (p + 46u > z->cd_end || rd32(data + p) != 0x02014b50u) {
            z->entries.clear();
            z->data.reset();
            *err = "corrupt central directory entry";
            return -1;
        }
        ZipEntry e;
        memset(&e, 0, sizeof(e));
        e.method = rd16(data + p + 10);
        e.comp_size = rd32(data + p + 20);
        e.uncomp_size = rd32(data + p + 24);
        size_t nlen = rd16(data + p + 28);
        size_t elen = rd16(data + p + 30);
        size_t clen = rd16(data + p + 32);
        e.local_off = rd32(data + p + 42);
        e.cd_pos = p;
        size_t ncopy = nlen < sizeof(e.name) - 1 ? nlen : sizeof(e.name) - 1;
        if (p + 46u + ncopy > sz) {
            z->entries.clear();
            z->data.reset();
            *err = "entry name out of bounds";
            return -1;
        }
        memcpy(e.name, data + p + 46u, ncopy);
        e.name[ncopy] = 0;
        size_t lo = e.local_off;
        if (lo + 30u > sz || rd32(data + lo) != 0x04034b50u) {
            z->entries.clear();
            z->data.reset();
            *err = "bad local file header";
            return -1;
        }
        size_t lnlen = rd16(data + lo + 26);
        size_t lelen = rd16(data + lo + 28);
        e.data_off = lo + 30u + lnlen + lelen;
        if (e.data_off + e.comp_size > sz) {
            z->entries.clear();
            z->data.reset();
            *err = "entry data out of bounds";
            return -1;
        }
        z->entries.push(e);
        p += 46u + nlen + elen + clen;
    }
    z->count = (int)z->entries.length();
    return 0;
}

static void zip_close(Zip *z) {
    z->drop();
}

static int zip_entry(Zip *z, int idx, ZipEntry *e, const char **err) {
    *err = "";
    if (idx < 0 || idx >= z->count) {
        *err = "entry index out of range";
        return -1;
    }
    *e = z->entries.at((size_t)idx);
    return 0;
}

static int zip_extract(Zip *z, const ZipEntry *e, Buf *out, const char **err) {
    *err = "";
    out->reset();
    if (e->method == 0) {
        if (e->comp_size > 0) out->append_n((const char *)(z->data.bytes() + e->data_off), e->comp_size);
        return 0;
    }
    if (e->method == 8) {
        return inflate_raw(z->data.bytes() + e->data_off, e->comp_size, out, err);
    }
    *err = "unsupported zip compression method (only stored and deflate)";
    return -1;
}

/* ------------------------------------------------------------------ */
/* Minimal JSON tree (used for the installed manifest)                 */
/* ------------------------------------------------------------------ */

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;

typedef struct JVal {
    JType type;
    double num;
    int bval;
    char *str;
    struct JVal **items;
    char **keys;
    int count;
    int cap;
} JVal;

/* JSON document arena: every node, key, string and child array is bump
 * allocated from one arena owned by this class, so drop() releases the whole
 * tree with no per-node free. */
class JDoc {
    stdlib_arena arena;
    Buf scratch;
    int active;

    JDoc() {
        error e = error();
        this->scratch = Buf();
        this->active = 0;
        if (stdlib_arena_init(&this->arena, 8u * 1024u * 1024u, &e) == STDLIB_OK)
            this->active = 1;
    }

    void drop(void) {
        error e = error();
        if (this->active) stdlib_arena_destroy(&this->arena, &e);
        this->active = 0;
        this->scratch.drop();
    }

    void *alloc(size_t n) {
        error e = error();
        if (!this->active) abort();
        void *p = stdlib_arena_alloc(&this->arena, n, 16u, &e);
        if (p == (void *)0) abort();
        return p;
    }

    void *grow(void *ptr, size_t old_size, size_t new_size) {
        void *p = this->alloc(new_size);
        if (ptr != (void *)0 && old_size > 0u) memcpy(p, ptr, old_size);
        return p;
    }

    JVal *new_val(JType t) {
        JVal *v = (JVal *)this->alloc(sizeof(JVal));
        memset(v, 0, sizeof(JVal));
        v->type = t;
        return v;
    }

    char *dup(const char *s, size_t n) {
        char *r = (char *)this->alloc(n + 2u);
        if (s != (const char *)0 && n > 0u) memcpy(r, s, n);
        r[n] = 0;
        return r;
    }

    char *dup_str(const char *s) {
        return this->dup(s, strlen(s));
    }
};

static void jpush(JDoc *d, JVal *v, CPLUS_NULLABLE char *key, JVal *item) {
    if (v->count == v->cap) {
        int ncap = v->cap == 0 ? 8 : v->cap * 2;
        v->items = (JVal **)d->grow(v->items, (size_t)v->cap * sizeof(JVal *),
                                    (size_t)ncap * sizeof(JVal *));
        if (v->type == J_OBJ)
            v->keys = (char **)d->grow(v->keys, (size_t)v->cap * sizeof(char *),
                                       (size_t)ncap * sizeof(char *));
        v->cap = ncap;
    }
    v->items[v->count] = item;
    if (v->type == J_OBJ) v->keys[v->count] = key;
    v->count++;
}

static void jskip_ws(const char **p) {
    while (**p == ' ' || **p == '\n' || **p == '\r' || **p == '\t') (*p)++;
}

static CPLUS_NULLABLE JVal *jparse(JDoc *d, const char **p);

static CPLUS_NULLABLE char *jparse_string(JDoc *d, const char **p) {
    if (**p != '"') return (char *)0;
    (*p)++;
    d->scratch.reset();
    while (**p != 0 && **p != '"') {
        char c = **p;
        if (c == '\\') {
            (*p)++;
            char e = **p;
            if (e == 0) break;
            if (e == 'n') d->scratch.append_ch('\n');
            else if (e == 't') d->scratch.append_ch('\t');
            else if (e == 'r') d->scratch.append_ch('\r');
            else if (e == 'u') {
                unsigned val = 0;
                for (int i = 0; i < 4; i++) {
                    (*p)++;
                    char h = **p;
                    int dig = 0;
                    if (h >= '0' && h <= '9') dig = h - '0';
                    else if (h >= 'a' && h <= 'f') dig = h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') dig = h - 'A' + 10;
                    val = val * 16u + (unsigned)dig;
                }
                if (val < 0x80u) d->scratch.append_ch((char)val);
                else d->scratch.append_ch('?');
            } else d->scratch.append_ch(e);
        } else {
            d->scratch.append_ch(c);
        }
        (*p)++;
    }
    if (**p == '"') (*p)++;
    return d->dup(d->scratch.cstr(), d->scratch.size());
}

static CPLUS_NULLABLE JVal *jparse(JDoc *d, const char **p) {
    jskip_ws(p);
    char c = **p;
    if (c == '"') {
        JVal *v = d->new_val(J_STR);
        v->str = jparse_string(d, p);
        return v;
    }
    if (c == '{') {
        (*p)++;
        JVal *v = d->new_val(J_OBJ);
        jskip_ws(p);
        if (**p == '}') { (*p)++; return v; }
        for (;;) {
            jskip_ws(p);
            char *key = jparse_string(d, p);
            if (key == (char *)0) return (JVal *)0;
            jskip_ws(p);
            if (**p != ':') return (JVal *)0;
            (*p)++;
            JVal *item = jparse(d, p);
            if (item == (JVal *)0) return (JVal *)0;
            jpush(d, v, key, item);
            jskip_ws(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == '}') { (*p)++; return v; }
            return (JVal *)0;
        }
    }
    if (c == '[') {
        (*p)++;
        JVal *v = d->new_val(J_ARR);
        jskip_ws(p);
        if (**p == ']') { (*p)++; return v; }
        for (;;) {
            JVal *item = jparse(d, p);
            if (item == (JVal *)0) return (JVal *)0;
            jpush(d, v, (char *)0, item);
            jskip_ws(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == ']') { (*p)++; return v; }
            return (JVal *)0;
        }
    }
    if (strncmp(*p, "true", 4) == 0) { (*p) += 4; JVal *v = d->new_val(J_BOOL); v->bval = 1; return v; }
    if (strncmp(*p, "false", 5) == 0) { (*p) += 5; JVal *v = d->new_val(J_BOOL); v->bval = 0; return v; }
    if (strncmp(*p, "null", 4) == 0) { (*p) += 4; return d->new_val(J_NULL); }
    char *end = nullptr;
    double dv = strtod(*p, &end);
    if (end == *p) return (JVal *)0;
    *p = end;
    JVal *v = d->new_val(J_NUM);
    v->num = dv;
    return v;
}

static CPLUS_NULLABLE JVal *jget(JVal *obj, const char *key) {
    if (obj == (JVal *)0 || obj->type != J_OBJ) return (JVal *)0;
    for (int i = 0; i < obj->count; i++)
        if (strcmp(obj->keys[i], key) == 0) return obj->items[i];
    return (JVal *)0;
}

static int jset(JDoc *d, JVal *obj, const char *key, JVal *val) {
    if (obj == (JVal *)0 || obj->type != J_OBJ) return -1;
    for (int i = 0; i < obj->count; i++) {
        if (strcmp(obj->keys[i], key) == 0) {
            obj->items[i] = val;
            return 0;
        }
    }
    jpush(d, obj, d->dup_str(key), val);
    return 0;
}

static int jdel(JVal *obj, const char *key) {
    if (obj == (JVal *)0 || obj->type != J_OBJ) return -1;
    for (int i = 0; i < obj->count; i++) {
        if (strcmp(obj->keys[i], key) == 0) {
            for (int k = i; k + 1 < obj->count; k++) {
                obj->items[k] = obj->items[k + 1];
                obj->keys[k] = obj->keys[k + 1];
            }
            obj->count--;
            return 0;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Filesystem helpers                                                  */
/* ------------------------------------------------------------------ */

static int mkdir_p(const char *path) {
    char tmp[2048];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof(tmp)) return -1;
    memcpy(tmp, path, n + 1u);
    for (size_t i = 1; i < n; i++) {
        if (tmp[i] == '/') {
            tmp[i] = 0;
            if (CPIP_MKDIR(tmp) != 0 && errno != EEXIST) return -1;
            tmp[i] = '/';
        }
    }
    if (CPIP_MKDIR(tmp) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int path_is_dir(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISDIR(st.st_mode) ? 1 : 0;
}

static int path_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 ? 1 : 0;
}

static int path_join(char *out, size_t cap, const char *a, const char *b) {
    size_t la = strlen(a);
    int need_sep = la > 0 && a[la - 1] != '/';
    int n = snprintf(out, cap, "%s%s%s", a, need_sep ? "/" : "", b);
    if (n < 0 || (size_t)n >= cap) return -1;
    return 0;
}

static int write_file(const char *path, const uint8_t *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (f == (FILE *)0) return -1;
    size_t w = len > 0 ? fwrite(data, 1, len, f) : 0;
    int rc = fclose(f);
    if (w != len) return -1;
    if (rc != 0) return -1;
    return 0;
}

static int read_file(const char *path, Buf *out) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 0) {
        close(fd);
        return -1;
    }
    size_t sz = (size_t)st.st_size;
    out->reset();
    if (out->reserve(sz + 1u) != 0) {
        close(fd);
        return -1;
    }
    char *buf = out->data_ptr();
    size_t off = 0;
    while (off < sz) {
        long n = read(fd, buf + off, sz - off);
        if (n <= 0) break;
        off += (size_t)n;
    }
    close(fd);
    if (off != sz) {
        out->reset();
        return -1;
    }
    buf[sz] = 0;
    out->set_len(sz);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Manifest                                                            */
/* ------------------------------------------------------------------ */

static int manifest_path(char *out, size_t cap, const char *target) {
    return path_join(out, cap, target, CPIP_MANIFEST);
}

/* Load the manifest; an absent/invalid manifest yields an empty object.
 * All nodes live in the JDoc arena. */
static JVal *manifest_load(JDoc *doc, const char *target) {
    char path[2048];
    JVal *root = doc->new_val(J_OBJ);
    if (manifest_path(path, sizeof(path), target) != 0) return root;
    Buf raw = Buf();
    if (read_file(path, &raw) != 0) {
        raw.drop();
        return root;
    }
    const char *p = raw.cstr();
    JVal *parsed = jparse(doc, &p);
    raw.drop();
    if (parsed != (JVal *)0 && parsed->type == J_OBJ) {
        JVal *pkgs = jget(parsed, "packages");
        if (pkgs != (JVal *)0 && pkgs->type == J_OBJ) return parsed;
    }
    return root;
}

static void json_emit(CPLUS_NULLABLE JVal *v, Buf *b) {
    if (v == (JVal *)0 || v->type == J_NULL) {
        b->append("null");
    } else if (v->type == J_BOOL) {
        b->append(v->bval ? "true" : "false");
    } else if (v->type == J_NUM) {
        double d = v->num;
        if (d == (double)(long long)d) b->printf("%lld", (long long)d);
        else b->printf("%.6f", d);
    } else if (v->type == J_STR) {
        buf_json_str(b, v->str == (char *)0 ? "" : v->str);
    } else if (v->type == J_ARR) {
        b->append_ch('[');
        for (int i = 0; i < v->count; i++) {
            if (i > 0) b->append(", ");
            json_emit(v->items[i], b);
        }
        b->append_ch(']');
    } else {
        b->append_ch('{');
        for (int i = 0; i < v->count; i++) {
            if (i > 0) b->append(", ");
            buf_json_str(b, v->keys[i]);
            b->append(": ");
            json_emit(v->items[i], b);
        }
        b->append_ch('}');
    }
}

static int manifest_save(const char *target, JVal *root) {
    char path[2048];
    if (manifest_path(path, sizeof(path), target) != 0) return -1;
    Buf b = Buf();
    b.append("{\n  \"schema\": 1,\n  \"packages\": {\n");
    JVal *pkgs = jget(root, "packages");
    int first = 1;
    if (pkgs != (JVal *)0) {
        for (int i = 0; i < pkgs->count; i++) {
            if (!first) b.append(",\n");
            first = 0;
            b.append("    ");
            buf_json_str(&b, pkgs->keys[i]);
            b.append(": ");
            json_emit(pkgs->items[i], &b);
        }
    }
    if (!first) b.append("\n");
    b.append("  }\n}\n");
    int rc = write_file(path, (const uint8_t *)b.cstr(), b.size());
    b.drop();
    return rc;
}

/* ------------------------------------------------------------------ */
/* Wheel helpers                                                       */
/* ------------------------------------------------------------------ */

/* Normalize a distribution name for comparison: lowercase, '-' -> '_'. */
static void norm_name(const char *in, char *out, size_t cap) {
    size_t n = strlen(in);
    if (n >= cap) n = cap - 1;
    for (size_t i = 0; i < n; i++) {
        char c = in[i];
        if (c == '-') c = '_';
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        out[i] = c;
    }
    out[n] = 0;
}

/* Parse a wheel basename into distribution and version. */
static int wheel_parse_name(const char *filename, char *name, size_t ncap, char *ver, size_t vcap) {
    const char *base = strrchr(filename, '/');
    base = base == (const char *)0 ? filename : base + 1;
    const char *d1 = strchr(base, '-');
    if (d1 == (const char *)0) return -1;
    const char *d2 = strchr(d1 + 1, '-');
    if (d2 == (const char *)0) return -1;
    size_t nl = (size_t)(d1 - base);
    if (nl == 0 || nl >= ncap) return -1;
    memcpy(name, base, nl);
    name[nl] = 0;
    size_t vl = (size_t)(d2 - (d1 + 1));
    if (vl == 0 || vl >= vcap) return -1;
    memcpy(ver, d1 + 1, vl);
    ver[vl] = 0;
    return 0;
}

static int version_cmp(const char *a, const char *b) {
    const char *pa = a, *pb = b;
    while (*pa != 0 && *pb != 0) {
        if (*pa >= '0' && *pa <= '9' && *pb >= '0' && *pb <= '9') {
            long na = 0, nb = 0;
            while (*pa >= '0' && *pa <= '9') { na = na * 10 + (*pa - '0'); pa++; }
            while (*pb >= '0' && *pb <= '9') { nb = nb * 10 + (*pb - '0'); pb++; }
            if (na != nb) return na < nb ? -1 : 1;
        } else if (*pa >= '0' && *pa <= '9') {
            return 1;
        } else if (*pb >= '0' && *pb <= '9') {
            return -1;
        } else if (*pa != *pb) {
            return *pa < *pb ? -1 : 1;
        } else {
            pa++;
            pb++;
        }
        if (*pa == '.' || *pa == '-' || *pa == '_') pa++;
        if (*pb == '.' || *pb == '-' || *pb == '_') pb++;
    }
    if (*pa != 0) return 1;
    if (*pb != 0) return -1;
    return 0;
}

/* Find the best matching wheel for `req` inside `wheelhouse`.
 * Returns 1 when found (writes path into out), 0 when not found, -1 on error. */
static int wheel_find(const char *wheelhouse, const char *req, char *out, size_t cap) {
    struct stat st;
    if (stat(req, &st) == 0 && !S_ISDIR(st.st_mode)) {
        size_t n = strlen(req);
        if (n < cap) { memcpy(out, req, n + 1u); return 1; }
        return -1;
    }
    char req_norm[256];
    norm_name(req, req_norm, sizeof(req_norm));

    char best_path[2048];
    char best_ver[128];
    best_path[0] = 0;
    best_ver[0] = 0;
    int found = 0;

#ifdef _WIN32
    char pat[2048];
    snprintf(pat, sizeof(pat), "%s\\*.whl", wheelhouse);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        const char *fname = fd.cFileName;
#else
    DIR *d = opendir(wheelhouse);
    if (d == (DIR *)0) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != (struct dirent *)0) {
        const char *fname = de->d_name;
#endif
        size_t fl = strlen(fname);
        if (fl > 4 && strcmp(fname + fl - 4, ".whl") == 0) {
            char wname[256], wver[128];
            if (wheel_parse_name(fname, wname, sizeof(wname), wver, sizeof(wver)) == 0) {
                char wnorm[256];
                norm_name(wname, wnorm, sizeof(wnorm));
                if (strcmp(wnorm, req_norm) == 0) {
                    if (found == 0 || version_cmp(wver, best_ver) > 0) {
                        char cand[2048];
                        if (path_join(cand, sizeof(cand), wheelhouse, fname) == 0) {
                            strcpy(best_path, cand);
                            strcpy(best_ver, wver);
                            found = 1;
                        }
                    }
                }
            }
        }
#ifdef _WIN32
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    }
    closedir(d);
#endif
    if (!found) return 0;
    size_t n = strlen(best_path);
    if (n >= cap) return -1;
    memcpy(out, best_path, n + 1u);
    return 1;
}

/* Read a METADATA field (case-insensitive key) into out. */
static int metadata_field(const uint8_t *meta, size_t len, const char *key, char *out, size_t cap) {
    size_t klen = strlen(key);
    size_t i = 0;
    while (i < len) {
        size_t start = i;
        while (i < len && meta[i] != '\n') i++;
        size_t end = i;
        if (i < len) i++;
        if (end == start) break; /* end of headers */
        if (end - start > klen && strncasecmp((const char *)meta + start, key, klen) == 0 &&
            meta[start + klen] == ':') {
            size_t vstart = start + klen + 1;
            while (vstart < end && (meta[vstart] == ' ' || meta[vstart] == '\t')) vstart++;
            size_t vlen = end - vstart;
            if (vlen >= cap) vlen = cap - 1;
            memcpy(out, meta + vstart, vlen);
            out[vlen] = 0;
            return 0;
        }
    }
    return -1;
}

/* Parse a RECORD line into path / hash / size. Returns 0 on success. */
static int record_parse_line(const char *line, size_t len, char *path, size_t pcap,
                             char *hash, size_t hcap, long long *size_out) {
    char field[3][1024];
    int fi = 0;
    size_t i = 0;
    field[0][0] = 0;
    field[1][0] = 0;
    field[2][0] = 0;
    size_t fl[3] = {0, 0, 0};
    while (i <= len && fi < 3) {
        int quoted = 0;
        if (i < len && line[i] == '"') { quoted = 1; i++; }
        while (i < len) {
            char c = line[i];
            if (quoted) {
                if (c == '"') {
                    if (i + 1 < len && line[i + 1] == '"') {
                        if (fl[fi] + 1 < sizeof(field[fi])) field[fi][fl[fi]++] = '"';
                        i += 2;
                        continue;
                    }
                    i++;
                    break;
                }
            } else if (c == ',') {
                break;
            }
            if (fl[fi] + 1 < sizeof(field[fi])) field[fi][fl[fi]++] = c;
            i++;
        }
        field[fi][fl[fi]] = 0;
        fi++;
        if (i >= len) break;
        if (line[i] == ',') i++;
        else if (i < len && line[i] == '"') {
            /* closing quote already consumed inside loop */
        }
    }
    if (len == 0) return -1;
    size_t pn = fl[0] < pcap ? fl[0] : pcap - 1;
    memcpy(path, field[0], pn);
    path[pn] = 0;
    hash[0] = 0;
    if (fl[1] > 0) {
        const char *h = field[1];
        if (strncmp(h, "sha256=", 7) == 0) h += 7;
        size_t hn = strlen(h);
        if (hn >= hcap) return -1;
        memcpy(hash, h, hn + 1u);
    }
    *size_out = -1;
    if (fl[2] > 0) {
        char *end = nullptr;
        long long v = strtoll(field[2], &end, 10);
        if (end != field[2]) *size_out = v;
    }
    return 0;
}

/* Path safety: reject absolute paths, drive letters, and ".." components. */
static int path_safe(const char *p) {
    if (p[0] == 0) return 0;
    if (p[0] == '/' || p[0] == '\\') return 0;
    if (p[1] == ':') return 0;
    const char *s = p;
    while (*s != 0) {
        if (s[0] == '.' && s[1] == '.' && (s[2] == '/' || s[2] == '\\' || s[2] == 0)) return 0;
        while (*s != 0 && *s != '/' && *s != '\\') s++;
        if (*s != 0) s++;
    }
    return 1;
}

/* Create parent directories of a target file path. */
static int ensure_parent_dirs(const char *filepath) {
    char tmp[2048];
    size_t n = strlen(filepath);
    if (n >= sizeof(tmp)) return -1;
    memcpy(tmp, filepath, n + 1u);
    char *slash = strrchr(tmp, '/');
    if (slash == (char *)0 || slash == tmp) return 0;
    *slash = 0;
    return mkdir_p(tmp);
}

/* ------------------------------------------------------------------ */
/* Install / list / uninstall / verify                                 */
/* ------------------------------------------------------------------ */

/* Arena that holds the staged file contents for one install; the whole batch
 * is bump-allocated and released together by drop(). */
class StageArena {
    stdlib_arena arena;
    int active;

    StageArena(size_t cap) {
        error e = error();
        this->active = 0;
        if (stdlib_arena_init(&this->arena, cap, &e) == STDLIB_OK) this->active = 1;
    }

    void drop(void) {
        error e = error();
        if (this->active) stdlib_arena_destroy(&this->arena, &e);
        this->active = 0;
    }

    uint8_t *alloc(size_t n) {
        error e = error();
        if (!this->active) return (uint8_t *)0;
        return (uint8_t *)stdlib_arena_alloc(&this->arena, n, 16u, &e);
    }
};

static int install_wheel(const char *wheelpath, const char *target, int force, int quiet) {
    Zip z = Zip();
    const char *err = "";
    if (zip_open(&z, wheelpath, &err) != 0) {
        fprintf(stderr, "cpip: error: %s: %s\n", wheelpath, err);
        z.drop();
        return 1;
    }
    /* pass 1: locate .dist-info/METADATA and RECORD */
    Buf meta = Buf();
    Buf record = Buf();
    int have_meta = 0;
    int have_record = 0;
    char distinfo[256];
    distinfo[0] = 0;
    int zcount = z.count;
    for (int i = 0; i < zcount; i++) {
        ZipEntry ep = z.entries.at((size_t)i);
        size_t nl = strlen(ep.name);
        if (nl > 9 && strcmp(ep.name + nl - 9, "/METADATA") == 0) {
            if (zip_extract(&z, &ep, &meta, &err) != 0) {
                fprintf(stderr, "cpip: error: %s: METADATA: %s\n", wheelpath, err);
                meta.drop(); record.drop(); z.drop();
                return 1;
            }
            have_meta = 1;
            size_t copy = nl - 9 < sizeof(distinfo) ? nl - 9 : sizeof(distinfo) - 1;
            memcpy(distinfo, ep.name, copy);
            distinfo[copy] = 0;
        } else if (nl > 7 && strcmp(ep.name + nl - 7, "/RECORD") == 0) {
            if (zip_extract(&z, &ep, &record, &err) != 0) {
                fprintf(stderr, "cpip: error: %s: RECORD: %s\n", wheelpath, err);
                meta.drop(); record.drop(); z.drop();
                return 1;
            }
            have_record = 1;
        }
    }
    if (!have_meta || !have_record) {
        fprintf(stderr, "cpip: error: %s: not a valid wheel (missing METADATA or RECORD)\n", wheelpath);
        meta.drop(); record.drop(); z.drop();
        return 1;
    }
    char meta_name[128], meta_ver[64];
    if (metadata_field(meta.bytes(), meta.size(), "Name", meta_name, sizeof(meta_name)) != 0)
        snprintf(meta_name, sizeof(meta_name), "unknown");
    if (metadata_field(meta.bytes(), meta.size(), "Version", meta_ver, sizeof(meta_ver)) != 0)
        snprintf(meta_ver, sizeof(meta_ver), "0");
    char fname[512], fver[128];
    char wheel_name[128] = "";
    if (wheel_parse_name(wheelpath, fname, sizeof(fname), fver, sizeof(fver)) == 0)
        snprintf(wheel_name, sizeof(wheel_name), "%s", fname);

    /* pass 2: parse RECORD rows into an arena-backed vector */
    vector<RecordRow, arena> rows;
    size_t ri = 0;
    size_t record_len = record.size();
    const char *record_text = record.cstr();
    while (ri < record_len) {
        size_t ls = ri;
        while (ri < record_len && record_text[ri] != '\n') ri++;
        size_t le = ri;
        if (ri < record_len) ri++;
        if (le > ls && record_text[le - 1] == '\r') le--;
        if (le == ls) continue;
        char line[2048];
        size_t ll = le - ls < sizeof(line) - 1 ? le - ls : sizeof(line) - 1;
        memcpy(line, record_text + ls, ll);
        line[ll] = 0;
        RecordRow row;
        memset(&row, 0, sizeof(row));
        long long rsz = -1;
        if (record_parse_line(line, ll, row.path, sizeof(row.path),
                              row.sha_b64, sizeof(row.sha_b64), &rsz) == 0) {
            row.has_hash = row.sha_b64[0] != 0 ? 1 : 0;
            rows.push(row);
        }
    }
    int rcount = (int)rows.length();

    /* pass 3: extract every RECORD entry into the staging arena and verify SHA-256 */
    size_t stage_cap = 1024u * 1024u;
    for (int i = 0; i < zcount; i++) {
        ZipEntry ze = z.entries.at((size_t)i);
        stage_cap += (size_t)ze.uncomp_size;
    }
    StageArena stage = StageArena(stage_cap);
    vector<StagedFile, arena> staged;
    Buf tmp = Buf();
    int failed = 0;
    size_t total_bytes = 0;
    for (int r = 0; r < rcount && !failed; r++) {
        RecordRow row = rows.at((size_t)r);
        const char *rpath = row.path;
        if (!path_safe(rpath)) {
            fprintf(stderr, "cpip: error: unsafe path in RECORD: %s\n", rpath);
            failed = 1;
            break;
        }
        int found = 0;
        ZipEntry match;
        memset(&match, 0, sizeof(match));
        for (int i = 0; i < zcount; i++) {
            ZipEntry ze = z.entries.at((size_t)i);
            if (strcmp(ze.name, rpath) == 0) {
                match = ze;
                found = 1;
                break;
            }
        }
        if (found) {
            if (zip_extract(&z, &match, &tmp, &err) != 0) {
                fprintf(stderr, "cpip: error: %s: %s: %s\n", wheelpath, rpath, err);
                failed = 1;
                break;
            }
            size_t olen = tmp.size();
            uint8_t *out = stage.alloc(olen + 1u);
            if (out == (uint8_t *)0) {
                fprintf(stderr, "cpip: error: out of memory\n");
                failed = 1;
                break;
            }
            if (olen > 0u) memcpy(out, tmp.bytes(), olen);
            out[olen] = 0;
            uint8_t actual[32];
            Sha256 sh;
            sha256_init(&sh);
            sha256_update(&sh, out, olen);
            sha256_final(&sh, actual);
            char hex[65];
            static const char *hexd = "0123456789abcdef";
            for (int hi = 0; hi < 32; hi++) {
                hex[hi * 2] = hexd[(actual[hi] >> 4) & 15];
                hex[hi * 2 + 1] = hexd[actual[hi] & 15];
            }
            hex[64] = 0;
            if (row.has_hash) {
                uint8_t expect[32];
                int en = b64_decode(row.sha_b64, expect, sizeof(expect));
                if (en != 32 || memcmp(expect, actual, 32) != 0) {
                    fprintf(stderr, "cpip: error: hash mismatch for %s (RECORD sha256=%s, actual=%s)\n",
                            rpath, row.sha_b64, hex);
                    failed = 1;
                    break;
                }
            }
            StagedFile sf;
            memset(&sf, 0, sizeof(sf));
            snprintf(sf.path, sizeof(sf.path), "%s", rpath);
            sf.data = out;
            sf.size = olen;
            snprintf(sf.sha_hex, sizeof(sf.sha_hex), "%s", hex);
            staged.push(sf);
            total_bytes += olen;
        }
        if (!found && !failed) {
            fprintf(stderr, "cpip: error: %s: file listed in RECORD missing from archive: %s\n", wheelpath, rpath);
            failed = 1;
        }
    }
    tmp.drop();
    rows.drop();
    record.drop();
    meta.drop();
    z.drop();
    if (failed) {
        staged.drop();
        stage.drop();
        return 1;
    }
    int scount = (int)staged.length();

    /* pass 4: write files into target */
    if (mkdir_p(target) != 0) {
        fprintf(stderr, "cpip: error: cannot create target directory %s\n", target);
        staged.drop();
        stage.drop();
        return 1;
    }
    for (int i = 0; i < scount; i++) {
        StagedFile sf = staged.at((size_t)i);
        char full[2048];
        if (path_join(full, sizeof(full), target, sf.path) != 0 || ensure_parent_dirs(full) != 0) {
            fprintf(stderr, "cpip: error: cannot create directory for %s\n", sf.path);
            staged.drop();
            stage.drop();
            return 1;
        }
        if (write_file(full, sf.data, sf.size) != 0) {
            fprintf(stderr, "cpip: error: cannot write %s: %s\n", full, strerror(errno));
            staged.drop();
            stage.drop();
            return 1;
        }
    }

    /* pass 5: update manifest */
    JDoc doc = JDoc();
    JVal *root = manifest_load(&doc, target);
    JVal *pkgs = jget(root, "packages");
    if (pkgs == (JVal *)0) {
        pkgs = doc.new_val(J_OBJ);
        jset(&doc, root, "packages", pkgs);
    }
    char pkg_key[128];
    norm_name(meta_name, pkg_key, sizeof(pkg_key));
    JVal *entry = doc.new_val(J_OBJ);
    JVal *vname = doc.new_val(J_STR);
    vname->str = doc.dup_str(meta_name);
    jset(&doc, entry, "name", vname);
    JVal *vver = doc.new_val(J_STR);
    vver->str = doc.dup_str(meta_ver);
    jset(&doc, entry, "version", vver);
    JVal *files_arr = doc.new_val(J_ARR);
    JVal *hashes = doc.new_val(J_OBJ);
    for (int i = 0; i < scount; i++) {
        StagedFile sf = staged.at((size_t)i);
        JVal *fs = doc.new_val(J_STR);
        fs->str = doc.dup_str(sf.path);
        jpush(&doc, files_arr, (char *)0, fs);
        JVal *hs = doc.new_val(J_STR);
        hs->str = doc.dup(sf.sha_hex, 64);
        jset(&doc, hashes, sf.path, hs);
    }
    jset(&doc, entry, "files", files_arr);
    jset(&doc, entry, "sha256", hashes);
    JVal *src = doc.new_val(J_STR);
    src->str = doc.dup_str(wheel_name);
    jset(&doc, entry, "wheel", src);
    jset(&doc, pkgs, pkg_key, entry);
    if (manifest_save(target, root) != 0) {
        fprintf(stderr, "cpip: error: cannot write manifest in %s\n", target);
        doc.drop();
        staged.drop();
        stage.drop();
        return 1;
    }
    doc.drop();
    staged.drop();
    stage.drop();

    if (!quiet) {
        printf("Installed %s-%s (%d files, %zu bytes) into %s\n", meta_name, meta_ver,
               scount, total_bytes, target);
        (void)force;
        (void)distinfo;
    }
    return 0;
}

static int cmd_install(int argc, char **argv, const char *wheelhouse, const char *target, int force, int quiet) {
    if (argc < 1) {
        fprintf(stderr, "cpip: error: install requires a wheel path or package name\n");
        return 2;
    }
    const char *spec = argv[0];
    char wheelpath[2048];
    int rc = wheel_find(wheelhouse, spec, wheelpath, sizeof(wheelpath));
    if (rc < 0) {
        fprintf(stderr, "cpip: error: cannot resolve %s\n", spec);
        return 1;
    }
    if (rc == 0) {
        fprintf(stderr, "cpip: error: no wheel found for '%s' in wheelhouse '%s'\n", spec, wheelhouse);
        return 1;
    }
    if (!quiet) printf("Looking in wheelhouse: %s\n", wheelhouse);
    return install_wheel(wheelpath, target, force, quiet);
}

static int cmd_list(const char *target, int json_out) {
    JDoc doc = JDoc();
    JVal *root = manifest_load(&doc, target);
    JVal *pkgs = jget(root, "packages");
    int count = pkgs == (JVal *)0 ? 0 : pkgs->count;
    if (json_out) {
        Buf b = Buf();
        if (pkgs == (JVal *)0) b.append("{}");
        else json_emit(pkgs, &b);
        printf("%s\n", b.cstr());
        b.drop();
        doc.drop();
        return 0;
    }
    if (count == 0) {
        printf("No packages installed in %s\n", target);
        doc.drop();
        return 0;
    }
    printf("%-20s %-12s %-8s %s\n", "Package", "Version", "Files", "Wheel");
    for (int i = 0; i < pkgs->count; i++) {
        JVal *e = pkgs->items[i];
        JVal *nm = jget(e, "name");
        JVal *vr = jget(e, "version");
        JVal *fl = jget(e, "files");
        JVal *wh = jget(e, "wheel");
        printf("%-20s %-12s %-8d %s\n",
               nm != (JVal *)0 && nm->str != (char *)0 ? nm->str : pkgs->keys[i],
               vr != (JVal *)0 && vr->str != (char *)0 ? vr->str : "?",
               fl != (JVal *)0 ? fl->count : 0,
               wh != (JVal *)0 && wh->str != (char *)0 ? wh->str : "-");
    }
    doc.drop();
    return 0;
}

static int cmd_uninstall(const char *name, const char *target) {
    JDoc doc = JDoc();
    JVal *root = manifest_load(&doc, target);
    JVal *pkgs = jget(root, "packages");
    char key[128];
    norm_name(name, key, sizeof(key));
    JVal *entry = jget(pkgs, key);
    if (entry == (JVal *)0) {
        fprintf(stderr, "cpip: error: package '%s' is not installed in %s\n", name, target);
        doc.drop();
        return 1;
    }
    JVal *fl = jget(entry, "files");
    int removed = 0;
    if (fl != (JVal *)0) {
        for (int i = 0; i < fl->count; i++) {
            JVal *p = fl->items[i];
            if (p->type != J_STR || p->str == (char *)0 || !path_safe(p->str)) continue;
            char full[2048];
            if (path_join(full, sizeof(full), target, p->str) != 0) continue;
            if (remove(full) == 0) removed++;
            /* prune empty parent directories up to target */
            char dir[2048];
            snprintf(dir, sizeof(dir), "%s", full);
            for (int depth = 0; depth < 16; depth++) {
                char *slash = strrchr(dir, '/');
                if (slash == (char *)0 || slash == dir) break;
                *slash = 0;
                if (strcmp(dir, target) == 0 || strlen(dir) <= strlen(target)) break;
                if (rmdir(dir) != 0) break;
            }
        }
    }
    char vbuf[64] = "";
    JVal *vr = jget(entry, "version");
    if (vr != (JVal *)0 && vr->str != (char *)0) snprintf(vbuf, sizeof(vbuf), "%s", vr->str);
    jdel(pkgs, key);
    if (manifest_save(target, root) != 0) {
        fprintf(stderr, "cpip: error: cannot write manifest in %s\n", target);
        doc.drop();
        return 1;
    }
    printf("Uninstalled %s-%s (%d files removed)\n", name, vbuf, removed);
    doc.drop();
    return 0;
}

static int cmd_verify(const char *target) {
    JDoc doc = JDoc();
    JVal *root = manifest_load(&doc, target);
    JVal *pkgs = jget(root, "packages");
    if (pkgs == (JVal *)0 || pkgs->count == 0) {
        printf("Nothing installed in %s\n", target);
        doc.drop();
        return 0;
    }
    int checked = 0, bad = 0;
    int npkgs = pkgs->count;
    Buf data = Buf();
    for (int i = 0; i < npkgs; i++) {
        JVal *e = pkgs->items[i];
        JVal *nm = jget(e, "name");
        JVal *hashes = jget(e, "sha256");
        if (hashes == (JVal *)0) continue;
        for (int k = 0; k < hashes->count; k++) {
            const char *rel = hashes->keys[k];
            JVal *hv = hashes->items[k];
            char full[2048];
            if (path_join(full, sizeof(full), target, rel) != 0) { bad++; continue; }
            int got = read_file(full, &data);
            checked++;
            if (got != 0) {
                fprintf(stderr, "cpip: verify: missing file %s\n", rel);
                bad++;
                continue;
            }
            char hex[65];
            sha256_hex(data.bytes(), data.size(), hex);
            if (hv->type == J_STR && hv->str != (char *)0 && strcmp(hv->str, hex) != 0) {
                fprintf(stderr, "cpip: verify: hash mismatch %s\n", rel);
                bad++;
            }
        }
        if (nm != (JVal *)0 && nm->str != (char *)0) {
            printf("OK %s (%d files)\n", nm->str, hashes->count);
        }
    }
    data.drop();
    doc.drop();
    if (bad > 0) {
        fprintf(stderr, "cpip: verify: %d of %d files failed\n", bad, checked);
        return 1;
    }
    printf("Verified %d files across %d package(s)\n", checked, npkgs);
    return 0;
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

static const char *env_or(const char *name, const char *def) {
    const char *v = getenv(name);
    return v != (const char *)0 && v[0] != 0 ? v : def;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fputs(CPIP_USAGE, stderr);
        return 2;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        fputs(CPIP_USAGE, stdout);
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
        printf("cpip %s\n", CPIP_VERSION);
        return 0;
    }

    const char *wheelhouse = env_or("CPIP_WHEELHOUSE", "wheelhouse");
    const char *target = env_or("CPIP_TARGET", ".cpip");
    int force = 0, quiet = 0, json_out = 0;
    const char *pos[8];
    int npos = 0;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--wheelhouse") == 0 && i + 1 < argc) {
            wheelhouse = argv[++i];
        } else if (strcmp(a, "--target") == 0 && i + 1 < argc) {
            target = argv[++i];
        } else if (strcmp(a, "--force") == 0) {
            force = 1;
        } else if (strcmp(a, "--quiet") == 0 || strcmp(a, "-q") == 0) {
            quiet = 1;
        } else if (strcmp(a, "--json") == 0) {
            json_out = 1;
        } else if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "cpip: error: unknown option '%s'\n", a);
            return 2;
        } else if (npos < 8) {
            pos[npos++] = a;
        } else {
            fprintf(stderr, "cpip: error: too many arguments\n");
            return 2;
        }
    }
    if (strcmp(cmd, "install") == 0) {
        if (npos < 1) {
            fprintf(stderr, "cpip: error: install requires a wheel path or package name\n");
            return 2;
        }
        return cmd_install(npos, (char **)pos, wheelhouse, target, force, quiet);
    }
    if (strcmp(cmd, "list") == 0) return cmd_list(target, json_out);
    if (strcmp(cmd, "uninstall") == 0) {
        if (npos < 1) {
            fprintf(stderr, "cpip: error: uninstall requires a package name\n");
            return 2;
        }
        return cmd_uninstall(pos[0], target);
    }
    if (strcmp(cmd, "verify") == 0) return cmd_verify(target);
    fprintf(stderr, "cpip: error: unknown command '%s'\n", cmd);
    fputs(CPIP_USAGE, stderr);
    return 2;
}
