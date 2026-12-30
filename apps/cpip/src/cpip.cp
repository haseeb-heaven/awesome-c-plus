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

#define CPIP_VERSION "0.2.0"
#define CPIP_MANIFEST "cpip-manifest.json"

static const char *CPIP_USAGE =
    "cpip - offline pip-compatible wheel installer in C+\n"
    "\n"
    "Usage:\n"
    "  cpip [global options] <command> [options]\n"
    "\n"
    "Commands:\n"
    "  install     Install packages from a local wheelhouse.\n"
    "  download    Copy valid wheels to a destination directory.\n"
    "  wheel       Build/copy wheels from the wheelhouse.\n"
    "  uninstall   Uninstall packages.\n"
    "  freeze      Output installed packages in requirements format.\n"
    "  list        List installed packages.\n"
    "  show        Show information about installed packages.\n"
    "  check       Verify installed packages have compatible dependencies.\n"
    "  hash        Compute hashes of package archives.\n"
    "  cache       Inspect and manage the unpacked-wheel cache.\n"
    "  verify      Re-hash installed files against the manifest.\n"
    "  help        Show help for commands.\n"
    "\n"
    "General Options:\n"
    "  -h, --help                  Show help.\n"
    "  --python <python>           Run against the given virtual environment.\n"
    "  -V, --version               Show version and exit.\n"
    "  -q, --quiet                 Give less output.\n"
    "  --cache-dir <dir>           Store the cache data in <dir>.\n"
    "  --no-cache-dir              Disable the cache.\n"
    "  --no-color                  Suppress colored output.\n"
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

class Sha256 {
public:
    uint32_t h[8];
    uint64_t total;
    uint8_t block[64];
    size_t blen;
    void compress(const uint8_t *p) {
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
    uint32_t a = this->h[0], b = this->h[1], c = this->h[2], d = this->h[3];
    uint32_t e = this->h[4], f = this->h[5], g = this->h[6], h = this->h[7];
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
    this->h[0] += a; this->h[1] += b; this->h[2] += c; this->h[3] += d;
    this->h[4] += e; this->h[5] += f; this->h[6] += g; this->h[7] += h;
}
    void init() {
    this->h[0] = 0x6a09e667u; this->h[1] = 0xbb67ae85u; this->h[2] = 0x3c6ef372u; this->h[3] = 0xa54ff53au;
    this->h[4] = 0x510e527fu; this->h[5] = 0x9b05688cu; this->h[6] = 0x1f83d9abu; this->h[7] = 0x5be0cd19u;
    this->total = 0;
    this->blen = 0;
}
    void update(const uint8_t *data, size_t len) {
    this->total += (uint64_t)len;
    if (this->blen > 0) {
        size_t take = 64u - this->blen;
        if (take > len) take = len;
        memcpy(this->block + this->blen, data, take);
        this->blen += take;
        data += take;
        len -= take;
        if (this->blen == 64u) {
            this->compress(this->block);
            this->blen = 0;
        }
    }
    while (len >= 64u) {
        this->compress(data);
        data += 64;
        len -= 64u;
    }
    if (len > 0u) {
        memcpy(this->block, data, len);
        this->blen = len;
    }
}
    void final(uint8_t out[32]) {
    uint64_t bits = this->total * 8u;
    uint8_t pad = 0x80u;
    this->update(&pad, 1u);
    uint8_t zero = 0;
    while (this->blen != 56u) this->update(&zero, 1u);
    uint8_t lenb[8];
    for (int i = 0; i < 8; i++) lenb[i] = (uint8_t)((bits >> (56 - i * 8)) & 0xFFu);
    this->update(lenb, 8u);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)((this->h[i] >> 24) & 0xFFu);
        out[i * 4 + 1] = (uint8_t)((this->h[i] >> 16) & 0xFFu);
        out[i * 4 + 2] = (uint8_t)((this->h[i] >> 8) & 0xFFu);
        out[i * 4 + 3] = (uint8_t)(this->h[i] & 0xFFu);
    }
}
};












static void sha256_hex(const uint8_t *data, size_t len, char out[65]) {
    static const char *hex = "0123456789abcdef";
    Sha256 s;
    s.init();
    s.update(data, len);
    uint8_t d[32];
    s.final(d);
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hex[(d[i] >> 4) & 15];
        out[i * 2 + 1] = hex[d[i] & 15];
    }
    out[64] = 0;
}

/* ------------------------------------------------------------------ */
/* SHA-512 / SHA-384 (hash command)                                    */
/* ------------------------------------------------------------------ */

static const uint64_t SHA512_K[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

static uint64_t rotr64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }

class Sha512 {
public:
    uint64_t h[8];
    uint64_t total;
    uint8_t block[128];
    size_t blen;
    void compress(const uint8_t *p) {
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
        uint64_t v = 0;
        for (int j = 0; j < 8; j++) v = (v << 8) | (uint64_t)p[i * 8 + j];
        w[i] = v;
    }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = this->h[0], b = this->h[1], c = this->h[2], d = this->h[3];
    uint64_t e = this->h[4], f = this->h[5], g = this->h[6], h = this->h[7];
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
        uint64_t ch = (e & f) ^ ((~e) & g);
        uint64_t t1 = h + S1 + ch + SHA512_K[i] + w[i];
        uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    this->h[0] += a; this->h[1] += b; this->h[2] += c; this->h[3] += d;
    this->h[4] += e; this->h[5] += f; this->h[6] += g; this->h[7] += h;
}
    void init(int is384) {
    if (is384) {
        uint64_t init384[8] = {
            0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL, 0x9159015a3070dd17ULL, 0x152fecd8f70e5939ULL,
            0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL, 0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL
        };
        for (int i = 0; i < 8; i++) this->h[i] = init384[i];
    } else {
        uint64_t init512[8] = {
            0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
            0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
        };
        for (int i = 0; i < 8; i++) this->h[i] = init512[i];
    }
    this->total = 0;
    this->blen = 0;
}
    void update(const uint8_t *data, size_t len) {
    this->total += len;
    if (this->blen > 0) {
        size_t need = 128u - this->blen;
        size_t take = len < need ? len : need;
        memcpy(this->block + this->blen, data, take);
        this->blen += take;
        data += take;
        len -= take;
        if (this->blen == 128u) {
            this->compress(this->block);
            this->blen = 0;
        }
    }
    while (len >= 128u) {
        this->compress(data);
        data += 128u;
        len -= 128u;
    }
    if (len > 0) {
        memcpy(this->block, data, len);
        this->blen = len;
    }
}
    void final(uint8_t *out, int is384) {
    uint64_t bits = this->total * 8u;
    uint8_t pad = 0x80u;
    this->update(&pad, 1u);
    uint8_t zero = 0;
    while (this->blen != 112u) this->update(&zero, 1u);
    uint8_t lenb[16];
    for (int i = 0; i < 8; i++) lenb[i] = 0;
    for (int i = 0; i < 8; i++) lenb[8 + i] = (uint8_t)((bits >> (56 - i * 8)) & 0xFFu);
    this->update(lenb, 16u);
    int words = is384 ? 6 : 8;
    for (int i = 0; i < words; i++) {
        out[i * 8] = (uint8_t)((this->h[i] >> 56) & 0xFFu);
        out[i * 8 + 1] = (uint8_t)((this->h[i] >> 48) & 0xFFu);
        out[i * 8 + 2] = (uint8_t)((this->h[i] >> 40) & 0xFFu);
        out[i * 8 + 3] = (uint8_t)((this->h[i] >> 32) & 0xFFu);
        out[i * 8 + 4] = (uint8_t)((this->h[i] >> 24) & 0xFFu);
        out[i * 8 + 5] = (uint8_t)((this->h[i] >> 16) & 0xFFu);
        out[i * 8 + 6] = (uint8_t)((this->h[i] >> 8) & 0xFFu);
        out[i * 8 + 7] = (uint8_t)(this->h[i] & 0xFFu);
    }
}
};












static void bytes_hex(const uint8_t *d, size_t n, char *out) {
    static const char *hex = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = hex[(d[i] >> 4) & 15];
        out[i * 2 + 1] = hex[d[i] & 15];
    }
    out[n * 2] = 0;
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

static void b64_encode_url(const uint8_t *data, size_t len, char *out, size_t cap) {
    static const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t o = 0;
    size_t i = 0;
    while (i + 3u <= len && o + 4u < cap) {
        uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8) | (uint32_t)data[i + 2];
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = tbl[(v >> 6) & 63];
        out[o++] = tbl[v & 63];
        i += 3u;
    }
    size_t rem = len - i;
    if (rem == 1u && o + 2u < cap) {
        uint32_t v = (uint32_t)data[i] << 16;
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
    } else if (rem == 2u && o + 3u < cap) {
        uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8);
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = tbl[(v >> 6) & 63];
    }
    out[o] = 0;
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
            int lidx = li < 0 ? 0 : (li > 28 ? 28 : li);
            int length = (int)INFL_LEN_BASE[lidx] + infl_bits(z, INFL_LEN_EXTRA[lidx]);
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
                uint8_t b = buf_bytes(z->buf)[outlen - 1];
                for (int i = 0; i < length; i++) dst[i] = b;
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
    int written = snprintf(out, cap, "%s%s%s", a, need_sep ? "/" : "", b);
    if (written < 0 || (size_t)written >= cap) return -1;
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

/* A file installed into the target: relative path, SHA-256 hex digest, size.
 * Also used as the row type for the unpacked-wheel cache metadata. */
typedef struct {
    char path[512];
    char sha_hex[65];
    long long size;
} FileRec;

static void norm_name(const char *in, char *out, size_t cap);

#define CPIP_MAX_FILES 8192
static FileRec g_recs[CPIP_MAX_FILES];
static int g_nrecs = 0;
static int g_write_manifest = 1;

