/* ckafka — a single-binary event-streaming system (Kafka subset) in Modern C+.
 *
 *   ckafka serve   --data DIR [--port 9092] [--host 127.0.0.1]
 *   ckafka topic   create NAME [--partitions N] [--retention-bytes N]
 *                  [--retention-ms N] | list | describe NAME | delete NAME
 *   ckafka produce TOPIC [--key K | --value V | stdin lines | --count N]
 *   ckafka consume TOPIC [--group G] [--partition P] [--offset O]
 *                  [--max N] [--follow] [--format value|jsonl]
 *   ckafka groups  list | describe G | delete G
 *   ckafka offsets reset --group G --topic T --partition P --to O
 *   ckafka offsets fetch --group G --topic T --partition P
 *   ckafka ping | --selftest | --version | --help
 *
 * Wire protocol: framed TCP binary protocol (see README "Protocol").
 *   request:  [u32 len][u16 api][u32 correlation_id][payload]
 *   response: [u32 len][u32 correlation_id][i16 error][payload]
 *   all integers big-endian; strings are u16 length + bytes; bytes are
 *   i32 length (-1 = null) + bytes.
 *
 * Storage: one directory per partition with append-only log segments
 * (000000000000000000.log) and their offset indexes (.index, 16 bytes per
 * record: i64 offset + u64 file position). Segment names are the base offset
 * of their first record, so retention is a matter of unlinking whole segments.
 *
 * Modern C+: state lives in classes (ByteWriter, ByteReader, Crc32, Partition,
 * Topic, Group, Commit, Broker, Conn, Endpoint, Client, Rec, TopicMeta, App)
 * with member functions; the metadata/commit lines and the CLI lists use the
 * C+ stdlib (`string<arena>`, `vector<T, arena>`).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <cplus/cplus.h>
#include "stdlib/ctl/vector.hp"
#include "stdlib/string.hp"
#include "stdlib/arena.hp"

#define CK_VERSION "0.1.0"
#define CK_PROTOCOL 1
#define CK_SERVER_ID "ckafka"

#define MAX_TOPICS 64
#define MAX_PARTITIONS 32
#define MAX_SEGMENTS 512
#define MAX_GROUPS 128
#define MAX_MEMBERS 32
#define MAX_COMMITS 16384
#define MAX_CONNS 32
#define MAX_FRAME (2 * 1024 * 1024)
#define IN_CAP (MAX_FRAME + 64)
#define OUT_CAP (MAX_FRAME + 64)
#define MAX_NAME 96
#define MAX_KEY_LEN (64 * 1024)
#define MAX_VALUE_LEN (1024 * 1024)
#define MAX_RECORD_BYTES (MAX_KEY_LEN + MAX_VALUE_LEN + 64)
#define MAX_PATH_LEN 512
#define MAX_METADATA 256

/* error codes (i16 on the wire) */
enum {
    E_NONE = 0,
    E_UNKNOWN_TOPIC = 1,
    E_UNKNOWN_PARTITION = 2,
    E_INVALID_REQUEST = 3,
    E_OFFSET_OUT_OF_RANGE = 4,
    E_TOPIC_EXISTS = 5,
    E_INVALID_TOPIC = 6,
    E_GROUP_NOT_FOUND = 7,
    E_STALE_GENERATION = 8,
    E_UNSUPPORTED = 9,
    E_MESSAGE_TOO_LARGE = 10,
    E_INTERNAL = 11,
    E_GROUP_FULL = 12,
    E_TOPIC_MISMATCH = 13
};

enum {
    API_PRODUCE = 0,
    API_FETCH = 1,
    API_METADATA = 2,
    API_CREATE_TOPIC = 3,
    API_DELETE_TOPIC = 4,
    API_GROUP_JOIN = 5,
    API_GROUP_HEARTBEAT = 6,
    API_GROUP_LEAVE = 7,
    API_OFFSET_COMMIT = 8,
    API_OFFSET_FETCH = 9,
    API_LIST_GROUPS = 10,
    API_DESCRIBE_GROUP = 11,
    API_DELETE_GROUP = 12,
    API_DELETE_RECORDS = 13,
    API_LIST_OFFSETS = 14,
    API_PING = 15
};

static const char *ck_err_name(int e) {
    switch (e) {
    case E_NONE: return "NONE";
    case E_UNKNOWN_TOPIC: return "UNKNOWN_TOPIC";
    case E_UNKNOWN_PARTITION: return "UNKNOWN_PARTITION";
    case E_INVALID_REQUEST: return "INVALID_REQUEST";
    case E_OFFSET_OUT_OF_RANGE: return "OFFSET_OUT_OF_RANGE";
    case E_TOPIC_EXISTS: return "TOPIC_EXISTS";
    case E_INVALID_TOPIC: return "INVALID_TOPIC";
    case E_GROUP_NOT_FOUND: return "GROUP_NOT_FOUND";
    case E_STALE_GENERATION: return "STALE_GENERATION";
    case E_UNSUPPORTED: return "UNSUPPORTED";
    case E_MESSAGE_TOO_LARGE: return "MESSAGE_TOO_LARGE";
    case E_GROUP_FULL: return "GROUP_FULL";
    case E_TOPIC_MISMATCH: return "TOPIC_MISMATCH";
    default: return "INTERNAL";
    }
}

/* ------------------------------------------------------------------ */
/* big-endian helpers                                                  */
/* ------------------------------------------------------------------ */

static unsigned short be16_get(const unsigned char *p) {
    return (unsigned short)(((unsigned)p[0] << 8) | p[1]);
}
static unsigned int be32_get(const unsigned char *p) {
    return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) | ((unsigned)p[2] << 8) | p[3];
}
static unsigned long long be64_get(const unsigned char *p) {
    return ((unsigned long long)be32_get(p) << 32) | be32_get(p + 4);
}
static void be16_put(unsigned char *p, unsigned int v) {
    p[0] = (unsigned char)((v >> 8) & 0xff);
    p[1] = (unsigned char)(v & 0xff);
}
static void be32_put(unsigned char *p, unsigned int v) {
    p[0] = (unsigned char)((v >> 24) & 0xff);
    p[1] = (unsigned char)((v >> 16) & 0xff);
    p[2] = (unsigned char)((v >> 8) & 0xff);
    p[3] = (unsigned char)(v & 0xff);
}
static void be64_put(unsigned char *p, unsigned long long v) {
    be32_put(p, (unsigned int)(v >> 32));
    be32_put(p + 4, (unsigned int)(v & 0xffffffffu));
}

/* ------------------------------------------------------------------ */
/* CRC32                                                               */
/* ------------------------------------------------------------------ */

class Crc32 {
    unsigned int table[256];
    int ready;

    Crc32() {
        this->ready = 0;
    }

    void init(void) {
        if (this->ready) return;
        for (unsigned int i = 0; i < 256; i++) {
            unsigned int c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
            this->table[i] = c;
        }
        this->ready = 1;
    }

    unsigned int update(unsigned int crc, const unsigned char *buf, size_t len) {
        this->init();
        unsigned int c = crc ^ 0xffffffffu;
        for (size_t i = 0; i < len; i++) c = this->table[(c ^ buf[i]) & 0xff] ^ (c >> 8);
        return c ^ 0xffffffffu;
    }
};

static Crc32 g_crc;

/* ------------------------------------------------------------------ */
/* wire writer / reader                                                */
/* ------------------------------------------------------------------ */

/* checked writer over a fixed buffer */
class ByteWriter {
    unsigned char *p;
    size_t len;
    size_t cap;
    int err;

    ByteWriter() {
        this->p = nullptr;
        this->len = 0;
        this->cap = 0;
        this->err = 0;
    }

    ByteWriter(unsigned char *buf, size_t capacity) {
        this->p = buf;
        this->len = 0;
        this->cap = capacity;
        this->err = 0;
    }

    void need(size_t n) {
        if (this->err) return;
        if (this->len + n > this->cap) this->err = 1;
    }
    void put_u8(unsigned int v) {
        this->need(1);
        if (!this->err) this->p[this->len++] = (unsigned char)(v & 0xff);
    }
    void put_u16(unsigned int v) {
        this->need(2);
        if (!this->err) { be16_put(this->p + this->len, v); this->len += 2; }
    }
    void put_u32(unsigned int v) {
        this->need(4);
        if (!this->err) { be32_put(this->p + this->len, v); this->len += 4; }
    }
    void put_i64(long long v) {
        this->need(8);
        if (!this->err) { be64_put(this->p + this->len, (unsigned long long)v); this->len += 8; }
    }
    void put_bytes(const unsigned char *b, int len) {
        if (b == nullptr) { this->put_u32(0xffffffffu); return; }
        this->put_u32((unsigned int)len);
        if (len > 0) {
            this->need((size_t)len);
            if (!this->err) { memcpy(this->p + this->len, b, (size_t)len); this->len += (size_t)len; }
        }
    }
    void put_str(const char *s) {
        size_t n = s ? strlen(s) : 0;
        if (n > 0xffff) n = 0xffff;
        this->put_u16((unsigned int)n);
        if (n > 0) {
            this->need(n);
            if (!this->err) { memcpy(this->p + this->len, s, n); this->len += n; }
        }
    }
    void patch_u32(size_t pos, unsigned int v) {
        be32_put(this->p + pos, v);
    }
};

/* checked reader over a byte range */
class ByteReader {
    const unsigned char *p;
    size_t len;
    size_t pos;
    int err;

    ByteReader() {
        this->p = nullptr;
        this->len = 0;
        this->pos = 0;
        this->err = 0;
    }

    ByteReader(const unsigned char *data, size_t length) {
        this->p = data;
        this->len = length;
        this->pos = 0;
        this->err = 0;
    }

    unsigned int u8(void) {
        if (this->err || this->pos + 1 > this->len) { this->err = 1; return 0; }
        return this->p[this->pos++];
    }
    unsigned int u16(void) {
        if (this->err || this->pos + 2 > this->len) { this->err = 1; return 0; }
        unsigned int v = be16_get(this->p + this->pos);
        this->pos += 2;
        return v;
    }
    unsigned int u32(void) {
        if (this->err || this->pos + 4 > this->len) { this->err = 1; return 0; }
        unsigned int v = be32_get(this->p + this->pos);
        this->pos += 4;
        return v;
    }
    int i32(void) { return (int)this->u32(); }
    long long i64(void) {
        if (this->err || this->pos + 8 > this->len) { this->err = 1; return 0; }
        long long v = (long long)be64_get(this->p + this->pos);
        this->pos += 8;
        return v;
    }
    int str(char *out, int cap) {
        unsigned int n = this->u16();
        if (this->err || (int)n >= cap || this->pos + n > this->len) { this->err = 1; return -1; }
        if (n > 0) memcpy(out, this->p + this->pos, n);
        out[n] = 0;
        this->pos += n;
        return 0;
    }
    /* bytes: i32 length, -1 = null; pointer stays inside the request buffer */
    int bytes(const unsigned char **out, int *outlen) {
        int n = this->i32();
        if (this->err) return -1;
        if (n == -1) { *out = nullptr; *outlen = 0; return 0; }
        if (n < 0 || this->pos + (size_t)n > this->len) { this->err = 1; return -1; }
        *out = this->p + this->pos;
        *outlen = n;
        this->pos += (size_t)n;
        return 0;
    }
};

/* ------------------------------------------------------------------ */
/* time                                                                */
/* ------------------------------------------------------------------ */

static long long now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return (long long)tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

/* ------------------------------------------------------------------ */
/* small string / path helpers                                         */
/* ------------------------------------------------------------------ */

