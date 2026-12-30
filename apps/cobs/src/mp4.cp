/* cobs — ISO BMFF / MP4 muxer and inspector (Modern C+).
 *
 * Muxing path: samples arrive as AVCC access units, are appended to an mdat
 * payload, and a complete moov (mvhd/trak/tkhd/mdia/mdhd/hdlr/minf/stbl with
 * avc1+avcC, stts, stss, stsc, stsz, stco|co64) is written at finalize.
 * With --faststart the payload is staged in a temp file and the moov is placed
 * before mdat, as progressive-download players expect.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "cplus/cplus.h"

#include "mp4.hp"
#include "stdlib/error.hp"

/* ------------------------------------------------------------------ */
/* growable byte buffer                                                */
/* ------------------------------------------------------------------ */

class BB {
public:
    uint8_t *p;
    size_t len;
    size_t cap;
    int oom;

    void init(void);
    void free(void);
    int need(size_t extra);
    void u8(uint32_t v);
    void u16(uint32_t v);
    void u32(uint32_t v);
    void u64(uint64_t v);
    void bytes(const void *src, size_t n);
    void zeros(size_t n);
    size_t box_begin(const char *type);
    void box_end(size_t start);
    void fullbox(const char *type, uint32_t version, uint32_t flags);
};

void BB::init(void) {
    this->p = NULL;
    this->len = 0;
    this->cap = 0;
    this->oom = 0;
}

void BB::free(void) {
    stdlib_release(this->p);
    this->p = NULL;
    this->len = 0;
    this->cap = 0;
    this->oom = 0;
}

int BB::need(size_t extra) {
    if (this->oom) return 0;
    if (this->len + extra <= this->cap) return 1;
    size_t ncap = this->cap > 0 ? this->cap * 2 : 256;
    while (ncap < this->len + extra) ncap *= 2;
    uint8_t *np = (uint8_t *)stdlib_realloc(this->p, ncap);
    if (np == NULL) {
        this->oom = 1;
        return 0;
    }
    this->p = np;
    this->cap = ncap;
    return 1;
}

void BB::u8(uint32_t v) {
    if (!this->need(1)) return;
    this->p[this->len] = (uint8_t)(v & 0xFF);
    this->len += 1;
}

void BB::u16(uint32_t v) {
    if (!this->need(2)) return;
    this->p[this->len] = (uint8_t)((v >> 8) & 0xFF);
    this->p[this->len + 1] = (uint8_t)(v & 0xFF);
    this->len += 2;
}

void BB::u32(uint32_t v) {
    if (!this->need(4)) return;
    this->p[this->len] = (uint8_t)((v >> 24) & 0xFF);
    this->p[this->len + 1] = (uint8_t)((v >> 16) & 0xFF);
    this->p[this->len + 2] = (uint8_t)((v >> 8) & 0xFF);
    this->p[this->len + 3] = (uint8_t)(v & 0xFF);
    this->len += 4;
}

void BB::u64(uint64_t v) {
    this->u32((uint32_t)(v >> 32));
    this->u32((uint32_t)(v & 0xFFFFFFFFu));
}

void BB::bytes(const void *src, size_t n) {
    if (!this->need(n)) return;
    memcpy(this->p + this->len, src, n);
    this->len += n;
}

void BB::zeros(size_t n) {
    if (!this->need(n)) return;
    memset(this->p + this->len, 0, n);
    this->len += n;
}

size_t BB::box_begin(const char *type) {
    size_t start = this->len;
    this->u32(0);
    this->bytes(type, 4);
    return start;
}

void BB::box_end(size_t start) {
    if (this->oom) return;
    if (start + 4 > this->len) return;
    uint32_t size = (uint32_t)(this->len - start);
    this->p[start] = (uint8_t)((size >> 24) & 0xFF);
    this->p[start + 1] = (uint8_t)((size >> 16) & 0xFF);
    this->p[start + 2] = (uint8_t)((size >> 8) & 0xFF);
    this->p[start + 3] = (uint8_t)(size & 0xFF);
}

void BB::fullbox(const char *type, uint32_t version, uint32_t flags) {
    this->u32((version << 24) | (flags & 0xFFFFFFu));
    (void)type;
}

/* ------------------------------------------------------------------ */
/* box builders                                                        */
/* ------------------------------------------------------------------ */

static void build_ftyp(BB *b) {
    size_t box = b->box_begin("ftyp");
    b->bytes("isom", 4);
    b->u32(0x200);
    b->bytes("isom", 4);
    b->bytes("iso2", 4);
    b->bytes("avc1", 4);
    b->bytes("mp41", 4);
    b->box_end(box);
}

static void put_matrix(BB *b) {
    b->u32(0x00010000); b->u32(0); b->u32(0);
    b->u32(0); b->u32(0x00010000); b->u32(0);
    b->u32(0); b->u32(0); b->u32(0x40000000);
}

static void put_compressorname(BB *b, const char *name) {
    uint8_t buf[32];
    memset(buf, 0, 32);
    size_t n = strlen(name);
    if (n > 31) n = 31;
    buf[0] = (uint8_t)n;
    memcpy(buf + 1, name, n);
    b->bytes(buf, 32);
}

