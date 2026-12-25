/*
 * raylib-cplus — thin zero-cost C+ bindings over raylib's C ABI (RAII guards
 * in raylib_cplus.h) plus three demos that share one binary:
 *
 *   --demo 8080   Intel 8080 emulator running a hand-assembled test ROM
 *   --demo seq    step sequencer synthesizing PCM into a WAV file
 *   --demo mandel Mandelbrot renderer (PPM in headless mode)
 *   --demo all    one raylib window showing all three panels live
 *
 * Headless mode (--headless) never opens a window: it writes the artefact
 * (PPM / WAV) and prints a one-line JSON summary, which is what the Python
 * tests assert on.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "cplus/cplus.h"
#include <cplus/stl.h>
#include "raylib_cplus.hp"
#include "loader8080.h"
#include "sequencer.h"
#include "mandelbrot.h"

/* --- hand-assembled 8080 test ROMs ------------------------------------- */
static const uint8_t ROM_SUM[] = {
    0x21, 0x00, 0x20,   /* LXI H,0x2000 */
    0x3E, 0x00,         /* MVI A,0 */
    0x06, 0x0A,         /* MVI B,10 */
    0x80,               /* ADD B   @0x0107 */
    0x23,               /* INX H */
    0x77,               /* MOV M,A */
    0x05,               /* DCR B */
    0xC2, 0x07, 0x01,   /* JNZ 0x0107 */
    0x32, 0x01, 0x20,   /* STA 0x2001 */
    0xD3, 0x01,         /* OUT 1 */
    0x76                /* HLT */
};
static const uint8_t ROM_CALL[] = {
    0x31, 0x00, 0x30,   /* LXI SP,0x3000 */
    0x0E, 0x05,         /* MVI C,5 */
    0x16, 0x00,         /* MVI D,0 */
    0xCD, 0x10, 0x01,   /* CALL 0x0110 @0x0107 */
    0x0D,               /* DCR C */
    0xC2, 0x07, 0x01,   /* JNZ 0x0107 */
    0x7A,               /* MOV A,D */
    0x76,               /* HLT */
    0x14, 0x14, 0x14,   /* INR D x3 @0x0110 */
    0xC9                /* RET */
};
static const uint8_t ROM_STACK[] = {
    0x01, 0x34, 0x12,   /* LXI B,0x1234 */
    0x11, 0x78, 0x56,   /* LXI D,0x5678 */
    0xC5,               /* PUSH B */
    0xD5,               /* PUSH D */
    0xC1,               /* POP B */
    0xD1,               /* POP D */
    0x09,               /* DAD B */
    0xEB,               /* XCHG */
    0x76                /* HLT */
};
static const uint8_t ROM_PLASMA[] = {
    0x21, 0x00, 0x24,   /* LXI H,0x2400 (VRAM base) */
    0x01, 0x00, 0x1C,   /* LXI B,0x1C00 (7168 bytes = 224x256 @ 1bpp) */
    0x7D,               /* MOV A,L   @0x0106 */
    0xAC,               /* XRA H */
    0x82,               /* ADD D */
    0x77,               /* MOV M,A */
    0x23,               /* INX H */
    0x0B,               /* DCX B */
    0x78,               /* MOV A,B */
    0xB1,               /* ORA C */
    0xC2, 0x06, 0x01,   /* JNZ 0x0106 */
    0x76                /* HLT */
};

/* --- 8080 demo --------------------------------------------------------- */

/* Run ROM_PLASMA for one animation frame (D = frame), then blit the 1bpp
 * 224x256 VRAM at 0x2400..0x27FF into a 0x00RRGGBB image. Returns CPU steps. */
static int emu_frame(uint32_t *img, int w, int h, I8080 *emu, int frame) {
    i8080_init(emu);
    emu->d = (uint8_t)(frame & 0xFF);
    i8080_load(emu, 0x0100, ROM_PLASMA, (int)sizeof(ROM_PLASMA));
    int steps = i8080_run(emu, 200000);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int idx = y * 28 + (x >> 3);
            int bit = (emu->mem[0x2400 + idx] >> (7 - (x & 7))) & 1;
            int v = bit ? 90 + ((x * 60 / w) & 63) : 8 + (y >> 4);
            img[(size_t)y * (size_t)w + (size_t)x] = ((uint32_t)(v / 3) << 16) | ((uint32_t)v << 8) | (uint32_t)(v / 2);
        }
    }
    return steps;
}