static int hex_to_bytes(const char *hex, uint8_t *out, size_t cap) {
    size_t n = strlen(hex);
    if ((n & 1u) != 0 || n / 2u > cap) return -1;
    for (size_t i = 0; i < n / 2u; i++) {
        char a = hex[i * 2], b = hex[i * 2 + 1];
        int hi = a >= '0' && a <= '9' ? a - '0' : (a >= 'a' && a <= 'f' ? a - 'a' + 10 : -1);
        int lo = b >= '0' && b <= '9' ? b - '0' : (b >= 'a' && b <= 'f' ? b - 'a' + 10 : -1);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return (int)(n / 2u);
}

static int manifest_update(const char *target, const char *name, const char *version,
                           const char *wheel_name, FileRec *recs, int nrecs) {
    if (!g_write_manifest) return 0;
    JDoc doc = JDoc();
    JVal *root = manifest_load(&doc, target);
    JVal *pkgs = jget(root, "packages");
    if (pkgs == (JVal *)0) {
        pkgs = doc.new_val(J_OBJ);
        jset(&doc, root, "packages", pkgs);
    }
    char pkg_key[128];
    norm_name(name, pkg_key, sizeof(pkg_key));
    JVal *entry = doc.new_val(J_OBJ);
    JVal *vname = doc.new_val(J_STR);
    vname->str = doc.dup_str(name);
    jset(&doc, entry, "name", vname);
    JVal *vver = doc.new_val(J_STR);
    vver->str = doc.dup_str(version);
    jset(&doc, entry, "version", vver);
    JVal *files_arr = doc.new_val(J_ARR);
    JVal *hashes = doc.new_val(J_OBJ);
    for (int i = 0; i < nrecs; i++) {
        JVal *fs = doc.new_val(J_STR);
        fs->str = doc.dup_str(recs[i].path);
        jpush(&doc, files_arr, (char *)0, fs);
        JVal *hs = doc.new_val(J_STR);
        hs->str = doc.dup(recs[i].sha_hex, 64);
        jset(&doc, hashes, recs[i].path, hs);
    }
    jset(&doc, entry, "files", files_arr);
    jset(&doc, entry, "sha256", hashes);
    JVal *src = doc.new_val(J_STR);
    src->str = doc.dup_str(wheel_name);
    jset(&doc, entry, "wheel", src);
    jset(&doc, pkgs, pkg_key, entry);
    int rc = manifest_save(target, root);
    doc.drop();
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

/* RFC 822-style METADATA header reader: handles folded continuation lines. */
static int meta_header_get(const char *text, size_t len, const char *key, char *out, size_t cap) {
    size_t klen = strlen(key);
    size_t i = 0, olen = 0;
    int found = 0, any = 0;
    out[0] = 0;
    while (i < len) {
        size_t ls = i;
        while (i < len && text[i] != '\n') i++;
        size_t le = i;
        if (i < len) i++;
        if (le > ls && text[le - 1] == '\r') le--;
        if (le == ls) break;
        if ((text[ls] == ' ' || text[ls] == '\t') && found) {
            if (olen + 1 < cap) out[olen++] = ' ';
            for (size_t k = ls; k < le && olen + 1 < cap; k++) out[olen++] = text[k];
        } else if (le > ls + klen && strncasecmp(text + ls, key, klen) == 0 && text[ls + klen] == ':') {
            found = 1;
            any = 1;
            olen = 0;
            size_t vs = ls + klen + 1;
            while (vs < le && (text[vs] == ' ' || text[vs] == '\t')) vs++;
            for (size_t k = vs; k < le && olen + 1 < cap; k++) out[olen++] = text[k];
        } else {
            found = 0;
        }
    }
    out[olen] = 0;
    return any ? 0 : -1;
}

/* Collect every occurrence of a header (e.g. Requires-Dist), newline separated. */
static int meta_header_collect(const char *text, size_t len, const char *key, char *out, size_t cap) {
    size_t klen = strlen(key);
    size_t i = 0, olen = 0;
    int count = 0;
    int active = 0;
    out[0] = 0;
    while (i < len) {
        size_t ls = i;
        while (i < len && text[i] != '\n') i++;
        size_t le = i;
        if (i < len) i++;
        if (le > ls && text[le - 1] == '\r') le--;
        if (le == ls) break;
        if ((text[ls] == ' ' || text[ls] == '\t') && active) {
            for (size_t k = ls; k < le && olen + 1 < cap; k++) out[olen++] = text[k];
        } else if (le > ls + klen && strncasecmp(text + ls, key, klen) == 0 && text[ls + klen] == ':') {
            if (getenv("CPIP_DEBUG_SCAN") != (const char *)0) fprintf(stderr, "meta: matched key=%s at %zu\n", key, ls);
            count++;
            active = 1;
            if (olen > 0 && olen + 1 < cap) out[olen++] = '\n';
            size_t vs = ls + klen + 1;
            while (vs < le && (text[vs] == ' ' || text[vs] == '\t')) vs++;
            for (size_t k = vs; k < le && olen + 1 < cap; k++) out[olen++] = text[k];
        } else {
            active = 0;
        }
    }
    out[olen] = 0;
    return count;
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

/* Cache key: basename + size + mtime of the wheel file. */
static int cache_key_for_wheel(const char *wheelpath, char *out, size_t cap) {
    struct stat st;
    if (stat(wheelpath, &st) != 0) return -1;
    const char *base = strrchr(wheelpath, '/');
    base = base == (const char *)0 ? wheelpath : base + 1;
    char seed[1024];
    snprintf(seed, sizeof(seed), "%s:%lld:%lld", base, (long long)st.st_size,
             (long long)st.st_mtime);
    char hex[65];
    sha256_hex((const uint8_t *)seed, strlen(seed), hex);
    snprintf(out, cap, "%.32s", hex);
    return 0;
}

static int copy_file_bytes(const char *src, const char *dst) {
    int fdin = open(src, O_RDONLY);
    if (fdin < 0) return -1;
    if (ensure_parent_dirs(dst) != 0) {
        close(fdin);
        return -1;
    }
    int fdout = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fdout < 0) {
        close(fdin);
        return -1;
    }
    char cbuf[65536];
    int crc = 0;
    for (;;) {
        long cn = read(fdin, cbuf, sizeof(cbuf));
        if (cn < 0) { crc = -1; break; }
        if (cn == 0) break;
        long off = 0;
        while (off < cn) {
            long wn = write(fdout, cbuf + off, (size_t)(cn - off));
            if (wn <= 0) { crc = -1; break; }
            off += wn;
        }
        if (crc != 0) break;
    }
    close(fdin);
    close(fdout);
    return crc;
}

static int install_wheel(const char *wheelpath, const char *target, int quiet,
                         CPLUS_NULLABLE const char *cache_dir, char *name_out, size_t ncap,
                         char *ver_out, size_t vcap, char *requires_out, size_t rcap) {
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
    char meta_requires[4096];
    meta_header_collect((const char *)meta.bytes(), meta.size(), "Requires-Dist", meta_requires,
                        sizeof(meta_requires));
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
            sh.init();
            sh.update(out, olen);
            sh.final(actual);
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
    /* pip writes an INSTALLER marker into the dist-info directory */
    if (distinfo[0] != 0) {
        StagedFile isf;
        memset(&isf, 0, sizeof(isf));
        snprintf(isf.path, sizeof(isf.path), "%s/INSTALLER", distinfo);
        uint8_t *idata = stage.alloc(6u);
        if (idata == (uint8_t *)0) {
            fprintf(stderr, "cpip: error: out of memory\n");
            staged.drop();
            stage.drop();
            return 1;
        }
        memcpy(idata, "cpip\n", 5);
        idata[5] = 0;
        isf.data = idata;
        isf.size = 5;
        sha256_hex(idata, 5, isf.sha_hex);
        staged.push(isf);
        total_bytes += 5;
    }
    int scount = (int)staged.length();

    /* unpacked-wheel cache location for this wheel */
    char cdir[2048];
    cdir[0] = 0;
    if (cache_dir != (const char *)0 && cache_dir[0] != 0) {
        char ckey[80], rootdir[2048];
        if (cache_key_for_wheel(wheelpath, ckey, sizeof(ckey)) == 0 &&
            path_join(rootdir, sizeof(rootdir), cache_dir, "unpacked") == 0 &&
            path_join(cdir, sizeof(cdir), rootdir, ckey) == 0) {
            mkdir_p(cdir);
        } else {
            cdir[0] = 0;
        }
    }

    /* pass 4: write files into target (and mirror into the unpacked cache) */
    if (mkdir_p(target) != 0) {
        fprintf(stderr, "cpip: error: cannot create target directory %s\n", target);
        staged.drop();
        stage.drop();
        return 1;
    }
    g_nrecs = 0;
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
        if (cdir[0] != 0) {
            char cfiles[2048], cfull[2048];
            if (path_join(cfiles, sizeof(cfiles), cdir, "files") == 0 &&
                path_join(cfull, sizeof(cfull), cfiles, sf.path) == 0 &&
                ensure_parent_dirs(cfull) == 0) {
                write_file(cfull, sf.data, sf.size);
            }
        }
        if (g_nrecs < CPIP_MAX_FILES) {
            memset(&g_recs[g_nrecs], 0, sizeof(FileRec));
            snprintf(g_recs[g_nrecs].path, sizeof(g_recs[g_nrecs].path), "%s", sf.path);
            snprintf(g_recs[g_nrecs].sha_hex, sizeof(g_recs[g_nrecs].sha_hex), "%s", sf.sha_hex);
            g_recs[g_nrecs].size = (long long)sf.size;
            g_nrecs++;
        }
    }

    /* write a pip-style RECORD: every file hashed, RECORD itself unhashed */
    if (distinfo[0] != 0) {
        char recpath[512];
        snprintf(recpath, sizeof(recpath), "%s/RECORD", distinfo);
        for (int i = 0; i < g_nrecs; i++) {
            if (strcmp(g_recs[i].path, recpath) == 0) {
                for (int k = i; k + 1 < g_nrecs; k++) g_recs[k] = g_recs[k + 1];
                g_nrecs--;
                break;
            }
        }
        Buf rc_buf = Buf();
        for (int i = 0; i < g_nrecs; i++) {
            uint8_t dig[32];
            char b64[64] = "";
            if (hex_to_bytes(g_recs[i].sha_hex, dig, sizeof(dig)) == 32)
                b64_encode_url(dig, 32, b64, sizeof(b64));
            rc_buf.printf("%s,sha256=%s,%lld\n", g_recs[i].path, b64, g_recs[i].size);
        }
        rc_buf.printf("%s,,\n", recpath);
        char full[2048];
        if (path_join(full, sizeof(full), target, recpath) == 0 && ensure_parent_dirs(full) == 0)
            write_file(full, rc_buf.bytes(), rc_buf.size());
        if (cdir[0] != 0) {
            char cfiles[2048], cfull[2048];
            if (path_join(cfiles, sizeof(cfiles), cdir, "files") == 0 &&
                path_join(cfull, sizeof(cfull), cfiles, recpath) == 0 &&
                ensure_parent_dirs(cfull) == 0)
                write_file(cfull, rc_buf.bytes(), rc_buf.size());
        }
        if (g_nrecs < CPIP_MAX_FILES) {
            memset(&g_recs[g_nrecs], 0, sizeof(FileRec));
            snprintf(g_recs[g_nrecs].path, sizeof(g_recs[g_nrecs].path), "%s", recpath);
            sha256_hex(rc_buf.bytes(), rc_buf.size(), g_recs[g_nrecs].sha_hex);
            g_recs[g_nrecs].size = (long long)rc_buf.size();
            g_nrecs++;
        }
        rc_buf.drop();
    }

    /* cache metadata: name/version/distinfo plus file rows */
    if (cdir[0] != 0) {
        Buf mb = Buf();
        mb.printf("name=%s\nversion=%s\ndistinfo=%s\nwheel=%s\n", meta_name, meta_ver, distinfo,
                  wheel_name);
        for (int i = 0; i < g_nrecs; i++)
            mb.printf("file\t%s\t%s\t%lld\n", g_recs[i].path, g_recs[i].sha_hex, g_recs[i].size);
        char mpath[2048];
        if (path_join(mpath, sizeof(mpath), cdir, "meta.txt") == 0)
            write_file(mpath, mb.bytes(), mb.size());
        mb.drop();
    }

    /* pass 5: update manifest */
    if (manifest_update(target, meta_name, meta_ver, wheel_name, g_recs, g_nrecs) != 0) {
        fprintf(stderr, "cpip: error: cannot write manifest in %s\n", target);
        staged.drop();
        stage.drop();
        return 1;
    }
    if (name_out != (char *)0 && ncap > 0) snprintf(name_out, ncap, "%s", meta_name);
    if (ver_out != (char *)0 && vcap > 0) snprintf(ver_out, vcap, "%s", meta_ver);
    if (requires_out != (char *)0 && rcap > 0) snprintf(requires_out, rcap, "%s", meta_requires);
    int out_files = g_nrecs;
    size_t out_bytes = total_bytes;
    staged.drop();
    stage.drop();

    if (!quiet) {
        printf("Installed %s-%s (%d files, %zu bytes) into %s\n", meta_name, meta_ver,
               out_files, out_bytes, target);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* pip-compatible CLI: text, PEP 440, PEP 508, installed scan, cache   */
/* ------------------------------------------------------------------ */

#ifdef _WIN32
#define CPIP_SYS_PLATFORM "win32"
#define CPIP_OS_NAME "nt"
#elif defined(__APPLE__)
#define CPIP_SYS_PLATFORM "darwin"
#define CPIP_OS_NAME "posix"
#else
#define CPIP_SYS_PLATFORM "linux"
#define CPIP_OS_NAME "posix"
#endif

typedef struct {
    CPLUS_NULLABLE const char *python;
    CPLUS_NULLABLE const char *cache_dir;
    int no_cache;
    int quiet;
    int verbose;
    int no_input;
} GlobalOpts;

static char g_pyver[32] = "3.12";
static char g_pyfull[32] = "3.12.0";
static char g_wh_buf[1024];
static const char *g_wheelhouse = "wheelhouse";
static char g_links[8][1024];
static int g_nlinks = 0;
static char g_cache_buf[1024];
static int g_cache_disabled = 0;

static const char *skip_ws(const char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    return s;
}

static int starts_with(const char *s, const char *p) {
    return strncmp(s, p, strlen(p)) == 0;
}

static int ends_with(const char *s, const char *suf) {
    size_t ls = strlen(s), lf = strlen(suf);
    return ls >= lf && strcmp(s + ls - lf, suf) == 0;
}

static void trim_copy(const char *s, char *out, size_t cap) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) n--;
    if (n >= cap) n = cap - 1;
    memcpy(out, s, n);
    out[n] = 0;
}

static int path_basename(const char *path, char *out, size_t cap) {
    const char *base = strrchr(path, '/');
    base = base == (const char *)0 ? path : base + 1;
    if (strlen(base) >= cap) return -1;
    snprintf(out, cap, "%s", base);
    return 0;
}

/* ------------------------------------------------------------------ */
/* PEP 440 versions and specifiers                                    */
/* ------------------------------------------------------------------ */

class PepVer {
public:
    int valid;
    long epoch;
    long rel[6];
    int nrel;
    int pre_kind; /* 0 none, 1 a, 2 b, 3 rc */
    long pre_num;
    int has_post;
    long post_num;
    int has_dev;
    long dev_num;
    char local[64];

    int parse(const char *s) {
    memset(this, 0, sizeof(*this));
    char b[256];
    size_t sn = strlen(s);
    if (sn >= sizeof(b)) sn = sizeof(b) - 1;
    size_t bi = 0;
    for (size_t i = 0; i < sn; i++) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        b[bi++] = c;
    }
    b[bi] = 0;
    const char *p = b;
    if (*p == 0) return -1;
    const char *bang = strchr(p, '!');
    if (bang != (const char *)0) {
        for (const char *q = p; q < bang; q++)
            if (*q < '0' || *q > '9') return -1;
        this->epoch = strtol(p, (char **)0, 10);
        p = bang + 1;
    }
    char *plus = strchr((char *)p, '+');
    if (plus != (char *)0) {
        snprintf(this->local, sizeof(this->local), "%s", plus + 1);
        *plus = 0;
    }
    while (*p >= '0' && *p <= '9') {
        long num = 0;
        while (*p >= '0' && *p <= '9') {
            num = num * 10 + (*p - '0');
            p++;
        }
        if (this->nrel < 6) this->rel[this->nrel++] = num;
        if (*p == '.') {
            p++;
            if (!(*p >= '0' && *p <= '9')) break;
        } else break;
    }
    if (this->nrel == 0) return -1;
    while (*p == '.' || *p == '-' || *p == '_') p++;
    if (strncmp(p, "alpha", 5) == 0) { this->pre_kind = 1; p += 5; }
    else if (strncmp(p, "beta", 4) == 0) { this->pre_kind = 2; p += 4; }
    else if (strncmp(p, "preview", 7) == 0) { this->pre_kind = 3; p += 7; }
    else if (strncmp(p, "pre", 3) == 0) { this->pre_kind = 3; p += 3; }
    else if (strncmp(p, "rc", 2) == 0) { this->pre_kind = 3; p += 2; }
    else if (*p == 'a') { this->pre_kind = 1; p++; }
    else if (*p == 'b') { this->pre_kind = 2; p++; }
    else if (*p == 'c') { this->pre_kind = 3; p++; }
    if (this->pre_kind != 0) {
        while (*p == '.' || *p == '-' || *p == '_') p++;
        long num = 0;
        while (*p >= '0' && *p <= '9') { num = num * 10 + (*p - '0'); p++; }
        this->pre_num = num;
    }
    while (*p == '.' || *p == '-' || *p == '_') p++;
    if (strncmp(p, "post", 4) == 0) { this->has_post = 1; p += 4; }
    else if (strncmp(p, "rev", 3) == 0) { this->has_post = 1; p += 3; }
    else if (*p == 'r' && p[1] >= '0' && p[1] <= '9') { this->has_post = 1; p++; }
    if (this->has_post) {
        while (*p == '.' || *p == '-' || *p == '_') p++;
        long num = 0;
        while (*p >= '0' && *p <= '9') { num = num * 10 + (*p - '0'); p++; }
        this->post_num = num;
    }
    while (*p == '.' || *p == '-' || *p == '_') p++;
    if (strncmp(p, "dev", 3) == 0) {
        this->has_dev = 1;
        p += 3;
        while (*p == '.' || *p == '-' || *p == '_') p++;
        long num = 0;
        while (*p >= '0' && *p <= '9') { num = num * 10 + (*p - '0'); p++; }
        this->dev_num = num;
    }
    this->valid = 1;
    return 0;
}
    int compare(const PepVer *other) {
        const PepVer *left = this;
        const PepVer *right = other;
    if (left->epoch != right->epoch) return left->epoch < right->epoch ? -1 : 1;
    int nr = left->nrel > right->nrel ? left->nrel : right->nrel;
    for (int i = 0; i < nr; i++) {
        long av = i < left->nrel ? left->rel[i] : 0;
        long bv = i < right->nrel ? right->rel[i] : 0;
        if (av != bv) return av < bv ? -1 : 1;
    }
    int ap = left->pre_kind, bp = right->pre_kind;
    if (ap != bp) {
        if (ap == 0) return left->has_dev ? -1 : 1;
        if (bp == 0) return right->has_dev ? 1 : -1;
        return ap < bp ? -1 : 1;
    }
    if (ap != 0 && left->pre_num != right->pre_num) return left->pre_num < right->pre_num ? -1 : 1;
    if (left->has_post != right->has_post) return left->has_post ? 1 : -1;
    if (left->has_post && left->post_num != right->post_num) return left->post_num < right->post_num ? -1 : 1;
    if (left->has_dev != right->has_dev) return left->has_dev ? -1 : 1;
    if (left->has_dev && left->dev_num != right->dev_num) return left->dev_num < right->dev_num ? -1 : 1;
    if (left->local[0] != 0 || right->local[0] != 0) {
        if (left->local[0] == 0) return -1;
        if (right->local[0] == 0) return 1;
        int ia = 0, ib = 0;
        int la_len = (int)strlen(left->local), lb_len = (int)strlen(right->local);
        while (ia < la_len || ib < lb_len) {
            if (ia >= la_len) return -1;
            if (ib >= lb_len) return 1;
            int ea = ia;
            while (ea < la_len && left->local[ea] != '.') ea++;
            int eb = ib;
            while (eb < lb_len && right->local[eb] != '.') eb++;
            int sa = ea - ia, sb = eb - ib;
            int na = 1, nb = 1;
            for (int i = ia; i < ea; i++) if (left->local[i] < '0' || left->local[i] > '9') na = 0;
            for (int i = ib; i < eb; i++) if (right->local[i] < '0' || right->local[i] > '9') nb = 0;
            if (na != nb) return na ? 1 : -1;
            if (na) {
                long va = 0, vb = 0;
                for (int i = ia; i < ea; i++) va = va * 10 + (left->local[i] - '0');
                for (int i = ib; i < eb; i++) vb = vb * 10 + (right->local[i] - '0');
                if (va != vb) return va < vb ? -1 : 1;
            } else {
                int ml = sa < sb ? sa : sb;
                for (int i = 0; i < ml; i++) {
                    char ca = left->local[ia + i], cb = right->local[ib + i];
                    if (ca != cb) return ca < cb ? -1 : 1;
                }
                if (sa != sb) return sa < sb ? -1 : 1;
            }
            ia = ea + 1;
            ib = eb + 1;
        }
    }
    return 0;

    }
};