static void build_avcc(BB *b, const CobsMp4 *m) {
    size_t box = b->box_begin("avcC");
    b->u8(1);
    b->u8(m->sps_len > 1 ? m->sps[1] : 0x4D);
    b->u8(m->sps_len > 2 ? m->sps[2] : 0x40);
    b->u8(m->sps_len > 3 ? m->sps[3] : 0x1F);
    b->u8(0xFF);
    b->u8(0xE1);
    b->u16((uint32_t)m->sps_len);
    b->bytes(m->sps, (size_t)m->sps_len);
    b->u8(1);
    b->u16((uint32_t)m->pps_len);
    b->bytes(m->pps, (size_t)m->pps_len);
    b->box_end(box);
}

static void build_avc1(BB *b, const CobsMp4 *m) {
    size_t box = b->box_begin("avc1");
    b->zeros(6);
    b->u16(1);
    b->u16(0);
    b->u16(0);
    b->zeros(12);
    b->u16((uint32_t)m->width);
    b->u16((uint32_t)m->height);
    b->u32(0x00480000);
    b->u32(0x00480000);
    b->u32(0);
    b->u16(1);
    put_compressorname(b, "cobs h264");
    b->u16(0x0018);
    b->u16(0xFFFF);
    build_avcc(b, m);
    b->box_end(box);
}

static void build_stbl(BB *b, const CobsMp4 *m, uint64_t base) {
    size_t stbl = b->box_begin("stbl");

    size_t stsd = b->box_begin("stsd");
    b->fullbox("stsd", 0, 0);
    b->u32(1);
    build_avc1(b, m);
    b->box_end(stsd);

    size_t stts = b->box_begin("stts");
    b->fullbox("stts", 0, 0);
    size_t count_pos = b->len;
    b->u32(0);
    uint32_t entries = 0;
    uint32_t run = 0;
    uint32_t run_delta = 0;
    int64_t total_us = 0;
    for (size_t i = 0; i < m->count; i++) {
        int64_t delta;
        if (i + 1 < m->count) delta = m->samples[i + 1].pts_us - m->samples[i].pts_us;
        else delta = m->samples[i].dur_us;
        if (delta < 1) delta = 1;
        total_us += delta;
        uint32_t d = (uint32_t)(delta > 0xFFFFFFFF ? 0xFFFFFFFF : delta);
        if (run > 0 && d == run_delta) {
            run++;
        } else {
            if (run > 0) {
                b->u32(run);
                b->u32(run_delta);
                entries++;
            }
            run = 1;
            run_delta = d;
        }
    }
    if (run > 0) {
        b->u32(run);
        b->u32(run_delta);
        entries++;
    }
    if (count_pos + 4 <= b->len) {
        b->p[count_pos] = (uint8_t)((entries >> 24) & 0xFF);
        b->p[count_pos + 1] = (uint8_t)((entries >> 16) & 0xFF);
        b->p[count_pos + 2] = (uint8_t)((entries >> 8) & 0xFF);
        b->p[count_pos + 3] = (uint8_t)(entries & 0xFF);
    }
    b->box_end(stts);

    uint32_t keys = 0;
    for (size_t i = 0; i < m->count; i++) {
        if (m->samples[i].key) keys++;
    }
    if (keys == 0) keys = 1; /* a stream without a sync sample is invalid */
    if (keys < m->count) {
        size_t stss = b->box_begin("stss");
        b->fullbox("stss", 0, 0);
        b->u32(keys);
        uint32_t written = 0;
        for (size_t i = 0; i < m->count; i++) {
            if (m->samples[i].key || (written == 0 && i == 0)) {
                if (written < keys) {
                    b->u32((uint32_t)(i + 1));
                    written++;
                }
            }
        }
        while (written < keys) {
            b->u32(1);
            written++;
        }
        b->box_end(stss);
    }

    size_t stsc = b->box_begin("stsc");
    b->fullbox("stsc", 0, 0);
    b->u32(1);
    b->u32(1);
    b->u32(1);
    b->u32(1);
    b->box_end(stsc);

    size_t stsz = b->box_begin("stsz");
    b->fullbox("stsz", 0, 0);
    b->u32(0);
    b->u32((uint32_t)m->count);
    for (size_t i = 0; i < m->count; i++) b->u32(m->samples[i].size);
    b->box_end(stsz);

    int co64 = (base + m->payload_bytes) > 0xFF000000ull;
    if (co64) {
        size_t box = b->box_begin("co64");
        b->fullbox("co64", 0, 0);
        b->u32((uint32_t)m->count);
        for (size_t i = 0; i < m->count; i++) b->u64(base + m->samples[i].offset);
        b->box_end(box);
    } else {
        size_t box = b->box_begin("stco");
        b->fullbox("stco", 0, 0);
        b->u32((uint32_t)m->count);
        for (size_t i = 0; i < m->count; i++) b->u32((uint32_t)(base + m->samples[i].offset));
        b->box_end(box);
    }
    (void)total_us;
    b->box_end(stbl);
}