/* --- output helpers ---------------------------------------------------- */

static uint32_t buf_hash_u32(const uint32_t *p, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}
static int write_ppm_u32(const char *path, const uint32_t *px, int w, int h) {
    unsigned char *row = (unsigned char *)malloc((size_t)w * 3);
    if (!row) return 0;
    FILE *f = fopen(path, "wb");
    if (!f) { free(row); return 0; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    int ok = 1;
    for (int y = 0; y < h && ok; y++) {
        for (int x = 0; x < w; x++) {
            uint32_t c = px[(size_t)y * (size_t)w + (size_t)x];
            row[x * 3] = (unsigned char)((c >> 16) & 255);
            row[x * 3 + 1] = (unsigned char)((c >> 8) & 255);
            row[x * 3 + 2] = (unsigned char)(c & 255);
        }
        if (fwrite(row, 1, (size_t)w * 3, f) != (size_t)w * 3) ok = 0;
    }
    free(row);
    fclose(f);
    return ok;
}
static void u32_to_rgba(const uint32_t *src, unsigned char *dst, int n) {
    for (int i = 0; i < n; i++) {
        uint32_t c = src[i];
        dst[i * 4] = (unsigned char)((c >> 16) & 255);
        dst[i * 4 + 1] = (unsigned char)((c >> 8) & 255);
        dst[i * 4 + 2] = (unsigned char)(c & 255);
        dst[i * 4 + 3] = 255;
    }
}

/* --- headless demos ---------------------------------------------------- */

static int run_headless_8080(int frames, CPLUS_NULLABLE const char *out) {
    const int w = 224, h = 256;
    uint32_t *img = (uint32_t *)malloc((size_t)w * h * sizeof(uint32_t));
    I8080 *emu = (I8080 *)malloc(sizeof(I8080));
    int steps = 0, sum = 0;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int f = 0; f < frames; f++) {
        steps = emu_frame(img, w, h, emu, f);
        sum = 0;
        for (int i = 0; i < 7168; i++) sum += emu->mem[0x2400 + i];
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ms = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
    if (out) write_ppm_u32(out, img, w, h);
    uint32_t hash = buf_hash_u32(img, w * h);
    printf("{\"demo\":\"8080\",\"frames\":%d,\"steps_per_frame\":%d,\"vram_sum\":%d,\"ms\":%.2f,\"output\":\"%s\",\"hash\":\"%08x\"}\n",
           frames, steps, sum, ms, out ? out : "", hash);
    free(img); free(emu);
    return 0;
}

static int run_headless_seq(int bars, CPLUS_NULLABLE const char *out) {
    SeqTrack tracks[SEQ_TRACKS];
    for (int t = 0; t < SEQ_TRACKS; t++) tracks[t] = seq_make_track(t);
    int per_bar = SEQ_STEPS * SEQ_STEP_SAMPLES;
    int total = per_bar * bars;
    int16_t *pcm = (int16_t *)malloc((size_t)total * sizeof(int16_t));
    int hits[SEQ_TRACKS];
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int b = 0; b < bars; b++) seq_render_bar(tracks, pcm + (size_t)b * (size_t)per_bar, b, hits);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ms_seq = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
    int peak = 0; double sumsq = 0; uint32_t hash = 2166136261u;
    for (int i = 0; i < total; i++) {
        int v = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (v > peak) peak = v;
        sumsq += (double)pcm[i] * (double)pcm[i];
        hash ^= (uint32_t)(uint16_t)pcm[i]; hash *= 16777619u;
    }
    if (out) seq_write_wav(out, pcm, total);
    printf("{\"demo\":\"seq\",\"bars\":%d,\"samples\":%d,\"sample_rate\":%d,\"out_peak\":%d,\"out_rms\":%.1f,\"ms\":%.2f,\"output\":\"%s\",\"hash\":\"%08x\"}\n",
           bars, total, SEQ_SR, peak, sqrt(sumsq / (double)total), ms_seq, out ? out : "", hash);
    free(pcm);
    return 0;
}