static int pep440_spec_match(const char *verstr, const char *specs) {
    if (specs == (const char *)0) return 1;
    char all[512];
    trim_copy(specs, all, sizeof(all));
    if (all[0] == 0) return 1;
    PepVer v;
    if (v.parse(verstr) != 0) return 0;
    CPLUS_NULLABLE char *save = (char *)0;
    char *tok = strtok_r(all, ",", &save);
    while (tok != (char *)0) {
        char clause[256];
        trim_copy(tok, clause, sizeof(clause));
        if (clause[0] != 0) {
            int ok = 1;
            int wildcard = 0;
            const char *rhs = clause;
            int op = 0;
            if (strncmp(clause, "===", 3) == 0) { op = 8; rhs = clause + 3; }
            else if (strncmp(clause, "==", 2) == 0) { op = 1; rhs = clause + 2; }
            else if (strncmp(clause, "!=", 2) == 0) { op = 2; rhs = clause + 2; }
            else if (strncmp(clause, "<=", 2) == 0) { op = 3; rhs = clause + 2; }
            else if (strncmp(clause, ">=", 2) == 0) { op = 4; rhs = clause + 2; }
            else if (clause[0] == '<') { op = 5; rhs = clause + 1; }
            else if (clause[0] == '>') { op = 6; rhs = clause + 1; }
            else if (strncmp(clause, "~=", 2) == 0) { op = 7; rhs = clause + 2; }
            else return 1;
            char rbuf[128];
            trim_copy(rhs, rbuf, sizeof(rbuf));
            size_t rl = strlen(rbuf);
            if (rl >= 2 && rbuf[rl - 2] == '.' && rbuf[rl - 1] == '*') {
                wildcard = 1;
                rbuf[rl - 2] = 0;
            }
            if (op == 8) {
                ok = strcmp(verstr, rbuf) == 0;
            } else if (op == 1 || op == 2) {
                int eq = 0;
                if (wildcard) {
                    PepVer pat;
                    if (pat.parse(rbuf) == 0 && v.epoch == pat.epoch) {
                        eq = 1;
                        for (int i = 0; i < pat.nrel; i++) {
                            long vv = i < v.nrel ? v.rel[i] : 0;
                            if (vv != pat.rel[i]) { eq = 0; break; }
                        }
                    }
                } else {
                    PepVer pat;
                    if (pat.parse(rbuf) == 0) {
                        PepVer vv2 = v;
                        if (pat.local[0] == 0) vv2.local[0] = 0;
                        eq = vv2.compare(&pat) == 0;
                    }
                }
                ok = op == 1 ? eq : !eq;
            } else if (op == 7) {
                PepVer pat;
                if (pat.parse(rbuf) == 0 && pat.nrel >= 2) {
                    int pc = v.compare(&pat);
                    int pref = v.epoch == pat.epoch;
                    if (pref) {
                        for (int i = 0; i < pat.nrel - 1; i++) {
                            long vv = i < v.nrel ? v.rel[i] : 0;
                            if (vv != pat.rel[i]) { pref = 0; break; }
                        }
                    }
                    ok = pc >= 0 && pref;
                } else ok = 0;
            } else {
                PepVer pat;
                if (pat.parse(rbuf) == 0) {
                    int c = v.compare(&pat);
                    if (op == 3) ok = c <= 0;
                    else if (op == 4) ok = c >= 0;
                    else if (op == 5) ok = c < 0;
                    else if (op == 6) ok = c > 0;
                } else ok = 0;
            }
            if (!ok) return 0;
        }
        tok = strtok_r((char *)0, ",", &save);
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* PEP 508 requirements and environment markers                       */
/* ------------------------------------------------------------------ */

typedef struct {
    char raw[512];
    char name[128];
    char norm[128];
    char extras[128];
    char spec[256];
    char url[512];
    char marker[256];
    int has_url;
} Req;

static int req_parse(const char *line, Req *r) {
    memset(r, 0, sizeof(*r));
    char tmp[512];
    trim_copy(line, tmp, sizeof(tmp));
    if (tmp[0] == 0) return -1;
    snprintf(r->raw, sizeof(r->raw), "%s", tmp);
    CPLUS_NULLABLE char *semi = (char *)0;
    int depth = 0;
    for (char *p = tmp; *p != 0; p++) {
        if (*p == '[') depth++;
        else if (*p == ']' && depth > 0) depth--;
        else if (*p == ';' && depth == 0) { semi = p; break; }
    }
    if (semi != (char *)0) {
        *semi = 0;
        trim_copy(semi + 1, r->marker, sizeof(r->marker));
    }
    size_t pos = 0;
    while (tmp[pos] == ' ') pos++;
    size_t ns = pos;
    while ((tmp[pos] >= 'a' && tmp[pos] <= 'z') || (tmp[pos] >= 'A' && tmp[pos] <= 'Z') ||
           (tmp[pos] >= '0' && tmp[pos] <= '9') || tmp[pos] == '.' || tmp[pos] == '_' ||
           tmp[pos] == '-')
        pos++;
    size_t nl = pos - ns;
    if (nl == 0 || nl >= sizeof(r->name)) return -1;
    memcpy(r->name, tmp + ns, nl);
    r->name[nl] = 0;
    norm_name(r->name, r->norm, sizeof(r->norm));
    if (tmp[pos] == '[') {
        pos++;
        size_t es = pos;
        while (tmp[pos] != 0 && tmp[pos] != ']') pos++;
        size_t el = pos - es;
        if (el >= sizeof(r->extras)) el = sizeof(r->extras) - 1;
        memcpy(r->extras, tmp + es, el);
        r->extras[el] = 0;
        if (tmp[pos] == ']') pos++;
    }
    while (tmp[pos] == ' ' || tmp[pos] == '\t') pos++;
    if (tmp[pos] == '@') {
        pos++;
        trim_copy(tmp + pos, r->url, sizeof(r->url));
        r->has_url = 1;
        return 0;
    }
    if (tmp[pos] == '(') {
        pos++;
        size_t se = pos;
        while (tmp[se] != 0 && tmp[se] != ')') se++;
        char inner[256];
        size_t il = se - pos;
        if (il >= sizeof(inner)) il = sizeof(inner) - 1;
        memcpy(inner, tmp + pos, il);
        inner[il] = 0;
        size_t o = 0;
        for (size_t i = 0; inner[i] != 0 && o + 1 < sizeof(r->spec); i++)
            if (inner[i] != ' ' && inner[i] != '\t') r->spec[o++] = inner[i];
        r->spec[o] = 0;
    } else {
        size_t o = 0;
        for (; tmp[pos] != 0 && o + 1 < sizeof(r->spec); pos++) {
            if (tmp[pos] == ' ' || tmp[pos] == '\t') continue;
            if (tmp[pos] == '-' && tmp[pos + 1] == '-') break;
            r->spec[o++] = tmp[pos];
        }
        r->spec[o] = 0;
    }
    return 0;
}

static int marker_atom_eval(const char *atom) {
    char a[256];
    trim_copy(atom, a, sizeof(a));
    if (a[0] == 0) return 1;
    if (strstr(a, "extra") != (char *)0) return 0;
    static const char *ops[7] = {"==", "!=", "<=", ">=", "~=", "<", ">"};
    int found = -1;
    CPLUS_NULLABLE const char *op_pos = (char *)0;
    int op_len = 0;
    for (int i = 0; i < 7; i++) {
        const char *q = strstr(a, ops[i]);
        if (q != (const char *)0) { found = i; op_pos = q; op_len = (int)strlen(ops[i]); break; }
    }
    if (found < 0) return 1;
    char lhs[64];
    size_t ll = (size_t)(op_pos - a);
    if (ll >= sizeof(lhs)) ll = sizeof(lhs) - 1;
    memcpy(lhs, a, ll);
    lhs[ll] = 0;
    char var[64];
    trim_copy(lhs, var, sizeof(var));
    char rhs[128];
    trim_copy(op_pos + op_len, rhs, sizeof(rhs));
    size_t rl = strlen(rhs);
    if (rl >= 2 && (rhs[0] == '"' || rhs[0] == '\'') && rhs[rl - 1] == rhs[0]) {
        memmove(rhs, rhs + 1, rl - 2);
        rhs[rl - 2] = 0;
    }
    char val[64] = "";
    if (strcmp(var, "python_version") == 0) snprintf(val, sizeof(val), "%s", g_pyver);
    else if (strcmp(var, "python_full_version") == 0) snprintf(val, sizeof(val), "%s", g_pyfull);
    else if (strcmp(var, "sys_platform") == 0) snprintf(val, sizeof(val), "%s", CPIP_SYS_PLATFORM);
    else if (strcmp(var, "os_name") == 0) snprintf(val, sizeof(val), "%s", CPIP_OS_NAME);
    else if (strcmp(var, "platform_system") == 0) {
#if defined(_WIN32)
        snprintf(val, sizeof(val), "Windows");
#elif defined(__APPLE__)
        snprintf(val, sizeof(val), "Darwin");
#else
        snprintf(val, sizeof(val), "Linux");
#endif
    } else if (strcmp(var, "platform_machine") == 0) {
#if defined(__aarch64__) || defined(__arm64__)
        snprintf(val, sizeof(val), "arm64");
#else
        snprintf(val, sizeof(val), "x86_64");
#endif
    } else if (strcmp(var, "implementation_name") == 0) snprintf(val, sizeof(val), "cpython");
    else if (strcmp(var, "platform_python_implementation") == 0) snprintf(val, sizeof(val), "CPython");
    else if (strcmp(var, "implementation_version") == 0) snprintf(val, sizeof(val), "%s", g_pyver);
    else return 1;
    int is_ver = strstr(var, "version") != (char *)0;
    int c = 0;
    if (is_ver) {
        PepVer av;
        PepVer bv;
        if (av.parse(val) == 0 && bv.parse(rhs) == 0) c = av.compare(&bv);
        else c = strcmp(val, rhs);
    } else {
        c = strcmp(val, rhs);
    }
    if (found == 0) return c == 0;
    if (found == 1) return c != 0;
    if (found == 2) return c <= 0;
    if (found == 3 || found == 4) return c >= 0;
    if (found == 5) return c < 0;
    return c > 0;
}

static int marker_eval(const char *marker) {
    if (marker == (const char *)0 || marker[0] == 0) return 1;
    char m[512];
    trim_copy(marker, m, sizeof(m));
    if (strstr(m, "extra") != (char *)0) return 0;
    char *p = m;
    int any = 0;
    while (*p != 0) {
        char *orpos = strstr(p, " or ");
        if (orpos != (char *)0) *orpos = 0;
        char *q = p;
        int group = 1;
        while (*q != 0) {
            char *andpos = strstr(q, " and ");
            if (andpos != (char *)0) *andpos = 0;
            if (!marker_atom_eval(q)) group = 0;
            if (andpos == (char *)0) break;
            q = andpos + 5;
        }
        if (group) any = 1;
        if (orpos == (char *)0) break;
        p = orpos + 4;
    }
    return any;
}

/* ------------------------------------------------------------------ */
/* Installed distribution scan (pip-style *.dist-info directories)     */
/* ------------------------------------------------------------------ */

#define CPIP_MAX_INSTALLED 512
typedef struct {
    char name[128];
    char norm[128];
    char version[64];
    char distinfo[256];
    char location[1024];
    char summary[256];
    char home_page[256];
    char author[256];
    char author_email[256];
    char license[256];
    char requires[3072];
} InstalledPkg;
static InstalledPkg g_installed[CPIP_MAX_INSTALLED];
static int g_installed_count = 0;

static void scan_installed(const char *target) {
    g_installed_count = 0;
    DIR *d = opendir(target);
    if (d == (DIR *)0) return;
    struct dirent *de;
    while ((de = readdir(d)) != (struct dirent *)0) {
        if (g_installed_count >= CPIP_MAX_INSTALLED) break;
        size_t nl = strlen(de->d_name);
        if (nl <= 10 || strcmp(de->d_name + nl - 10, ".dist-info") != 0) continue;
        char ddir[2048], mpath[2048];
        if (path_join(ddir, sizeof(ddir), target, de->d_name) != 0) continue;
        if (!path_is_dir(ddir)) continue;
        if (path_join(mpath, sizeof(mpath), ddir, "METADATA") != 0) continue;
        Buf raw = Buf();
        if (read_file(mpath, &raw) != 0) { raw.drop(); continue; }
        const char *t = raw.cstr();
        size_t tl = raw.size();
        InstalledPkg *p = &g_installed[g_installed_count];
        memset(p, 0, sizeof(*p));
        if (meta_header_get(t, tl, "Name", p->name, sizeof(p->name)) != 0) {
            raw.drop();
            continue;
        }
        meta_header_get(t, tl, "Version", p->version, sizeof(p->version));
        meta_header_get(t, tl, "Summary", p->summary, sizeof(p->summary));
        meta_header_get(t, tl, "Home-page", p->home_page, sizeof(p->home_page));
        meta_header_get(t, tl, "Author", p->author, sizeof(p->author));
        meta_header_get(t, tl, "Author-email", p->author_email, sizeof(p->author_email));
        if (meta_header_get(t, tl, "License", p->license, sizeof(p->license)) != 0)
            meta_header_get(t, tl, "License-Expression", p->license, sizeof(p->license));
        meta_header_collect(t, tl, "Requires-Dist", p->requires, sizeof(p->requires));
        snprintf(p->distinfo, sizeof(p->distinfo), "%s", de->d_name);
        snprintf(p->location, sizeof(p->location), "%s", target);
        norm_name(p->name, p->norm, sizeof(p->norm));
        raw.drop();
        g_installed_count++;
    }
    closedir(d);
    for (int i = 1; i < g_installed_count; i++) {
        InstalledPkg key = g_installed[i];
        int j = i - 1;
        while (j >= 0 && strcmp(g_installed[j].norm, key.norm) > 0) {
            g_installed[j + 1] = g_installed[j];
            j--;
        }
        g_installed[j + 1] = key;
    }
}

static CPLUS_NULLABLE InstalledPkg *find_installed_pkg(const char *name) {
    char n[128];
    norm_name(name, n, sizeof(n));
    for (int i = 0; i < g_installed_count; i++)
        if (strcmp(g_installed[i].norm, n) == 0) return &g_installed[i];
    return (InstalledPkg *)0;
}

static int record_load(const InstalledPkg *p, Buf *out) {
    char ddir[2048], rp[2048];
    if (path_join(ddir, sizeof(ddir), p->location, p->distinfo) != 0) return -1;
    if (path_join(rp, sizeof(rp), ddir, "RECORD") != 0) return -1;
    return read_file(rp, out);
}

static int rm_rf(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d != (DIR *)0) {
            struct dirent *de;
            while ((de = readdir(d)) != (struct dirent *)0) {
                if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
                char child[2048];
                if (path_join(child, sizeof(child), path, de->d_name) == 0) rm_rf(child);
            }
            closedir(d);
        }
        return rmdir(path);
    }
    return remove(path);
}