static void build_moov(BB *b, const CobsMp4 *m, uint64_t base) {
    int64_t total_us = 0;
    for (size_t i = 0; i < m->count; i++) {
        int64_t delta;
        if (i + 1 < m->count) delta = m->samples[i + 1].pts_us - m->samples[i].pts_us;
        else delta = m->samples[i].dur_us;
        if (delta < 1) delta = 1;
        total_us += delta;
    }
    uint32_t movie_ts = 1000;
    uint32_t movie_dur = (uint32_t)((total_us + 500) / 1000);
    if (movie_dur == 0) movie_dur = 1;

    size_t moov = b->box_begin("moov");

    size_t mvhd = b->box_begin("mvhd");
    b->fullbox("mvhd", 0, 0);
    b->u32(0);
    b->u32(0);
    b->u32(movie_ts);
    b->u32(movie_dur);
    b->u32(0x00010000);
    b->u16(0x0100);
    b->zeros(10);
    put_matrix(b);
    b->zeros(24);
    b->u32(2);
    b->box_end(mvhd);

    size_t trak = b->box_begin("trak");

    size_t tkhd = b->box_begin("tkhd");
    b->fullbox("tkhd", 0, 7);
    b->u32(0);
    b->u32(0);
    b->u32(1);
    b->u32(0);
    b->u32(movie_dur);
    b->zeros(8);
    b->u16(0);
    b->u16(0);
    b->u16(0);
    b->u16(0);
    put_matrix(b);
    b->u32(((uint32_t)m->width) << 16);
    b->u32(((uint32_t)m->height) << 16);
    b->box_end(tkhd);

    size_t mdia = b->box_begin("mdia");

    size_t mdhd = b->box_begin("mdhd");
    b->fullbox("mdhd", 0, 0);
    b->u32(0);
    b->u32(0);
    b->u32(1000000);
    b->u32((uint32_t)total_us);
    b->u16(0x55C4);
    b->u16(0);
    b->box_end(mdhd);

    size_t hdlr = b->box_begin("hdlr");
    b->fullbox("hdlr", 0, 0);
    b->u32(0);
    b->bytes("vide", 4);
    b->zeros(12);
    b->bytes("VideoHandler", 13);
    b->box_end(hdlr);

    size_t minf = b->box_begin("minf");

    size_t vmhd = b->box_begin("vmhd");
    b->fullbox("vmhd", 0, 1);
    b->u16(0);
    b->u16(0);
    b->u16(0);
    b->u16(0);
    b->box_end(vmhd);

    size_t dinf = b->box_begin("dinf");
    size_t dref = b->box_begin("dref");
    b->fullbox("dref", 0, 0);
    b->u32(1);
    size_t url = b->box_begin("url ");
    b->fullbox("url ", 0, 1);
    b->box_end(url);
    b->box_end(dref);
    b->box_end(dinf);

    build_stbl(b, m, base);

    b->box_end(minf);
    b->box_end(mdia);
    b->box_end(trak);
    b->box_end(moov);
}

/* ------------------------------------------------------------------ */
/* muxer                                                               */
/* ------------------------------------------------------------------ */

static void set_err(char *err, size_t cap, const char *msg) {
    if (err != NULL && cap > 0) snprintf(err, cap, "%s", msg);
}

int mp4_open(CobsMp4 *m, const char *path, int faststart, int overwrite,
             int width, int height, int fps, char *err, size_t errcap) {
    if (err != NULL && errcap > 0) err[0] = '\0';
    if (m == NULL || path == NULL || path[0] == '\0' || width < 2 || height < 2 || fps < 1) {
        set_err(err, errcap, "invalid mp4 parameters");
        return MP4_ERR_ARG;
    }
    memset(m, 0, sizeof(*m));
    m->faststart = faststart ? 1 : 0;
    m->width = width;
    m->height = height;
    m->fps = fps;
    snprintf(m->path, sizeof(m->path), "%s", path);

    if (!overwrite) {
        FILE *probe = fopen(path, "rb");
        if (probe != NULL) {
            fclose(probe);
            set_err(err, errcap, "output file exists (pass --overwrite to replace it)");
            return MP4_ERR_EXISTS;
        }
    }

    if (m->faststart) {
        snprintf(m->tmp_path, sizeof(m->tmp_path), "%s.cobs-mdat.tmp", path);
        m->fp = fopen(m->tmp_path, "w+b");
        if (m->fp == NULL) {
            set_err(err, errcap, "cannot create the faststart staging file");
            return MP4_ERR_IO;
        }
        m->payload_base = 0;
    } else {
        m->fp = fopen(path, "w+b");
        if (m->fp == NULL) {
            set_err(err, errcap, "cannot create the output file");
            return MP4_ERR_IO;
        }
        m->dest_open = 1;
        BB ftyp;
        ftyp.init();
        build_ftyp(&ftyp);
        if (ftyp.oom || fwrite(ftyp.p, 1, ftyp.len, m->fp) != ftyp.len) {
            ftyp.free();
            fclose(m->fp);
            m->fp = NULL;
            remove(path);
            set_err(err, errcap, "cannot write the ftyp box");
            return MP4_ERR_IO;
        }
        uint8_t hdr[8];
        hdr[0] = 0; hdr[1] = 0; hdr[2] = 0; hdr[3] = 0;
        hdr[4] = 'm'; hdr[5] = 'd'; hdr[6] = 'a'; hdr[7] = 't';
        if (fwrite(hdr, 1, 8, m->fp) != 8) {
            ftyp.free();
            fclose(m->fp);
            m->fp = NULL;
            remove(path);
            set_err(err, errcap, "cannot write the mdat header");
            return MP4_ERR_IO;
        }
        m->payload_base = (uint64_t)ftyp.len + 8;
        ftyp.free();
    }
    m->samples = NULL;
    m->count = 0;
    m->cap = 0;
    m->payload_bytes = 0;
    m->last_pts_us = -1;
    m->last_dur_us = 0;
    m->started = 1;
    return MP4_OK;
}