static int mkdir_p(const char *path) {
    char tmp[MAX_PATH_LEN];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof(tmp)) return -1;
    memcpy(tmp, path, n + 1);
    for (size_t i = 1; i < n; i++) {
        if (tmp[i] == '/') {
            tmp[i] = 0;
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
            tmp[i] = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int write_full(int fd, const unsigned char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, &buf[off], len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static int read_full(int fd, unsigned char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = read(fd, &buf[off], len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static int valid_name(const char *s) {
    size_t n = strlen(s);
    if (n == 0 || n >= MAX_NAME) return 0;
    if (s[0] == '.' || s[0] == '_' || s[0] == '-') return 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!(isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-')) return 0;
    }
    if (strstr(s, "..") != nullptr) return 0;
    return 1;
}

/* FNV-1a 32-bit: deterministic key -> partition routing */
static unsigned int fnv1a(const unsigned char *buf, int len) {
    unsigned int h = 2166136261u;
    for (int i = 0; i < len; i++) {
        h ^= buf[i];
        h *= 16777619u;
    }
    return h;
}

static int cmp_ll(const void *a, const void *b) {
    long long x = *(const long long *)a, y = *(const long long *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* ------------------------------------------------------------------ */
/* global settings (explicitly initialised in main)                    */
/* ------------------------------------------------------------------ */

class Settings {
    long long segment_bytes;
    int fsync;
    long long default_retention_bytes;
    long long default_retention_ms;
    int quiet;

    Settings() {
        this->init();
    }

    void init(void) {
        this->segment_bytes = 8LL * 1024 * 1024;
        this->fsync = 0;
        this->default_retention_bytes = 1024LL * 1024 * 1024;
        this->default_retention_ms = 7LL * 24 * 3600 * 1000;
        this->quiet = 0;
    }
};

static Settings g_settings;

/* ------------------------------------------------------------------ */
/* partition log (segments, index, fetch, retention)                   */
/* ------------------------------------------------------------------ */

class Partition {
    char dir[MAX_PATH_LEN];
    int fd;                 /* active segment log */
    int idx_fd;             /* active segment index */
    long long base_offset;  /* base offset of the active segment */
    long long next_offset;  /* next offset to assign == high watermark */
    long long log_start;    /* earliest retained offset */
    long long active_size;  /* bytes in the active segment */
    long long total_bytes;  /* bytes across all segments */
    long long last_ts;
    int seg_count;
    long long seg[MAX_SEGMENTS];

    void seg_path(char *out, size_t cap, long long base, int is_index) {
        snprintf(out, cap, "%s/%020lld.%s", this->dir, base, is_index ? "index" : "log");
    }

    /* Validate and index one log segment by sequential scan.
     * Returns the number of valid records; sets *valid_len, *last_offset, *last_ts. */
    int scan_segment(const char *log_path, const char *idx_path, long long *valid_len,
                     long long *last_offset, long long *last_ts, int rebuild_index) {
        int fd = open(log_path, O_RDWR | O_CREAT, 0644);
        if (fd < 0) return -1;
        struct stat st;
        if (fstat(fd, &st) != 0) { close(fd); return -1; }
        long long size = (long long)st.st_size;
        int ifd = -1;
        if (rebuild_index && idx_path != nullptr) {
            ifd = open(idx_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (ifd < 0) { close(fd); return -1; }
        }
        long long pos = 0;
        int count = 0;
        *last_offset = -1;
        *last_ts = 0;
        unsigned char hdr[32];
        while (pos + 32 <= size) {
            if (pread(fd, hdr, 32, (off_t)pos) != 32) break;
            unsigned int rec_len = be32_get(hdr);
            if (rec_len < 28 || (long long)rec_len + 4 > size - pos || rec_len > MAX_RECORD_BYTES) break;
            long long off = (long long)be64_get(hdr + 4);
            long long ts = (long long)be64_get(hdr + 12);
            unsigned int crc = be32_get(hdr + 20);
            unsigned int klen_raw = be32_get(hdr + 24);
            unsigned int vlen = be32_get(hdr + 28);
            unsigned int klen = klen_raw == 0xffffffffu ? 0u : klen_raw;
            if ((klen_raw != 0xffffffffu && klen_raw > MAX_KEY_LEN) || vlen > MAX_VALUE_LEN ||
                28 + klen + vlen != rec_len) break;
            /* verify crc over the payload */
            unsigned int c = g_crc.update(0, hdr + 4, 16);
            unsigned char kv[8];
            be32_put(kv, klen_raw);
            be32_put(kv + 4, vlen);
            c = g_crc.update(c, kv, 8);
            static unsigned char scan_buf[65536];
            long long rem = (long long)klen + (long long)vlen;
            long long roff = pos + 32;
            int bad = 0;
            while (rem > 0) {
                size_t chunk = rem > (long long)sizeof(scan_buf) ? sizeof(scan_buf) : (size_t)rem;
                if (pread(fd, scan_buf, chunk, (off_t)roff) != (ssize_t)chunk) { bad = 1; break; }
                c = g_crc.update(c, scan_buf, chunk);
                roff += (long long)chunk;
                rem -= (long long)chunk;
            }
            if (bad || c != crc) break;
            if (ifd >= 0) {
                unsigned char ent[16];
                be64_put(ent, (unsigned long long)off);
                be64_put(ent + 8, (unsigned long long)pos);
                if (write_full(ifd, ent, 16) != 0) { close(ifd); close(fd); return -1; }
            }
            *last_offset = off;
            *last_ts = ts;
            count++;
            pos += 4 + (long long)rec_len;
        }
        if (pos != size) {
            /* truncated or corrupt tail: drop it so the log only holds valid records */
            if (ftruncate(fd, (off_t)pos) != 0) { /* keep going; appended records start after the bad tail */ }
        }
        if (ifd >= 0) close(ifd);
        close(fd);
        *valid_len = pos;
        return count;
    }

    int open_append(long long base) {
        char lp[MAX_PATH_LEN], ip[MAX_PATH_LEN];
        this->seg_path(lp, sizeof(lp), base, 0);
        this->seg_path(ip, sizeof(ip), base, 1);
        this->fd = open(lp, O_RDWR | O_CREAT, 0644);
        if (this->fd < 0) return -1;
        this->idx_fd = open(ip, O_RDWR | O_CREAT, 0644);
        if (this->idx_fd < 0) { close(this->fd); this->fd = -1; return -1; }
        if (lseek(this->fd, 0, SEEK_END) < 0) return -1;
        if (lseek(this->idx_fd, 0, SEEK_END) < 0) return -1;
        this->base_offset = base;
        return 0;
    }

    void close_files(void) {
        if (this->fd >= 0) { if (g_settings.fsync) fsync(this->fd); close(this->fd); }
        if (this->idx_fd >= 0) { if (g_settings.fsync) fsync(this->idx_fd); close(this->idx_fd); }
        this->fd = -1;
        this->idx_fd = -1;
    }

    int init(const char *dir_path) {
        this->fd = -1;
        this->idx_fd = -1;
        this->base_offset = 0;
        this->next_offset = 0;
        this->log_start = 0;
        this->active_size = 0;
        this->total_bytes = 0;
        this->last_ts = 0;
        this->seg_count = 0;
        for (int i = 0; i < MAX_SEGMENTS; i++) this->seg[i] = 0;
        snprintf(this->dir, sizeof(this->dir), "%s", dir_path);
        if (mkdir_p(dir_path) != 0) return -1;
        this->seg_count = 0;
        DIR *d = opendir(dir_path);
        if (d != nullptr) {
            struct dirent *de;
            while ((de = readdir(d)) != nullptr) {
                size_t n = strlen(de->d_name);
                if (n > 4 && strcmp(de->d_name + n - 4, ".log") == 0) {
                    if (this->seg_count >= MAX_SEGMENTS) continue;
                    long long base = strtoll(de->d_name, nullptr, 10);
                    this->seg[this->seg_count++] = base;
                }
            }
            closedir(d);
        }
        if (this->seg_count == 0) {
            this->seg[0] = 0;
            this->seg_count = 1;
        }
        qsort(this->seg, (size_t)this->seg_count, sizeof(long long), cmp_ll);
        this->total_bytes = 0;
        this->last_ts = 0;
        long long last_valid = 0, last_ts = 0;
        for (int i = 0; i < this->seg_count; i++) {
            char lp[MAX_PATH_LEN], ip[MAX_PATH_LEN];
            this->seg_path(lp, sizeof(lp), this->seg[i], 0);
            this->seg_path(ip, sizeof(ip), this->seg[i], 1);
            struct stat ist;
            int need_rebuild = 1;
            if (stat(ip, &ist) == 0 && ist.st_size >= 16) need_rebuild = 0;
            long long vlen = 0, lo = -1, ts = 0;
            if (i == this->seg_count - 1) {
                /* active segment: recover and always rebuild its index */
                int n = this->scan_segment(lp, ip, &vlen, &lo, &ts, 1);
                if (n < 0) return -1;
                last_valid = vlen;
                last_ts = ts;
                if (lo >= 0) {
                    this->next_offset = lo + 1;
                } else {
                    this->next_offset = this->seg[i];
                }
                this->last_ts = ts;
            } else {
                struct stat lst;
                if (stat(lp, &lst) != 0) return -1;
                vlen = (long long)lst.st_size;
                if (need_rebuild) {
                    if (this->scan_segment(lp, ip, &vlen, &lo, &ts, 1) < 0) return -1;
                } else if (stat(lp, &lst) == 0) {
                    vlen = (long long)lst.st_size;
                }
            }
            this->total_bytes += vlen;
        }
        this->log_start = this->seg[0];
        this->active_size = last_valid;
        if (this->open_append(this->seg[this->seg_count - 1]) != 0) return -1;
        if (g_settings.fsync) fsync(this->fd);
        return 0;
    }

    int roll(void) {
        if (this->seg_count >= MAX_SEGMENTS) return -1;
        this->close_files();
        long long base = this->next_offset;
        this->seg[this->seg_count++] = base;
        this->active_size = 0;
        if (this->open_append(base) != 0) return -1;
        return 0;
    }

    /* Append one record; returns its offset, or -1 on error. */
    long long append(long long ts, const unsigned char *key, int klen,
                     const unsigned char *val, int vlen) {
        if (klen < -1 || vlen < 0 || klen > MAX_KEY_LEN || vlen > MAX_VALUE_LEN) return -1;
        unsigned int kbytes = klen > 0 ? (unsigned int)klen : 0u;
        unsigned int rec_len = 28u + kbytes + (unsigned int)vlen;
        if (this->active_size > 0 && this->active_size + 4 + (long long)rec_len > g_settings.segment_bytes) {
            if (this->roll() != 0) return -1;
        }
        long long off = this->next_offset;
        unsigned char hdr[32];
        be32_put(hdr, rec_len);
        be64_put(hdr + 4, (unsigned long long)off);
        be64_put(hdr + 12, (unsigned long long)ts);
        be32_put(hdr + 20, 0);
        be32_put(hdr + 24, klen < 0 ? 0xffffffffu : (unsigned int)klen);
        be32_put(hdr + 28, (unsigned int)vlen);
        unsigned int c = g_crc.update(0, hdr + 4, 16);
        unsigned char kl[8];
        be32_put(kl, klen < 0 ? 0xffffffffu : (unsigned int)klen);
        be32_put(kl + 4, (unsigned int)vlen);
        c = g_crc.update(c, kl, 8);
        if (kbytes > 0) c = g_crc.update(c, key, (size_t)kbytes);
        if (vlen > 0) c = g_crc.update(c, val, (size_t)vlen);
        be32_put(hdr + 20, c);
        long long pos = this->active_size;
        if (write_full(this->fd, hdr, 32) != 0) return -1;
        if (kbytes > 0 && write_full(this->fd, key, (size_t)kbytes) != 0) return -1;
        if (vlen > 0 && write_full(this->fd, val, (size_t)vlen) != 0) return -1;
        unsigned char ent[16];
        be64_put(ent, (unsigned long long)off);
        be64_put(ent + 8, (unsigned long long)pos);
        if (write_full(this->idx_fd, ent, 16) != 0) return -1;
        if (g_settings.fsync) { fsync(this->fd); fsync(this->idx_fd); }
        this->active_size += 4 + (long long)rec_len;
        this->total_bytes += 4 + (long long)rec_len;
        this->next_offset = off + 1;
        this->last_ts = ts;
        return off;
    }

    /* Delete the oldest segment (never the active one). Returns 1 if deleted. */
    int drop_oldest(void) {
        if (this->seg_count <= 1) return 0;
        char lp[MAX_PATH_LEN], ip[MAX_PATH_LEN];
        this->seg_path(lp, sizeof(lp), this->seg[0], 0);
        this->seg_path(ip, sizeof(ip), this->seg[0], 1);
        struct stat st;
        long long sz = 0;
        if (stat(lp, &st) == 0) sz = (long long)st.st_size;
        unlink(lp);
        unlink(ip);
        for (int i = 1; i < this->seg_count; i++) this->seg[i - 1] = this->seg[i];
        this->seg_count--;
        this->total_bytes -= sz;
        if (this->total_bytes < 0) this->total_bytes = 0;
        this->log_start = this->seg[0];
        return 1;
    }

    void retention(long long retention_bytes, long long retention_ms, long long now) {
        while (this->seg_count > 1) {
            int drop = 0;
            if (retention_bytes > 0 && this->total_bytes > retention_bytes) drop = 1;
            if (!drop && retention_ms > 0) {
                char lp[MAX_PATH_LEN];
                this->seg_path(lp, sizeof(lp), this->seg[0], 0);
                struct stat st;
                if (stat(lp, &st) == 0) {
                    long long age = now - (long long)st.st_mtime * 1000LL;
                    if (age > retention_ms) drop = 1;
                }
            }
            if (!drop) break;
            if (!this->drop_oldest()) break;
        }
    }

    /* index: return file position of the last entry with offset <= target (0 if none) */
    long long index_lookup(int ifd, long long target) {
        struct stat st;
        if (fstat(ifd, &st) != 0) return 0;
        long long n = (long long)st.st_size / 16;
        long long lo = 0, hi = n - 1, best = -1;
        unsigned char ent[16];
        while (lo <= hi) {
            long long mid = (lo + hi) / 2;
            if (pread(ifd, ent, 16, (off_t)(mid * 16)) != 16) break;
            long long off = (long long)be64_get(ent);
            if (off <= target) { best = mid; lo = mid + 1; } else { hi = mid - 1; }
        }
        if (best < 0) return 0;
        if (pread(ifd, ent, 16, (off_t)(best * 16)) != 16) return 0;
        return (long long)be64_get(ent + 8);
    }

    /* Fetch records into writer w (caller has already written hw + log_start and a
     * count placeholder at cnt_pos). Returns error code, sets *count. */
    int fetch(long long offset, int max_bytes, ByteWriter *w, int *count) {
        *count = 0;
        if (offset < 0 || offset < this->log_start) return E_OFFSET_OUT_OF_RANGE;
        if (offset >= this->next_offset) return E_NONE;
        int si = 0;
        for (int i = 0; i < this->seg_count; i++) {
            if (this->seg[i] <= offset) si = i; else break;
        }
        static unsigned char pay[MAX_RECORD_BYTES];
        long long target = offset;
        while (si < this->seg_count) {
            char lp[MAX_PATH_LEN], ip[MAX_PATH_LEN];
            this->seg_path(lp, sizeof(lp), this->seg[si], 0);
            this->seg_path(ip, sizeof(ip), this->seg[si], 1);
            int lfd = open(lp, O_RDONLY);
            int ifd = open(ip, O_RDONLY);
            if (lfd < 0) { if (ifd >= 0) close(ifd); return E_INTERNAL; }
            struct stat lst;
            if (fstat(lfd, &lst) != 0) { close(lfd); if (ifd >= 0) close(ifd); return E_INTERNAL; }
            long long seg_size = (long long)lst.st_size;
            long long pos = 0;
            if (ifd >= 0) { pos = this->index_lookup(ifd, target); close(ifd); }
            if (pos < 0 || pos > seg_size) pos = 0;
            long long seg_end_offset = (si + 1 < this->seg_count) ? this->seg[si + 1] : this->next_offset;
            unsigned char hdr[32];
            int done = 0;
            while (pos + 32 <= seg_size) {
                if (pread(lfd, hdr, 32, (off_t)pos) != 32) break;
                unsigned int rec_len = be32_get(hdr);
                if (rec_len < 28 || pos + 4 + (long long)rec_len > seg_size || rec_len > MAX_RECORD_BYTES) break;
                long long roff = (long long)be64_get(hdr + 4);
                long long rts = (long long)be64_get(hdr + 12);
                unsigned int klen_raw = be32_get(hdr + 24);
                unsigned int vlen = be32_get(hdr + 28);
                unsigned int klen = klen_raw == 0xffffffffu ? 0u : klen_raw;
                if (roff >= seg_end_offset) { done = 1; break; }
                if (roff < target) { pos += 4 + (long long)rec_len; continue; }
                /* size budget: always deliver at least one record */
                if (*count > 0 && (int)w->len + (int)(4 + 12 + 8 + 8 + klen + vlen) > max_bytes) { done = 2; break; }
                int plen = (int)(klen + vlen);
                if (plen > 0 && pread(lfd, pay, (size_t)plen, (off_t)(pos + 32)) != plen) break;
                unsigned int c = g_crc.update(0, hdr + 4, 16);
                unsigned char kl[8];
                be32_put(kl, klen_raw);
                be32_put(kl + 4, vlen);
                c = g_crc.update(c, kl, 8);
                if (plen > 0) c = g_crc.update(c, pay, (size_t)plen);
                if (c != be32_get(hdr + 20)) { close(lfd); return E_INTERNAL; }
                w->put_i64(roff);
                w->put_i64(rts);
                if (klen_raw == 0xffffffffu) w->put_bytes(nullptr, 0);
                else w->put_bytes(klen > 0 ? pay : (const unsigned char *)"", (int)klen);
                w->put_bytes(vlen > 0 ? pay + klen : (const unsigned char *)"", (int)vlen);
                if (w->err) { close(lfd); return E_MESSAGE_TOO_LARGE; }
                (*count)++;
                pos += 4 + (long long)rec_len;
            }
            close(lfd);
            if (done == 2) break;
            si++;
            if (si < this->seg_count) target = this->seg[si];
        }
        return E_NONE;
    }
};

/* ------------------------------------------------------------------ */
/* broker state: topics, groups, committed offsets                    */
/* ------------------------------------------------------------------ */

class Group {
    int used;
    char name[MAX_NAME];
    char topic[MAX_NAME];
    int generation;
    int member_count;
    char member[MAX_MEMBERS][64];
    long long seen[MAX_MEMBERS];

    int member_index(const char *member_id) {
        for (int i = 0; i < this->member_count; i++)
            if (strcmp(this->member[i], member_id) == 0) return i;
        return -1;
    }

    void remove_member(int idx) {
        for (int i = idx + 1; i < this->member_count; i++) {
            memcpy(this->member[i - 1], this->member[i], 64);
            this->seen[i - 1] = this->seen[i];
        }
        this->member_count--;
        this->generation++;
    }
};

class Commit {
    int used;
    char group[MAX_NAME];
    char topic[MAX_NAME];
    int partition;
    long long offset;
    char metadata[MAX_METADATA];
};

class Topic {
    int used;
    char name[MAX_NAME];
    int partitions;
    long long retention_bytes;
    long long retention_ms;
    long long created_ms;
    Partition part[MAX_PARTITIONS];

    int write_meta(const char *data_dir) {
        char dir[MAX_PATH_LEN], path[MAX_PATH_LEN];
        snprintf(dir, sizeof(dir), "%s/topics/%s", data_dir, this->name);
        if (mkdir_p(dir) != 0) return -1;
        snprintf(path, sizeof(path), "%s/meta", dir);
        string buf = string("");
        char tmp[512];
        int n = snprintf(tmp, sizeof(tmp),
                         "version=%d\npartitions=%d\nretention_bytes=%lld\nretention_ms=%lld\ncreated_ms=%lld\n",
                         CK_PROTOCOL, this->partitions, this->retention_bytes, this->retention_ms, this->created_ms);
        buf.append(tmp);
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) return -1;
        int rc = write_full(fd, (const unsigned char *)buf.c_str(), buf.length());
        (void)n;
        close(fd);
        return rc;
    }
};

class Conn {
    int fd;
    unsigned char *in;
    size_t in_len;
    unsigned char *out;
    size_t out_len;
    size_t out_sent;
    int used;

    Conn() {
        this->fd = -1;
        this->in = nullptr;
        this->out = nullptr;
        this->in_len = 0;
        this->out_len = 0;
        this->out_sent = 0;
        this->used = 0;
    }

    int open_conn(int cfd) {
        this->in = (unsigned char *)malloc(IN_CAP);
        this->out = (unsigned char *)malloc(OUT_CAP);
        if (this->in == nullptr || this->out == nullptr) {
            free(this->in);
            free(this->out);
            this->in = nullptr;
            this->out = nullptr;
            return -1;
        }
        this->fd = cfd;
        this->used = 1;
        int fl = fcntl(cfd, F_GETFL, 0);
        fcntl(cfd, F_SETFL, fl | O_NONBLOCK);
        int tcpn = 1;
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &tcpn, sizeof(tcpn));
        return 0;
    }

    void close_now(void) {
        if (this->fd >= 0) close(this->fd);
        free(this->in);
        free(this->out);
        this->in = nullptr;
        this->out = nullptr;
        this->fd = -1;
        this->used = 0;
        this->in_len = 0;
        this->out_len = 0;
        this->out_sent = 0;
    }
};

static Conn g_conns[MAX_CONNS];
static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

class Broker {
    Topic topics[MAX_TOPICS];
    int topic_count;
    char data_dir[MAX_PATH_LEN];
    Group groups[MAX_GROUPS];
    Commit commits[MAX_COMMITS];
    int commit_count;
    unsigned long member_seq;

    Topic *topic_find(const char *name) {
        for (int i = 0; i < this->topic_count; i++) {
            if (this->topics[i].used && strcmp(this->topics[i].name, name) == 0) return &this->topics[i];
        }
        return nullptr;
    }

    void seg_path_topic(const char *topic, int partition, char *out, size_t cap) {
        snprintf(out, cap, "%s/topics/%s/%d", this->data_dir, topic, partition);
    }

    int topic_create(const char *name, int partitions, long long retention_bytes, long long retention_ms) {
        if (!valid_name(name)) return E_INVALID_TOPIC;
        if (this->topic_find(name) != nullptr) return E_TOPIC_EXISTS;
        if (partitions <= 0) partitions = 1;
        if (partitions > MAX_PARTITIONS) return E_INVALID_REQUEST;
        if (this->topic_count >= MAX_TOPICS) return E_INTERNAL;
        Topic *t = &this->topics[this->topic_count];
        memset(t, 0, sizeof(*t));
        snprintf(t->name, sizeof(t->name), "%s", name);
        t->partitions = partitions;
        t->retention_bytes = retention_bytes > 0 ? retention_bytes : g_settings.default_retention_bytes;
        t->retention_ms = retention_ms > 0 ? retention_ms : g_settings.default_retention_ms;
        t->created_ms = now_ms();
        for (int i = 0; i < partitions; i++) {
            char dir[MAX_PATH_LEN];
            this->seg_path_topic(name, i, dir, sizeof(dir));
            Partition *pt = &t->part[i];
            if (pt->init(dir) != 0) {
                for (int j = 0; j < i; j++) {
                    Partition *pj = &t->part[j];
                    pj->close_files();
                }
                return E_INTERNAL;
            }
        }
        t->used = 1;
        this->topic_count++;
        Topic *tt = t;
        if (tt->write_meta(this->data_dir) != 0) return E_INTERNAL;
        return E_NONE;
    }

    int remove_topic_files(const char *name, int partitions) {
        for (int i = 0; i < partitions; i++) {
            char dir[MAX_PATH_LEN];
            this->seg_path_topic(name, i, dir, sizeof(dir));
            DIR *d = opendir(dir);
            if (d != nullptr) {
                struct dirent *de;
                while ((de = readdir(d)) != nullptr) {
                    if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
                    char p[MAX_PATH_LEN];
                    snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
                    unlink(p);
                }
                closedir(d);
            }
            rmdir(dir);
        }
        char dir[MAX_PATH_LEN], path[MAX_PATH_LEN];
        snprintf(dir, sizeof(dir), "%s/topics/%s", this->data_dir, name);
        snprintf(path, sizeof(path), "%s/meta", dir);
        unlink(path);
        rmdir(dir);
        return 0;
    }

    int topic_delete(const char *name) {
        for (int i = 0; i < this->topic_count; i++) {
            if (this->topics[i].used && strcmp(this->topics[i].name, name) == 0) {
                for (int p = 0; p < this->topics[i].partitions; p++) {
                    Partition *pp = &this->topics[i].part[p];
                    pp->close_files();
                }
                this->remove_topic_files(name, this->topics[i].partitions);
                this->topics[i].used = 0;
                /* compact the topic table */
                for (int j = i; j + 1 < this->topic_count; j++) this->topics[j] = this->topics[j + 1];
                this->topic_count--;
                if (this->topic_count > 0) memset(&this->topics[this->topic_count], 0, sizeof(Topic));
                return E_NONE;
            }
        }
        return E_UNKNOWN_TOPIC;
    }

    int topic_delete_records(const char *topic, int partition, long long offset, long long *new_start) {
        Topic *t = this->topic_find(topic);
        if (t == nullptr) return E_UNKNOWN_TOPIC;
        if (partition < 0 || partition >= t->partitions) return E_UNKNOWN_PARTITION;
        Partition *p = &t->part[partition];
        if (offset > p->next_offset) offset = p->next_offset;
        if (offset < 0) offset = 0;
        while (p->seg_count > 1 && p->seg[1] <= offset) {
            if (!p->drop_oldest()) break;
        }
        if (p->seg_count == 1 && p->seg[0] < offset) {
            /* delete inside the active segment: roll at the requested offset is not
             * possible if offset < next_offset; keep records until it rolls */
        }
        if (offset > p->log_start) {
            /* whole-segment deletion only: log_start moves to the first kept segment base
             * when offset lands on a segment boundary, otherwise to the offset requested
             * once the segment is rolled past. Record the effective value. */
            if (p->seg_count > 1 && p->seg[1] <= offset) p->log_start = p->seg[0];
        }
        *new_start = p->log_start;
        return E_NONE;
    }

    /* ---- committed offsets ---- */

    void commits_path(char *out, size_t cap) {
        snprintf(out, cap, "%s/offsets/commits.log", this->data_dir);
    }

    Commit *commit_find(const char *group, const char *topic, int partition) {
        for (int i = 0; i < this->commit_count; i++) {
            if (this->commits[i].used && this->commits[i].partition == partition &&
                strcmp(this->commits[i].group, group) == 0 && strcmp(this->commits[i].topic, topic) == 0)
                return &this->commits[i];
        }
        return nullptr;
    }

    int commit_set(const char *group, const char *topic, int partition, long long offset, const char *metadata) {
        Commit *c = this->commit_find(group, topic, partition);
        if (c == nullptr) {
            if (this->commit_count >= MAX_COMMITS) return E_INTERNAL;
            c = &this->commits[this->commit_count++];
            memset(c, 0, sizeof(*c));
            c->used = 1;
            snprintf(c->group, sizeof(c->group), "%s", group);
            snprintf(c->topic, sizeof(c->topic), "%s", topic);
            c->partition = partition;
        }
        c->offset = offset;
        snprintf(c->metadata, sizeof(c->metadata), "%s", metadata ? metadata : "");
        char dir[MAX_PATH_LEN], path[MAX_PATH_LEN];
        snprintf(dir, sizeof(dir), "%s/offsets", this->data_dir);
        if (mkdir_p(dir) != 0) return E_INTERNAL;
        this->commits_path(path, sizeof(path));
        int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd < 0) return E_INTERNAL;
        char tmp[MAX_NAME * 2 + MAX_METADATA + 64];
        int n = snprintf(tmp, sizeof(tmp), "%s\t%s\t%d\t%lld\t%s\n", c->group, c->topic, c->partition,
                         c->offset, c->metadata);
        string line = string("");
        line.append(tmp);
        int rc = write_full(fd, (const unsigned char *)line.c_str(), (size_t)n);
        if (g_settings.fsync) fsync(fd);
        close(fd);
        return rc == 0 ? E_NONE : E_INTERNAL;
    }

    long long commit_get(const char *group, const char *topic, int partition, char *meta_out, int meta_cap) {
        Commit *c = this->commit_find(group, topic, partition);
        if (c == nullptr) {
            if (meta_out && meta_cap > 0) meta_out[0] = 0;
            return -1;
        }
        if (meta_out && meta_cap > 0) snprintf(meta_out, (size_t)meta_cap, "%s", c->metadata);
        return c->offset;
    }

    int commit_delete_group(const char *group) {
        int removed = 0;
        for (int i = 0; i < this->commit_count; i++) {
            if (this->commits[i].used && strcmp(this->commits[i].group, group) == 0) {
                this->commits[i].used = 0;
                removed++;
            }
        }
        /* rewrite the commit log without the group */
        char path[MAX_PATH_LEN], tmp[MAX_PATH_LEN + 8];
        this->commits_path(path, sizeof(path));
        snprintf(tmp, sizeof(tmp), "%s.tmp", path);
        int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            char line[MAX_NAME * 2 + MAX_METADATA + 64];
            for (int i = 0; i < this->commit_count; i++) {
                if (!this->commits[i].used) continue;
                int n = snprintf(line, sizeof(line), "%s\t%s\t%d\t%lld\t%s\n", this->commits[i].group,
                                 this->commits[i].topic, this->commits[i].partition, this->commits[i].offset,
                                 this->commits[i].metadata);
                write_full(fd, (const unsigned char *)line, (size_t)n);
            }
            close(fd);
            rename(tmp, path);
        }
        /* compact */
        int w = 0;
        for (int i = 0; i < this->commit_count; i++) {
            if (this->commits[i].used) {
                if (w != i) this->commits[w] = this->commits[i];
                w++;
            }
        }
        this->commit_count = w;
        return removed;
    }

    void commits_load(void) {
        char path[MAX_PATH_LEN];
        this->commits_path(path, sizeof(path));
        FILE *f = fopen(path, "r");
        if (f == nullptr) return;
        char line[1024];
        while (fgets(line, sizeof(line), f) != nullptr) {
            char *nl = strchr(line, '\n');
            if (nl) *nl = 0;
            if (line[0] == 0) continue;
            char *p1 = strchr(line, '\t');
            if (p1 == nullptr) continue;
            *p1++ = 0;
            char *p2 = strchr(p1, '\t');
            if (p2 == nullptr) continue;
            *p2++ = 0;
            char *p3 = strchr(p2, '\t');
            if (p3 == nullptr) continue;
            *p3++ = 0;
            char *p4 = strchr(p3, '\t');
            const char *meta = "";
            if (p4 != nullptr) { *p4++ = 0; meta = p4; }
            Commit *c = this->commit_find(line, p1, atoi(p2));
            if (c == nullptr) {
                if (this->commit_count >= MAX_COMMITS) continue;
                c = &this->commits[this->commit_count++];
                memset(c, 0, sizeof(*c));
                c->used = 1;
                snprintf(c->group, sizeof(c->group), "%s", line);
                snprintf(c->topic, sizeof(c->topic), "%s", p1);
                c->partition = atoi(p2);
            }
            c->offset = strtoll(p3, nullptr, 10);
            snprintf(c->metadata, sizeof(c->metadata), "%s", meta);
        }
        fclose(f);
    }

    void load_topics(void) {
        char root[MAX_PATH_LEN];
        snprintf(root, sizeof(root), "%s/topics", this->data_dir);
        mkdir_p(root);
        DIR *d = opendir(root);
        if (d == nullptr) return;
        struct dirent *de;
        while ((de = readdir(d)) != nullptr) {
            if (de->d_name[0] == '.') continue;
            char meta_path[MAX_PATH_LEN];
            snprintf(meta_path, sizeof(meta_path), "%s/%s/meta", root, de->d_name);
            FILE *f = fopen(meta_path, "r");
            if (f == nullptr) continue;
            Topic t;
            memset(&t, 0, sizeof(t));
            snprintf(t.name, sizeof(t.name), "%s", de->d_name);
            t.partitions = 1;
            t.retention_bytes = g_settings.default_retention_bytes;
            t.retention_ms = g_settings.default_retention_ms;
            t.created_ms = now_ms();
            char line[256];
            while (fgets(line, sizeof(line), f) != nullptr) {
                char *eq = strchr(line, '=');
                if (eq == nullptr) continue;
                *eq++ = 0;
                char *nl = strchr(eq, '\n');
                if (nl) *nl = 0;
                if (strcmp(line, "partitions") == 0) t.partitions = atoi(eq);
                else if (strcmp(line, "retention_bytes") == 0) t.retention_bytes = strtoll(eq, nullptr, 10);
                else if (strcmp(line, "retention_ms") == 0) t.retention_ms = strtoll(eq, nullptr, 10);
                else if (strcmp(line, "created_ms") == 0) t.created_ms = strtoll(eq, nullptr, 10);
            }
            fclose(f);
            if (t.partitions <= 0 || t.partitions > MAX_PARTITIONS) continue;
            if (this->topic_count >= MAX_TOPICS) break;
            int ok = 1;
            for (int i = 0; i < t.partitions; i++) {
                char dir[MAX_PATH_LEN];
                this->seg_path_topic(t.name, i, dir, sizeof(dir));
                Partition *pt = &t.part[i];
                if (pt->init(dir) != 0) { ok = 0; break; }
            }
            if (!ok) continue;
            t.used = 1;
            this->topics[this->topic_count++] = t;
        }
        closedir(d);
    }

    void sweep(long long now) {
        for (int i = 0; i < this->topic_count; i++) {
            Topic *t = &this->topics[i];
            if (!t->used) continue;
            for (int p = 0; p < t->partitions; p++) {
                Partition *pt = &t->part[p];
                pt->retention(t->retention_bytes, t->retention_ms, now);
            }
        }
    }

    /* ---- groups ---- */

    Group *group_find(const char *name) {
        for (int i = 0; i < MAX_GROUPS; i++)
            if (this->groups[i].used && strcmp(this->groups[i].name, name) == 0) return &this->groups[i];
        return nullptr;
    }

    /* ------------------------------------------------------------------ */
    /* request dispatch (server side)                                      */
    /* ------------------------------------------------------------------ */

    int api_produce(ByteReader *r, ByteWriter *w) {
        char topic[MAX_NAME];
        if (r->str(topic, sizeof(topic)) != 0) return E_INVALID_REQUEST;
        int partition = r->i32();
        unsigned int count = r->u32();
        if (r->err) return E_INVALID_REQUEST;
        Topic *t = this->topic_find(topic);
        if (t == nullptr) return E_UNKNOWN_TOPIC;
        if (partition == -1) {
            /* key-routed: peek the first record's key */
            size_t save = r->pos;
            const unsigned char *k = nullptr;
            int klen = 0;
            if (count > 0) {
                ByteReader peek = ByteReader(r->p, r->len);
                ByteReader *pk = &peek;
                pk->pos = r->pos;
                pk->err = r->err;
                if (pk->bytes(&k, &klen) == 0 && !pk->err && klen > 0) {
                    unsigned int h = fnv1a(k, klen);
                    partition = (int)(h % (unsigned int)t->partitions);
                } else {
                    partition = 0;
                }
            } else {
                partition = 0;
            }
            r->pos = save;
        }
        if (partition < 0 || partition >= t->partitions) return E_UNKNOWN_PARTITION;
        Partition *p = &t->part[partition];
        long long base = p->next_offset;
        long long ts = now_ms();
        for (unsigned int i = 0; i < count; i++) {
            const unsigned char *k = nullptr, *v = nullptr;
            int klen = 0, vlen = 0;
            if (r->bytes(&k, &klen) != 0) return E_INVALID_REQUEST;
            if (r->bytes(&v, &vlen) != 0) return E_INVALID_REQUEST;
            if (k == nullptr) klen = -1;
            if (klen > MAX_KEY_LEN || vlen > MAX_VALUE_LEN) return E_MESSAGE_TOO_LARGE;
            if (p->append(ts, k, klen, v, vlen) < 0) return E_INTERNAL;
        }
        if (count > 0) {
            p->retention(t->retention_bytes, t->retention_ms, now_ms());
            if (p->next_offset - 1 < p->log_start) return E_INTERNAL;
        }
        w->put_i64(base);
        w->put_u32(count);
        w->put_u32((unsigned int)partition);
        return E_NONE;
    }

    int api_fetch(ByteReader *r, ByteWriter *w) {
        char topic[MAX_NAME];
        if (r->str(topic, sizeof(topic)) != 0) return E_INVALID_REQUEST;
        int partition = r->i32();
        long long offset = r->i64();
        int max_bytes = r->i32();
        if (r->err) return E_INVALID_REQUEST;
        if (max_bytes <= 0 || max_bytes > MAX_FRAME - 64) max_bytes = 64 * 1024;
        Topic *t = this->topic_find(topic);
        if (t == nullptr) return E_UNKNOWN_TOPIC;
        if (partition < 0 || partition >= t->partitions) return E_UNKNOWN_PARTITION;
        Partition *p = &t->part[partition];
        w->put_i64(p->next_offset);
        w->put_i64(p->log_start);
        size_t cnt_pos = w->len;
        w->put_u32(0);
        int count = 0;
        int rc = p->fetch(offset, max_bytes, w, &count);
        if (rc != E_NONE) return rc;
        be32_put(w->p + cnt_pos, (unsigned int)count);
        return E_NONE;
    }

    int api_metadata(ByteReader *r, ByteWriter *w) {
        char topic[MAX_NAME];
        if (r->str(topic, sizeof(topic)) != 0) return E_INVALID_REQUEST;
        int match_all = topic[0] == 0;
        Topic *only = nullptr;
        if (!match_all) {
            only = this->topic_find(topic);
            if (only == nullptr) return E_UNKNOWN_TOPIC;
        }
        w->put_str(CK_SERVER_ID);
        size_t cnt_pos = w->len;
        w->put_u32(0);
        unsigned int n = 0;
        for (int i = 0; i < this->topic_count; i++) {
            Topic *t = &this->topics[i];
            if (!t->used) continue;
            if (!match_all && t != only) continue;
            w->put_str(t->name);
            w->put_u32((unsigned int)t->partitions);
            w->put_i64(t->retention_bytes);
            w->put_i64(t->retention_ms);
            for (int p = 0; p < t->partitions; p++) {
                Partition *pt = &t->part[p];
                w->put_u32((unsigned int)p);
                w->put_i64(pt->log_start);
                w->put_i64(pt->next_offset);
                w->put_u32((unsigned int)pt->seg_count);
            }
            n++;
        }
        if (w->err) return E_MESSAGE_TOO_LARGE;
        be32_put(w->p + cnt_pos, n);
        return E_NONE;
    }

    int api_create_topic(ByteReader *r, ByteWriter *w) {
        char name[MAX_NAME];
        if (r->str(name, sizeof(name)) != 0) return E_INVALID_REQUEST;
        int partitions = r->i32();
        long long rb = r->i64();
        long long rm = r->i64();
        if (r->err) return E_INVALID_REQUEST;
        int rc = this->topic_create(name, partitions, rb, rm);
        if (rc != E_NONE) return rc;
        w->put_str(name);
        return E_NONE;
    }

    int api_delete_topic(ByteReader *r, ByteWriter *w) {
        char name[MAX_NAME];
        if (r->str(name, sizeof(name)) != 0) return E_INVALID_REQUEST;
        (void)w;
        return this->topic_delete(name);
    }

    int api_group_join(ByteReader *r, ByteWriter *w) {
        char group[MAX_NAME], member[64], topic[MAX_NAME];
        if (r->str(group, sizeof(group)) != 0) return E_INVALID_REQUEST;
        if (r->str(member, sizeof(member)) != 0) return E_INVALID_REQUEST;
        if (r->str(topic, sizeof(topic)) != 0) return E_INVALID_REQUEST;
        if (!valid_name(group)) return E_INVALID_REQUEST;
        Topic *t = this->topic_find(topic);
        if (t == nullptr) return E_UNKNOWN_TOPIC;
        Group *g = this->group_find(group);
        if (g == nullptr) {
            for (int i = 0; i < MAX_GROUPS; i++) {
                if (!this->groups[i].used) { g = &this->groups[i]; break; }
            }
            if (g == nullptr) return E_INTERNAL;
            memset(g, 0, sizeof(*g));
            g->used = 1;
            snprintf(g->name, sizeof(g->name), "%s", group);
            snprintf(g->topic, sizeof(g->topic), "%s", topic);
            g->generation = 0;
            g->member_count = 0;
        } else if (strcmp(g->topic, topic) != 0) {
            return E_TOPIC_MISMATCH;
        }
        int idx = -1;
        if (member[0] == 0) {
            if (g->member_count >= MAX_MEMBERS) return E_GROUP_FULL;
            this->member_seq++;
            snprintf(member, sizeof(member), "member-%lu-%ld", this->member_seq, (long)getpid());
            idx = -1;
        } else {
            idx = g->member_index(member);
        }
        if (idx < 0) {
            if (g->member_count >= MAX_MEMBERS) return E_GROUP_FULL;
            snprintf(g->member[g->member_count], 64, "%s", member);
            g->seen[g->member_count] = now_ms();
            g->member_count++;
            g->generation++;
            idx = g->member_count - 1;
        } else {
            g->seen[idx] = now_ms();
        }
        w->put_str(member);
        w->put_u32((unsigned int)g->generation);
        w->put_u32((unsigned int)g->member_count);
        /* round-robin assignment: member idx [0..n) owns partitions p with p % n == idx */
        int assigned = 0;
        for (int p = 0; p < t->partitions; p++) if (p % g->member_count == idx) assigned++;
        w->put_u32((unsigned int)assigned);
        for (int p = 0; p < t->partitions; p++) {
            if (p % g->member_count == idx) w->put_u32((unsigned int)p);
        }
        return E_NONE;
    }

    int api_group_heartbeat(ByteReader *r, ByteWriter *w) {
        char group[MAX_NAME], member[64];
        if (r->str(group, sizeof(group)) != 0) return E_INVALID_REQUEST;
        if (r->str(member, sizeof(member)) != 0) return E_INVALID_REQUEST;
        int gen = r->i32();
        if (r->err) return E_INVALID_REQUEST;
        Group *g = this->group_find(group);
        if (g == nullptr) return E_GROUP_NOT_FOUND;
        int idx = g->member_index(member);
        if (idx < 0 || gen != g->generation) return E_STALE_GENERATION;
        g->seen[idx] = now_ms();
        w->put_u32((unsigned int)g->generation);
        return E_NONE;
    }

    int api_group_leave(ByteReader *r, ByteWriter *w) {
        char group[MAX_NAME], member[64];
        if (r->str(group, sizeof(group)) != 0) return E_INVALID_REQUEST;
        if (r->str(member, sizeof(member)) != 0) return E_INVALID_REQUEST;
        (void)w;
        Group *g = this->group_find(group);
        if (g == nullptr) return E_GROUP_NOT_FOUND;
        int idx = g->member_index(member);
        if (idx < 0) return E_GROUP_NOT_FOUND;
        g->remove_member(idx);
        return E_NONE;
    }

    int api_offset_commit(ByteReader *r, ByteWriter *w) {
        char group[MAX_NAME], topic[MAX_NAME], meta[MAX_METADATA];
        if (r->str(group, sizeof(group)) != 0) return E_INVALID_REQUEST;
        if (r->str(topic, sizeof(topic)) != 0) return E_INVALID_REQUEST;
        int partition = r->i32();
        long long offset = r->i64();
        if (r->str(meta, sizeof(meta)) != 0) meta[0] = 0;
        if (r->err) return E_INVALID_REQUEST;
        Topic *t = this->topic_find(topic);
        if (t == nullptr) return E_UNKNOWN_TOPIC;
        if (partition < 0 || partition >= t->partitions) return E_UNKNOWN_PARTITION;
        if (offset < 0) return E_INVALID_REQUEST;
        (void)w;
        return this->commit_set(group, topic, partition, offset, meta);
    }

    int api_offset_fetch(ByteReader *r, ByteWriter *w) {
        char group[MAX_NAME], topic[MAX_NAME];
        if (r->str(group, sizeof(group)) != 0) return E_INVALID_REQUEST;
        if (r->str(topic, sizeof(topic)) != 0) return E_INVALID_REQUEST;
        int partition = r->i32();
        if (r->err) return E_INVALID_REQUEST;
        Topic *t = this->topic_find(topic);
        if (t == nullptr) return E_UNKNOWN_TOPIC;
        if (partition < 0 || partition >= t->partitions) return E_UNKNOWN_PARTITION;
        char meta[MAX_METADATA];
        long long off = this->commit_get(group, topic, partition, meta, sizeof(meta));
        w->put_i64(off);
        w->put_str(meta);
        return E_NONE;
    }

    int api_list_groups(ByteReader *r, ByteWriter *w) {
        (void)r;
        size_t cnt_pos = w->len;
        w->put_u32(0);
        unsigned int n = 0;
        for (int i = 0; i < MAX_GROUPS; i++) {
            Group *g = &this->groups[i];
            if (!g->used) continue;
            w->put_str(g->name);
            w->put_str(g->topic);
            w->put_str(g->member_count > 0 ? "Stable" : "Empty");
            w->put_u32((unsigned int)g->member_count);
            w->put_u32((unsigned int)g->generation);
            n++;
        }
        if (w->err) return E_MESSAGE_TOO_LARGE;
        be32_put(w->p + cnt_pos, n);
        return E_NONE;
    }

    int api_describe_group(ByteReader *r, ByteWriter *w) {
        char group[MAX_NAME];
        if (r->str(group, sizeof(group)) != 0) return E_INVALID_REQUEST;
        Group *g = this->group_find(group);
        if (g == nullptr) return E_GROUP_NOT_FOUND;
        w->put_str(g->name);
        w->put_str(g->topic);
        w->put_str(g->member_count > 0 ? "Stable" : "Empty");
        w->put_u32((unsigned int)g->generation);
        w->put_u32((unsigned int)g->member_count);
        for (int i = 0; i < g->member_count; i++) w->put_str(g->member[i]);
        unsigned int n = 0;
        size_t cnt_pos = w->len;
        w->put_u32(0);
        for (int i = 0; i < this->commit_count; i++) {
            Commit *c = &this->commits[i];
            if (!c->used || strcmp(c->group, group) != 0) continue;
            w->put_str(c->topic);
            w->put_u32((unsigned int)c->partition);
            w->put_i64(c->offset);
            w->put_str(c->metadata);
            n++;
        }
        if (w->err) return E_MESSAGE_TOO_LARGE;
        be32_put(w->p + cnt_pos, n);
        return E_NONE;
    }

    int api_delete_group(ByteReader *r, ByteWriter *w) {
        char group[MAX_NAME];
        if (r->str(group, sizeof(group)) != 0) return E_INVALID_REQUEST;
        (void)w;
        Group *g = this->group_find(group);
        int removed = this->commit_delete_group(group);
        if (g != nullptr) { g->used = 0; removed++; }
        return removed > 0 ? E_NONE : E_GROUP_NOT_FOUND;
    }

    int api_delete_records(ByteReader *r, ByteWriter *w) {
        char topic[MAX_NAME];
        if (r->str(topic, sizeof(topic)) != 0) return E_INVALID_REQUEST;
        int partition = r->i32();
        long long offset = r->i64();
        if (r->err) return E_INVALID_REQUEST;
        long long ns = 0;
        int rc = this->topic_delete_records(topic, partition, offset, &ns);
        if (rc != E_NONE) return rc;
        w->put_i64(ns);
        return E_NONE;
    }

    int api_list_offsets(ByteReader *r, ByteWriter *w) {
        char topic[MAX_NAME];
        if (r->str(topic, sizeof(topic)) != 0) return E_INVALID_REQUEST;
        int partition = r->i32();
        if (r->err) return E_INVALID_REQUEST;
        Topic *t = this->topic_find(topic);
        if (t == nullptr) return E_UNKNOWN_TOPIC;
        if (partition < 0 || partition >= t->partitions) return E_UNKNOWN_PARTITION;
        Partition *p = &t->part[partition];
        w->put_i64(p->log_start);
        w->put_i64(p->next_offset);
        w->put_i64(p->total_bytes);
        w->put_u32((unsigned int)p->seg_count);
        return E_NONE;
    }

    int api_ping(ByteWriter *w) {
        char srv[64];
        snprintf(srv, sizeof(srv), "%s/%s", CK_SERVER_ID, CK_VERSION);
        w->put_str(srv);
        w->put_u32(CK_PROTOCOL);
        return E_NONE;
    }

    int dispatch(unsigned short api, const unsigned char *payload, int plen, ByteWriter *w) {
        ByteReader r = ByteReader(payload, (size_t)(plen < 0 ? 0 : plen));
        int rc = E_UNSUPPORTED;
        switch (api) {
        case API_PRODUCE: rc = this->api_produce(&r, w); break;
        case API_FETCH: rc = this->api_fetch(&r, w); break;
        case API_METADATA: rc = this->api_metadata(&r, w); break;
        case API_CREATE_TOPIC: rc = this->api_create_topic(&r, w); break;
        case API_DELETE_TOPIC: rc = this->api_delete_topic(&r, w); break;
        case API_GROUP_JOIN: rc = this->api_group_join(&r, w); break;
        case API_GROUP_HEARTBEAT: rc = this->api_group_heartbeat(&r, w); break;
        case API_GROUP_LEAVE: rc = this->api_group_leave(&r, w); break;
        case API_OFFSET_COMMIT: rc = this->api_offset_commit(&r, w); break;
        case API_OFFSET_FETCH: rc = this->api_offset_fetch(&r, w); break;
        case API_LIST_GROUPS: rc = this->api_list_groups(&r, w); break;
        case API_DESCRIBE_GROUP: rc = this->api_describe_group(&r, w); break;
        case API_DELETE_GROUP: rc = this->api_delete_group(&r, w); break;
        case API_DELETE_RECORDS: rc = this->api_delete_records(&r, w); break;
        case API_LIST_OFFSETS: rc = this->api_list_offsets(&r, w); break;
        case API_PING: rc = this->api_ping(w); break;
        default: return E_UNSUPPORTED;
        }
        if (r.err && rc == E_NONE) rc = E_INVALID_REQUEST;
        return rc;
    }

    /* ------------------------------------------------------------------ */
    /* broker server loop                                                  */
    /* ------------------------------------------------------------------ */

    /* returns 0 keep connection, -1 close */
    int process_frames(Conn *c) {
        while (c->in_len >= 4) {
            unsigned int flen = be32_get(c->in);
            if (flen < 6 || flen > MAX_FRAME) return -1;
            if (c->in_len < 4u + (size_t)flen) break;
            unsigned short api = be16_get(c->in + 4);
            unsigned int corr = be32_get(c->in + 6);
            if (c->out_len + 10 + MAX_FRAME > OUT_CAP && c->out_len > 0) break;

            ByteWriter w = ByteWriter(c->out + c->out_len + 10, OUT_CAP - c->out_len - 10);
            int err = this->dispatch(api, c->in + 10, (int)(flen - 6), &w);
            if (w.err) {
                err = E_MESSAGE_TOO_LARGE;
                w.len = 0;
            }
            be32_put(c->out + c->out_len, (unsigned int)(w.len + 6));
            be32_put(c->out + c->out_len + 4, corr);
            be16_put(c->out + c->out_len + 8, (unsigned int)err & 0xffff);
            c->out_len += 10 + w.len;
            size_t used = 4u + (size_t)flen;
            memmove(c->in, c->in + used, c->in_len - used);
            c->in_len -= used;
        }
        return 0;
    }

    int open_listener(const char *host, int port) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((unsigned short)port);
        if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
            close(fd);
            return -1;
        }
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            close(fd);
            return -1;
        }
        if (listen(fd, 128) != 0) {
            close(fd);
            return -1;
        }
        int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        return fd;
    }

    int init_broker(const char *dir) {
        snprintf(this->data_dir, sizeof(this->data_dir), "%s", dir);
        if (mkdir_p(this->data_dir) != 0) return -1;
        this->load_topics();
        this->commits_load();
        return 0;
    }

    int serve(const char *host, int port, const char *dir) {
        g_crc.init();
        if (this->init_broker(dir) != 0) {
            fprintf(stderr, "ckafka: cannot initialise data dir %s: %s\n", dir, strerror(errno));
            return 1;
        }
        int lfd = this->open_listener(host, port);
        if (lfd < 0) {
            fprintf(stderr, "ckafka: cannot listen on %s:%d: %s\n", host, port, strerror(errno));
            return 1;
        }
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_signal;
        sigaction(SIGINT, &sa, nullptr);
        sigaction(SIGTERM, &sa, nullptr);
        signal(SIGPIPE, SIG_IGN);

        if (!g_settings.quiet) {
            printf("ckafka broker %s listening on %s:%d data=%s topics=%d\n", CK_VERSION, host, port, dir, this->topic_count);
            fflush(stdout);
        }
        long long last_sweep = now_ms();
        while (!g_stop) {
            struct pollfd pfds[MAX_CONNS + 1];
            int map[MAX_CONNS + 1];
            int n = 0;
            pfds[n].fd = lfd;
            pfds[n].events = POLLIN;
            pfds[n].revents = 0;
            map[n] = -1;
            n++;
            for (int i = 0; i < MAX_CONNS; i++) {
                if (!g_conns[i].used) continue;
                pfds[n].fd = g_conns[i].fd;
                pfds[n].events = POLLIN;
                if (g_conns[i].out_sent < g_conns[i].out_len) pfds[n].events |= POLLOUT;
                pfds[n].revents = 0;
                map[n] = i;
                n++;
            }
            int pr = poll(pfds, (nfds_t)n, 100);
            if (pr > 0) {
                if (pfds[0].revents & POLLIN) {
                    for (;;) {
                        int cfd = accept(lfd, nullptr, nullptr);
                        if (cfd < 0) break;
                        int slot = -1;
                        for (int i = 0; i < MAX_CONNS; i++) {
                            if (!g_conns[i].used) { slot = i; break; }
                        }
                        if (slot < 0) { close(cfd); continue; }
                        Conn *c = &g_conns[slot];
                        *c = Conn();
                        if (c->open_conn(cfd) != 0) { close(cfd); continue; }
                    }
                }
                for (int k = 1; k < n; k++) {
                    int ci = map[k];
                    Conn *c = &g_conns[ci];
                    if (!c->used) continue;
                    if (pfds[k].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                        if (!(pfds[k].revents & POLLIN)) { c->close_now(); continue; }
                    }
                    if (pfds[k].revents & POLLIN) {
                        if (c->in_len >= IN_CAP) { c->close_now(); continue; }
                        ssize_t got = read(c->fd, c->in + c->in_len, IN_CAP - c->in_len);
                        if (got <= 0) {
                            if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                                /* nothing to read yet */
                            } else {
                                c->close_now();
                                continue;
                            }
                        } else {
                            c->in_len += (size_t)got;
                            if (this->process_frames(c) != 0) { c->close_now(); continue; }
                        }
                    }
                    if (c->out_sent < c->out_len) {
                        ssize_t sent = write(c->fd, c->out + c->out_sent, c->out_len - c->out_sent);
                        if (sent > 0) {
                            c->out_sent += (size_t)sent;
                            if (c->out_sent == c->out_len) { c->out_sent = 0; c->out_len = 0; }
                        } else if (sent < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                            c->close_now();
                            continue;
                        }
                    }
                }
            }
            long long now = now_ms();
            if (now - last_sweep >= 100) {
                this->sweep(now);
                last_sweep = now;
            }
        }
        for (int i = 0; i < MAX_CONNS; i++) if (g_conns[i].used) g_conns[i].close_now();
        close(lfd);
        for (int i = 0; i < this->topic_count; i++) {
            for (int p = 0; p < this->topics[i].partitions; p++) {
                Partition *pp = &this->topics[i].part[p];
                pp->close_files();
            }
        }
        return 0;
    }
};