/* ------------------------------------------------------------------ */
/* Cache helpers                                                      */
/* ------------------------------------------------------------------ */

static const char *cache_root_dir(void) {
    if (g_cache_buf[0] != 0) return g_cache_buf;
    const char *env = getenv("CPIP_CACHE_DIR");
    if (env != (const char *)0 && env[0] != 0) {
        snprintf(g_cache_buf, sizeof(g_cache_buf), "%s", env);
        return g_cache_buf;
    }
    const char *home = getenv("HOME");
    if (home == (const char *)0 || home[0] == 0) home = getenv("USERPROFILE");
    if (home == (const char *)0 || home[0] == 0) home = ".";
    snprintf(g_cache_buf, sizeof(g_cache_buf), "%s/.cache/cpip", home);
    return g_cache_buf;
}

static void format_size(long long bytes, char *out, size_t cap) {
    if (bytes < 1024) snprintf(out, cap, "%lld bytes", bytes);
    else if (bytes < 1024LL * 1024LL) snprintf(out, cap, "%.1f kB", (double)bytes / 1024.0);
    else if (bytes < 1024LL * 1024LL * 1024LL) snprintf(out, cap, "%.1f MB", (double)bytes / 1048576.0);
    else snprintf(out, cap, "%.1f GB", (double)bytes / 1073741824.0);
}

static int wild_match(const char *pat, const char *str) {
    if (*pat == 0) return *str == 0;
    if (*pat == '*') {
        for (const char *s = str;; s++) {
            if (wild_match(pat + 1, s)) return 1;
            if (*s == 0) break;
        }
        return 0;
    }
    if (*str == 0) return 0;
    char a = *pat, b = *str;
    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    if (a == '?' || a == b) return wild_match(pat + 1, str + 1);
    return 0;
}

typedef struct {
    char key[64];
    char name[128];
    char version[64];
    long long bytes;
    int nfiles;
} CacheEntry;
static CacheEntry g_cache_entries[512];
static int g_cache_entry_count = 0;

static int cache_meta_read(const char *cdir, char *name, size_t ncap, char *version, size_t vcap,
                           long long *bytes_out, int *nfiles_out) {
    char mpath[2048];
    if (path_join(mpath, sizeof(mpath), cdir, "meta.txt") != 0) return -1;
    Buf raw = Buf();
    if (read_file(mpath, &raw) != 0) { raw.drop(); return -1; }
    name[0] = 0;
    version[0] = 0;
    long long bytes = 0;
    int nf = 0;
    const char *t = raw.cstr();
    size_t plen = raw.size();
    size_t i = 0;
    while (i < plen) {
        size_t ls = i;
        while (i < plen && t[i] != '\n') i++;
        size_t le = i;
        if (i < plen) i++;
        if (le > ls && t[le - 1] == '\r') le--;
        size_t ll = le - ls;
        if (ll == 0) continue;
        char line[1024];
        size_t cp = ll < sizeof(line) - 1 ? ll : sizeof(line) - 1;
        memcpy(line, t + ls, cp);
        line[cp] = 0;
        if (starts_with(line, "name=")) snprintf(name, ncap, "%s", line + 5);
        else if (starts_with(line, "version=")) snprintf(version, vcap, "%s", line + 8);
        else if (starts_with(line, "file\t")) {
            nf++;
            char *t2 = strchr(line + 5, '\t');
            if (t2 != (char *)0) {
                char *t3 = strchr(t2 + 1, '\t');
                if (t3 != (char *)0) bytes += strtoll(t3 + 1, (char **)0, 10);
            }
        }
    }
    raw.drop();
    if (bytes_out != (long long *)0) *bytes_out = bytes;
    if (nfiles_out != (int *)0) *nfiles_out = nf;
    return name[0] != 0 ? 0 : -1;
}

static int cache_scan(void) {
    g_cache_entry_count = 0;
    char root[2048];
    if (path_join(root, sizeof(root), cache_root_dir(), "unpacked") != 0) return 0;
    DIR *d = opendir(root);
    if (d == (DIR *)0) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != (struct dirent *)0) {
        if (g_cache_entry_count >= 512) break;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char cdir[2048];
        if (path_join(cdir, sizeof(cdir), root, de->d_name) != 0) continue;
        if (!path_is_dir(cdir)) continue;
        CacheEntry *ce = &g_cache_entries[g_cache_entry_count];
        memset(ce, 0, sizeof(*ce));
        snprintf(ce->key, sizeof(ce->key), "%s", de->d_name);
        if (cache_meta_read(cdir, ce->name, sizeof(ce->name), ce->version, sizeof(ce->version),
                            &ce->bytes, &ce->nfiles) != 0)
            continue;
        g_cache_entry_count++;
    }
    closedir(d);
    for (int i = 1; i < g_cache_entry_count; i++) {
        CacheEntry key = g_cache_entries[i];
        int j = i - 1;
        while (j >= 0 && strcmp(g_cache_entries[j].name, key.name) > 0) {
            g_cache_entries[j + 1] = g_cache_entries[j];
            j--;
        }
        g_cache_entries[j + 1] = key;
    }
    return g_cache_entry_count;
}

/* ------------------------------------------------------------------ */
/* Python environment discovery (--python / --prefix)                 */
/* ------------------------------------------------------------------ */