int mp4_write_sample(CobsMp4 *m, const uint8_t *data, size_t len, int64_t pts_us,
                     int64_t dur_us, int is_key, const uint8_t *sps, int sps_len,
                     const uint8_t *pps, int pps_len, char *err, size_t errcap) {
    if (m == NULL || m->fp == NULL || !m->started || m->finalized || m->failed) {
        set_err(err, errcap, "muxer is not open");
        return MP4_ERR_STATE;
    }
    if (data == NULL || len == 0 || len > 0x7FFFFFFF) {
        set_err(err, errcap, "invalid sample");
        m->failed = 1;
        return MP4_ERR_ARG;
    }
    if (sps != NULL && sps_len > 0 && m->sps_len == 0 && sps_len <= (int)sizeof(m->sps)) {
        memcpy(m->sps, sps, (size_t)sps_len);
        m->sps_len = sps_len;
    }
    if (pps != NULL && pps_len > 0 && m->pps_len == 0 && pps_len <= (int)sizeof(m->pps)) {
        memcpy(m->pps, pps, (size_t)pps_len);
        m->pps_len = pps_len;
    }
    if (m->sps_len == 0 || m->pps_len == 0) {
        set_err(err, errcap, "sample has no H.264 parameter sets yet");
        m->failed = 1;
        return MP4_ERR_STATE;
    }
    if (pts_us <= m->last_pts_us) pts_us = m->last_pts_us + 1;
    if (dur_us <= 0) dur_us = 1000000 / m->fps;

    if (m->count == m->cap) {
        size_t ncap = m->cap > 0 ? m->cap * 2 : 1024;
        CobsSample *ns = (CobsSample *)realloc(m->samples, ncap * sizeof(CobsSample));
        if (ns == NULL) {
            set_err(err, errcap, "out of memory growing the sample table");
            m->failed = 1;
            return MP4_ERR_IO;
        }
        m->samples = ns;
        m->cap = ncap;
    }
    if (fwrite(data, 1, len, m->fp) != len) {
        set_err(err, errcap, "short write to the mdat payload");
        m->failed = 1;
        return MP4_ERR_IO;
    }
    CobsSample *s = &m->samples[m->count];
    s->pts_us = pts_us;
    s->dur_us = dur_us;
    s->size = (uint32_t)len;
    s->offset = m->payload_bytes;
    s->key = is_key ? 1 : 0;
    m->count += 1;
    m->payload_bytes += (uint64_t)len;
    m->last_pts_us = pts_us;
    m->last_dur_us = dur_us;
    return MP4_OK;
}