static int run_headless_mandel(int w, int h, int max_iter, double zoom, CPLUS_NULLABLE const char *out) {
    uint32_t *img = (uint32_t *)malloc((size_t)w * h * sizeof(uint32_t));
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int escaped = mandelbrot_render(img, w, h, -0.743643887037151, 0.13182590420533, zoom, max_iter);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ms = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
    if (out) write_ppm_u32(out, img, w, h);
    printf("{\"demo\":\"mandel\",\"width\":%d,\"height\":%d,\"max_iter\":%d,\"zoom\":%.3f,\"escaped\":%d,\"ms\":%.2f,\"output\":\"%s\",\"hash\":\"%08x\"}\n",
           w, h, max_iter, zoom, escaped, ms, out ? out : "", buf_hash_u32(img, w * h));
    free(img);
    return 0;
}

/* --- self test --------------------------------------------------------- */

static int selftest(void) {
    int fails = 0;
    I8080 *emu = (I8080 *)malloc(sizeof(I8080));

    i8080_init(emu);
    i8080_load(emu, 0x0100, ROM_SUM, (int)sizeof(ROM_SUM));
    int steps = i8080_run(emu, 1000);
    if (emu->a == 55 && emu->mem[0x2001] == 55 && emu->mem[0x200A] == 55 && emu->out_port[1] == 55 && emu->halted)
        printf("PASS 8080 sum 1..10 = %d (mem[0x2001]=%d, port1=%d, steps=%d, cycles=%llu)\n", emu->a, emu->mem[0x2001], emu->out_port[1], steps, (unsigned long long)emu->cycles);
    else { printf("FAIL 8080 sum a=%d m1=%d m2=%d port=%d\n", emu->a, emu->mem[0x2001], emu->mem[0x200A], emu->out_port[1]); fails++; }

    i8080_init(emu);
    i8080_load(emu, 0x0100, ROM_CALL, (int)sizeof(ROM_CALL));
    i8080_run(emu, 1000);
    if (emu->a == 15 && emu->halted) printf("PASS 8080 CALL/RET loop A=%d D=%d\n", emu->a, emu->d);
    else { printf("FAIL 8080 CALL/RET a=%d d=%d halted=%d\n", emu->a, emu->d, emu->halted); fails++; }

    i8080_init(emu);
    i8080_load(emu, 0x0100, ROM_STACK, (int)sizeof(ROM_STACK));
    i8080_run(emu, 1000);
    if (emu->h == 0x12 && emu->l == 0x34 && emu->d == 0x56 && emu->e == 0x78)
        printf("PASS 8080 PUSH/POP/DAD/XCHG HL=%02x%02x DE=%02x%02x\n", emu->h, emu->l, emu->d, emu->e);
    else { printf("FAIL 8080 stack HL=%02x%02x DE=%02x%02x\n", emu->h, emu->l, emu->d, emu->e); fails++; }

    /* DAA: 0x15 + 0x27 = 0x42 (BCD) */
    i8080_init(emu);
    uint8_t daa_rom[] = { 0x3E, 0x15, 0xC6, 0x27, 0x27, 0x76 };
    i8080_load(emu, 0x0100, daa_rom, 6);
    i8080_run(emu, 100);
    if (emu->a == 0x42) printf("PASS 8080 DAA 0x15+0x27=0x%02x\n", emu->a);
    else { printf("FAIL 8080 DAA a=0x%02x\n", emu->a); fails++; }

    /* plasma ROM: deterministic VRAM checksum per frame */
    uint32_t *img = (uint32_t *)malloc(224u * 256u * sizeof(uint32_t));
    emu_frame(img, 224, 256, emu, 0);
    uint8_t vram0[7168];
    int nz = 0;
    for (int i = 0; i < 7168; i++) { vram0[i] = emu->mem[0x2400 + i]; if (vram0[i]) nz++; }
    emu_frame(img, 224, 256, emu, 1);
    int changed = 0;
    for (int i = 0; i < 7168; i++) if (emu->mem[0x2400 + i] != vram0[i]) changed++;
    if (changed > 6000 && nz > 6000)
        printf("PASS 8080 plasma VRAM frame1 changed %d/7168 bytes, nonzero=%d\n", changed, nz);
    else { printf("FAIL 8080 plasma changed=%d nz=%d\n", changed, nz); fails++; }
    free(img);

    /* sequencer */
    SeqTrack tracks[SEQ_TRACKS];
    for (int t = 0; t < SEQ_TRACKS; t++) tracks[t] = seq_make_track(t);
    int16_t *pcm = (int16_t *)malloc((size_t)SEQ_STEPS * SEQ_STEP_SAMPLES * sizeof(int16_t));
    seq_render_bar(tracks, pcm, 0, NULL);
    int total = SEQ_STEPS * SEQ_STEP_SAMPLES;
    int peak = 0; double sumsq = 0; uint32_t h1 = 2166136261u;
    for (int i = 0; i < total; i++) {
        int v = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (v > peak) peak = v;
        sumsq += (double)pcm[i] * (double)pcm[i];
        h1 ^= (uint32_t)(uint16_t)pcm[i]; h1 *= 16777619u;
    }
    double rms = sqrt(sumsq / (double)total);
    int16_t *pcm2 = (int16_t *)malloc((size_t)total * sizeof(int16_t));
    seq_render_bar(tracks, pcm2, 0, NULL);
    int same = memcmp(pcm, pcm2, (size_t)total * sizeof(int16_t)) == 0;
    if (peak > 4000 && rms > 500.0 && same) printf("PASS sequencer peak=%d rms=%.1f deterministic=1 hash=%08x\n", peak, rms, h1);
    else { printf("FAIL sequencer peak=%d rms=%.1f same=%d\n", peak, rms, same); fails++; }
    free(pcm); free(pcm2);

    /* mandelbrot */
    int mw = 160, mh = 120;
    uint32_t *m1 = (uint32_t *)malloc((size_t)mw * mh * sizeof(uint32_t));
    uint32_t *m2 = (uint32_t *)malloc((size_t)mw * mh * sizeof(uint32_t));
    int escaped = mandelbrot_render(m1, mw, mh, -0.5, 0.0, 1.0, 128);
    mandelbrot_render(m2, mw, mh, -0.5, 0.0, 1.0, 128);
    int det = buf_hash_u32(m1, mw * mh) == buf_hash_u32(m2, mw * mh);
    uint32_t center = m1[(size_t)(mh / 2) * (size_t)mw + (size_t)(mw / 2)];
    uint32_t corner = m1[0];
    if (escaped > mw * mh / 5 && escaped < mw * mh * 9 / 10 && center == 0 && corner != 0 && det)
        printf("PASS mandelbrot escaped=%d/%d center_set=1 corner=%06x deterministic=1\n", escaped, mw * mh, corner);
    else { printf("FAIL mandelbrot escaped=%d center=%06x corner=%06x det=%d\n", escaped, center, corner, det); fails++; }
    int esc2 = mandelbrot_render(m1, mw, mh, -0.743643887037151, 0.13182590420533, 64.0, 128);
    if (esc2 > 0) printf("PASS mandelbrot zoom escaped=%d\n", esc2);
    else { printf("FAIL mandelbrot zoom\n"); fails++; }
    free(m1); free(m2);

    free(emu);
    printf("SELFTEST %s (%d failures)\n", fails ? "FAILED" : "PASSED", fails);
    return fails ? 1 : 0;
}