static Broker g_broker;

/* ------------------------------------------------------------------ */
/* client side: framing + typed API calls                              */
/* ------------------------------------------------------------------ */

class Endpoint {
    char host[128];
    int port;

    Endpoint() {
        this->host[0] = 0;
        this->port = 0;
    }

    int parse(const char *s) {
        const char *colon = strrchr(s, ':');
        if (colon == nullptr || colon == s) return -1;
        size_t hl = (size_t)(colon - s);
        if (hl >= sizeof(this->host)) return -1;
        memcpy(this->host, s, hl);
        this->host[hl] = 0;
        int p = atoi(colon + 1);
        if (p <= 0 || p > 65535) return -1;
        if (strcmp(this->host, "localhost") == 0) snprintf(this->host, sizeof(this->host), "127.0.0.1");
        this->port = p;
        return 0;
    }

    int connect_now(void) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((unsigned short)this->port);
        if (inet_pton(AF_INET, this->host, &addr.sin_addr) != 1) { close(fd); errno = EINVAL; return -1; }
        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            int e = errno;
            close(fd);
            errno = e;
            return -1;
        }
        int tcpn = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &tcpn, sizeof(tcpn));
        return fd;
    }
};

class PartInfo {
    int partition;
    long long log_start;
    long long high;
    int segments;
};