int mp4_finalize(CobsMp4 *m, char *err, size_t errcap) {
    if (err != NULL && errcap > 0) err[0] = '\0';
    if (m == NULL || m->fp == NULL || m->finalized) {
        set_err(err, errcap, "muxer is not open");
        return MP4_ERR_STATE;
    }
    if (m->failed || m->count == 0) {
        set_err(err, errcap, "no samples were written");
        mp4_abort(m);
        return MP4_ERR_STATE;
    }

    BB ftyp;
    ftyp.init();
    build_ftyp(&ftyp);
    BB moov;
    moov.init();
    build_moov(&moov, m, 0);
    if (moov.oom || ftyp.oom) {
        ftyp.free();
        moov.free();
        set_err(err, errcap, "out of memory building the moov box");
        mp4_abort(m);
        return MP4_ERR_IO;
    }
    uint64_t base;
    if (m->faststart) base = (uint64_t)ftyp.len + (uint64_t)moov.len + 8;
    else base = (uint64_t)ftyp.len + 8;
    moov.free();
    moov.init();
    build_moov(&moov, m, base);
    if (moov.oom) {
        ftyp.free();
        moov.free();
        set_err(err, errcap, "out of memory building the moov box");
        mp4_abort(m);
        return MP4_ERR_IO;
    }

    int rc = MP4_OK;
    if (m->faststart) {
        FILE *tfp = m->fp;
        FILE *ofp = fopen(m->path, "wb");
        if (ofp == NULL) {
            set_err(err, errcap, "cannot create the output file");
            ftyp.free();
            moov.free();
            mp4_abort(m);
            return MP4_ERR_IO;
        }
        uint8_t hdr[8];
        uint32_t mdat_size = (uint32_t)(8 + m->payload_bytes);
        hdr[0] = (uint8_t)((mdat_size >> 24) & 0xFF);
        hdr[1] = (uint8_t)((mdat_size >> 16) & 0xFF);
        hdr[2] = (uint8_t)((mdat_size >> 8) & 0xFF);
        hdr[3] = (uint8_t)(mdat_size & 0xFF);
        hdr[4] = 'm'; hdr[5] = 'd'; hdr[6] = 'a'; hdr[7] = 't';
        if (fwrite(ftyp.p, 1, ftyp.len, ofp) != ftyp.len ||
            fwrite(moov.p, 1, moov.len, ofp) != moov.len ||
            fwrite(hdr, 1, 8, ofp) != 8) {
            set_err(err, errcap, "short write while writing ftyp/moov");
            rc = MP4_ERR_IO;
        }
        if (rc == MP4_OK) {
            fflush(tfp);
            rewind(tfp);
            uint8_t *chunk = (uint8_t *)malloc(65536);
            if (chunk == NULL) {
                rc = MP4_ERR_IO;
                set_err(err, errcap, "out of memory copying the mdat payload");
            } else {
                uint64_t left = m->payload_bytes;
                while (left > 0 && rc == MP4_OK) {
                    size_t want = left > 65536 ? 65536 : (size_t)left;
                    size_t got = fread(chunk, 1, want, tfp);
                    if (got == 0 || fwrite(chunk, 1, got, ofp) != got) {
                        rc = MP4_ERR_IO;
                        set_err(err, errcap, "short read/write copying the mdat payload");
                    }
                    left -= got;
                }
                free(chunk);
            }
        }
        if (fclose(tfp) != 0 && rc == MP4_OK) {
            rc = MP4_ERR_IO;
            set_err(err, errcap, "failed to close the staging file");
        }
        m->fp = NULL;
        if (fclose(ofp) != 0 && rc == MP4_OK) {
            rc = MP4_ERR_IO;
            set_err(err, errcap, "failed to close the output file");
        }
        remove(m->tmp_path);
    } else {
        FILE *fp = m->fp;
        uint32_t mdat_size = (uint32_t)(8 + m->payload_bytes);
        uint8_t hdr[4];
        hdr[0] = (uint8_t)((mdat_size >> 24) & 0xFF);
        hdr[1] = (uint8_t)((mdat_size >> 16) & 0xFF);
        hdr[2] = (uint8_t)((mdat_size >> 8) & 0xFF);
        hdr[3] = (uint8_t)(mdat_size & 0xFF);
        if (fseeko(fp, (off_t)ftyp.len, SEEK_SET) != 0 || fwrite(hdr, 1, 4, fp) != 4) {
            set_err(err, errcap, "cannot patch the mdat size");
            rc = MP4_ERR_IO;
        }
        if (rc == MP4_OK) {
            if (fseeko(fp, 0, SEEK_END) != 0 || fwrite(moov.p, 1, moov.len, fp) != moov.len) {
                set_err(err, errcap, "short write while appending moov");
                rc = MP4_ERR_IO;
            }
        }
        if (fclose(fp) != 0 && rc == MP4_OK) {
            rc = MP4_ERR_IO;
            set_err(err, errcap, "failed to close the output file");
        }
        m->fp = NULL;
    }
    ftyp.free();
    moov.free();
    if (rc != MP4_OK) {
        if (m->dest_open) remove(m->path);
        free(m->samples);
        m->samples = NULL;
        m->count = 0;
        m->cap = 0;
        m->failed = 1;
        return rc;
    }
    m->finalized = 1;
    free(m->samples);
    m->samples = NULL;
    m->count = 0;
    m->cap = 0;
    return MP4_OK;
}

void mp4_abort(CobsMp4 *m) {
    if (m == NULL) return;
    if (m->fp != NULL) {
        fclose(m->fp);
        m->fp = NULL;
    }
    if (m->dest_open && m->path[0] != '\0') remove(m->path);
    if (m->tmp_path[0] != '\0') remove(m->tmp_path);
    free(m->samples);
    m->samples = NULL;
    m->count = 0;
    m->cap = 0;
    m->failed = 1;
}