/* --- raylib windowed mode: three live panels --------------------------- */

#define P_W 1360
#define P_H 660

/* RAII pixel buffers for the two demo panels. */
class PixBuf {
    uint32_t *px;
    int n;
    PixBuf(int count) {
        this->n = count;
        this->px = (uint32_t *)calloc((size_t)count, sizeof(uint32_t));
    }
    void drop(void) {
        if (this->px != NULL) { free(this->px); this->px = NULL; }
    }
};

class RgbaBuf {
    unsigned char *bytes;
    int n;
    RgbaBuf(int count) {
        this->n = count;
        this->bytes = (unsigned char *)calloc((size_t)count, 4u);
    }
    void drop(void) {
        if (this->bytes != NULL) { free(this->bytes); this->bytes = NULL; }
    }
};

static int run_window(int frames, int demo_mask) {
    RlWindow win = RlWindow(P_W, P_H, "raylib-cplus - bindings + 8080 / sequencer / mandelbrot");
    if (!win.valid()) { fprintf(stderr, "raylib-cplus: cannot open raylib window\n"); return 1; }
    SetWindowPosition(40, 50);
    RlAudio audio = RlAudio();

    /* panel 1: 8080 VRAM (224x256) scaled 2x */
    const int ew = 224, eh = 256;
    PixBuf eimgBuf = PixBuf(ew * eh);
    uint32_t *eimg = eimgBuf.px;
    RgbaBuf ergbaBuf = RgbaBuf(ew * eh);
    unsigned char *ergba = ergbaBuf.bytes;
    Image eim = { 0 };
    eim.width = ew; eim.height = eh; eim.mipmaps = 1; eim.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    I8080 emu;
    memset(&emu, 0, sizeof(emu));
    emu_frame(eimg, ew, eh, &emu, 0);
    u32_to_rgba(eimg, ergba, ew * eh);
    eim.data = ergba;
    RlTexture etex = RlTexture(eim);
    Texture2D etex_use = etex.tex;

    /* panel 2: sequencer grid */
    SeqTrack tracks[SEQ_TRACKS];
    for (int t = 0; t < SEQ_TRACKS; t++) tracks[t] = seq_make_track(t);

    /* panel 3: mandelbrot (320x240) */
    const int mw = 320, mh = 240;
    PixBuf mimgBuf = PixBuf(mw * mh);
    uint32_t *mimg = mimgBuf.px;
    RgbaBuf mrgbaBuf = RgbaBuf(mw * mh);
    unsigned char *mrgba = mrgbaBuf.bytes;
    Image mim = { 0 };
    mim.width = mw; mim.height = mh; mim.mipmaps = 1; mim.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    mandelbrot_render(mimg, mw, mh, -0.743643887037151, 0.13182590420533, 1.0, 96);
    u32_to_rgba(mimg, mrgba, mw * mh);
    mim.data = mrgba;
    RlTexture mtex = RlTexture(mim);
    Texture2D mtex_use = mtex.tex;

    /* the sequencer renders one bar and plays it through raylib audio */
    const int seq_bar_samples = SEQ_STEPS * SEQ_STEP_SAMPLES;
    int16_t *seq_pcm = (int16_t *)malloc((size_t)seq_bar_samples * sizeof(int16_t));
    int seq_hits[SEQ_TRACKS];
    seq_render_bar(tracks, seq_pcm, 0, seq_hits);
    seq_write_wav("/tmp/raylib_cplus_seq.wav", seq_pcm, seq_bar_samples);
    free(seq_pcm);
    RlSound seq_sound = RlSound("/tmp/raylib_cplus_seq.wav");
    if (audio.valid() && seq_sound.valid()) seq_sound.play();

    int f = 0;
    while (!WindowShouldClose()) {
        if (frames > 0 && f >= frames) break;
        /* emulator panel: one animation frame */
        if (demo_mask & 1) {
            emu_frame(eimg, ew, eh, &emu, f);
            u32_to_rgba(eimg, ergba, ew * eh);
            UpdateTexture(etex_use, ergba);
        }
        /* mandelbrot panel: cycle zoom */
        if (demo_mask & 4) {
            double zoom = 1.0 + 0.35 * (double)(f % 180);
            mandelbrot_render(mimg, mw, mh, -0.743643887037151, 0.13182590420533, zoom, 96);
            u32_to_rgba(mimg, mrgba, mw * mh);
            UpdateTexture(mtex_use, mrgba);
        }
        BeginDrawing();
        ClearBackground(rl_rgb(16, 18, 26));
        DrawText("raylib-cplus  -  zero-cost C+ bindings over raylib C ABI", 20, 14, 22, rl_rgb(230, 236, 246));
        DrawText("Modern C+ classes with drop(): RlWindow / RlTexture / RlRenderTarget / RlAudio / RlModel / RlSound", 20, 42, 14, rl_rgb(120, 140, 170));

        /* panel 1 */
        DrawRectangleLines(18, 74, 2 * ew + 4, 2 * eh + 4, rl_rgb(70, 90, 110));
        DrawTextureEx(etex_use, rl_vec2(20, 76), 0.0f, 2.0f, WHITE);
        DrawText("INTEL 8080", 20, 600, 18, rl_rgb(120, 255, 170));
        DrawText("ROM at 0x0100 -> 1bpp VRAM at 0x2400", 20, 622, 14, rl_rgb(150, 170, 180));

        /* loop the sequencer bar once per displayed pass */
        if (audio.valid() && seq_sound.valid() && f > 0 && (f % (6 * SEQ_STEPS)) == 0) seq_sound.play();
        /* panel 2 */
        DrawText("STEP SEQUENCER  8 tracks x 16 steps", 500, 78, 18, rl_rgb(250, 210, 110));
        int gx = 500, gy = 112, cell = 27;
        int play = (f / 6) % SEQ_STEPS;
        for (int t = 0; t < SEQ_TRACKS; t++) {
            DrawText(tracks[t].name, gx - 1, gy + t * (cell + 4) + 6, 12, rl_rgb(170, 180, 200));
            for (int s = 0; s < SEQ_STEPS; s++) {
                int x0 = gx + 62 + s * cell, y0 = gy + t * (cell + 4);
                Color c = tracks[t].pattern[s] ? rl_rgb(90 + t * 14, 200 - t * 8, 170 + t * 6) : rl_rgb(34, 40, 54);
                DrawRectangle(x0, y0, cell - 3, cell - 3, c);
                if (s == play) DrawRectangleLinesEx(rl_rect((float)x0 - 1, (float)y0 - 1, (float)cell - 1, (float)cell - 1), 2.0f, WHITE);
            }
        }
        DrawText("synth: square / triangle / sine / noise voices -> 44.1 kHz WAV", 500, 112 + 8 * 31 + 14, 14, rl_rgb(150, 170, 180));

        /* panel 3 */
        DrawText("MANDELBROT", 950, 78, 18, rl_rgb(140, 200, 255));
        DrawRectangleLines(948, 108, mw + 4, mh + 4, rl_rgb(70, 90, 110));
        DrawTexture(mtex_use, 950, 110, WHITE);
        DrawText(TextFormat("zoom %.2fx   max_iter 96", 1.0 + 0.35 * (double)(f % 180)), 950, 362, 14, rl_rgb(150, 170, 180));

        DrawText(TextFormat("raylib %s   frame %d", RAYLIB_VERSION, f), P_W - 250, P_H - 26, 14, rl_rgb(110, 130, 150));
        EndDrawing();
        f++;
    }
    /* RAII classes release sound, textures and the window at scope exit */
    return 0;
}

int main(int argc, char **argv) {
    const char *demo = "all";
    CPLUS_NULLABLE const char *out = NULL;
    int headless = 0, self = 0, frames = 0, bars = 4, max_iter = 96;
    double zoom = 1.0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--demo") && i + 1 < argc) demo = argv[++i];
        else if (!strcmp(argv[i], "--headless")) headless = 1;
        else if (!strcmp(argv[i], "--selftest")) self = 1;
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--bars") && i + 1 < argc) bars = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--iter") && i + 1 < argc) max_iter = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--zoom") && i + 1 < argc) zoom = atof(argv[++i]);
    }
    if (self) return selftest();
    if (!strcmp(demo, "8080")) return headless ? run_headless_8080(frames > 0 ? frames : 60, out) : run_window(frames, 1);
    if (!strcmp(demo, "seq")) return headless ? run_headless_seq(bars, out) : run_window(frames, 2);
    if (!strcmp(demo, "mandel")) return headless ? run_headless_mandel(320, 240, max_iter, zoom, out) : run_window(frames, 4);
    return run_window(frames, 7);
}