class TopicMeta {
    char name[MAX_NAME];
    int partitions;
    long long retention_bytes;
    long long retention_ms;
    PartInfo part[MAX_PARTITIONS];

    void print_json(void) {
        printf("{\"name\":\""); fputs(this->name, stdout);
        printf("\",\"partitions\":%d,\"retention_bytes\":%lld,\"retention_ms\":%lld,\"partition_detail\":[",
               this->partitions, this->retention_bytes, this->retention_ms);
        for (int p = 0; p < this->partitions; p++) {
            if (p) fputc(',', stdout);
            printf("{\"partition\":%d,\"log_start\":%lld,\"high_watermark\":%lld,\"segments\":%d}",
                   this->part[p].partition, this->part[p].log_start, this->part[p].high, this->part[p].segments);
        }
        printf("]}\n");
    }

    long long total_records(void) {
        long long recs = 0;
        for (int p = 0; p < this->partitions; p++) recs += this->part[p].high;
        return recs;
    }

    long long retained_records(void) {
        long long kept = 0;
        for (int p = 0; p < this->partitions; p++) kept += this->part[p].high - this->part[p].log_start;
        return kept;
    }
};

static void json_str(FILE *out, const unsigned char *s, int len) {
    fputc('"', out);
    for (int i = 0; i < len; i++) {
        unsigned char c = s[i];
        switch (c) {
        case '"': fputs("\\\"", out); break;
        case '\\': fputs("\\\\", out); break;
        case '\n': fputs("\\n", out); break;
        case '\r': fputs("\\r", out); break;
        case '\t': fputs("\\t", out); break;
        default:
            if (c < 0x20 || c >= 0x7f) fprintf(out, "\\u%04x", c);
            else fputc(c, out);
        }
    }
    fputc('"', out);
}

class Rec {
    long long offset;
    long long ts;
    int partition;
    int has_key;
    unsigned char *key;
    int klen;
    unsigned char *val;
    int vlen;

    void print(const char *topic, const char *format) {
        if (strcmp(format, "jsonl") == 0) {
            fputs("{\"topic\":", stdout);
            json_str(stdout, (const unsigned char *)topic, (int)strlen(topic));
            printf(",\"partition\":%d,\"offset\":%lld,\"timestamp\":%lld,\"key\":", this->partition, this->offset, this->ts);
            if (this->has_key && this->key != nullptr) json_str(stdout, this->key, this->klen);
            else fputs("null", stdout);
            fputs(",\"value\":", stdout);
            json_str(stdout, this->val ? this->val : (const unsigned char *)"", this->vlen);
            fputs("}\n", stdout);
        } else {
            if (this->vlen > 0) fwrite(this->val, 1, (size_t)this->vlen, stdout);
            fputc('\n', stdout);
        }
    }
};

#define MAX_FETCH_RECS 4096

static unsigned char g_req[MAX_FRAME + 16];
static unsigned char g_resp[MAX_FRAME + 16];
static const char *g_broker_opt = nullptr;

class Client {
    int fd;
    unsigned int corr;

    Client() {
        this->fd = -1;
        this->corr = 0;
    }

    void close_now(void) {
        if (this->fd >= 0) close(this->fd);
        this->fd = -1;
    }

    ByteWriter begin(void) {
        return ByteWriter(g_req + 10, MAX_FRAME);
    }

    /* Send the request built in g_req and read the response into g_resp.
     * Returns transport status (0 ok), sets *err to the broker error code. */
    int send_req(unsigned short api, ByteWriter *w, int *resp_len, int *err) {
        if (w->err) { *err = E_MESSAGE_TOO_LARGE; return -1; }
        this->corr++;
        be32_put(g_req, (unsigned int)(w->len + 6));
        be16_put(g_req + 4, api);
        be32_put(g_req + 6, this->corr);
        if (write_full(this->fd, g_req, w->len + 10) != 0) return -1;
        unsigned char lbuf[4];
        if (read_full(this->fd, lbuf, 4) != 0) return -1;
        unsigned int rlen = be32_get(lbuf);
        if (rlen < 6 || rlen > MAX_FRAME) { *err = E_INVALID_REQUEST; return -1; }
        if (read_full(this->fd, g_resp, rlen) != 0) return -1;
        if (be32_get(g_resp) != this->corr) { *err = E_INVALID_REQUEST; return -1; }
        *err = (int)(short)be16_get(g_resp + 4);
        *resp_len = (int)(rlen - 6);
        return 0;
    }