/* ------------------------------------------------------------------ */
/* inspector                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
    const uint8_t *p;
    size_t len;
} Span;

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t rd64(const uint8_t *p) {
    return ((uint64_t)rd32(p) << 32) | (uint64_t)rd32(p + 4);
}

static int span_find(Span s, const char *type, Span *out) {
    size_t pos = 0;
    while (pos + 8 <= s.len) {
        const uint8_t *h = s.p + pos;
        uint64_t size = rd32(h);
        size_t hdr = 8;
        if (size == 1) {
            if (pos + 16 > s.len) return 0;
            size = rd64(h + 8);
            hdr = 16;
        } else if (size == 0) {
            size = (uint64_t)(s.len - pos);
        }
        if (size < hdr || pos + size > s.len) return 0;
        if (memcmp(h + 4, type, 4) == 0) {
            out->p = h + hdr;
            out->len = (size_t)(size - hdr);
            return 1;
        }
        pos += (size_t)size;
    }
    return 0;
}

static uint64_t file_size_of(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) return 0;
    if (fseeko(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return 0;
    }
    uint64_t n = (uint64_t)ftello(fp);
    fclose(fp);
    return n;
}

static int read_at(const char *path, uint64_t off, uint8_t *dst, size_t len) {
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) return 0;
    int ok = 0;
    if (fseeko(fp, (off_t)off, SEEK_SET) == 0 && fread(dst, 1, len, fp) == len) ok = 1;
    fclose(fp);
    return ok;
}

static int read_box_at(const char *path, uint64_t pos, uint64_t limit, char type_out[5],
                       uint64_t *payload_off, uint64_t *box_size) {
    uint8_t h[16];
    if (pos + 8 > limit) return 0;
    if (!read_at(path, pos, h, 8)) return 0;
    uint64_t size = rd32(h);
    size_t hdr = 8;
    if (size == 1) {
        if (!read_at(path, pos + 8, h + 8, 8)) return 0;
        size = rd64(h + 8);
        hdr = 16;
    } else if (size == 0) {
        size = limit - pos;
    }
    if (size < hdr || pos + size > limit) return 0;
    memcpy(type_out, h + 4, 4);
    type_out[4] = '\0';
    *payload_off = pos + hdr;
    *box_size = size;
    return 1;
}

static const char *h264_profile_name(int idc) {
    switch (idc) {
        case 66: return "Baseline";
        case 77: return "Main";
        case 88: return "Extended";
        case 100: return "High";
        case 110: return "High 10";
        case 122: return "High 4:2:2";
        case 244: return "High 4:4:4";
        default: return "Unknown";
    }
}

int mp4_inspect(const char *path, CobsMp4Info *out, char *err, size_t errcap) {
    if (err != NULL && errcap > 0) err[0] = '\0';
    if (out != NULL) memset(out, 0, sizeof(*out));
    if (path == NULL || out == NULL) {
        set_err(err, errcap, "invalid arguments");
        return MP4_ERR_ARG;
    }
    uint64_t file_size = file_size_of(path);
    if (file_size < 8) {
        set_err(err, errcap, "cannot open file or it is too small to be an MP4");
        return MP4_ERR_IO;
    }
    out->file_size = file_size;

    uint64_t moov_off = 0, moov_size = 0;
    uint64_t mdat_off = 0, mdat_size = 0;
    int have_moov = 0, have_mdat = 0, have_ftyp = 0;
    uint64_t pos = 0;
    while (pos + 8 <= file_size) {
        char type[5];
        uint64_t payload_off = 0, bsize = 0;
        if (!read_box_at(path, pos, file_size, type, &payload_off, &bsize)) break;
        if (memcmp(type, "ftyp", 4) == 0 && !have_ftyp) {
            uint8_t brand[4];
            if (read_at(path, payload_off, brand, 4)) {
                memcpy(out->major_brand, brand, 4);
                out->major_brand[4] = '\0';
            }
            have_ftyp = 1;
        } else if (memcmp(type, "moov", 4) == 0 && !have_moov) {
            moov_off = payload_off;
            moov_size = bsize - (payload_off - pos);
            have_moov = 1;
        } else if (memcmp(type, "mdat", 4) == 0 && !have_mdat) {
            mdat_off = pos;
            mdat_size = bsize;
            have_mdat = 1;
        }
        pos += bsize;
    }
    if (!have_moov || moov_size == 0) {
        set_err(err, errcap, "no moov box found (file is truncated or not an MP4)");
        return MP4_ERR_ARG;
    }
    out->faststart = have_mdat && moov_off < mdat_off;
    out->mdat_offset = mdat_off;
    out->mdat_size = mdat_size;

    uint8_t *mbuf = (uint8_t *)malloc((size_t)moov_size);
    if (mbuf == NULL) {
        set_err(err, errcap, "out of memory reading moov");
        return MP4_ERR_IO;
    }
    if (!read_at(path, moov_off, mbuf, (size_t)moov_size)) {
        free(mbuf);
        set_err(err, errcap, "cannot read the moov box");
        return MP4_ERR_IO;
    }

    Span moov = { mbuf, (size_t)moov_size };
    Span s_mvhd = { NULL, 0 }, s_trak = { NULL, 0 }, s_mdia = { NULL, 0 }, s_minf = { NULL, 0 };
    Span s_stbl = { NULL, 0 }, s_tkhd = { NULL, 0 }, s_mdhd = { NULL, 0 }, s_hdlr = { NULL, 0 };
    Span s_stsd = { NULL, 0 };
    span_find(moov, "mvhd", &s_mvhd);
    if (s_mvhd.len < 20) {
        free(mbuf);
        set_err(err, errcap, "moov has no mvhd");
        return MP4_ERR_ARG;
    }
    if (s_mvhd.p[0] == 1) {
        out->movie_timescale = (int64_t)rd32(s_mvhd.p + 20);
    } else {
        out->movie_timescale = (int64_t)rd32(s_mvhd.p + 12);
    }
    if (!span_find(moov, "trak", &s_trak) || !span_find(s_trak, "mdia", &s_mdia) ||
        !span_find(s_mdia, "minf", &s_minf) || !span_find(s_minf, "stbl", &s_stbl)) {
        free(mbuf);
        set_err(err, errcap, "moov is missing trak/mdia/minf/stbl");
        return MP4_ERR_ARG;
    }
    if (span_find(s_trak, "tkhd", &s_tkhd) && s_tkhd.len >= 8) {
        out->width = (int)(rd32(s_tkhd.p + s_tkhd.len - 8) >> 16);
        out->height = (int)(rd32(s_tkhd.p + s_tkhd.len - 4) >> 16);
    }
    if (!span_find(s_mdia, "mdhd", &s_mdhd)) {
        free(mbuf);
        set_err(err, errcap, "moov has no mdhd");
        return MP4_ERR_ARG;
    }
    if (s_mdhd.p[0] == 1) {
        out->media_timescale = (int64_t)rd32(s_mdhd.p + 20);
        out->duration_us = (int64_t)(rd64(s_mdhd.p + 24) * 1000000ull / (uint64_t)(out->media_timescale > 0 ? out->media_timescale : 1));
    } else {
        out->media_timescale = (int64_t)rd32(s_mdhd.p + 12);
        uint64_t dur = rd32(s_mdhd.p + 16);
        out->duration_us = (int64_t)(dur * 1000000ull / (uint64_t)(out->media_timescale > 0 ? out->media_timescale : 1));
    }
    if (span_find(s_mdia, "hdlr", &s_hdlr) && s_hdlr.len >= 12) {
        if (memcmp(s_hdlr.p + 8, "vide", 4) != 0) {
            free(mbuf);
            set_err(err, errcap, "the track is not a video track");
            return MP4_ERR_ARG;
        }
    }
    out->has_video = 1;
    snprintf(out->codec, sizeof(out->codec), "none");

    int avcc_ok = 0;
    int stsz_sample_size = 0;
    Span s_avc1 = { NULL, 0 }, s_avcc = { NULL, 0 }, s_stts = { NULL, 0 }, s_stss = { NULL, 0 };
    Span s_stsz = { NULL, 0 }, s_stco = { NULL, 0 }, s_co64 = { NULL, 0 };
    if (span_find(s_stbl, "stsd", &s_stsd) && s_stsd.len > 8) {
        uint32_t entries = rd32(s_stsd.p + 4);
        Span entries_span = { s_stsd.p + 8, s_stsd.len - 8 };
        if (entries >= 1) {
            uint32_t esize = rd32(entries_span.p);
            if (esize >= 8 && esize <= entries_span.len && memcmp(entries_span.p + 4, "avc1", 4) == 0) {
                s_avc1.p = entries_span.p;
                s_avc1.len = esize;
                snprintf(out->codec, sizeof(out->codec), "h264");
                if (esize > 86) {
                    out->width = (int)rd16(entries_span.p + 32);
                    out->height = (int)rd16(entries_span.p + 34);
                    Span inner = { entries_span.p + 86, esize - 86 };
                    if (span_find(inner, "avcC", &s_avcc) && s_avcc.len >= 8) {
                        avcc_ok = 1;
                        out->profile_idc = s_avcc.p[1];
                        out->level_idc = s_avcc.p[3];
                        out->avcc_len_size = (s_avcc.p[4] & 3) + 1;
                        snprintf(out->profile_name, sizeof(out->profile_name), "%s", h264_profile_name(out->profile_idc));
                        uint32_t nsps = s_avcc.p[5] & 0x1F;
                        size_t off = 6;
                        if (nsps >= 1 && off + 2 <= s_avcc.len) {
                            int sl = rd16(s_avcc.p + off);
                            out->sps_len = sl;
                            off += 2 + (size_t)sl;
                        }
                        if (off + 3 <= s_avcc.len) {
                            int np = s_avcc.p[off];
                            if (np >= 1) {
                                int pl = rd16(s_avcc.p + off + 1);
                                out->pps_len = pl;
                            }
                        }
                    }
                }
            }
        }
    }

    int64_t stts_samples = 0;
    int64_t stts_delta = 0;
    if (span_find(s_stbl, "stts", &s_stts) && s_stts.len >= 8) {
        uint32_t n = rd32(s_stts.p + 4);
        out->stts_count = (int)n;
        size_t off = 8;
        for (uint32_t i = 0; i < n && off + 8 <= s_stts.len; i++) {
            uint32_t cnt = rd32(s_stts.p + off);
            uint32_t delta = rd32(s_stts.p + off + 4);
            stts_samples += (int64_t)cnt;
            stts_delta += (int64_t)cnt * (int64_t)delta;
            off += 8;
        }
    }
    if (span_find(s_stbl, "stss", &s_stss) && s_stss.len >= 8) {
        out->key_count = (int)rd32(s_stss.p + 4);
    }
    uint64_t total_bytes = 0;
    uint32_t max_sample = 0;
    int stsz_ok = 0;
    if (span_find(s_stbl, "stsz", &s_stsz) && s_stsz.len >= 12) {
        stsz_sample_size = (int)rd32(s_stsz.p + 4);
        uint32_t n = rd32(s_stsz.p + 8);
        out->sample_count = (int)n;
        if (stsz_sample_size != 0) {
            total_bytes = (uint64_t)stsz_sample_size * (uint64_t)n;
            max_sample = (uint32_t)stsz_sample_size;
            stsz_ok = 1;
        } else if (s_stsz.len >= 12 + (size_t)n * 4) {
            for (uint32_t i = 0; i < n; i++) {
                uint32_t sz = rd32(s_stsz.p + 12 + (size_t)i * 4);
                total_bytes += (uint64_t)sz;
                if (sz > max_sample) max_sample = sz;
            }
            stsz_ok = 1;
        }
    }
    out->sample_bytes = total_bytes;
    out->max_sample = max_sample;
    if (out->sample_count > 0) out->avg_sample = (uint32_t)(total_bytes / (uint64_t)out->sample_count);
    if (out->key_count == 0 && out->sample_count > 0) out->key_count = out->sample_count;

    uint64_t first_off = 0;
    int stco_ok = 0;
    int stco_entries = 0;
    uint64_t last_off = 0;
    if (span_find(s_stbl, "stco", &s_stco) && s_stco.len >= 8) {
        uint32_t n = rd32(s_stco.p + 4);
        stco_entries = (int)n;
        if (n >= 1 && s_stco.len >= 8 + (size_t)n * 4) {
            first_off = rd32(s_stco.p + 8);
            last_off = rd32(s_stco.p + 8 + (size_t)(n - 1) * 4);
            stco_ok = 1;
        }
    } else if (span_find(s_stbl, "co64", &s_co64) && s_co64.len >= 8) {
        uint32_t n = rd32(s_co64.p + 4);
        stco_entries = (int)n;
        if (n >= 1 && s_co64.len >= 8 + (size_t)n * 8) {
            first_off = rd64(s_co64.p + 8);
            last_off = rd64(s_co64.p + 8 + (size_t)(n - 1) * 8);
            stco_ok = 1;
        }
    }
    out->first_sample_offset = first_off;

    double dur_s = (double)out->duration_us / 1000000.0;
    if (out->sample_count > 0 && dur_s > 0.0) {
        out->fps = (double)out->sample_count / dur_s;
        out->bitrate_bps = (double)total_bytes * 8.0 / dur_s;
    }

    int problems = 0;
    char vmsg[160];
    snprintf(vmsg, sizeof(vmsg), "ok");
    char add[96];
    if (!stsz_ok) {
        snprintf(add, sizeof(add), "stsz missing; ");
        strncat(vmsg, add, sizeof(vmsg) - strlen(vmsg) - 1);
        problems++;
    }
    if (!stco_ok) {
        if (problems == 0) snprintf(vmsg, sizeof(vmsg), "");
        snprintf(add, sizeof(add), "sample offset table missing; ");
        strncat(vmsg, add, sizeof(vmsg) - strlen(vmsg) - 1);
        problems++;
    }
    if (stts_samples != (int64_t)out->sample_count) {
        if (problems == 0) snprintf(vmsg, sizeof(vmsg), "");
        snprintf(add, sizeof(add), "stts covers %lld of %d samples; ", (long long)stts_samples, out->sample_count);
        strncat(vmsg, add, sizeof(vmsg) - strlen(vmsg) - 1);
        problems++;
    }
    if (stco_entries != out->sample_count) {
        if (problems == 0) snprintf(vmsg, sizeof(vmsg), "");
        snprintf(add, sizeof(add), "stco entries %d != samples %d; ", stco_entries, out->sample_count);
        strncat(vmsg, add, sizeof(vmsg) - strlen(vmsg) - 1);
        problems++;
    }
    if (!avcc_ok) {
        if (problems == 0) snprintf(vmsg, sizeof(vmsg), "");
        snprintf(add, sizeof(add), "avcC missing; ");
        strncat(vmsg, add, sizeof(vmsg) - strlen(vmsg) - 1);
        problems++;
    }
    if (have_mdat && stco_ok) {
        uint64_t mdat_end = mdat_off + mdat_size;
        if (first_off < mdat_off + 8 || last_off > mdat_end) {
            if (problems == 0) snprintf(vmsg, sizeof(vmsg), "");
            snprintf(add, sizeof(add), "samples point outside mdat; ");
            strncat(vmsg, add, sizeof(vmsg) - strlen(vmsg) - 1);
            problems++;
        } else {
            /* the first length prefix must fit inside the first sample */
            uint8_t lp[4];
            if (read_at(path, first_off, lp, 4)) {
                uint32_t nal_len = rd32(lp);
                uint32_t first_size = stsz_sample_size > 0 ? (uint32_t)stsz_sample_size
                                      : (s_stsz.len >= 16 ? rd32(s_stsz.p + 12) : 0);
                if (nal_len == 0 || (uint64_t)nal_len + 4 > (uint64_t)first_size) {
                    if (problems == 0) snprintf(vmsg, sizeof(vmsg), "");
                    snprintf(add, sizeof(add), "first NAL length prefix does not fit; ");
                    strncat(vmsg, add, sizeof(vmsg) - strlen(vmsg) - 1);
                    problems++;
                }
            }
        }
    }
    out->validation_ok = problems == 0 ? 1 : 0;
    snprintf(out->validation, sizeof(out->validation), "%s", vmsg);

    free(mbuf);
    return MP4_OK;
}