static int venv_site_packages(const char *python, char *venv_out, size_t vcap,
                              char *pyver_out, size_t pcap, char *pyfull_out, size_t fcap,
                              char *sp_out, size_t scap) {
    char vroot[1024];
    vroot[0] = 0;
    struct stat st;
    if (stat(python, &st) == 0 && !S_ISDIR(st.st_mode)) {
        char tmp[1024];
        snprintf(tmp, sizeof(tmp), "%s", python);
        char *s1 = strrchr(tmp, '/');
        if (s1 != (char *)0) {
            *s1 = 0;
            char *s2 = strrchr(tmp, '/');
            if (s2 != (char *)0) {
                *s2 = 0;
                snprintf(vroot, sizeof(vroot), "%s", tmp);
            }
        }
    } else {
        snprintf(vroot, sizeof(vroot), "%s", python);
    }
    if (vroot[0] == 0) return -1;
    char cfg[2048];
    if (path_join(cfg, sizeof(cfg), vroot, "pyvenv.cfg") == 0 && path_exists(cfg)) {
        Buf raw = Buf();
        if (read_file(cfg, &raw) == 0) {
            const char *t = raw.cstr();
            size_t plen = raw.size();
            size_t i = 0;
            while (i < plen) {
                size_t ls = i;
                while (i < plen && t[i] != '\n') i++;
                size_t le = i;
                if (i < plen) i++;
                if (le > ls && t[le - 1] == '\r') le--;
                size_t ll = le - ls;
                if (ll == 0) continue;
                char line[512];
                size_t cp = ll < sizeof(line) - 1 ? ll : sizeof(line) - 1;
                memcpy(line, t + ls, cp);
                line[cp] = 0;
                if (starts_with(line, "version") || starts_with(line, "version_info")) {
                    char *eq = strchr(line, '=');
                    if (eq == (char *)0) continue;
                    char vbuf[128];
                    trim_copy(eq + 1, vbuf, sizeof(vbuf));
                    long major = 0, minor = 0, patch = 0;
                    const char *q = vbuf;
                    int nf = 0;
                    while (*q >= '0' && *q <= '9') { major = major * 10 + (*q - '0'); q++; }
                    if (*q == '.') {
                        q++;
                        while (*q >= '0' && *q <= '9') { minor = minor * 10 + (*q - '0'); q++; }
                        nf = 2;
                        if (*q == '.') {
                            q++;
                            while (*q >= '0' && *q <= '9') { patch = patch * 10 + (*q - '0'); q++; }
                            nf = 3;
                        }
                    }
                    if (nf >= 2) {
                        snprintf(pyver_out, pcap, "%ld.%ld", major, minor);
                        if (nf >= 3) snprintf(pyfull_out, fcap, "%ld.%ld.%ld", major, minor, patch);
                        else snprintf(pyfull_out, fcap, "%ld.%ld.0", major, minor);
                        break;
                    }
                }
            }
            raw.drop();
        }
    }
    if (pyver_out[0] == 0) {
        char libdir[2048];
        if (path_join(libdir, sizeof(libdir), vroot, "lib") == 0) {
            DIR *d = opendir(libdir);
            if (d != (DIR *)0) {
                struct dirent *de;
                while ((de = readdir(d)) != (struct dirent *)0) {
                    if (!starts_with(de->d_name, "python")) continue;
                    char cand[2048], sp2[2048];
                    if (path_join(cand, sizeof(cand), libdir, de->d_name) == 0 &&
                        path_join(sp2, sizeof(sp2), cand, "site-packages") == 0 &&
                        path_is_dir(sp2)) {
                        snprintf(pyver_out, pcap, "%s", de->d_name + 6);
                        if (pyfull_out[0] == 0) {
                            snprintf(pyfull_out, fcap, "%s.0", de->d_name + 6);
                        }
                        snprintf(sp_out, scap, "%s", sp2);
                        closedir(d);
                        if (venv_out) snprintf(venv_out, vcap, "%s", vroot);
                        return 0;
                    }
                }
                closedir(d);
            }
        }
    }
    if (pyver_out[0] != 0) {
        if (path_join(sp_out, scap, vroot, "lib") == 0) {
            /* append pythonX.Y/site-packages */
            char tmp[2048];
            snprintf(tmp, sizeof(tmp), "%s/lib/python%s/site-packages", vroot, pyver_out);
            if (strlen(tmp) < scap) {
                strcpy(sp_out, tmp);
                if (venv_out) snprintf(venv_out, vcap, "%s", vroot);
                if (path_is_dir(sp_out)) return 0;
            }
        }
    }
    char win_sp[2048];
    if (path_join(win_sp, sizeof(win_sp), vroot, "Lib") == 0) {
        if (path_join(sp_out, scap, win_sp, "site-packages") == 0 && path_is_dir(sp_out)) {
            if (venv_out) snprintf(venv_out, vcap, "%s", vroot);
            return 0;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Wheel lookup across --wheelhouse and --find-links directories      */
/* ------------------------------------------------------------------ */

static void scan_dir_best(const char *dir, const char *req_norm, const char *spec, char *best,
                          size_t cap, char *bver, size_t vcap, int *found) {
    DIR *d = opendir(dir);
    if (d == (DIR *)0) return;
    struct dirent *de;
    while ((de = readdir(d)) != (struct dirent *)0) {
        const char *fname = de->d_name;
        size_t fl = strlen(fname);
        if (fl <= 4 || strcmp(fname + fl - 4, ".whl") != 0) continue;
        char wn[256], wv[128];
        if (wheel_parse_name(fname, wn, sizeof(wn), wv, sizeof(wv)) != 0) continue;
        char wnorm[256];
        norm_name(wn, wnorm, sizeof(wnorm));
        if (strcmp(wnorm, req_norm) != 0) continue;
        if (spec != (const char *)0 && spec[0] != 0 && !pep440_spec_match(wv, spec)) continue;
        if (!*found || version_cmp(wv, bver) > 0) {
            char cand[2048];
            if (path_join(cand, sizeof(cand), dir, fname) != 0) continue;
            snprintf(best, cap, "%s", cand);
            snprintf(bver, vcap, "%s", wv);
            *found = 1;
        }
    }
    closedir(d);
}

static int wheel_find_spec(const char *req_norm, const char *spec, char *out, size_t cap) {
    char best[2048];
    best[0] = 0;
    char bver[128];
    bver[0] = 0;
    int found = 0;
    scan_dir_best(g_wheelhouse, req_norm, spec, best, sizeof(best), bver, sizeof(bver), &found);
    for (int i = 0; i < g_nlinks; i++)
        scan_dir_best(g_links[i], req_norm, spec, best, sizeof(best), bver, sizeof(bver), &found);
    if (!found) return 0;
    snprintf(out, cap, "%s", best);
    return 1;
}

/* Open a wheel and confirm METADATA + RECORD exist; optionally return Requires-Dist. */
static int wheel_validate(const char *wheelpath, char *requires_out, size_t rcap) {
    Zip z = Zip();
    const char *err = "";
    if (zip_open(&z, wheelpath, &err) != 0) {
        z.drop();
        return -1;
    }
    Buf meta = Buf();
    int have_meta = 0, have_record = 0;
    int zcount = z.count;
    for (int i = 0; i < zcount; i++) {
        ZipEntry ep = z.entries.at((size_t)i);
        size_t nl = strlen(ep.name);
        if (nl > 9 && strcmp(ep.name + nl - 9, "/METADATA") == 0) {
            if (zip_extract(&z, &ep, &meta, &err) == 0) have_meta = 1;
        } else if (nl > 7 && strcmp(ep.name + nl - 7, "/RECORD") == 0) {
            have_record = 1;
        }
    }
    if (!have_meta || !have_record) {
        meta.drop();
        z.drop();
        return -1;
    }
    if (requires_out != (char *)0)
        meta_header_collect((const char *)meta.bytes(), meta.size(), "Requires-Dist", requires_out, rcap);
    meta.drop();
    z.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* Install with dependency resolution and warm cache                  */
/* ------------------------------------------------------------------ */

typedef struct {
    char target[1024];
    int no_deps;
    int force_reinstall;
    int quiet;
    int dry_run;
    int installing;
    char seen[64][128];
    int nseen;
} InstallCtx;
static InstallCtx g_inst;
static int install_requirement_text(const char *text, int depth);

static int warm_install_from_cache(const char *cdir, const char *target, int quiet,
                                   char *name_out, size_t ncap, char *ver_out, size_t vcap,
                                   char *requires_out, size_t rcap) {
    char mpath[2048];
    if (path_join(mpath, sizeof(mpath), cdir, "meta.txt") != 0) return -1;
    Buf raw = Buf();
    if (read_file(mpath, &raw) != 0) { raw.drop(); return -1; }
    char name[128] = "", version[64] = "", distinfo[256] = "", wheel[256] = "";
    g_nrecs = 0;
    const char *t = raw.cstr();
    size_t plen = raw.size();
    size_t i = 0;
    size_t total = 0;
    mkdir_p(target);
    while (i < plen) {
        size_t ls = i;
        while (i < plen && t[i] != '\n') i++;
        size_t le = i;
        if (i < plen) i++;
        if (le > ls && t[le - 1] == '\r') le--;
        size_t ll = le - ls;
        if (ll == 0) continue;
        char line[1024];
        size_t cp = ll < sizeof(line) - 1 ? ll : sizeof(line) - 1;
        memcpy(line, t + ls, cp);
        line[cp] = 0;
        if (starts_with(line, "name=")) snprintf(name, sizeof(name), "%s", line + 5);
        else if (starts_with(line, "version=")) snprintf(version, sizeof(version), "%s", line + 8);
        else if (starts_with(line, "distinfo=")) snprintf(distinfo, sizeof(distinfo), "%s", line + 9);
        else if (starts_with(line, "wheel=")) snprintf(wheel, sizeof(wheel), "%s", line + 6);
        else if (starts_with(line, "file\t")) {
            char *f1 = line + 5;
            char *t1 = strchr(f1, '\t');
            if (t1 == (char *)0) continue;
            *t1 = 0;
            char *f2 = t1 + 1;
            char *t2 = strchr(f2, '\t');
            if (t2 == (char *)0) continue;
            *t2 = 0;
            char *f3 = t2 + 1;
            long long sz = strtoll(f3, (char **)0, 10);
            char cf[2048], cs[2048], cd[2048];
            if (path_join(cf, sizeof(cf), cdir, "files") == 0 &&
                path_join(cs, sizeof(cs), cf, f1) == 0 &&
                path_join(cd, sizeof(cd), target, f1) == 0) {
                if (copy_file_bytes(cs, cd) == 0) total += (size_t)sz;
            }
            if (g_nrecs < CPIP_MAX_FILES) {
                memset(&g_recs[g_nrecs], 0, sizeof(FileRec));
                snprintf(g_recs[g_nrecs].path, sizeof(g_recs[g_nrecs].path), "%s", f1);
                snprintf(g_recs[g_nrecs].sha_hex, sizeof(g_recs[g_nrecs].sha_hex), "%s", f2);
                g_recs[g_nrecs].size = sz;
                g_nrecs++;
            }
        }
    }
    raw.drop();
    if (name[0] == 0) return -1;
    manifest_update(target, name, version, wheel, g_recs, g_nrecs);
    if (requires_out != (char *)0 && rcap > 0) {
        requires_out[0] = 0;
        if (distinfo[0] != 0) {
            char ddir[2048], mp2[2048];
            if (path_join(ddir, sizeof(ddir), target, distinfo) == 0 &&
                path_join(mp2, sizeof(mp2), ddir, "METADATA") == 0) {
                Buf mraw = Buf();
                if (read_file(mp2, &mraw) == 0)
                    meta_header_collect(mraw.cstr(), mraw.size(), "Requires-Dist", requires_out, rcap);
                mraw.drop();
            }
        }
    }
    if (name_out != (char *)0) snprintf(name_out, ncap, "%s", name);
    if (ver_out != (char *)0) snprintf(ver_out, vcap, "%s", version);
    if (!quiet)
        printf("Installed %s-%s (%d files, %zu bytes) into %s\n", name, version, g_nrecs, total, target);
    return 0;
}

static int install_one_wheel(const char *wheelpath, int depth) {
    char fname[256], fver[128];
    if (wheel_parse_name(wheelpath, fname, sizeof(fname), fver, sizeof(fver)) != 0) {
        fprintf(stderr, "ERROR: not a wheel file: %s\n", wheelpath);
        return 1;
    }
    char fnorm[256];
    norm_name(fname, fnorm, sizeof(fnorm));
    scan_installed(g_inst.target);
    InstalledPkg *ip = find_installed_pkg(fnorm);
    if (ip != (InstalledPkg *)0 && !g_inst.force_reinstall && strcmp(ip->version, fver) == 0) {
        if (!g_inst.quiet)
            printf("Requirement already satisfied: %s in %s (%s)\n", ip->name, g_inst.target, ip->version);
        return 0;
    }
    char cdir[2048];
    cdir[0] = 0;
    char ckey[80];
    if (!g_cache_disabled && cache_key_for_wheel(wheelpath, ckey, sizeof(ckey)) == 0) {
        char root[2048];
        if (path_join(root, sizeof(root), cache_root_dir(), "unpacked") == 0 &&
            path_join(cdir, sizeof(cdir), root, ckey) == 0) {
            char meta[2048];
            if (path_join(meta, sizeof(meta), cdir, "meta.txt") != 0 || !path_exists(meta)) cdir[0] = 0;
        } else {
            cdir[0] = 0;
        }
    }
    char iname[128] = "", iver[64] = "";
    char requires[4096];
    requires[0] = 0;
    int rc;
    if (cdir[0] != 0) {
        rc = warm_install_from_cache(cdir, g_inst.target, g_inst.quiet, iname, sizeof(iname), iver,
                                     sizeof(iver), requires, sizeof(requires));
        if (rc != 0) {
            /* fall back to a fresh unpack when the cache entry is incomplete */
            char croot[2048];
            CPLUS_NULLABLE const char *cr = (const char *)0;
            if (!g_cache_disabled) {
                snprintf(croot, sizeof(croot), "%s", cache_root_dir());
                cr = croot;
            }
            rc = install_wheel(wheelpath, g_inst.target, g_inst.quiet, cr, iname, sizeof(iname), iver,
                               sizeof(iver), requires, sizeof(requires));
        }
    } else {
        char croot[2048];
        CPLUS_NULLABLE const char *cr = (const char *)0;
        if (!g_cache_disabled) {
            snprintf(croot, sizeof(croot), "%s", cache_root_dir());
            cr = croot;
        }
        rc = install_wheel(wheelpath, g_inst.target, g_inst.quiet, cr, iname, sizeof(iname), iver,
                           sizeof(iver), requires, sizeof(requires));
    }
    if (rc != 0) return rc;
    if (!g_inst.no_deps && depth < 8) {
        char copy[4096];
        snprintf(copy, sizeof(copy), "%s", requires);
        char *p = copy;
        while (*p != 0) {
            char *nl = strchr(p, '\n');
            if (nl != (char *)0) *nl = 0;
            char line[512];
            trim_copy(p, line, sizeof(line));
            if (line[0] != 0) {
                Req pr;
                if (req_parse(line, &pr) == 0 && marker_eval(pr.marker)) {
                    scan_installed(g_inst.target);
                    InstalledPkg *dep = find_installed_pkg(pr.norm);
                    int ok = 0;
                    if (dep != (InstalledPkg *)0)
                        ok = (pr.spec[0] == 0) || pep440_spec_match(dep->version, pr.spec);
                    if (!ok) {
                        if (install_requirement_text(line, depth + 1) != 0) return 1;
                    }
                }
            }
            if (nl == (char *)0) break;
            p = nl + 1;
        }
    }
    return 0;
}

static int install_requirement_text(const char *text, int depth) {
    char trimmed[512];
    trim_copy(text, trimmed, sizeof(trimmed));
    if (trimmed[0] == 0) return 0;
    struct stat st;
    if (stat(trimmed, &st) == 0 && !S_ISDIR(st.st_mode) && ends_with(trimmed, ".whl")) {
        if (!g_inst.quiet) printf("Processing %s\n", trimmed);
        return install_one_wheel(trimmed, depth);
    }
    Req r;
    if (req_parse(trimmed, &r) != 0) {
        fprintf(stderr, "ERROR: Invalid requirement: '%s'\n", trimmed);
        return 1;
    }
    if (!marker_eval(r.marker)) return 0;
    char wheelpath[2048];
    int found = 0;
    if (r.has_url) {
        const char *u = r.url;
        if (starts_with(u, "file://")) u += 7;
        if (path_exists(u)) {
            snprintf(wheelpath, sizeof(wheelpath), "%s", u);
            found = 1;
        }
    } else {
        found = wheel_find_spec(r.norm, r.spec, wheelpath, sizeof(wheelpath));
    }
    if (!found) {
        fprintf(stderr, "ERROR: No matching distribution found for %s\n", trimmed);
        return 1;
    }
    if (g_inst.dry_run) {
        if (!g_inst.quiet) printf("Would install %s\n", r.name);
        return 0;
    }
    if (!g_inst.quiet) printf("Collecting %s\n", trimmed);
    return install_one_wheel(wheelpath, depth);
}

/* ------------------------------------------------------------------ */
/* Commands                                                           */
/* ------------------------------------------------------------------ */

static CPLUS_NULLABLE const char *opt_value(int argc, char **argv, int *i, const char *arg, const char *name) {
    size_t nl = strlen(name);
    if (strncmp(arg, name, nl) == 0 && arg[nl] == '=') return arg + nl + 1;
    if (strcmp(arg, name) == 0 && *i + 1 < argc) {
        (*i)++;
        return argv[*i];
    }
    return (const char *)0;
}

static int resolve_target_opt(GlobalOpts *g, CPLUS_NULLABLE const char *target_opt,
                              CPLUS_NULLABLE const char *prefix_opt, char *out, size_t cap) {
    (void)g;
    if (target_opt != (const char *)0 && target_opt[0] != 0) {
        if (strlen(target_opt) >= cap) return -1;
        strcpy(out, target_opt);
        return 0;
    }
    if (prefix_opt != (const char *)0 && prefix_opt[0] != 0) {
        char pyver[32];
        snprintf(pyver, sizeof(pyver), "%s", g_pyver[0] ? g_pyver : "3.12");
        snprintf(out, cap, "%s/lib/python%s/site-packages", prefix_opt, pyver);
        return 0;
    }
    if (g->python != (const char *)0 && g->python[0] != 0) {
        char vroot[1024], pyver[32] = "", pyfull[32] = "", sp[1024];
        if (venv_site_packages(g->python, vroot, sizeof(vroot), pyver, sizeof(pyver), pyfull,
                               sizeof(pyfull), sp, sizeof(sp)) != 0) {
            fprintf(stderr, "ERROR: Could not find a Python environment at '%s'\n", g->python);
            return -1;
        }
        snprintf(g_pyver, sizeof(g_pyver), "%s", pyver);
        snprintf(g_pyfull, sizeof(g_pyfull), "%s", pyfull);
        snprintf(out, cap, "%s", sp);
        return 0;
    }
    const char *env = getenv("CPIP_TARGET");
    if (env != (const char *)0 && env[0] != 0) {
        snprintf(out, cap, "%s", env);
        return 0;
    }
    snprintf(out, cap, ".cpip");
    return 0;
}

static int read_requirements_file(const char *path, char *out, size_t cap, int depth) {
    Buf raw = Buf();
    if (read_file(path, &raw) != 0) {
        fprintf(stderr, "ERROR: Could not open requirements file: [Errno 2] No such file or directory: '%s'\n", path);
        raw.drop();
        return -1;
    }
    const char *t = raw.cstr();
    size_t plen = raw.size();
    size_t i = 0;
    size_t olen = strlen(out);
    while (i < plen) {
        size_t ls = i;
        while (i < plen && t[i] != '\n') i++;
        size_t le = i;
        if (i < plen) i++;
        if (le > ls && t[le - 1] == '\r') le--;
        size_t ll = le - ls;
        if (ll == 0) continue;
        char line[1024];
        size_t cp = ll < sizeof(line) - 1 ? ll : sizeof(line) - 1;
        memcpy(line, t + ls, cp);
        line[cp] = 0;
        char *hash = strchr(line, '#');
        if (hash != (char *)0) *hash = 0;
        char trimmed[1024];
        trim_copy(line, trimmed, sizeof(trimmed));
        if (trimmed[0] == 0) continue;
        if (starts_with(trimmed, "-r ") || starts_with(trimmed, "--requirement ")) {
            if (depth < 8) {
                const char *p2 = trimmed + (starts_with(trimmed, "-r ") ? 3 : 14);
                char sub[1024];
                trim_copy(p2, sub, sizeof(sub));
                read_requirements_file(sub, out, cap, depth + 1);
            }
            continue;
        }
        if (trimmed[0] == '-') {
            /* options such as --find-links=..., --hash=..., -e: ignored here */
            continue;
        }
        if (strlen(trimmed) + olen + 2 >= cap) break;
        memcpy(out + olen, trimmed, strlen(trimmed));
        olen += strlen(trimmed);
        out[olen++] = '\n';
        out[olen] = 0;
    }
    raw.drop();
    return 0;
}

static int cmd_install(int argc, char **argv, GlobalOpts *g) {
    CPLUS_NULLABLE const char *target_opt = (const char *)0;
    CPLUS_NULLABLE const char *prefix_opt = (const char *)0;
    char req_buf[16384];
    req_buf[0] = 0;
    int no_deps = 0, force = 0, quiet = g->quiet, dry_run = 0;
    const char *wh = g_wheelhouse;
    char wh_buf[1024];
    snprintf(wh_buf, sizeof(wh_buf), "%s", wh);
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        const char *v;
        if (strcmp(a, "--") == 0) continue;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("Usage: cpip install [options] <package|wheel|requirements>\n");
            printf("  --wheelhouse DIR  --find-links/-f DIR  -r/--requirement FILE\n");
            printf("  --no-deps  --force-reinstall  --target/-t DIR  --prefix DIR\n");
            printf("  --python VENV  --no-compile  --dry-run  --no-cache-dir  --cache-dir DIR\n");
            return 0;
        }
        if ((v = opt_value(argc, argv, &i, a, "--wheelhouse")) != (const char *)0) {
            snprintf(wh_buf, sizeof(wh_buf), "%s", v);
            wh = wh_buf;
        } else if ((v = opt_value(argc, argv, &i, a, "--find-links")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "-f")) != (const char *)0) {
            if (g_nlinks < 8 && strlen(v) < sizeof(g_links[0])) snprintf(g_links[g_nlinks++], sizeof(g_links[0]), "%s", v);
        } else if ((v = opt_value(argc, argv, &i, a, "--target")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "-t")) != (const char *)0) {
            target_opt = v;
        } else if ((v = opt_value(argc, argv, &i, a, "--prefix")) != (const char *)0) {
            prefix_opt = v;
        } else if ((v = opt_value(argc, argv, &i, a, "--python")) != (const char *)0) {
            g->python = v;
        } else if ((v = opt_value(argc, argv, &i, a, "--requirement")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "-r")) != (const char *)0) {
            read_requirements_file(v, req_buf, sizeof(req_buf), 0);
        } else if (strcmp(a, "--no-deps") == 0 || strcmp(a, "--no-dependencies") == 0) {
            no_deps = 1;
        } else if (strcmp(a, "--force-reinstall") == 0) {
            force = 1;
        } else if (strcmp(a, "-U") == 0 || strcmp(a, "--upgrade") == 0) {
            /* offline: still replaces with the newest wheel available */
        } else if (strcmp(a, "-I") == 0 || strcmp(a, "--ignore-installed") == 0) {
            force = 1;
        } else if (strcmp(a, "--no-compile") == 0) {
            /* no bytecode is compiled; accepted for CLI compatibility */
        } else if (strcmp(a, "--dry-run") == 0) {
            dry_run = 1;
        } else if (strcmp(a, "--no-cache-dir") == 0) {
            g_cache_disabled = 1;
        } else if ((v = opt_value(argc, argv, &i, a, "--cache-dir")) != (const char *)0) {
            snprintf(g_cache_buf, sizeof(g_cache_buf), "%s", v);
        } else if (strcmp(a, "--no-index") == 0 || strcmp(a, "--pre") == 0 ||
                   strcmp(a, "--prefer-binary") == 0 || strcmp(a, "--user") == 0 ||
                   strcmp(a, "--break-system-packages") == 0 || strcmp(a, "--no-build-isolation") == 0 ||
                   strcmp(a, "--build-isolation") == 0 || strcmp(a, "--no-warn-script-location") == 0 ||
                   strcmp(a, "--no-warn-conflicts") == 0 || strcmp(a, "--ignore-requires-python") == 0 ||
                   strcmp(a, "--no-input") == 0 || strcmp(a, "--no-color") == 0 ||
                   strcmp(a, "--disable-pip-version-check") == 0) {
            /* accepted no-ops for offline installs */
        } else if ((v = opt_value(argc, argv, &i, a, "--constraint")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "-c")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--index-url")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "-i")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--extra-index-url")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--report")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--upgrade-strategy")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--root")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--platform")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--python-version")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--implementation")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--abi")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--only-binary")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--no-binary")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--progress-bar")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--root-user-action")) != (const char *)0) {
            (void)v;
        } else if (strcmp(a, "-q") == 0 || strcmp(a, "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(a, "-v") == 0 || strcmp(a, "--verbose") == 0) {
            /* verbose accepted */
        } else if (a[0] == '-') {
            fprintf(stderr, "ERROR: no such option: %s\n", a);
            return 2;
        } else {
            if (strlen(a) + strlen(req_buf) + 2 < sizeof(req_buf)) {
                strcat(req_buf, a);
                strcat(req_buf, "\n");
            }
        }
    }
    char target[1024];
    if (resolve_target_opt(g, target_opt, prefix_opt, target, sizeof(target)) != 0) return 1;
    if (prefix_opt != (const char *)0 || g->python != (const char *)0)
        g_write_manifest = 0;
    if (strlen(req_buf) == 0) {
        fprintf(stderr, "ERROR: You must give at least one requirement to install (see \"pip help install\")\n");
        return 1;
    }
    g_wheelhouse = wh;
    memset(&g_inst, 0, sizeof(g_inst));
    snprintf(g_inst.target, sizeof(g_inst.target), "%s", target);
    g_inst.no_deps = no_deps;
    g_inst.force_reinstall = force;
    g_inst.quiet = quiet;
    g_inst.dry_run = dry_run;
    if (!quiet) printf("Looking in wheelhouse: %s\n", wh);
    char copy[16384];
    snprintf(copy, sizeof(copy), "%s", req_buf);
    char *p = copy;
    while (*p != 0) {
        char *nl = strchr(p, '\n');
        if (nl != (char *)0) *nl = 0;
        char line[1024];
        trim_copy(p, line, sizeof(line));
        if (line[0] != 0) {
            if (install_requirement_text(line, 0) != 0) return 1;
        }
        if (nl == (char *)0) break;
        p = nl + 1;
    }
    return 0;
}