    ByteReader reader(int rlen) {
        return ByteReader(g_resp + 6, (size_t)(rlen < 0 ? 0 : rlen));
    }

    int connect_broker(const char *b) {
        Endpoint ep = Endpoint();
        if (ep.parse(b) != 0) {
            fprintf(stderr, "ckafka: invalid broker address '%s' (expected host:port)\n", b);
            return -1;
        }
        int s = ep.connect_now();
        if (s < 0) {
            fprintf(stderr, "ckafka: cannot connect to broker %s:%d: %s\n", ep.host, ep.port, strerror(errno));
            return -1;
        }
        this->fd = s;
        return 0;
    }

    int metadata(const char *topic, vector<TopicMeta, arena> *out) {
        ByteWriter w = this->begin();
        w.put_str(topic ? topic : "");
        int rlen = 0, err = 0;
        if (this->send_req(API_METADATA, &w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        if (err != E_NONE) return err;
        ByteReader r = this->reader(rlen);
        char server[64];
        r.str(server, sizeof(server));
        unsigned int n = r.u32();
        out->clear();
        for (unsigned int i = 0; i < n; i++) {
            char name[MAX_NAME];
            if (r.str(name, sizeof(name)) != 0) break;
            int parts = r.i32();
            long long rb = r.i64();
            long long rm = r.i64();
            if (r.err) break;
            TopicMeta t;
            memset(&t, 0, sizeof(t));
            snprintf(t.name, sizeof(t.name), "%s", name);
            t.partitions = parts;
            t.retention_bytes = rb;
            t.retention_ms = rm;
            for (int p = 0; p < parts; p++) {
                int pn = r.i32();
                long long ls = r.i64();
                long long hw = r.i64();
                int sc = r.i32();
                if (pn >= 0 && pn < MAX_PARTITIONS) {
                    t.part[pn].partition = pn;
                    t.part[pn].log_start = ls;
                    t.part[pn].high = hw;
                    t.part[pn].segments = sc;
                }
            }
            out->push(t);
        }
        return r.err ? E_INVALID_REQUEST : E_NONE;
    }

    int list_offsets(const char *topic, int partition, long long *log_start,
                     long long *high, long long *bytes, int *segments) {
        ByteWriter w = this->begin();
        w.put_str(topic);
        w.put_u32((unsigned int)partition);
        int rlen = 0, err = 0;
        if (this->send_req(API_LIST_OFFSETS, &w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        if (err != E_NONE) return err;
        ByteReader r = this->reader(rlen);
        *log_start = r.i64();
        *high = r.i64();
        *bytes = r.i64();
        *segments = r.i32();
        return r.err ? E_INVALID_REQUEST : E_NONE;
    }

    int create_topic(const char *name, int partitions, long long rb, long long rm) {
        ByteWriter w = this->begin();
        w.put_str(name);
        w.put_u32((unsigned int)partitions);
        w.put_i64(rb);
        w.put_i64(rm);
        int rlen = 0, err = 0;
        if (this->send_req(API_CREATE_TOPIC, &w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        return err;
    }

    int delete_topic(const char *name) {
        ByteWriter w = this->begin();
        w.put_str(name);
        int rlen = 0, err = 0;
        if (this->send_req(API_DELETE_TOPIC, &w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        return err;
    }

    int ping(char *server, int cap, int *proto) {
        ByteWriter w = this->begin();
        int rlen = 0, err = 0;
        if (this->send_req(API_PING, &w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        if (err != E_NONE) return err;
        ByteReader r = this->reader(rlen);
        r.str(server, cap);
        if (proto) *proto = r.i32();
        return r.err ? E_INVALID_REQUEST : E_NONE;
    }

    int produce(const char *topic, int partition, const unsigned char *key, int klen,
                const unsigned char *val, int vlen, long long *base_out, int *partition_out) {
        ByteWriter w = this->begin();
        w.put_str(topic);
        w.put_u32((unsigned int)partition);
        w.put_u32(1);
        w.put_bytes(key, klen);
        w.put_bytes(val, vlen);
        int rlen = 0, err = 0;
        if (this->send_req(API_PRODUCE, &w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        if (err != E_NONE) return err;
        ByteReader r = this->reader(rlen);
        *base_out = r.i64();
        r.u32();
        *partition_out = r.i32();
        return r.err ? E_INVALID_REQUEST : E_NONE;
    }

    /* Fetch up to max_bytes; records point into static decode storage valid until the next call. */
    int fetch(const char *topic, int partition, long long offset, int max_bytes,
              vector<Rec, arena> *recs, int max_recs, long long *high, long long *log_start) {
        static unsigned char dec[MAX_FRAME];
        ByteWriter w = this->begin();
        w.put_str(topic);
        w.put_u32((unsigned int)partition);
        w.put_i64(offset);
        w.put_u32((unsigned int)max_bytes);
        int rlen = 0, err = 0;
        if (this->send_req(API_FETCH, &w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        if (err != E_NONE) return err;
        ByteReader r = this->reader(rlen);
        *high = r.i64();
        *log_start = r.i64();
        unsigned int n = r.u32();
        if (r.err || (int)n > rlen) return E_INVALID_REQUEST;
        size_t dpos = 0;
        recs->clear();
        for (unsigned int i = 0; i < n; i++) {
            long long off = r.i64();
            long long ts = r.i64();
            const unsigned char *k = nullptr, *v = nullptr;
            int klen = 0, vlen = 0;
            if (r.bytes(&k, &klen) != 0) return E_INVALID_REQUEST;
            if (r.bytes(&v, &vlen) != 0) return E_INVALID_REQUEST;
            if ((int)recs->length() < max_recs) {
                Rec rc;
                rc.offset = off;
                rc.ts = ts;
                rc.partition = partition;
                rc.has_key = k != nullptr ? 1 : 0;
                rc.klen = klen;
                if (klen > 0 && k != nullptr) { memcpy(dec + dpos, k, (size_t)klen); rc.key = dec + dpos; dpos += (size_t)klen; }
                else rc.key = nullptr;
                rc.vlen = vlen;
                if (vlen > 0 && v != nullptr) { memcpy(dec + dpos, v, (size_t)vlen); rc.val = dec + dpos; dpos += (size_t)vlen; }
                else rc.val = nullptr;
                recs->push(rc);
            }
        }
        return E_NONE;
    }

    int group_join(const char *group, const char *member_in, const char *topic,
                   char *member_out, int mcap, int *generation, int *partitions, int *count) {
        ByteWriter w = this->begin();
        w.put_str(group);
        w.put_str(member_in);
        w.put_str(topic);
        int rlen = 0, err = 0;
        if (this->send_req(API_GROUP_JOIN, &w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        if (err != E_NONE) return err;
        ByteReader r = this->reader(rlen);
        r.str(member_out, mcap);
        *generation = r.i32();
        int mc = r.i32();
        (void)mc;
        unsigned int n = r.u32();
        *count = 0;
        for (unsigned int i = 0; i < n; i++) {
            int p = r.i32();
            if ((int)i < MAX_PARTITIONS) partitions[(*count)++] = p;
        }
        return r.err ? E_INVALID_REQUEST : E_NONE;
    }

    int group_heartbeat(const char *group, const char *member, int generation, int *new_gen) {
        ByteWriter w = this->begin();
        w.put_str(group);
        w.put_str(member);
        w.put_u32((unsigned int)generation);
        int rlen = 0, err = 0;
        if (this->send_req(API_GROUP_HEARTBEAT, &w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        if (err != E_NONE) return err;
        ByteReader r = this->reader(rlen);
        if (new_gen) *new_gen = r.i32();
        return E_NONE;
    }

    int group_leave(const char *group, const char *member) {
        ByteWriter w = this->begin();
        w.put_str(group);
        w.put_str(member);
        int rlen = 0, err = 0;
        if (this->send_req(API_GROUP_LEAVE, &w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        return err;
    }

    int offset_commit(const char *group, const char *topic, int partition, long long offset,
                      const char *meta) {
        ByteWriter w = this->begin();
        w.put_str(group);
        w.put_str(topic);
        w.put_u32((unsigned int)partition);
        w.put_i64(offset);
        w.put_str(meta ? meta : "");
        int rlen = 0, err = 0;
        if (this->send_req(API_OFFSET_COMMIT, &w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        return err;
    }

    int offset_fetch(const char *group, const char *topic, int partition, long long *offset,
                     char *meta, int mcap) {
        ByteWriter w = this->begin();
        w.put_str(group);
        w.put_str(topic);
        w.put_u32((unsigned int)partition);
        int rlen = 0, err = 0;
        if (this->send_req(API_OFFSET_FETCH, &w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        if (err != E_NONE) return err;
        ByteReader r = this->reader(rlen);
        *offset = r.i64();
        if (meta && mcap > 0) r.str(meta, mcap);
        return r.err ? E_INVALID_REQUEST : E_NONE;
    }
};

static long long parse_size(const char *s, int *ok) {
    char *end = nullptr;
    long long v = strtoll(s, &end, 10);
    if (ok) *ok = 1;
    if (end && *end) {
        char c = (char)tolower((unsigned char)*end);
        if (c == 'k') v *= 1024LL;
        else if (c == 'm') v *= 1024LL * 1024;
        else if (c == 'g') v *= 1024LL * 1024 * 1024;
        else if (ok) *ok = 0;
    }
    return v;
}

static const char *g_usage =
    "ckafka " CK_VERSION " - single-binary event-streaming system (Kafka subset) in C+\n"
    "\n"
    "Usage:\n"
    "  ckafka serve --data DIR [--port N] [--host ADDR] [--segment-bytes N]\n"
    "               [--retention-bytes N] [--retention-ms N] [--fsync] [--quiet]\n"
    "  ckafka topic create NAME [--partitions N] [--retention-bytes N] [--retention-ms N]\n"
    "  ckafka topic list\n"
    "  ckafka topic describe NAME\n"
    "  ckafka topic delete NAME\n"
    "  ckafka produce TOPIC [--key K] [--value V] [--partition P] [--count N]\n"
    "                        [--value-size N] [--batch N] [--json]\n"
    "                        (records are read from stdin, one per line, when neither\n"
    "                         --value nor --count is given)\n"
    "  ckafka consume TOPIC [--group G] [--partition P] [--offset O]\n"
    "                       [--max N] [--follow] [--idle-ms N] [--format value|jsonl]\n"
    "                       (--offset: earliest | latest | <number>)\n"
    "  ckafka groups list | describe GROUP | delete GROUP\n"
    "  ckafka offsets reset --group G --topic T --partition P --to earliest|latest|N [--metadata M]\n"
    "  ckafka offsets fetch --group G --topic T --partition P\n"
    "  ckafka ping\n"
    "  ckafka --selftest | --version | --help\n"
    "\n"
    "Global options:\n"
    "  --broker HOST:PORT   broker endpoint (default $CKAFKA_BROKER or 127.0.0.1:9092)\n"
    "  --json               machine-readable output where supported\n";

static int parse_target(const char *s, long long *out) {
    if (strcmp(s, "earliest") == 0) { *out = -2; return 0; }
    if (strcmp(s, "latest") == 0) { *out = -1; return 0; }
    char *end = nullptr;
    long long v = strtoll(s, &end, 10);
    if (end == s || (end && *end)) return -1;
    *out = v;
    return 0;
}

/* ------------------------------------------------------------------ */
/* CLI: commands                                                       */
/* ------------------------------------------------------------------ */

static int pick_free_port(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 0;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { close(fd); return 0; }
    socklen_t sl = sizeof(addr);
    if (getsockname(fd, (struct sockaddr *)&addr, &sl) != 0) { close(fd); return 0; }
    int port = ntohs(addr.sin_port);
    close(fd);
    return port;
}

static void rm_rf_simple(const char *dir) {
    DIR *d = opendir(dir);
    if (d != nullptr) {
        struct dirent *de;
        while ((de = readdir(d)) != nullptr) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            char p[MAX_PATH_LEN];
            snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
            struct stat st;
            if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode)) rm_rf_simple(p);
            else unlink(p);
        }
        closedir(d);
    }
    rmdir(dir);
}

class App {
    int st_total;
    int st_fail;

    App() {
        this->st_total = 0;
        this->st_fail = 0;
    }

    const char *broker_addr(int argc, char **argv, int start) {
        const char *b = g_broker_opt;
        for (int i = start; i < argc; i++) {
            if (strcmp(argv[i], "--broker") == 0 && i + 1 < argc) b = argv[i + 1];
            else if (strncmp(argv[i], "--broker=", 9) == 0) b = argv[i] + 9;
        }
        if (b) return b;
        const char *env = getenv("CKAFKA_BROKER");
        if (env && env[0]) return env;
        return "127.0.0.1:9092";
    }

    int open_client(int argc, char **argv, int start, Client *cl) {
        const char *b = this->broker_addr(argc, argv, start);
        return cl->connect_broker(b);
    }

    int resolve_offset(Client *cl, const char *topic, int partition, const char *spec, long long *out) {
        if (spec == nullptr || strcmp(spec, "earliest") == 0) {
            long long ls = 0, hw = 0, bytes = 0;
            int segs = 0;
            int rc = cl->list_offsets(topic, partition, &ls, &hw, &bytes, &segs);
            if (rc != E_NONE) return rc;
            *out = ls;
            return E_NONE;
        }
        if (strcmp(spec, "latest") == 0) {
            long long ls = 0, hw = 0, bytes = 0;
            int segs = 0;
            int rc = cl->list_offsets(topic, partition, &ls, &hw, &bytes, &segs);
            if (rc != E_NONE) return rc;
            *out = hw;
            return E_NONE;
        }
        return parse_target(spec, out) == 0 ? E_NONE : E_INVALID_REQUEST;
    }

    int topic_cmd(int argc, char **argv) {
        if (argc < 2) { fprintf(stderr, "usage: ckafka topic create|list|describe|delete ...\n"); return 2; }
        const char *sub = argv[1];
        int json = 0;
        for (int i = 1; i < argc; i++) if (strcmp(argv[i], "--json") == 0) json = 1;
        Client cl = Client();
        if (this->open_client(argc, argv, 1, &cl) != 0) return 1;

        if (strcmp(sub, "create") == 0) {
            const char *name = nullptr;
            int partitions = 1;
            long long rb = 0, rm = 0;
            for (int i = 2; i < argc; i++) {
                const char *a = argv[i];
                if (strcmp(a, "--partitions") == 0 && i + 1 < argc) partitions = atoi(argv[++i]);
                else if (strncmp(a, "--partitions=", 13) == 0) partitions = atoi(a + 13);
                else if (strcmp(a, "--retention-bytes") == 0 && i + 1 < argc) rb = parse_size(argv[++i], nullptr);
                else if (strncmp(a, "--retention-bytes=", 18) == 0) rb = parse_size(a + 18, nullptr);
                else if (strcmp(a, "--retention-ms") == 0 && i + 1 < argc) rm = strtoll(argv[++i], nullptr, 10);
                else if (strncmp(a, "--retention-ms=", 15) == 0) rm = strtoll(a + 15, nullptr, 10);
                else if (a[0] != '-') name = a;
            }
            if (name == nullptr) { fprintf(stderr, "ckafka topic create: missing topic name\n"); cl.close_now(); return 2; }
            int rc = cl.create_topic(name, partitions, rb, rm);
            cl.close_now();
            if (rc != E_NONE) { fprintf(stderr, "ckafka: %s: %s\n", name, ck_err_name(rc)); return 1; }
            if (json) printf("{\"created\":\"%s\",\"partitions\":%d}\n", name, partitions);
            else printf("created topic %s (partitions=%d)\n", name, partitions);
            return 0;
        }
        if (strcmp(sub, "list") == 0) {
            vector<TopicMeta, arena> metas;
            int rc = cl.metadata("", &metas);
            int count = (int)metas.length();
            cl.close_now();
            if (rc != E_NONE) { fprintf(stderr, "ckafka: %s\n", ck_err_name(rc)); return 1; }
            if (json) {
                printf("{\"topics\":[");
                for (int i = 0; i < count; i++) { if (i) fputc(',', stdout); TopicMeta t = metas.at((size_t)i); t.print_json(); }
                printf("]}\n");
                return 0;
            }
            if (count == 0) { printf("no topics\n"); return 0; }
            printf("%-24s %10s %12s %12s %14s %16s\n", "TOPIC", "PARTITIONS", "RECORDS", "RETAINED", "RETENTION_BYTES", "RETENTION_MS");
            for (int i = 0; i < count; i++) {
                TopicMeta t = metas.at((size_t)i);
                printf("%-24s %10d %12lld %12lld %14lld %16lld\n", t.name, t.partitions,
                       t.total_records(), t.retained_records(), t.retention_bytes, t.retention_ms);
            }
            return 0;
        }
        if (strcmp(sub, "describe") == 0) {
            const char *name = nullptr;
            for (int i = 2; i < argc; i++) if (argv[i][0] != '-') name = argv[i];
            if (name == nullptr) { fprintf(stderr, "ckafka topic describe: missing topic name\n"); cl.close_now(); return 2; }
            vector<TopicMeta, arena> metas;
            int rc = cl.metadata(name, &metas);
            cl.close_now();
            if (rc != E_NONE) { fprintf(stderr, "ckafka: %s: %s\n", name, ck_err_name(rc)); return 1; }
            TopicMeta t = metas.at(0);
            if (json) { t.print_json(); return 0; }
            printf("topic: %s\npartitions: %d\nretention_bytes: %lld\nretention_ms: %lld\n",
                   t.name, t.partitions, t.retention_bytes, t.retention_ms);
            printf("%-10s %12s %16s %10s\n", "PARTITION", "LOG_START", "HIGH_WATERMARK", "SEGMENTS");
            for (int p = 0; p < t.partitions; p++)
                printf("%-10d %12lld %16lld %10d\n", t.part[p].partition, t.part[p].log_start,
                       t.part[p].high, t.part[p].segments);
            return 0;
        }
        if (strcmp(sub, "delete") == 0) {
            const char *name = nullptr;
            for (int i = 2; i < argc; i++) if (argv[i][0] != '-') name = argv[i];
            if (name == nullptr) { fprintf(stderr, "ckafka topic delete: missing topic name\n"); cl.close_now(); return 2; }
            int rc = cl.delete_topic(name);
            cl.close_now();
            if (rc != E_NONE) { fprintf(stderr, "ckafka: %s: %s\n", name, ck_err_name(rc)); return 1; }
            if (json) printf("{\"deleted\":\"%s\"}\n", name);
            else printf("deleted topic %s\n", name);
            return 0;
        }
        cl.close_now();
        fprintf(stderr, "ckafka topic: unknown subcommand '%s'\n", sub);
        return 2;
    }

    /* ------------------------------------------------------------------ */
    /* CLI: produce                                                        */
    /* ------------------------------------------------------------------ */

    void produce_begin(ByteWriter *w, const char *topic, int partition, size_t *cnt_pos) {
        *w = ByteWriter(g_req + 10, MAX_FRAME);
        w->put_str(topic);
        w->put_u32((unsigned int)partition);
        *cnt_pos = w->len;
        w->put_u32(0);
    }

    int send_produce_batch(Client *cl, const char *topic, int partition, ByteWriter *w, size_t cnt_pos,
                           int in_batch, long long *base_out, int *part_out) {
        be32_put(w->p + cnt_pos, (unsigned int)in_batch);
        int rlen = 0, err = 0;
        if (cl->send_req(API_PRODUCE, w, &rlen, &err) != 0) return err ? err : E_INTERNAL;
        if (err != E_NONE) return err;
        ByteReader r = cl->reader(rlen);
        *base_out = r.i64();
        r.u32();
        *part_out = r.i32();
        (void)topic;
        return r.err ? E_INVALID_REQUEST : E_NONE;
    }

    int produce_cmd(int argc, char **argv) {
        const char *topic = nullptr, *key = nullptr, *value = nullptr;
        int partition = -1, partition_set = 0, json = 0, quiet = 0, batch = 100;
        long long count = 0, value_size = 64;
        for (int i = 1; i < argc; i++) {
            const char *a = argv[i];
            if (strcmp(a, "--topic") == 0 && i + 1 < argc) topic = argv[++i];
            else if (strncmp(a, "--topic=", 8) == 0) topic = a + 8;
            else if (strcmp(a, "--key") == 0 && i + 1 < argc) key = argv[++i];
            else if (strncmp(a, "--key=", 6) == 0) key = a + 6;
            else if (strcmp(a, "--value") == 0 && i + 1 < argc) value = argv[++i];
            else if (strncmp(a, "--value=", 8) == 0) value = a + 8;
            else if (strcmp(a, "--partition") == 0 && i + 1 < argc) { partition = atoi(argv[++i]); partition_set = 1; }
            else if (strncmp(a, "--partition=", 12) == 0) { partition = atoi(a + 12); partition_set = 1; }
            else if (strcmp(a, "--count") == 0 && i + 1 < argc) count = strtoll(argv[++i], nullptr, 10);
            else if (strncmp(a, "--count=", 8) == 0) count = strtoll(a + 8, nullptr, 10);
            else if (strcmp(a, "--value-size") == 0 && i + 1 < argc) value_size = strtoll(argv[++i], nullptr, 10);
            else if (strncmp(a, "--value-size=", 13) == 0) value_size = strtoll(a + 13, nullptr, 10);
            else if (strcmp(a, "--batch") == 0 && i + 1 < argc) batch = atoi(argv[++i]);
            else if (strncmp(a, "--batch=", 8) == 0) batch = atoi(a + 8);
            else if (strcmp(a, "--broker") == 0 && i + 1 < argc) { g_broker_opt = argv[++i]; i++; continue; }
            else if (strcmp(a, "--json") == 0) json = 1;
            else if (strcmp(a, "--quiet") == 0) quiet = 1;
            else if (a[0] != '-') topic = a;
        }
        if (topic == nullptr) { fprintf(stderr, "ckafka produce: missing topic name\n"); return 2; }
        if (batch <= 0) batch = 100;
        if (value_size < 0) value_size = 0;
        if (value_size > MAX_VALUE_LEN) value_size = MAX_VALUE_LEN;

        Client cl = Client();
        if (this->open_client(argc, argv, 1, &cl) != 0) return 1;
        vector<TopicMeta, arena> metas;
        int rc = cl.metadata(topic, &metas);
        if (rc != E_NONE) {
            fprintf(stderr, "ckafka: %s: %s\n", topic ? topic : "", ck_err_name(rc));
            cl.close_now();
            return 1;
        }
        TopicMeta meta = metas.at(0);
        if (partition_set) {
            if (partition < 0 || partition >= meta.partitions) {
                fprintf(stderr, "ckafka: %s: %s\n", topic, ck_err_name(E_UNKNOWN_PARTITION));
                cl.close_now();
                return 1;
            }
        } else if (key != nullptr) {
            partition = (int)(fnv1a((const unsigned char *)key, (int)strlen(key)) % (unsigned int)meta.partitions);
        } else {
            partition = 0;
        }

        long long produced = 0, first_offset = -1, last_offset = -1;
        int attempt;
        for (attempt = 0; attempt < 2; attempt++) {
            ByteWriter w = ByteWriter();
            size_t cnt_pos = 0;
            this->produce_begin(&w, topic, partition, &cnt_pos);
            int in_batch = 0;
            produced = 0;
            first_offset = -1;
            last_offset = -1;
            int failed = 0;
            if (count > 0) {
                static unsigned char gval[MAX_VALUE_LEN];
                for (long long i = 0; i < count && !failed; i++) {
                    size_t need = (size_t)value_size;
                    char prefix[64];
                    int plen = snprintf(prefix, sizeof(prefix), "msg-%lld-", i);
                    if (need == 0) need = (size_t)plen;
                    size_t fill = 0;
                    if (plen > 0) {
                        size_t cp = (size_t)plen < need ? (size_t)plen : need;
                        memcpy(gval, prefix, cp);
                        fill = cp;
                    }
                    while (fill < need) {
                        int fch = 97 + (int)(fill % 26);
                        gval[fill] = (unsigned char)fch;
                        fill = fill + 1;
                    }
                    w.put_bytes((const unsigned char *)key, key ? (int)strlen(key) : 0);
                    w.put_bytes(gval, (int)need);
                    if (w.err) { fprintf(stderr, "ckafka: request too large (reduce --batch or --value-size)\n"); failed = 1; break; }
                    in_batch++;
                    if (in_batch >= batch || i + 1 == count) {
                        long long base = 0;
                        int part_out = 0;
                        rc = this->send_produce_batch(&cl, topic, partition, &w, cnt_pos, in_batch, &base, &part_out);
                        if (rc != E_NONE) { fprintf(stderr, "ckafka: produce failed: %s\n", ck_err_name(rc)); failed = 1; break; }
                        if (first_offset < 0) first_offset = base;
                        last_offset = base + in_batch - 1;
                        produced += in_batch;
                        in_batch = 0;
                        this->produce_begin(&w, topic, partition, &cnt_pos);
                    }
                }
            } else if (value != nullptr) {
                w.put_bytes((const unsigned char *)key, key ? (int)strlen(key) : 0);
                w.put_bytes((const unsigned char *)value, (int)strlen(value));
                long long base = 0;
                int part_out = 0;
                rc = this->send_produce_batch(&cl, topic, partition, &w, cnt_pos, 1, &base, &part_out);
                if (rc != E_NONE) { fprintf(stderr, "ckafka: produce failed: %s\n", ck_err_name(rc)); failed = 1; }
                else { produced = 1; first_offset = base; last_offset = base; }
            } else {
                static char line[MAX_VALUE_LEN];
                size_t klen = key ? strlen(key) : 0;
                while (fgets(line, (int)sizeof(line), stdin) != nullptr) {
                    size_t n = strlen(line);
                    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
                    w.put_bytes((const unsigned char *)key, key ? (int)klen : 0);
                    w.put_bytes((const unsigned char *)line, (int)n);
                    if (w.err) { fprintf(stderr, "ckafka: request too large (reduce --batch)\n"); failed = 1; break; }
                    in_batch++;
                    if (in_batch >= batch) {
                        long long base = 0;
                        int part_out = 0;
                        rc = this->send_produce_batch(&cl, topic, partition, &w, cnt_pos, in_batch, &base, &part_out);
                        if (rc != E_NONE) { fprintf(stderr, "ckafka: produce failed: %s\n", ck_err_name(rc)); failed = 1; break; }
                        if (first_offset < 0) first_offset = base;
                        last_offset = base + in_batch - 1;
                        produced += in_batch;
                        in_batch = 0;
                        this->produce_begin(&w, topic, partition, &cnt_pos);
                    }
                }
                if (!failed && in_batch > 0) {
                    long long base = 0;
                    int part_out = 0;
                    rc = this->send_produce_batch(&cl, topic, partition, &w, cnt_pos, in_batch, &base, &part_out);
                    if (rc != E_NONE) { fprintf(stderr, "ckafka: produce failed: %s\n", ck_err_name(rc)); failed = 1; }
                    else {
                        if (first_offset < 0) first_offset = base;
                        last_offset = base + in_batch - 1;
                        produced += in_batch;
                    }
                }
            }
            if (!failed) break;
            /* a fetch/produce may have failed because the write buffer filled mid-batch:
             * retry once with a fresh connection state */
            if (attempt == 0) continue;
        }
        cl.close_now();
        if (json) {
            printf("{\"topic\":\""); fputs(topic, stdout);
            printf("\",\"partition\":%d,\"records\":%lld,\"first_offset\":%lld,\"next_offset\":%lld}\n",
                   partition, produced, first_offset, last_offset + 1);
        } else if (!quiet) {
            if (produced > 0)
                printf("produced %lld records to %s[%d] offsets %lld..%lld\n", produced, topic, partition, first_offset, last_offset);
            else
                printf("produced 0 records to %s[%d]\n", topic, partition);
        }
        return 0;
    }

    /* ------------------------------------------------------------------ */
    /* CLI: consume                                                        */
    /* ------------------------------------------------------------------ */

    int consume_cmd(int argc, char **argv) {
        const char *topic = nullptr, *group = nullptr, *offset_spec = nullptr, *format = "value";
        int partition = -1, partition_set = 0, follow = 0, json = 0, quiet = 0;
        long long max_records = 0, idle_ms = 2000;
        int max_bytes = 64 * 1024;
        for (int i = 1; i < argc; i++) {
            const char *a = argv[i];
            if (strcmp(a, "--topic") == 0 && i + 1 < argc) topic = argv[++i];
            else if (strncmp(a, "--topic=", 8) == 0) topic = a + 8;
            else if (strcmp(a, "--group") == 0 && i + 1 < argc) group = argv[++i];
            else if (strncmp(a, "--group=", 8) == 0) group = a + 8;
            else if (strcmp(a, "--partition") == 0 && i + 1 < argc) { partition = atoi(argv[++i]); partition_set = 1; }
            else if (strncmp(a, "--partition=", 12) == 0) { partition = atoi(a + 12); partition_set = 1; }
            else if (strcmp(a, "--offset") == 0 && i + 1 < argc) offset_spec = argv[++i];
            else if (strncmp(a, "--offset=", 9) == 0) offset_spec = a + 9;
            else if (strcmp(a, "--max") == 0 && i + 1 < argc) max_records = strtoll(argv[++i], nullptr, 10);
            else if (strncmp(a, "--max=", 6) == 0) max_records = strtoll(a + 6, nullptr, 10);
            else if (strcmp(a, "--idle-ms") == 0 && i + 1 < argc) idle_ms = strtoll(argv[++i], nullptr, 10);
            else if (strncmp(a, "--idle-ms=", 10) == 0) idle_ms = strtoll(a + 10, nullptr, 10);
            else if (strcmp(a, "--max-bytes") == 0 && i + 1 < argc) max_bytes = atoi(argv[++i]);
            else if (strcmp(a, "--format") == 0 && i + 1 < argc) format = argv[++i];
            else if (strncmp(a, "--format=", 9) == 0) format = a + 9;
            else if (strcmp(a, "--follow") == 0 || strcmp(a, "-f") == 0) follow = 1;
            else if (strcmp(a, "--json") == 0) json = 1;
            else if (strcmp(a, "--quiet") == 0) quiet = 1;
            else if (a[0] != '-') topic = a;
        }
        if (topic == nullptr) { fprintf(stderr, "ckafka consume: missing topic name\n"); return 2; }
        if (strcmp(format, "value") != 0 && strcmp(format, "jsonl") != 0) {
            fprintf(stderr, "ckafka consume: unknown format '%s' (use value or jsonl)\n", format);
            return 2;
        }
        if (max_bytes < 256) max_bytes = 256;
        if (max_bytes > MAX_FRAME - 128) max_bytes = MAX_FRAME - 128;

        Client cl = Client();
        if (this->open_client(argc, argv, 1, &cl) != 0) return 1;
        vector<TopicMeta, arena> metas;
        int rc = cl.metadata(topic, &metas);
        if (rc != E_NONE) {
            fprintf(stderr, "ckafka: %s: %s\n", topic ? topic : "", ck_err_name(rc));
            cl.close_now();
            return 1;
        }
        TopicMeta meta = metas.at(0);
        if (partition_set && (partition < 0 || partition >= meta.partitions)) {
            fprintf(stderr, "ckafka: %s: %s\n", topic, ck_err_name(E_UNKNOWN_PARTITION));
            cl.close_now();
            return 1;
        }
        if (offset_spec != nullptr) {
            long long tmp = 0;
            if (!(strcmp(offset_spec, "earliest") == 0 || strcmp(offset_spec, "latest") == 0) &&
                (parse_target(offset_spec, &tmp) != 0 || tmp < 0)) {
                fprintf(stderr, "ckafka consume: invalid offset '%s' (earliest, latest or a non-negative number)\n", offset_spec);
                cl.close_now();
                return 2;
            }
        }

        vector<Rec, arena> recs;
        long long consumed = 0;
        int status = 0;

        if (group == nullptr) {
            int part = partition_set ? partition : 0;
            long long off = 0;
            rc = this->resolve_offset(&cl, topic, part, offset_spec, &off);
            if (rc != E_NONE) { fprintf(stderr, "ckafka: %s\n", ck_err_name(rc)); cl.close_now(); return 1; }
            long long last_data = now_ms();
            for (;;) {
                if (g_stop) break;
                long long hw = 0, ls = 0;
                rc = cl.fetch(topic, part, off, max_bytes, &recs, MAX_FETCH_RECS, &hw, &ls);
                if (rc == E_OFFSET_OUT_OF_RANGE) {
                    fprintf(stderr, "ckafka: offset %lld out of range for %s[%d] (log start %lld)\n", off, topic, part, ls);
                    status = 1;
                    break;
                }
                if (rc != E_NONE) { fprintf(stderr, "ckafka: fetch failed: %s\n", ck_err_name(rc)); status = 1; break; }
                int n = (int)recs.length();
                if (n > 0) {
                    for (int i = 0; i < n; i++) {
                        Rec rec = recs.at((size_t)i);
                        rec.print(topic, format);
                        off = rec.offset + 1;
                        consumed++;
                        if (max_records > 0 && consumed >= max_records) break;
                    }
                    last_data = now_ms();
                    if (max_records > 0 && consumed >= max_records) break;
                } else {
                    if (!follow) break;
                    if (now_ms() - last_data > idle_ms) break;
                    usleep(20000);
                }
            }
            cl.close_now();
            fflush(stdout);
            if (!quiet && !json) fprintf(stderr, "consumed %lld records from %s[%d]\n", consumed, topic, part);
            if (json) printf("{\"topic\":\"%s\",\"partition\":%d,\"records\":%lld,\"next_offset\":%lld}\n", topic, part, consumed, off);
            return status;
        }

        /* ---- consumer group ---- */
        char member[64] = "";
        int gen = 0, assigned[MAX_PARTITIONS], nassigned = 0;
        rc = cl.group_join(group, "", topic, member, sizeof(member), &gen, assigned, &nassigned);
        if (rc != E_NONE) { fprintf(stderr, "ckafka: join group %s: %s\n", group, ck_err_name(rc)); cl.close_now(); return 1; }
        if (partition_set) {
            int j = 0;
            for (int i = 0; i < nassigned; i++) if (assigned[i] == partition) assigned[j++] = assigned[i];
            nassigned = j;
        }
        long long offs[MAX_PARTITIONS];
        for (int i = 0; i < nassigned; i++) {
            long long committed = -1;
            char cmeta[MAX_METADATA];
            cl.offset_fetch(group, topic, assigned[i], &committed, cmeta, sizeof(cmeta));
            if (committed >= 0) offs[i] = committed;
            else {
                rc = this->resolve_offset(&cl, topic, assigned[i], offset_spec ? offset_spec : "earliest", &offs[i]);
                if (rc != E_NONE) offs[i] = 0;
            }
        }
        long long last_data = now_ms();
        int done = 0;
        while (!done && !g_stop) {
            int got = 0;
            for (int i = 0; i < nassigned && !done; i++) {
                long long hw = 0, ls = 0;
                rc = cl.fetch(topic, assigned[i], offs[i], max_bytes, &recs, MAX_FETCH_RECS, &hw, &ls);
                if (rc == E_OFFSET_OUT_OF_RANGE) {
                    offs[i] = ls;
                    rc = cl.fetch(topic, assigned[i], offs[i], max_bytes, &recs, MAX_FETCH_RECS, &hw, &ls);
                }
                if (rc != E_NONE) { fprintf(stderr, "ckafka: fetch failed: %s\n", ck_err_name(rc)); status = 1; done = 1; break; }
                int n = (int)recs.length();
                if (n > 0) {
                    got = 1;
                    last_data = now_ms();
                    for (int k = 0; k < n; k++) {
                        Rec rec = recs.at((size_t)k);
                        rec.print(topic, format);
                        offs[i] = rec.offset + 1;
                        consumed++;
                        if (max_records > 0 && consumed >= max_records) break;
                    }
                    cl.offset_commit(group, topic, assigned[i], offs[i], "");
                    if (max_records > 0 && consumed >= max_records) { done = 1; break; }
                }
            }
            if (done) break;
            int new_gen = 0;
            int hrc = cl.group_heartbeat(group, member, gen, &new_gen);
            if (hrc == E_STALE_GENERATION || hrc == E_GROUP_NOT_FOUND) {
                /* rebalance: rejoin with our member id and refresh offsets for new partitions */
                char new_member[64];
                snprintf(new_member, sizeof(new_member), "%s", member);
                int old_assigned[MAX_PARTITIONS];
                int old_n = nassigned;
                for (int i = 0; i < nassigned; i++) old_assigned[i] = assigned[i];
                rc = cl.group_join(group, new_member, topic, member, sizeof(member), &gen, assigned, &nassigned);
                if (rc != E_NONE) { done = 1; break; }
                if (partition_set) {
                    int j = 0;
                    for (int i = 0; i < nassigned; i++) if (assigned[i] == partition) assigned[j++] = assigned[i];
                    nassigned = j;
                }
                for (int i = 0; i < nassigned; i++) {
                    int was = 0;
                    for (int j = 0; j < old_n; j++) if (old_assigned[j] == assigned[i]) { was = 1; break; }
                    if (was) {
                        for (int j = 0; j < old_n; j++) if (old_assigned[j] == assigned[i]) { offs[i] = offs[j]; break; }
                    } else {
                        long long committed = -1;
                        char cmeta[MAX_METADATA];
                        cl.offset_fetch(group, topic, assigned[i], &committed, cmeta, sizeof(cmeta));
                        if (committed >= 0) offs[i] = committed;
                        else {
                            rc = this->resolve_offset(&cl, topic, assigned[i], offset_spec ? offset_spec : "earliest", &offs[i]);
                            if (rc != E_NONE) offs[i] = 0;
                        }
                    }
                }
                continue;
            }
            if (hrc != E_NONE) { fprintf(stderr, "ckafka: heartbeat failed: %s\n", ck_err_name(hrc)); status = 1; done = 1; break; }
            if (!got) {
                if (!follow) break;
                if (now_ms() - last_data > idle_ms) break;
                usleep(20000);
            }
        }
        cl.group_leave(group, member);
        cl.close_now();
        fflush(stdout);
        if (!quiet && !json) fprintf(stderr, "consumed %lld records from %s (group %s, member %s)\n", consumed, topic, group, member);
        if (json) printf("{\"topic\":\"%s\",\"group\":\"%s\",\"records\":%lld}\n", topic, group, consumed);
        return status;
    }

    /* ------------------------------------------------------------------ */
    /* CLI: groups, offsets, ping                                          */
    /* ------------------------------------------------------------------ */

    int groups_cmd(int argc, char **argv) {
        if (argc < 2) { fprintf(stderr, "usage: ckafka groups list|describe|delete ...\n"); return 2; }
        const char *sub = argv[1];
        int json = 0;
        for (int i = 1; i < argc; i++) if (strcmp(argv[i], "--json") == 0) json = 1;
        Client cl = Client();
        if (this->open_client(argc, argv, 1, &cl) != 0) return 1;
        if (strcmp(sub, "list") == 0) {
            ByteWriter w = cl.begin();
            int rlen = 0, err = 0;
            if (cl.send_req(API_LIST_GROUPS, &w, &rlen, &err) != 0) { fprintf(stderr, "ckafka: broker error\n"); cl.close_now(); return 1; }
            if (err != E_NONE) { fprintf(stderr, "ckafka: %s\n", ck_err_name(err)); cl.close_now(); return 1; }
            ByteReader r = cl.reader(rlen);
            unsigned int n = r.u32();
            if (json) {
                printf("{\"groups\":[");
                for (unsigned int i = 0; i < n; i++) {
                    char g[MAX_NAME], t[MAX_NAME], st[16];
                    r.str(g, sizeof(g)); r.str(t, sizeof(t)); r.str(st, sizeof(st));
                    int mc = r.i32(); int gen = r.i32();
                    if (i) fputc(',', stdout);
                    printf("{\"group\":\"%s\",\"topic\":\"%s\",\"state\":\"%s\",\"members\":%d,\"generation\":%d}", g, t, st, mc, gen);
                }
                printf("]}\n");
                cl.close_now();
                return 0;
            }
            if (n == 0) { printf("no groups\n"); cl.close_now(); return 0; }
            printf("%-24s %-20s %-8s %8s %11s\n", "GROUP", "TOPIC", "STATE", "MEMBERS", "GENERATION");
            for (unsigned int i = 0; i < n; i++) {
                char g[MAX_NAME], t[MAX_NAME], st[16];
                r.str(g, sizeof(g)); r.str(t, sizeof(t)); r.str(st, sizeof(st));
                int mc = r.i32(); int gen = r.i32();
                printf("%-24s %-20s %-8s %8d %11d\n", g, t, st, mc, gen);
            }
            cl.close_now();
            return 0;
        }
        if (strcmp(sub, "describe") == 0) {
            const char *name = nullptr;
            for (int i = 2; i < argc; i++) if (argv[i][0] != '-') name = argv[i];
            if (name == nullptr) { fprintf(stderr, "ckafka groups describe: missing group name\n"); cl.close_now(); return 2; }
            ByteWriter w = cl.begin();
            w.put_str(name);
            int rlen = 0, err = 0;
            if (cl.send_req(API_DESCRIBE_GROUP, &w, &rlen, &err) != 0) { fprintf(stderr, "ckafka: broker error\n"); cl.close_now(); return 1; }
            cl.close_now();
            if (err != E_NONE) { fprintf(stderr, "ckafka: %s: %s\n", name, ck_err_name(err)); return 1; }
            ByteReader r = cl.reader(rlen);
            char g[MAX_NAME], t[MAX_NAME], st[16];
            r.str(g, sizeof(g)); r.str(t, sizeof(t)); r.str(st, sizeof(st));
            int gen = r.i32();
            int mc = r.i32();
            static char members[MAX_MEMBERS][64];
            for (int i = 0; i < mc && i < MAX_MEMBERS; i++) r.str(members[i], 64);
            unsigned int noff = r.u32();
            if (json) {
                printf("{\"group\":\"%s\",\"topic\":\"%s\",\"state\":\"%s\",\"generation\":%d,\"members\":[", g, t, st, gen);
                for (int i = 0; i < mc && i < MAX_MEMBERS; i++) { if (i) fputc(',', stdout); printf("\"%s\"", members[i]); }
                printf("],\"offsets\":[");
                for (unsigned int i = 0; i < noff; i++) {
                    char tt[MAX_NAME], meta[MAX_METADATA];
                    r.str(tt, sizeof(tt));
                    int p = r.i32();
                    long long o = r.i64();
                    r.str(meta, sizeof(meta));
                    if (i) fputc(',', stdout);
                    printf("{\"topic\":\"%s\",\"partition\":%d,\"offset\":%lld,\"metadata\":\"%s\"}", tt, p, o, meta);
                }
                printf("]}\n");
                return 0;
            }
            printf("group: %s\ntopic: %s\nstate: %s\ngeneration: %d\nmembers: %d\n", g, t, st, gen, mc);
            for (int i = 0; i < mc && i < MAX_MEMBERS; i++) printf("  - %s\n", members[i]);
            if (noff == 0) {
                printf("committed offsets: none\n");
            } else {
                printf("%-20s %10s %12s %s\n", "TOPIC", "PARTITION", "OFFSET", "METADATA");
                for (unsigned int i = 0; i < noff; i++) {
                    char tt[MAX_NAME], meta[MAX_METADATA];
                    r.str(tt, sizeof(tt));
                    int p = r.i32();
                    long long o = r.i64();
                    r.str(meta, sizeof(meta));
                    printf("%-20s %10d %12lld %s\n", tt, p, o, meta);
                }
            }
            return 0;
        }
        if (strcmp(sub, "delete") == 0) {
            const char *name = nullptr;
            for (int i = 2; i < argc; i++) if (argv[i][0] != '-') name = argv[i];
            if (name == nullptr) { fprintf(stderr, "ckafka groups delete: missing group name\n"); cl.close_now(); return 2; }
            ByteWriter w = cl.begin();
            w.put_str(name);
            int rlen = 0, err = 0;
            if (cl.send_req(API_DELETE_GROUP, &w, &rlen, &err) != 0) { fprintf(stderr, "ckafka: broker error\n"); cl.close_now(); return 1; }
            cl.close_now();
            if (err != E_NONE) { fprintf(stderr, "ckafka: %s: %s\n", name, ck_err_name(err)); return 1; }
            if (json) printf("{\"deleted\":\"%s\"}\n", name);
            else printf("deleted group %s\n", name);
            return 0;
        }
        cl.close_now();
        fprintf(stderr, "ckafka groups: unknown subcommand '%s'\n", sub);
        return 2;
    }

    int offsets_cmd(int argc, char **argv) {
        if (argc < 2) { fprintf(stderr, "usage: ckafka offsets reset|fetch ...\n"); return 2; }
        const char *sub = argv[1];
        const char *group = nullptr, *topic = nullptr, *to = nullptr, *meta = "";
        int partition = 0, json = 0;
        for (int i = 2; i < argc; i++) {
            const char *a = argv[i];
            if (strcmp(a, "--group") == 0 && i + 1 < argc) group = argv[++i];
            else if (strncmp(a, "--group=", 8) == 0) group = a + 8;
            else if (strcmp(a, "--topic") == 0 && i + 1 < argc) topic = argv[++i];
            else if (strncmp(a, "--topic=", 8) == 0) topic = a + 8;
            else if (strcmp(a, "--partition") == 0 && i + 1 < argc) partition = atoi(argv[++i]);
            else if (strncmp(a, "--partition=", 12) == 0) partition = atoi(a + 12);
            else if (strcmp(a, "--to") == 0 && i + 1 < argc) to = argv[++i];
            else if (strncmp(a, "--to=", 5) == 0) to = a + 5;
            else if (strcmp(a, "--metadata") == 0 && i + 1 < argc) meta = argv[++i];
            else if (strcmp(a, "--json") == 0) json = 1;
        }
        if (group == nullptr || topic == nullptr) {
            fprintf(stderr, "ckafka offsets %s: --group and --topic are required\n", sub);
            return 2;
        }
        Client cl = Client();
        if (this->open_client(argc, argv, 1, &cl) != 0) return 1;
        if (strcmp(sub, "reset") == 0) {
            if (to == nullptr) { fprintf(stderr, "ckafka offsets reset: --to earliest|latest|N is required\n"); cl.close_now(); return 2; }
            long long target = 0;
            long long ls = 0, hw = 0, bytes = 0;
            int segs = 0;
            int rc = cl.list_offsets(topic, partition, &ls, &hw, &bytes, &segs);
            if (rc != E_NONE) { fprintf(stderr, "ckafka: %s: %s\n", topic ? topic : "", ck_err_name(rc)); cl.close_now(); return 1; }
            if (strcmp(to, "earliest") == 0) target = ls;
            else if (strcmp(to, "latest") == 0) target = hw;
            else {
                char *end = nullptr;
                target = strtoll(to, &end, 10);
                if (end == to || (end && *end) || target < ls || target > hw) {
                    fprintf(stderr, "ckafka: --to must be earliest, latest or an offset between %lld and %lld\n", ls, hw);
                    cl.close_now();
                    return 2;
                }
            }
            rc = cl.offset_commit(group, topic, partition, target, meta);
            cl.close_now();
            if (rc != E_NONE) { fprintf(stderr, "ckafka: commit failed: %s\n", ck_err_name(rc)); return 1; }
            if (json) printf("{\"group\":\"%s\",\"topic\":\"%s\",\"partition\":%d,\"offset\":%lld}\n", group, topic, partition, target);
            else printf("committed offset %lld for group %s on %s[%d]\n", target, group, topic, partition);
            return 0;
        }
        if (strcmp(sub, "fetch") == 0) {
            long long off = -1;
            char cmeta[MAX_METADATA];
            int rc = cl.offset_fetch(group, topic, partition, &off, cmeta, sizeof(cmeta));
            cl.close_now();
            if (rc != E_NONE) { fprintf(stderr, "ckafka: %s\n", ck_err_name(rc)); return 1; }
            if (json) {
                if (off < 0) printf("{\"group\":\"%s\",\"topic\":\"%s\",\"partition\":%d,\"offset\":null}\n", group, topic, partition);
                else printf("{\"group\":\"%s\",\"topic\":\"%s\",\"partition\":%d,\"offset\":%lld,\"metadata\":\"%s\"}\n", group, topic, partition, off, cmeta);
            } else if (off < 0) {
                printf("none\n");
            } else {
                printf("%lld\n", off);
            }
            return 0;
        }
        cl.close_now();
        fprintf(stderr, "ckafka offsets: unknown subcommand '%s'\n", sub);
        return 2;
    }

    int ping_cmd(int argc, char **argv) {
        int json = 0;
        for (int i = 1; i < argc; i++) if (strcmp(argv[i], "--json") == 0) json = 1;
        Client cl = Client();
        if (this->open_client(argc, argv, 1, &cl) != 0) return 1;
        char server[64];
        int proto = 0;
        int rc = cl.ping(server, sizeof(server), &proto);
        cl.close_now();
        if (rc != E_NONE) { fprintf(stderr, "ckafka: ping failed: %s\n", ck_err_name(rc)); return 1; }
        if (json) printf("{\"server\":\"%s\",\"protocol\":%d,\"ok\":true}\n", server, proto);
        else printf("%s protocol=%d\n", server, proto);
        return 0;
    }

    /* ------------------------------------------------------------------ */
    /* selftest                                                            */
    /* ------------------------------------------------------------------ */

    void check(int cond, const char *name) {
        this->st_total++;
        if (cond) printf("ok %d - %s\n", this->st_total, name);
        else { this->st_fail++; printf("not ok %d - %s\n", this->st_total, name); }
    }

    int selftest_connect(int port) {
        Endpoint ep = Endpoint();
        snprintf(ep.host, sizeof(ep.host), "127.0.0.1");
        ep.port = port;
        for (int i = 0; i < 200; i++) {
            int fd = ep.connect_now();
            if (fd >= 0) {
                Client pcl = Client();
                pcl.fd = fd;
                char srv[64];
                int proto = 0;
                if (pcl.ping(srv, sizeof(srv), &proto) == E_NONE) return fd;
                close(fd);
            }
            usleep(20000);
        }
        return -1;
    }

    void st_topics(Client *cl) {
        char srv[64];
        int proto = 0;
        this->check(cl->ping(srv, sizeof(srv), &proto) == E_NONE && strstr(srv, "ckafka") != nullptr && proto == CK_PROTOCOL,
                    "ping reports ckafka server and protocol version");

        vector<TopicMeta, arena> metas;
        this->check(cl->metadata("", &metas) == E_NONE && metas.length() == 0, "metadata on fresh broker lists no topics");
        this->check(cl->metadata("missing", &metas) == E_UNKNOWN_TOPIC, "metadata for unknown topic returns UNKNOWN_TOPIC");

        this->check(cl->create_topic("orders", 2, 0, 0) == E_NONE, "create topic orders with 2 partitions");
        this->check(cl->create_topic("orders", 2, 0, 0) == E_TOPIC_EXISTS, "duplicate create returns TOPIC_EXISTS");
        this->check(cl->create_topic("../escape", 1, 0, 0) == E_INVALID_TOPIC, "path-like topic name rejected");
        this->check(cl->create_topic("bad name", 1, 0, 0) == E_INVALID_TOPIC, "topic name with space rejected");
        int meta_ok = cl->metadata("orders", &metas) == E_NONE && metas.length() == 1 ? 1 : 0;
        if (meta_ok) { TopicMeta m0 = metas.at(0); meta_ok = m0.partitions == 2 ? 1 : 0; }
        this->check(meta_ok, "metadata reports orders with 2 partitions");

        int prod_ok = 1;
        for (int i = 0; i < 10; i++) {
            char v[32];
            snprintf(v, sizeof(v), "order-%d", i);
            long long base = 0;
            int po = 0;
            if (cl->produce("orders", 0, nullptr, 0, (const unsigned char *)v, (int)strlen(v), &base, &po) != E_NONE) prod_ok = 0;
            if (base != i) prod_ok = 0;
        }
        this->check(prod_ok, "produce 10 records returns consecutive offsets 0..9");

        vector<Rec, arena> recs;
        long long hw = 0, ls = 0;
        int rc = cl->fetch("orders", 0, 0, 1024 * 1024, &recs, MAX_FETCH_RECS, &hw, &ls);
        int cnt = (int)recs.length();
        int fetch_ok = (rc == E_NONE && cnt == 10 && hw == 10 && ls == 0) ? 1 : 0;
        if (fetch_ok) {
            Rec f0 = recs.at(0);
            Rec f9 = recs.at(9);
            fetch_ok = (f0.offset == 0 && f9.offset == 9) ? 1 : 0;
        }
        this->check(fetch_ok, "fetch from 0 returns 10 records in offset order");
        int order_ok = (rc == E_NONE && cnt == 10) ? 1 : 0;
        for (int i = 0; i < 10 && order_ok; i++) {
            char exp[32];
            snprintf(exp, sizeof(exp), "order-%d", i);
            Rec rec = recs.at((size_t)i);
            if (rec.vlen != (int)strlen(exp) || memcmp(rec.val, exp, (size_t)rec.vlen) != 0) order_ok = 0;
            if (rec.offset != i) order_ok = 0;
        }
        this->check(order_ok, "record payloads and offsets match produce order (0..9)");

        rc = cl->fetch("orders", 0, 5, 1024 * 1024, &recs, MAX_FETCH_RECS, &hw, &ls);
        cnt = (int)recs.length();
        char exp5[32];
        snprintf(exp5, sizeof(exp5), "order-5");
        int f5_ok = (rc == E_NONE && cnt == 5) ? 1 : 0;
        if (f5_ok) {
            Rec r5 = recs.at(0);
            f5_ok = (r5.offset == 5 && r5.vlen == (int)strlen(exp5) &&
                     memcmp(r5.val, exp5, strlen(exp5)) == 0) ? 1 : 0;
        }
        this->check(f5_ok, "fetch by offset 5 starts at record 5 and returns 5 records");
        rc = cl->fetch("orders", 0, 99, 1024 * 1024, &recs, MAX_FETCH_RECS, &hw, &ls);
        cnt = (int)recs.length();
        this->check(rc == E_NONE && cnt == 0 && hw == 10, "fetch past high watermark returns empty set");
        rc = cl->fetch("orders", 0, -3, 1024 * 1024, &recs, MAX_FETCH_RECS, &hw, &ls);
        this->check(rc == E_OFFSET_OUT_OF_RANGE, "negative fetch offset returns OFFSET_OUT_OF_RANGE");

        long long base = 0;
        int po = 0;
        this->check(cl->produce("no-such-topic", 0, nullptr, 0, (const unsigned char *)"x", 1, &base, &po) == E_UNKNOWN_TOPIC,
                    "produce to unknown topic returns UNKNOWN_TOPIC");
        this->check(cl->produce("orders", 7, nullptr, 0, (const unsigned char *)"x", 1, &base, &po) == E_UNKNOWN_PARTITION,
                    "produce to unknown partition returns UNKNOWN_PARTITION");
        rc = cl->fetch("orders", 7, 0, 1024, &recs, MAX_FETCH_RECS, &hw, &ls);
        this->check(rc == E_UNKNOWN_PARTITION, "fetch from unknown partition returns UNKNOWN_PARTITION");

        long long hw0 = 0, hw1 = 0, lx = 0, bx = 0;
        int sx = 0;
        cl->list_offsets("orders", 0, &lx, &hw0, &bx, &sx);
        cl->list_offsets("orders", 1, &lx, &hw1, &bx, &sx);
        long long base1 = 0, base2 = 0;
        int p1 = 0, p2 = 0;
        cl->produce("orders", -1, (const unsigned char *)"user-42", 7, (const unsigned char *)"k1", 2, &base1, &p1);
        cl->produce("orders", -1, (const unsigned char *)"user-42", 7, (const unsigned char *)"k2", 2, &base2, &p2);
        this->check(p1 == p2 && p1 >= 0 && p1 < 2, "keyed records with partition -1 route deterministically by key hash");
        long long after0 = 0, after1 = 0;
        cl->list_offsets("orders", 0, &lx, &after0, &bx, &sx);
        cl->list_offsets("orders", 1, &lx, &after1, &bx, &sx);
        this->check((p1 == 0 ? after0 - hw0 : after1 - hw1) == 2 && (p1 == 0 ? after1 - hw1 : after0 - hw0) == 0,
                    "key routing writes both keyed records to one partition only");
    }

    void st_groups(Client *cl) {
        char member[64];
        int gen = 0, assigned[MAX_PARTITIONS], na = 0;
        int rc = cl->group_join("g1", "", "orders", member, sizeof(member), &gen, assigned, &na);
        this->check(rc == E_NONE && gen >= 1 && na == 2, "group join assigns all partitions to a single member");
        char member2[64];
        int gen2 = 0, assigned2[MAX_PARTITIONS], na2 = 0;
        rc = cl->group_join("g1", "", "orders", member2, sizeof(member2), &gen2, assigned2, &na2);
        this->check(rc == E_NONE && gen2 == gen + 1 && na2 == 1 && na == 2, "second member bumps generation and splits partitions");
        int hb_gen = 0;
        this->check(cl->group_heartbeat("g1", member, gen, &hb_gen) == E_STALE_GENERATION, "stale-generation heartbeat is rejected");
        this->check(cl->group_heartbeat("g1", member2, gen2, &hb_gen) == E_NONE, "current-generation heartbeat succeeds");
        this->check(cl->group_leave("g1", member) == E_NONE, "member leave succeeds");
        this->check(cl->group_leave("g1", member2) == E_NONE, "second member leave succeeds");

        long long base = 0;
        this->check(cl->offset_fetch("g1", "orders", 0, &base, nullptr, 0) == E_NONE && base == -1, "uncommitted offset reads as -1");
        this->check(cl->offset_commit("g1", "orders", 0, 6, "checkpoint") == E_NONE, "commit offset 6");
        this->check(cl->offset_commit("g1", "orders", 0, 10, "done") == E_NONE, "overwrite commit to 10");
        char cm[MAX_METADATA];
        base = 0;
        this->check(cl->offset_fetch("g1", "orders", 0, &base, cm, sizeof(cm)) == E_NONE && base == 10 &&
                    strcmp(cm, "done") == 0, "offset fetch returns latest committed offset and metadata");
        vector<Rec, arena> recs;
        long long hw = 0, ls = 0;
        rc = cl->fetch("orders", 0, base, 1024 * 1024, &recs, MAX_FETCH_RECS, &hw, &ls);
        int cnt = (int)recs.length();
        this->check(rc == E_NONE && cnt == 0, "resume from committed offset at high watermark returns no duplicates");
        this->check(cl->offset_commit("g1", "orders", 0, 4, "rewind") == E_NONE, "rewind commit to offset 4");
        base = 0;
        cl->offset_fetch("g1", "orders", 0, &base, nullptr, 0);
        rc = cl->fetch("orders", 0, base, 1024 * 1024, &recs, MAX_FETCH_RECS, &hw, &ls);
        cnt = (int)recs.length();
        int resume_ok = (rc == E_NONE && cnt == 6) ? 1 : 0;
        if (resume_ok) {
            Rec r0 = recs.at(0);
            Rec r5 = recs.at(5);
            resume_ok = (r0.offset == 4 && r5.offset == 9) ? 1 : 0;
        }
        this->check(resume_ok, "resume from offset 4 returns records 4..9");
        this->check(cl->offset_commit("g1", "orders", 1, 0, "") == E_NONE, "commit on partition 1");
    }

    void st_group_assign(Client *cl) {
        char member[64];
        int gen = 0, assigned[MAX_PARTITIONS], na = 0;
        int rc = 0;
        char m3[3][64];
        int g3 = 0, a3[3][MAX_PARTITIONS], n3[3];
        for (int i = 0; i < 3; i++) {
            rc = cl->group_join("g2", "", "orders", m3[i], 64, &g3, a3[i], &n3[i]);
            if (rc != E_NONE) n3[i] = -1;
        }
        this->check(n3[0] == 2 && n3[1] == 1 && n3[2] == 0,
                    "three members: first joined with both partitions, second gets one, third gets none");
        char m3b[64];
        gen = 0;
        rc = cl->group_join("g2", m3[0], "orders", m3b, sizeof(m3b), &gen, assigned, &na);
        this->check(rc == E_NONE && strcmp(m3b, m3[0]) == 0, "rejoin with existing member id keeps the member");
        cl->create_topic("events", 1, 0, 0);
        this->check(cl->group_join("g2", "", "events", member, sizeof(member), &gen, assigned, &na) == E_TOPIC_MISMATCH,
                    "joining a group with a different topic is rejected");
        for (int i = 0; i < 3; i++) cl->group_leave("g2", m3[i]);

        ByteWriter w = cl->begin();
        int rlen = 0, err = 0;
        cl->send_req(API_LIST_GROUPS, &w, &rlen, &err);
        ByteReader rr = cl->reader(rlen);
        unsigned int ng = rr.u32();
        this->check(err == E_NONE && ng == 2, "group list shows both known groups after members left");
        w = cl->begin();
        w.put_str("g1");
        cl->send_req(API_DESCRIBE_GROUP, &w, &rlen, &err);
        rr = cl->reader(rlen);
        char gname[MAX_NAME];
        rr.str(gname, sizeof(gname));
        this->check(err == E_NONE && strcmp(gname, "g1") == 0, "describe group returns g1");
        char srv[64];
        int proto = 0;
        this->check(cl->ping(srv, sizeof(srv), &proto) == E_NONE, "broker still responsive after group operations");
    }

    void st_segments(Client *cl) {
        long long base = 0;
        int po = 0;
        int roll_ok = 1;
        for (int i = 0; i < 400; i++) {
            char v[96];
            memset(v, 'r', sizeof(v));
            snprintf(v, sizeof(v), "roll-%04d", i);
            if (cl->produce("orders", 1, nullptr, 0, (const unsigned char *)v, 96, &base, &po) != E_NONE) roll_ok = 0;
        }
        long long bytes = 0, hw = 0, ls = 0;
        int segs = 0;
        int rc = cl->list_offsets("orders", 1, &ls, &hw, &bytes, &segs);
        this->check(roll_ok && rc == E_NONE && segs >= 3 && hw >= 400, "small segment threshold rolls the log into multiple segments");
        vector<Rec, arena> recs;
        rc = cl->fetch("orders", 1, 0, 1024 * 1024, &recs, 100, &hw, &ls);
        int cnt = (int)recs.length();
        int across_ok = (rc == E_NONE && cnt == 100) ? 1 : 0;
        if (across_ok) {
            Rec a0 = recs.at(0);
            for (int i = 0; i < 100 && across_ok; i++) {
                Rec ri = recs.at((size_t)i);
                if (ri.offset != a0.offset + i) across_ok = 0;
            }
        }
        this->check(across_ok, "fetch across segment boundaries preserves consecutive offsets");
        rc = cl->fetch("orders", 1, hw - 50, 1024 * 1024, &recs, MAX_FETCH_RECS, &hw, &ls);
        cnt = (int)recs.length();
        int mid_ok = (rc == E_NONE && cnt == 50) ? 1 : 0;
        if (mid_ok) {
            Rec m0 = recs.at(0);
            Rec m49 = recs.at(49);
            mid_ok = (m0.offset == hw - 50 && m49.offset == hw - 1) ? 1 : 0;
        }
        this->check(mid_ok, "index lookup fetches the last 50 records inside a later segment");
    }

    void st_retention(Client *cl) {
        long long base = 0;
        int po = 0;
        this->check(cl->create_topic("retained", 1, 20 * 1024, 0) == E_NONE, "create topic with 20 KiB retention");
        for (int i = 0; i < 300; i++) {
            char v[128];
            memset(v, 'z', sizeof(v));
            cl->produce("retained", 0, nullptr, 0, (const unsigned char *)v, 128, &base, &po);
        }
        usleep(250000);
        long long hw = 0, ls = 0, bytes = 0;
        int segs = 0;
        int rc = cl->list_offsets("retained", 0, &ls, &hw, &bytes, &segs);
        this->check(rc == E_NONE && ls > 0 && hw == 300 && bytes <= 20 * 1024 + 16 * 1024 + 512,
                    "size retention deletes old segments and advances log start");
        vector<Rec, arena> recs;
        rc = cl->fetch("retained", 0, 0, 1024 * 1024, &recs, MAX_FETCH_RECS, &hw, &ls);
        this->check(rc == E_OFFSET_OUT_OF_RANGE, "fetch below log start after retention returns OFFSET_OUT_OF_RANGE");
        rc = cl->fetch("retained", 0, ls, 1024 * 1024, &recs, MAX_FETCH_RECS, &hw, &ls);
        int ret_ok = (rc == E_NONE && recs.length() > 0) ? 1 : 0;
        if (ret_ok) { Rec r0 = recs.at(0); ret_ok = r0.offset == ls ? 1 : 0; }
        this->check(ret_ok, "fetch at new log start returns retained records");

        ByteWriter w = cl->begin();
        int rlen = 0, err = 0;
        w.put_str("g1");
        cl->send_req(API_DELETE_GROUP, &w, &rlen, &err);
        this->check(err == E_NONE, "delete group g1");
        base = 0;
        this->check(cl->offset_fetch("g1", "orders", 0, &base, nullptr, 0) == E_NONE && base == -1, "deleted group has no committed offsets");
        this->check(cl->delete_topic("orders") == E_NONE, "delete topic orders");
        vector<TopicMeta, arena> metas;
        this->check(cl->metadata("orders", &metas) == E_UNKNOWN_TOPIC, "deleted topic no longer in metadata");

        w = cl->begin();
        cl->send_req(999, &w, &rlen, &err);
        this->check(err == E_UNSUPPORTED, "unknown api key returns UNSUPPORTED");
    }

    int selftest_cmd(int argc, char **argv) {
        (void)argc;
        (void)argv;
        this->st_total = 0;
        this->st_fail = 0;
        char tmp[] = "/tmp/ckafka-selftest-XXXXXX";
        if (mkdtemp(tmp) == nullptr) { fprintf(stderr, "ckafka selftest: mkdtemp failed\n"); return 1; }
        int port = pick_free_port();
        if (port <= 0) { fprintf(stderr, "ckafka selftest: no free port\n"); rm_rf_simple(tmp); return 1; }
        printf("# selftest broker dir=%s port=%d\n", tmp, port);
        fflush(stdout);

        pid_t pid = fork();
        if (pid < 0) { fprintf(stderr, "ckafka selftest: fork failed\n"); rm_rf_simple(tmp); return 1; }
        if (pid == 0) {
            g_settings.quiet = 1;
            g_settings.segment_bytes = 16 * 1024;
            g_settings.default_retention_bytes = 1024LL * 1024;
            g_settings.default_retention_ms = 24LL * 3600 * 1000;
            fflush(stdout);
            int devnull = open("/dev/null", O_WRONLY);
            if (devnull >= 0) { dup2(devnull, 1); dup2(devnull, 2); close(devnull); }
            int rc = g_broker.serve("127.0.0.1", port, tmp);
            _exit(rc);
        }
        int fd = this->selftest_connect(port);
        if (fd < 0) {
            kill(pid, SIGTERM);
            waitpid(pid, nullptr, 0);
            fprintf(stderr, "ckafka selftest: broker did not start\n");
            rm_rf_simple(tmp);
            return 1;
        }
        Client cl = Client();
        cl.fd = fd;
        this->st_topics(&cl);
        this->st_groups(&cl);
        this->st_group_assign(&cl);
        this->st_segments(&cl);
        this->st_retention(&cl);
        cl.close_now();
        kill(pid, SIGTERM);
        int wstatus = 0;
        waitpid(pid, &wstatus, 0);
        rm_rf_simple(tmp);
        printf("# selftest: %d passed, %d failed\n", this->st_total - this->st_fail, this->st_fail);
        return this->st_fail == 0 ? 0 : 1;
    }

    /* ------------------------------------------------------------------ */
    /* CLI: serve                                                          */
    /* ------------------------------------------------------------------ */

    int serve_cmd(int argc, char **argv) {
        const char *host = "127.0.0.1";
        const char *data = nullptr;
        int port = 9092;
        for (int i = 1; i < argc; i++) {
            const char *a = argv[i];
            if (strcmp(a, "--host") == 0 && i + 1 < argc) host = argv[++i];
            else if (strncmp(a, "--host=", 7) == 0) host = a + 7;
            else if (strcmp(a, "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
            else if (strncmp(a, "--port=", 7) == 0) port = atoi(a + 7);
            else if (strcmp(a, "--data") == 0 && i + 1 < argc) data = argv[++i];
            else if (strncmp(a, "--data=", 7) == 0) data = a + 7;
            else if (strcmp(a, "--segment-bytes") == 0 && i + 1 < argc) g_settings.segment_bytes = parse_size(argv[++i], nullptr);
            else if (strncmp(a, "--segment-bytes=", 16) == 0) g_settings.segment_bytes = parse_size(a + 16, nullptr);
            else if (strcmp(a, "--retention-bytes") == 0 && i + 1 < argc) g_settings.default_retention_bytes = parse_size(argv[++i], nullptr);
            else if (strncmp(a, "--retention-bytes=", 18) == 0) g_settings.default_retention_bytes = parse_size(a + 18, nullptr);
            else if (strcmp(a, "--retention-ms") == 0 && i + 1 < argc) g_settings.default_retention_ms = strtoll(argv[++i], nullptr, 10);
            else if (strncmp(a, "--retention-ms=", 15) == 0) g_settings.default_retention_ms = strtoll(a + 15, nullptr, 10);
            else if (strcmp(a, "--fsync") == 0) g_settings.fsync = 1;
            else if (strcmp(a, "--quiet") == 0) g_settings.quiet = 1;
        }
        if (data == nullptr) {
            fprintf(stderr, "ckafka serve: --data DIR is required\n");
            return 2;
        }
        if (port <= 0 || port > 65535) { fprintf(stderr, "ckafka serve: invalid port %d\n", port); return 2; }
        if (g_settings.segment_bytes < 512) g_settings.segment_bytes = 512;
        return g_broker.serve(host, port, data);
    }

    int run(int argc, char **argv) {
        if (argc < 2) {
            fputs(g_usage, stdout);
            return 2;
        }
        const char *cmd = argv[1];
        if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
            fputs(g_usage, stdout);
            return 0;
        }
        if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0 || strcmp(cmd, "version") == 0) {
            printf("ckafka %s (protocol %d)\n", CK_VERSION, CK_PROTOCOL);
            return 0;
        }
        if (strcmp(cmd, "--selftest") == 0 || strcmp(cmd, "selftest") == 0) return this->selftest_cmd(argc - 1, argv + 1);
        if (strcmp(cmd, "serve") == 0 || strcmp(cmd, "broker") == 0) return this->serve_cmd(argc - 1, argv + 1);
        if (strcmp(cmd, "topic") == 0) return this->topic_cmd(argc - 1, argv + 1);
        if (strcmp(cmd, "produce") == 0) return this->produce_cmd(argc - 1, argv + 1);
        if (strcmp(cmd, "consume") == 0) return this->consume_cmd(argc - 1, argv + 1);
        if (strcmp(cmd, "groups") == 0 || strcmp(cmd, "group") == 0) return this->groups_cmd(argc - 1, argv + 1);
        if (strcmp(cmd, "offsets") == 0 || strcmp(cmd, "offset") == 0) return this->offsets_cmd(argc - 1, argv + 1);
        if (strcmp(cmd, "ping") == 0) return this->ping_cmd(argc - 1, argv + 1);
        fprintf(stderr, "ckafka: unknown command '%s' (try --help)\n", cmd);
        return 2;
    }
};

/* ------------------------------------------------------------------ */
/* selftest helpers                                                    */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

/* pull --broker HOST:PORT out of argv so every subcommand sees clean positionals */
static void strip_broker_args(int *argc, char **argv) {
    int w = 1;
    for (int i = 1; i < *argc; i++) {
        if (strcmp(argv[i], "--broker") == 0 && i + 1 < *argc) { g_broker_opt = argv[i + 1]; i++; continue; }
        if (strncmp(argv[i], "--broker=", 9) == 0) { g_broker_opt = argv[i] + 9; continue; }
        argv[w++] = argv[i];
    }
    *argc = w;
}

int main(int argc, char **argv) {
    g_settings.init();
    g_crc.init();
    strip_broker_args(&argc, argv);
    App app = App();
    return app.run(argc, argv);
}