static int cmd_list(int argc, char **argv, GlobalOpts *g) {
    const char *fmt = "columns";
    CPLUS_NULLABLE const char *target_opt = (const char *)0;
    char excludes[16][128];
    int nexcl = 0;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        const char *v;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("Usage: cpip list [--format columns|freeze|json] [--path DIR] [--exclude NAME]\n");
            return 0;
        }
        if ((v = opt_value(argc, argv, &i, a, "--format")) != (const char *)0) {
            fmt = v;
        } else if (strcmp(a, "--json") == 0) {
            fmt = "json";
        } else if ((v = opt_value(argc, argv, &i, a, "--path")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--target")) != (const char *)0) {
            target_opt = v;
        } else if ((v = opt_value(argc, argv, &i, a, "--exclude")) != (const char *)0) {
            if (nexcl < 16) snprintf(excludes[nexcl++], sizeof(excludes[0]), "%s", v);
        } else if (strcmp(a, "-e") == 0 || strcmp(a, "--editable") == 0 || strcmp(a, "-l") == 0 ||
                   strcmp(a, "--local") == 0 || strcmp(a, "--user") == 0 || strcmp(a, "--not-required") == 0 ||
                   strcmp(a, "--exclude-editable") == 0 || strcmp(a, "--include-editable") == 0 ||
                   strcmp(a, "--pre") == 0 || strcmp(a, "--no-index") == 0) {
            /* accepted no-ops */
        } else if (a[0] == '-') {
            fprintf(stderr, "ERROR: no such option: %s\n", a);
            return 2;
        }
    }
    if (strcmp(fmt, "columns") != 0 && strcmp(fmt, "freeze") != 0 && strcmp(fmt, "json") != 0) {
        fprintf(stderr, "ERROR: Invalid format '%s'. Choose from: columns, freeze, json.\n", fmt);
        return 2;
    }
    char target[1024];
    if (resolve_target_opt(g, target_opt, (const char *)0, target, sizeof(target)) != 0) return 1;
    scan_installed(target);
    int idxs[CPIP_MAX_INSTALLED];
    int n = 0;
    for (int i = 0; i < g_installed_count; i++) {
        int skip = 0;
        for (int k = 0; k < nexcl; k++) {
            char en[128];
            norm_name(excludes[k], en, sizeof(en));
            if (strcmp(en, g_installed[i].norm) == 0) skip = 1;
        }
        if (!skip) idxs[n++] = i;
    }
    if (strcmp(fmt, "json") == 0) {
        Buf b = Buf();
        b.append_ch('[');
        for (int i = 0; i < n; i++) {
            if (i > 0) b.append(", ");
            b.append("{\"name\": ");
            buf_json_str(&b, g_installed[idxs[i]].name);
            b.append(", \"version\": ");
            buf_json_str(&b, g_installed[idxs[i]].version);
            b.append("}");
        }
        b.append("]\n");
        fputs(b.cstr(), stdout);
        b.drop();
        return 0;
    }
    if (strcmp(fmt, "freeze") == 0) {
        for (int i = 0; i < n; i++)
            printf("%s==%s\n", g_installed[idxs[i]].name, g_installed[idxs[i]].version);
        return 0;
    }
    if (n == 0) return 0;
    size_t w0 = strlen("Package"), w1 = strlen("Version");
    for (int i = 0; i < n; i++) {
        size_t a = strlen(g_installed[idxs[i]].name);
        size_t b = strlen(g_installed[idxs[i]].version);
        if (a > w0) w0 = a;
        if (b > w1) w1 = b;
    }
    printf("%-*s %s\n", (int)w0, "Package", "Version");
    for (size_t k = 0; k < w0; k++) putchar('-');
    putchar(' ');
    for (size_t k = 0; k < w1; k++) putchar('-');
    putchar('\n');
    for (int i = 0; i < n; i++) {
        const InstalledPkg *p = &g_installed[idxs[i]];
        printf("%-*s %s\n", (int)w0, p->name, p->version);
    }
    return 0;
}

static int cmd_freeze(int argc, char **argv, GlobalOpts *g) {
    CPLUS_NULLABLE const char *target_opt = (const char *)0;
    int include_all = 0;
    char excludes[16][128];
    int nexcl = 0;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        const char *v;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("Usage: cpip freeze [--all] [--path DIR] [--exclude NAME]\n");
            return 0;
        }
        if (strcmp(a, "--all") == 0) include_all = 1;
        else if ((v = opt_value(argc, argv, &i, a, "--path")) != (const char *)0 ||
                 (v = opt_value(argc, argv, &i, a, "--target")) != (const char *)0) target_opt = v;
        else if ((v = opt_value(argc, argv, &i, a, "--exclude")) != (const char *)0) {
            if (nexcl < 16) snprintf(excludes[nexcl++], sizeof(excludes[0]), "%s", v);
        } else if (strcmp(a, "-l") == 0 || strcmp(a, "--local") == 0 || strcmp(a, "--user") == 0 ||
                   strcmp(a, "--exclude-editable") == 0 || strcmp(a, "--require-hashes") == 0) {
            /* accepted no-ops */
        } else if (a[0] == '-') {
            fprintf(stderr, "ERROR: no such option: %s\n", a);
            return 2;
        }
    }
    char target[1024];
    if (resolve_target_opt(g, target_opt, (const char *)0, target, sizeof(target)) != 0) return 1;
    scan_installed(target);
    for (int i = 0; i < g_installed_count; i++) {
        const InstalledPkg *p = &g_installed[i];
        if (!include_all && strcmp(p->norm, "pip") == 0) continue;
        int skip = 0;
        for (int k = 0; k < nexcl; k++) {
            char en[128];
            norm_name(excludes[k], en, sizeof(en));
            if (strcmp(en, p->norm) == 0) skip = 1;
        }
        if (skip) continue;
        printf("%s==%s\n", p->name, p->version);
    }
    return 0;
}

static int cmd_show(int argc, char **argv, GlobalOpts *g) {
    int show_files = 0;
    CPLUS_NULLABLE const char *target_opt = (const char *)0;
    const char *queries[32];
    int nq = 0;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        const char *v;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("Usage: cpip show [-f|--files] <package> ...\n");
            return 0;
        }
        if (strcmp(a, "-f") == 0 || strcmp(a, "--files") == 0) show_files = 1;
        else if ((v = opt_value(argc, argv, &i, a, "--path")) != (const char *)0 ||
                 (v = opt_value(argc, argv, &i, a, "--target")) != (const char *)0) target_opt = v;
        else if (a[0] == '-') {
            fprintf(stderr, "ERROR: no such option: %s\n", a);
            return 2;
        } else if (nq < 32) queries[nq++] = a;
    }
    if (nq == 0) {
        fprintf(stderr, "WARNING: Please provide a package name or names.\n");
        return 1;
    }
    char target[1024];
    if (resolve_target_opt(g, target_opt, (const char *)0, target, sizeof(target)) != 0) return 1;
    scan_installed(target);
    InstalledPkg *found[32];
    int nf = 0;
    char missing[512];
    missing[0] = 0;
    for (int i = 0; i < nq; i++) {
        InstalledPkg *p = find_installed_pkg(queries[i]);
        if (p == (InstalledPkg *)0) {
            if (missing[0] != 0) strcat(missing, ", ");
            strcat(missing, queries[i]);
        } else {
            int dup = 0;
            for (int k = 0; k < nf; k++) if (found[k] == p) dup = 1;
            if (!dup) found[nf++] = p;
        }
    }
    if (missing[0] != 0) fprintf(stderr, "WARNING: Package(s) not found: %s\n", missing);
    if (nf == 0) return 1;
    for (int fi = 0; fi < nf; fi++) {
        InstalledPkg *p = found[fi];
        if (fi > 0) printf("---\n");
        printf("Name: %s\n", p->name);
        printf("Version: %s\n", p->version);
        printf("Summary: %s\n", p->summary);
        printf("Home-page: %s\n", p->home_page);
        printf("Author: %s\n", p->author);
        printf("Author-email: %s\n", p->author_email);
        printf("License: %s\n", p->license);
        printf("Location: %s\n", p->location);
        /* Requires: direct dependency names */
        char reqnames[1024];
        reqnames[0] = 0;
        char copy[3072];
        snprintf(copy, sizeof(copy), "%s", p->requires);
        char *q = copy;
        while (*q != 0) {
            char *nl = strchr(q, '\n');
            if (nl != (char *)0) *nl = 0;
            Req r;
            if (req_parse(q, &r) == 0 && marker_eval(r.marker)) {
                if (reqnames[0] != 0) strcat(reqnames, ", ");
                if (strlen(reqnames) + strlen(r.name) + 1 < sizeof(reqnames)) strcat(reqnames, r.name);
            }
            if (nl == (char *)0) break;
            q = nl + 1;
        }
        printf("Requires: %s\n", reqnames);
        char reqby[1024];
        reqby[0] = 0;
        for (int i = 0; i < g_installed_count; i++) {
            InstalledPkg *o = &g_installed[i];
            char ocopy[3072];
            snprintf(ocopy, sizeof(ocopy), "%s", o->requires);
            char *rq = ocopy;
            int requires_me = 0;
            while (*rq != 0) {
                char *nl = strchr(rq, '\n');
                if (nl != (char *)0) *nl = 0;
                Req r;
                if (req_parse(rq, &r) == 0 && marker_eval(r.marker) && strcmp(r.norm, p->norm) == 0)
                    requires_me = 1;
                if (nl == (char *)0) break;
                rq = nl + 1;
            }
            if (requires_me) {
                if (reqby[0] != 0) strcat(reqby, ", ");
                if (strlen(reqby) + strlen(o->name) + 1 < sizeof(reqby)) strcat(reqby, o->name);
            }
        }
        printf("Required-by: %s\n", reqby);
        if (show_files) {
            printf("Files:\n");
            Buf rec = Buf();
            if (record_load(p, &rec) != 0) {
                printf("Cannot locate RECORD or installed-files.txt\n");
            } else {
                const char *t = rec.cstr();
                size_t plen = rec.size();
                size_t i = 0;
                while (i < plen) {
                    size_t ls = i;
                    while (i < plen && t[i] != '\n') i++;
                    size_t le = i;
                    if (i < plen) i++;
                    if (le > ls && t[le - 1] == '\r') le--;
                    if (le == ls) continue;
                    char line[1024];
                    size_t cp = le - ls < sizeof(line) - 1 ? le - ls : sizeof(line) - 1;
                    memcpy(line, t + ls, cp);
                    line[cp] = 0;
                    char rpath[512], rhash[128];
                    long long rsz = -1;
                    if (record_parse_line(line, strlen(line), rpath, sizeof(rpath), rhash, sizeof(rhash), &rsz) == 0)
                        if (rpath[0] != 0) printf("  %s\n", rpath);
                }
            }
            rec.drop();
        }
    }
    return 0;
}

static int cmd_check(int argc, char **argv, GlobalOpts *g) {
    CPLUS_NULLABLE const char *target_opt = (const char *)0;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        const char *v;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("Usage: cpip check\n");
            return 0;
        }
        if ((v = opt_value(argc, argv, &i, a, "--path")) != (const char *)0 ||
            (v = opt_value(argc, argv, &i, a, "--target")) != (const char *)0) target_opt = v;
        else {
            fprintf(stderr, "ERROR: no such option: %s\n", a);
            return 2;
        }
    }
    char target[1024];
    if (resolve_target_opt(g, target_opt, (const char *)0, target, sizeof(target)) != 0) return 1;
    scan_installed(target);
    int broken = 0;
    for (int i = 0; i < g_installed_count; i++) {
        InstalledPkg *p = &g_installed[i];
        char copy[3072];
        snprintf(copy, sizeof(copy), "%s", p->requires);
        char *q = copy;
        while (*q != 0) {
            char *nl = strchr(q, '\n');
            if (nl != (char *)0) *nl = 0;
            Req r;
            if (req_parse(q, &r) == 0 && marker_eval(r.marker)) {
                InstalledPkg *dep = find_installed_pkg(r.norm);
                if (dep == (InstalledPkg *)0) {
                    printf("%s %s requires %s, which is not installed.\n", p->name, p->version, r.name);
                    broken = 1;
                } else if (r.spec[0] != 0 && !pep440_spec_match(dep->version, r.spec)) {
                    char extras_part[160] = "";
                    if (r.extras[0] != 0) snprintf(extras_part, sizeof(extras_part), "[%s]", r.extras);
                    printf("%s %s has requirement %s%s%s, but you have %s %s.\n", p->name, p->version,
                           r.name, extras_part, r.spec, dep->name, dep->version);
                    broken = 1;
                }
            }
            if (nl == (char *)0) break;
            q = nl + 1;
        }
    }
    if (!broken) {
        printf("No broken requirements found.\n");
        return 0;
    }
    return 1;
}

static void prune_empty_parents(const char *target, const char *fullpath) {
    char dir[2048];
    snprintf(dir, sizeof(dir), "%s", fullpath);
    for (int depth = 0; depth < 24; depth++) {
        char *slash = strrchr(dir, '/');
        if (slash == (char *)0 || slash == dir) break;
        *slash = 0;
        if (strcmp(dir, target) == 0 || strlen(dir) <= strlen(target)) break;
        if (rmdir(dir) != 0) break;
    }
}

static int cmd_uninstall(int argc, char **argv, GlobalOpts *g) {
    int yes = 0;
    CPLUS_NULLABLE const char *target_opt = (const char *)0;
    char names[4096];
    names[0] = 0;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        const char *v;
        if (strcmp(a, "--") == 0) continue;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("Usage: cpip uninstall [-y|--yes] [-r FILE] <package> ...\n");
            return 0;
        }
        if (strcmp(a, "-y") == 0 || strcmp(a, "--yes") == 0) yes = 1;
        else if ((v = opt_value(argc, argv, &i, a, "--target")) != (const char *)0 ||
                 (v = opt_value(argc, argv, &i, a, "-t")) != (const char *)0) target_opt = v;
        else if ((v = opt_value(argc, argv, &i, a, "--requirement")) != (const char *)0 ||
                 (v = opt_value(argc, argv, &i, a, "-r")) != (const char *)0) {
            read_requirements_file(v, names, sizeof(names), 0);
        } else if (strcmp(a, "--break-system-packages") == 0) {
            /* accepted */
        } else if ((v = opt_value(argc, argv, &i, a, "--root-user-action")) != (const char *)0) {
            (void)v;
        } else if (a[0] == '-') {
            fprintf(stderr, "ERROR: no such option: %s\n", a);
            return 2;
        } else {
            if (strlen(a) + strlen(names) + 2 < sizeof(names)) {
                strcat(names, a);
                strcat(names, "\n");
            }
        }
    }
    char target[1024];
    if (resolve_target_opt(g, target_opt, (const char *)0, target, sizeof(target)) != 0) return 1;
    if (names[0] == 0) {
        fprintf(stderr, "ERROR: You must give at least one requirement to uninstall (see \"pip help uninstall\")\n");
        return 1;
    }
    char copy[4096];
    snprintf(copy, sizeof(copy), "%s", names);
    char *p = copy;
    char cur_name[128];
    char version_of_removed[64];
    snprintf(version_of_removed, sizeof(version_of_removed), "");
    while (*p != 0) {
        char *nl = strchr(p, '\n');
        if (nl != (char *)0) *nl = 0;
        char line[512];
        trim_copy(p, line, sizeof(line));
        if (line[0] != 0) {
            Req r;
            if (req_parse(line, &r) == 0) snprintf(cur_name, sizeof(cur_name), "%s", r.name);
            else snprintf(cur_name, sizeof(cur_name), "%s", line);
            scan_installed(target);
            InstalledPkg *ip = find_installed_pkg(cur_name);
            if (ip == (InstalledPkg *)0) {
                fprintf(stderr, "WARNING: Skipping %s as it is not installed.\n", cur_name);
            } else {
                if (!yes) {
                    printf("Proceed (Y/n)? ");
                    fflush(stdout);
                    char ans[64];
                    if (fgets(ans, sizeof(ans), stdin) != (char *)0) {
                        char *pp = ans;
                        while (*pp == ' ') pp++;
                        if (*pp == 'n' || *pp == 'N') {
                            if (nl == (char *)0) break;
                            p = nl + 1;
                            continue;
                        }
                    }
                }
                char pname[128], pver[64], pdist[256];
                snprintf(pname, sizeof(pname), "%s", ip->name);
                snprintf(pver, sizeof(pver), "%s", ip->version);
                snprintf(pdist, sizeof(pdist), "%s", ip->distinfo);
                printf("Found existing installation: %s %s\n", pname, pver);
                printf("Uninstalling %s-%s:\n", pname, pver);
                int removed = 0;
                Buf rec = Buf();
                if (record_load(ip, &rec) == 0) {
                    const char *t = rec.cstr();
                    size_t plen = rec.size();
                    size_t ri = 0;
                    while (ri < plen) {
                        size_t ls = ri;
                        while (ri < plen && t[ri] != '\n') ri++;
                        size_t le = ri;
                        if (ri < plen) ri++;
                        if (le > ls && t[le - 1] == '\r') le--;
                        if (le == ls) continue;
                        char rline[1024];
                        size_t cp = le - ls < sizeof(rline) - 1 ? le - ls : sizeof(rline) - 1;
                        memcpy(rline, t + ls, cp);
                        rline[cp] = 0;
                        char rpath[512], rhash[128];
                        long long rsz = -1;
                        if (record_parse_line(rline, strlen(rline), rpath, sizeof(rpath), rhash, sizeof(rhash), &rsz) == 0 &&
                            rpath[0] != 0 && path_safe(rpath)) {
                            char full[2048];
                            if (path_join(full, sizeof(full), target, rpath) == 0) {
                                if (remove(full) == 0) removed++;
                                prune_empty_parents(target, full);
                            }
                        }
                    }
                    rec.drop();
                } else {
                    /* fall back to the cpip manifest file list */
                    JDoc doc = JDoc();
                    JVal *root = manifest_load(&doc, target);
                    JVal *pkgs = jget(root, "packages");
                    char key[128];
                    norm_name(pname, key, sizeof(key));
                    JVal *entry = jget(pkgs, key);
                    JVal *fl = entry != (JVal *)0 ? jget(entry, "files") : (JVal *)0;
                    if (fl != (JVal *)0) {
                        for (int k = 0; k < fl->count; k++) {
                            JVal *pv = fl->items[k];
                            if (pv->type != J_STR || pv->str == (char *)0 || !path_safe(pv->str)) continue;
                            char full[2048];
                            if (path_join(full, sizeof(full), target, pv->str) == 0) {
                                if (remove(full) == 0) removed++;
                                prune_empty_parents(target, full);
                            }
                        }
                    }
                    doc.drop();
                }
                char ddir[2048];
                if (path_join(ddir, sizeof(ddir), target, pdist) == 0) rm_rf(ddir);
                /* drop from the cpip manifest when one exists */
                char mpath[2048];
                if (manifest_path(mpath, sizeof(mpath), target) == 0 && path_exists(mpath)) {
                    JDoc doc = JDoc();
                    JVal *root = manifest_load(&doc, target);
                    JVal *pkgs = jget(root, "packages");
                    char key[128];
                    norm_name(pname, key, sizeof(key));
                    jdel(pkgs, key);
                    manifest_save(target, root);
                    doc.drop();
                }
                printf("  Successfully uninstalled %s-%s\n", pname, pver);
                (void)removed;
            }
        }
        if (nl == (char *)0) break;
        p = nl + 1;
    }
    return 0;
}

static int cmd_download_or_wheel(int argc, char **argv, GlobalOpts *g, int is_wheel) {
    const char *dest = is_wheel ? "." : ".";
    CPLUS_NULLABLE const char *target_opt = (const char *)0;
    int no_deps = 0;
    char specs[16384];
    specs[0] = 0;
    char wh_buf[1024];
    snprintf(wh_buf, sizeof(wh_buf), "%s", g_wheelhouse);
    const char *wh = wh_buf;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        const char *v;
        if (strcmp(a, "--") == 0) continue;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            if (is_wheel) printf("Usage: cpip wheel [options] <package|wheel> ...\n");
            else printf("Usage: cpip download [options] <package|wheel> ...\n");
            return 0;
        }
        if ((v = opt_value(argc, argv, &i, a, is_wheel ? "--wheel-dir" : "--dest")) != (const char *)0 ||
            (v = opt_value(argc, argv, &i, a, is_wheel ? "-w" : "-d")) != (const char *)0 ||
            (!is_wheel && (v = opt_value(argc, argv, &i, a, "--destination-directory")) != (const char *)0)) {
            dest = v;
        } else if ((v = opt_value(argc, argv, &i, a, "--wheelhouse")) != (const char *)0) {
            snprintf(wh_buf, sizeof(wh_buf), "%s", v);
            wh = wh_buf;
        } else if ((v = opt_value(argc, argv, &i, a, "--find-links")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "-f")) != (const char *)0) {
            if (g_nlinks < 8 && strlen(v) < sizeof(g_links[0])) snprintf(g_links[g_nlinks++], sizeof(g_links[0]), "%s", v);
        } else if ((v = opt_value(argc, argv, &i, a, "--requirement")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "-r")) != (const char *)0) {
            read_requirements_file(v, specs, sizeof(specs), 0);
        } else if (strcmp(a, "--no-deps") == 0 || strcmp(a, "--no-dependencies") == 0) no_deps = 1;
        else if ((v = opt_value(argc, argv, &i, a, "--target")) != (const char *)0) target_opt = v;
        else if (strcmp(a, "--no-index") == 0 || strcmp(a, "--no-cache-dir") == 0 ||
                 strcmp(a, "--pre") == 0 || strcmp(a, "--prefer-binary") == 0 ||
                 strcmp(a, "--no-deps") == 0 || strcmp(a, "--only-binary") == 0 ||
                 strcmp(a, "-q") == 0 || strcmp(a, "--quiet") == 0) {
            /* accepted */
        } else if ((v = opt_value(argc, argv, &i, a, "--only-binary")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--no-binary")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--platform")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--python-version")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--implementation")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--abi")) != (const char *)0 ||
                   (v = opt_value(argc, argv, &i, a, "--cache-dir")) != (const char *)0) {
            (void)v;
        } else if (a[0] == '-') {
            fprintf(stderr, "ERROR: no such option: %s\n", a);
            return 2;
        } else {
            if (strlen(a) + strlen(specs) + 2 < sizeof(specs)) {
                strcat(specs, a);
                strcat(specs, "\n");
            }
        }
    }
    (void)target_opt;
    if (specs[0] == 0) {
        fprintf(stderr, "ERROR: You must give at least one requirement to %s (see \"pip help %s\")\n",
                is_wheel ? "wheel" : "download", is_wheel ? "wheel" : "download");
        return 1;
    }
    g_wheelhouse = wh;
    mkdir_p(dest);
    char queue[16384];
    snprintf(queue, sizeof(queue), "%s", specs);
    char collected[1024];
    collected[0] = 0;
    int seen_names = 0;
    char seen[64][128];
    char *p = queue;
    while (*p != 0) {
        char *nl = strchr(p, '\n');
        if (nl != (char *)0) *nl = 0;
        char line[512];
        trim_copy(p, line, sizeof(line));
        if (line[0] != 0) {
            char wheelpath[2048];
            wheelpath[0] = 0;
            struct stat st;
            if (stat(line, &st) == 0 && !S_ISDIR(st.st_mode) && ends_with(line, ".whl")) {
                snprintf(wheelpath, sizeof(wheelpath), "%s", line);
            } else {
                Req r;
                if (req_parse(line, &r) != 0) {
                    fprintf(stderr, "ERROR: Invalid requirement: '%s'\n", line);
                    return 1;
                }
                if (!marker_eval(r.marker)) {
                    if (nl == (char *)0) break;
                    p = nl + 1;
                    continue;
                }
                int dup = 0;
                for (int k = 0; k < seen_names; k++) if (strcmp(seen[k], r.norm) == 0) dup = 1;
                if (dup) {
                    if (nl == (char *)0) break;
                    p = nl + 1;
                    continue;
                }
                if (seen_names < 64) snprintf(seen[seen_names++], sizeof(seen[0]), "%s", r.norm);
                if (!wheel_find_spec(r.norm, r.spec, wheelpath, sizeof(wheelpath))) {
                    fprintf(stderr, "ERROR: No matching distribution found for %s\n", line);
                    return 1;
                }
            }
            char requires[4096];
            requires[0] = 0;
            if (wheel_validate(wheelpath, requires, sizeof(requires)) != 0) {
                fprintf(stderr, "ERROR: invalid wheel: %s\n", wheelpath);
                return 1;
            }
            char base[512];
            path_basename(wheelpath, base, sizeof(base));
            char dst[2048];
            if (path_join(dst, sizeof(dst), dest, base) != 0) {
                fprintf(stderr, "ERROR: destination path too long\n");
                return 1;
            }
            if (strcmp(wheelpath, dst) != 0) {
                if (copy_file_bytes(wheelpath, dst) != 0) {
                    fprintf(stderr, "ERROR: could not write %s\n", dst);
                    return 1;
                }
            }
            if (is_wheel) {
                printf("  Created wheel for %s: filename=%s\n", base, base);
                printf("  Stored in directory: %s\n", dest);
            }
            printf("Saved %s\n", dst);
            if (collected[0] != 0) strcat(collected, " ");
            if (strlen(collected) + strlen(base) + 1 < sizeof(collected)) strcat(collected, base);
            if (!no_deps) {
                char copy[4096];
                snprintf(copy, sizeof(copy), "%s", requires);
                char *rq = copy;
                while (*rq != 0) {
                    char *rnl = strchr(rq, '\n');
                    if (rnl != (char *)0) *rnl = 0;
                    char rline[512];
                    trim_copy(rq, rline, sizeof(rline));
                    if (rline[0] != 0) {
                        Req rr;
                        if (req_parse(rline, &rr) == 0 && marker_eval(rr.marker)) {
                            int dup = 0;
                            for (int k = 0; k < seen_names; k++) if (strcmp(seen[k], rr.norm) == 0) dup = 1;
                            if (!dup && seen_names < 64) {
                                snprintf(seen[seen_names++], sizeof(seen[0]), "%s", rr.norm);
                                char dep_wh[2048];
                                if (wheel_find_spec(rr.norm, rr.spec, dep_wh, sizeof(dep_wh))) {
                                    char dep_base[512], dep_dst[2048];
                                    path_basename(dep_wh, dep_base, sizeof(dep_base));
                                    if (path_join(dep_dst, sizeof(dep_dst), dest, dep_base) == 0) {
                                        if (copy_file_bytes(dep_wh, dep_dst) == 0) printf("Saved %s\n", dep_dst);
                                    }
                                } else {
                                    fprintf(stderr, "ERROR: No matching distribution found for %s\n", rline);
                                    return 1;
                                }
                            }
                        }
                    }
                    if (rnl == (char *)0) break;
                    rq = rnl + 1;
                }
            }
        }
        if (nl == (char *)0) break;
        p = nl + 1;
    }
    if (is_wheel) printf("Successfully built %s\n", collected);
    else printf("Successfully downloaded %s\n", collected);
    return 0;
}

static int cmd_hash(int argc, char **argv) {
    const char *alg = "sha256";
    const char *files[64];
    int nf = 0;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        const char *v;
        if (strcmp(a, "--") == 0) continue;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("Usage: cpip hash [-a sha256|sha384|sha512] <file> ...\n");
            return 0;
        }
        if ((v = opt_value(argc, argv, &i, a, "--algorithm")) != (const char *)0 ||
            (v = opt_value(argc, argv, &i, a, "-a")) != (const char *)0) {
            alg = v;
        } else if (a[0] == '-') {
            fprintf(stderr, "ERROR: no such option: %s\n", a);
            return 2;
        } else if (nf < 64) {
            files[nf++] = a;
        }
    }
    if (strcmp(alg, "sha256") != 0 && strcmp(alg, "sha384") != 0 && strcmp(alg, "sha512") != 0) {
        fprintf(stderr, "ERROR: Invalid algorithm '%s'. Choose from: sha256, sha384, sha512\n", alg);
        return 2;
    }
    if (nf == 0) {
        fprintf(stderr, "ERROR: You must give at least one file to hash.\n");
        return 1;
    }
    for (int i = 0; i < nf; i++) {
        if (path_is_dir(files[i])) {
            fprintf(stderr, "ERROR: '%s' is a directory, not a file.\n", files[i]);
            return 1;
        }
        Buf raw = Buf();
        if (read_file(files[i], &raw) != 0) {
            fprintf(stderr, "ERROR: Could not read file '%s'\n", files[i]);
            raw.drop();
            return 1;
        }
        char hex[160];
        if (strcmp(alg, "sha256") == 0) {
            uint8_t d[32];
            Sha256 s;
            s.init();
            s.update(raw.bytes(), raw.size());
            s.final(d);
            bytes_hex(d, 32, hex);
        } else {
            uint8_t d[64];
            Sha512 s;
            int is384 = strcmp(alg, "sha384") == 0;
            s.init(is384);
            s.update(raw.bytes(), raw.size());
            s.final(d, is384);
            bytes_hex(d, is384 ? 48 : 64, hex);
        }
        raw.drop();
        printf("%s:\n--hash=%s:%s\n", files[i], alg, hex);
    }
    return 0;
}

static int count_files_recursive(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return 1;
    int n = 0;
    DIR *d = opendir(path);
    if (d == (DIR *)0) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != (struct dirent *)0) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char child[2048];
        if (path_join(child, sizeof(child), path, de->d_name) == 0) n += count_files_recursive(child);
    }
    closedir(d);
    return n;
}

static int cmd_cache(int argc, char **argv, GlobalOpts *g) {
    const char *fmt = "human";
    CPLUS_NULLABLE const char *action = (const char *)0;
    const char *pattern = "*";
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        const char *v;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("Usage: cpip cache [--format human|abspath] <dir|info|list|remove|purge>\n");
            return 0;
        }
        if ((v = opt_value(argc, argv, &i, a, "--format")) != (const char *)0) {
            fmt = v;
        } else if ((v = opt_value(argc, argv, &i, a, "--cache-dir")) != (const char *)0) {
            snprintf(g_cache_buf, sizeof(g_cache_buf), "%s", v);
        } else if (a[0] == '-') {
            fprintf(stderr, "ERROR: no such option: %s\n", a);
            return 2;
        } else if (action == (const char *)0) {
            action = a;
        } else {
            pattern = a;
        }
    }
    (void)g;
    if (strcmp(fmt, "human") != 0 && strcmp(fmt, "abspath") != 0) {
        fprintf(stderr, "ERROR: Invalid --format '%s'. Choose from: human, abspath\n", fmt);
        return 1;
    }
    if (g_cache_disabled) {
        fprintf(stderr, "ERROR: pip cache commands can not function since cache is disabled.\n");
        return 1;
    }
    if (action == (const char *)0) {
        fprintf(stderr, "ERROR: Need an action (dir, info, list, remove, purge) to perform.\n");
        return 1;
    }
    const char *cache_dir = cache_root_dir();
    char unpacked[2048];
    path_join(unpacked, sizeof(unpacked), cache_dir, "unpacked");
    if (strcmp(action, "dir") == 0) {
        printf("%s\n", cache_dir);
        return 0;
    }
    if (strcmp(action, "info") == 0) {
        cache_scan();
        long long total_bytes = 0;
        int total_files = 0;
        for (int i = 0; i < g_cache_entry_count; i++) {
            total_bytes += g_cache_entries[i].bytes;
            total_files += g_cache_entries[i].nfiles;
        }
        char sz[64];
        format_size(total_bytes, sz, sizeof(sz));
        char httpv2[2048], http1[2048], wheels[2048];
        path_join(httpv2, sizeof(httpv2), cache_dir, "http-v2");
        path_join(http1, sizeof(http1), cache_dir, "http");
        path_join(wheels, sizeof(wheels), cache_dir, "wheels");
        printf("Package index page cache location (pip v23.3+): %s\n", httpv2);
        printf("Package index page cache location (older pips): %s\n", http1);
        printf("Package index page cache size: 0 bytes\n");
        printf("Number of HTTP files: 0\n");
        printf("Locally built wheels location: %s\n", wheels);
        printf("Locally built wheels size: 0 bytes\n");
        printf("Number of locally built wheels: 0\n");
        printf("Unpacked wheel cache location: %s\n", unpacked);
        printf("Unpacked wheel cache size: %s\n", sz);
        printf("Number of unpacked wheels: %d\n", g_cache_entry_count);
        printf("Number of unpacked files: %d\n", total_files);
        return 0;
    }
    if (strcmp(action, "list") == 0) {
        cache_scan();
        int matched = 0;
        for (int i = 0; i < g_cache_entry_count; i++) {
            CacheEntry *ce = &g_cache_entries[i];
            char label[256];
            snprintf(label, sizeof(label), "%s-%s", ce->name, ce->version);
            if (!wild_match(pattern, label) && !wild_match(pattern, ce->name)) continue;
            matched++;
            if (strcmp(fmt, "abspath") == 0) {
                char edir[2048];
                path_join(edir, sizeof(edir), unpacked, ce->key);
                printf("%s\n", edir);
            }
        }
        if (strcmp(fmt, "human") == 0) {
            if (matched == 0) {
                printf("No cached wheels.\n");
            } else {
                printf("Cache contents:\n\n");
                for (int i = 0; i < g_cache_entry_count; i++) {
                    CacheEntry *ce = &g_cache_entries[i];
                    char label[256];
                    snprintf(label, sizeof(label), "%s-%s", ce->name, ce->version);
                    if (!wild_match(pattern, label) && !wild_match(pattern, ce->name)) continue;
                    char sz[64];
                    format_size(ce->bytes, sz, sizeof(sz));
                    printf(" - %s (%s)\n", label, sz);
                }
            }
        }
        return 0;
    }
    if (strcmp(action, "remove") == 0) {
        if (pattern[0] == 0) {
            fprintf(stderr, "ERROR: Please provide a package name or patterns to remove\n");
            return 1;
        }
        cache_scan();
        int removed = 0;
        for (int i = 0; i < g_cache_entry_count; i++) {
            CacheEntry *ce = &g_cache_entries[i];
            char label[256];
            snprintf(label, sizeof(label), "%s-%s", ce->name, ce->version);
            if (!wild_match(pattern, label) && !wild_match(pattern, ce->name)) continue;
            char edir[2048];
            if (path_join(edir, sizeof(edir), unpacked, ce->key) == 0) {
                removed += count_files_recursive(edir);
                rm_rf(edir);
            }
        }
        if (removed == 0) fprintf(stderr, "WARNING: No matching packages\n");
        printf("Files removed: %d\n", removed);
        return 0;
    }
    if (strcmp(action, "purge") == 0) {
        int total = 0;
        if (path_is_dir(unpacked)) {
            total += count_files_recursive(unpacked);
            rm_rf(unpacked);
        }
        char sub[2048];
        const char *extra_dirs[3] = {"wheels", "http", "http-v2"};
        for (int i = 0; i < 3; i++) {
            if (path_join(sub, sizeof(sub), cache_dir, extra_dirs[i]) == 0 && path_is_dir(sub)) {
                total += count_files_recursive(sub);
                rm_rf(sub);
            }
        }
        printf("Files removed: %d\n", total);
        return 0;
    }
    fprintf(stderr, "ERROR: Unknown action '%s'. Expected one of: dir, info, list, remove, purge.\n", action);
    return 1;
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
    GlobalOpts g;
    g.python = (const char *)0;
    g.cache_dir = (const char *)0;
    g.no_cache = 0;
    g.quiet = 0;
    g.verbose = 0;
    g.no_input = 0;
    const char *wh_env = getenv("CPIP_WHEELHOUSE");
    if (wh_env != (const char *)0 && wh_env[0] != 0) snprintf(g_wh_buf, sizeof(g_wh_buf), "%s", wh_env);
    else snprintf(g_wh_buf, sizeof(g_wh_buf), "wheelhouse");
    g_wheelhouse = g_wh_buf;
    const char *cache_env = getenv("CPIP_CACHE_DIR");
    if (cache_env != (const char *)0 && cache_env[0] != 0)
        snprintf(g_cache_buf, sizeof(g_cache_buf), "%s", cache_env);

    char *cmd_args[256];
    int ncmd_args = 0;
    CPLUS_NULLABLE const char *cmd = (const char *)0;
    int show_help = 0, show_version = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (cmd != (const char *)0) {
            if (ncmd_args < 255) cmd_args[ncmd_args++] = argv[i];
            continue;
        }
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) { show_help = 1; continue; }
        if (strcmp(a, "--version") == 0 || strcmp(a, "-V") == 0) { show_version = 1; continue; }
        const char *v;
        if (strcmp(a, "--python") == 0 && i + 1 < argc) { g.python = argv[++i]; continue; }
        if (starts_with(a, "--python=")) { g.python = a + 9; continue; }
        if (strcmp(a, "--cache-dir") == 0 && i + 1 < argc) {
            snprintf(g_cache_buf, sizeof(g_cache_buf), "%s", argv[++i]);
            continue;
        }
        if (starts_with(a, "--cache-dir=")) {
            snprintf(g_cache_buf, sizeof(g_cache_buf), "%s", a + 12);
            continue;
        }
        if (strcmp(a, "--no-cache-dir") == 0) { g_cache_disabled = 1; continue; }
        if (strcmp(a, "-q") == 0 || strcmp(a, "--quiet") == 0) { g.quiet++; continue; }
        if (strcmp(a, "-v") == 0 || strcmp(a, "--verbose") == 0 || strcmp(a, "-vv") == 0 ||
            strcmp(a, "-vvv") == 0) { g.verbose++; continue; }
        if (strcmp(a, "--no-input") == 0) { g.no_input = 1; continue; }
        if (strcmp(a, "--no-color") == 0 || strcmp(a, "--isolated") == 0 ||
            strcmp(a, "--disable-pip-version-check") == 0 || strcmp(a, "--require-virtualenv") == 0 ||
            strcmp(a, "--break-system-packages") == 0) continue;
        if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "ERROR: no such option: %s\n", a);
            return 2;
        }
        cmd = a;
    }
    if (show_version) {
        printf("cpip %s\n", CPIP_VERSION);
        return 0;
    }
    if (show_help || cmd == (const char *)0) {
        fputs(CPIP_USAGE, stdout);
        return 0;
    }
    char *cargv[258];
    int cargc = 0;
    cargv[cargc++] = argv[0];
    cargv[cargc++] = (char *)cmd;
    for (int i = 0; i < ncmd_args && cargc < 257; i++) cargv[cargc++] = cmd_args[i];

    if (strcmp(cmd, "help") == 0) {
        fputs(CPIP_USAGE, stdout);
        return 0;
    }
    if (strcmp(cmd, "install") == 0) return cmd_install(cargc, cargv, &g);
    if (strcmp(cmd, "download") == 0) return cmd_download_or_wheel(cargc, cargv, &g, 0);
    if (strcmp(cmd, "wheel") == 0) return cmd_download_or_wheel(cargc, cargv, &g, 1);
    if (strcmp(cmd, "uninstall") == 0) return cmd_uninstall(cargc, cargv, &g);
    if (strcmp(cmd, "freeze") == 0) return cmd_freeze(cargc, cargv, &g);
    if (strcmp(cmd, "list") == 0) return cmd_list(cargc, cargv, &g);
    if (strcmp(cmd, "show") == 0) return cmd_show(cargc, cargv, &g);
    if (strcmp(cmd, "check") == 0) return cmd_check(cargc, cargv, &g);
    if (strcmp(cmd, "hash") == 0) return cmd_hash(cargc, cargv);
    if (strcmp(cmd, "cache") == 0) return cmd_cache(cargc, cargv, &g);
    if (strcmp(cmd, "verify") == 0) {
        char target[1024];
        CPLUS_NULLABLE const char *vtarget = (const char *)0;
        for (int i = 2; i < cargc; i++) {
            CPLUS_NULLABLE const char *vv = opt_value(cargc, cargv, &i, cargv[i], "--target");
            if (vv != (const char *)0) vtarget = vv;
        }
        if (resolve_target_opt(&g, vtarget, (const char *)0, target, sizeof(target)) != 0)
            return 1;
        return cmd_verify(target);
    }
    fprintf(stderr, "ERROR: unknown command \"%s\"\n", cmd);
    fputs(CPIP_USAGE, stderr);
    return 2;
}
