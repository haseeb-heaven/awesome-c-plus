/*
 * caudacity — a waveform audio editor and converter in Modern C+.
 *
 *   caudacity <input> [ops...] -o <output>
 *   caudacity info <file>
 *   caudacity gui [file]
 *   caudacity record <seconds> -o <output>
 *   caudacity play <file>
 *   caudacity --selftest
 *   caudacity --bench
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "caudacity.h"
#include "dsp.hp"
#include "formats.hp"
#include "engine.hp"
#include "script.hp"
#include "gui.hp"

static void print_help(FILE *out) {
    fprintf(out,
        "caudacity " CAU_VERSION " — waveform audio editor & converter in Modern C+\n"
        "\n"
        "Usage:\n"
        "  caudacity <input> [ops...] -o <output>   edit a file and export\n"
        "  caudacity convert <input> -o <output> [-f FORMAT] [ops...]\n"
        "  caudacity info <file>                    print format and measurements\n"
        "  caudacity gui [file] [--shot FILE.bmp] [--script \"ops\"] [-f FORMAT]\n"
        "  caudacity play <file> [--from T] [--to T]\n"
        "  caudacity record <seconds> -o <output> [--channels N] [--rate R]\n"
        "  caudacity --selftest                     run built-in unit tests\n"
        "  caudacity --bench [--seconds N]          DSP and codec benchmark\n"
        "  caudacity --help | --version\n"
        "\n"
        "Operations (applied left to right):\n"
        "  --select A B            select a range; value ops target the selection\n"
        "                          when active, otherwise the whole buffer\n"
        "  --trim A B              keep only frames A..B\n"
        "  --cut [A B]             remove a range into the clipboard\n"
        "  --copy [A B]            copy a range to the clipboard\n"
        "  --paste [AT]            insert the clipboard at AT (default: end)\n"
        "  --silence [A B]         zero a range\n"
        "  --fade in|out DUR [A B] linear fade over DUR at the range's start/end\n"
        "  --normalize [PEAK_DB]   scale to PEAK_DB (-1.0 default, 0 = full scale)\n"
        "  --amplify DB            multiply by DB decibels (alias: --gain)\n"
        "  --reverse [A B]         reverse a range\n"
        "  --eq low|mid|high FREQ GAIN_DB [Q]   shelving / peaking biquad EQ\n"
        "  --lowpass FREQ [Q]      low-pass biquad (Q default 0.707)\n"
        "  --highpass FREQ [Q]     high-pass biquad (Q default 0.707)\n"
        "  --channels N            convert to N channels (e.g. stereo <-> mono)\n"
        "  --format FMT            wav16 | wav24 | wav32 | wav32f | aiff16 | aiff24\n"
        "  --export PATH           write the current buffer now\n"
        "  --undo | --redo         step through the edit history\n"
        "\n"
        "Times are seconds (e.g. 0.25) or sample counts with an s suffix (4800s).\n"
        "Reads WAV (PCM 8/16/24/32, float 32/64, extensible), AIFF/AIFC and MP3\n"
        "(through the miniaudio decoder). Writes WAV and AIFF.\n"
        "\n"
        "Examples:\n"
        "  caudacity voice.wav --trim 0.5 4.0 --fade in 0.05 --normalize -1 -o clean.wav\n"
        "  caudacity song.mp3 --select 10 20 --amplify -3 --format wav24 -o cut.wav\n"
        "  caudacity mix.wav --copy 0 1.5 --paste 3 --reverse --export out.wav\n"
        "  caudacity gui demo.wav\n"
    );
}

static void print_gui_help(void) {
    fprintf(stdout,
        "caudacity gui — keys and controls\n"
        "  mouse drag   select a range (click to place the cursor)\n"
        "  wheel / + -  zoom; 0 fits the whole file; I/O zoom in/out\n"
        "  Space        play / stop     R   record / stop recording\n"
        "  Ctrl+Z / Ctrl+Y (or Ctrl+Shift+Z)  undo / redo\n"
        "  Ctrl+X / Ctrl+C / Ctrl+V   cut / copy / paste at selection\n"
        "  Delete       silence selection     T  trim to selection\n"
        "  F / G        fade in / fade out (prompts for seconds)\n"
        "  N            normalize to -1 dBFS  A  amplify (prompts for dB)\n"
        "  B / E        bass / treble EQ (prompts for dB)\n"
        "  = / -        amplify +1 / -1 dB     E (Ctrl+E) export edited copy\n"
        "  Left/Right   nudge cursor          Esc  quit\n"
        "\n"
        "--shot FILE writes a BMP frame; --script \"op; op\" runs commands headlessly.\n"
    );
}

static int file_exists(const char *path) {
    struct stat st;
    return path != NULL && stat(path, &st) == 0;
}

static int ends_with(const char *s, const char *suffix) {
    size_t n, m;
    if (s == NULL || suffix == NULL)
        return 0;
    n = strlen(s);
    m = strlen(suffix);
    return n >= m && strcmp(s + n - m, suffix) == 0;
}

static int infer_format(const char *path) {
    if (ends_with(path, ".aiff") || ends_with(path, ".aif") || ends_with(path, ".aifc"))
        return CAU_FMT_AIFF16;
    return CAU_FMT_WAV16;
}

/* ------------------------------------------------------------------ */
/* info                                                                */
/* ------------------------------------------------------------------ */

static int cmd_info(const char *path) {
    Audio a;
    char info[96];
    char err[256];
    audio_init(&a);
    info[0] = '\0';
    err[0] = '\0';
    if (!audio_load(path, &a, info, sizeof(info), err, sizeof(err))) {
        fprintf(stderr, "caudacity: %s\n", err);
        return 1;
    }
    printf("file: %s\n", path);
    printf("format: %s\n", info);
    printf("channels: %d\n", a.channels);
    printf("sample_rate: %d\n", a.rate);
    printf("frames: %zu\n", a.frames);
    printf("duration: %.6f\n", (double)a.frames / (double)a.rate);
    printf("peak_db: %.2f\n", dsp_peak_db(&a, 0, a.frames));
    printf("rms_db: %.2f\n", dsp_rms_db(&a, 0, a.frames));
    audio_free(&a);
    return 0;
}

/* ------------------------------------------------------------------ */
/* selftest                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    int pass;
    int total;
    int fails;
} TestCount;

static void check(TestCount *tc, int cond, const char *name, CPLUS_NULLABLE const char *detail) {
    tc->total++;
    if (cond) {
        tc->pass++;
        printf("ok   %s\n", name);
    } else {
        tc->fails++;
        printf("FAIL %s%s%s\n", name, detail != NULL ? ": " : "", detail != NULL ? detail : "");
    }
}

static void synth_tone(Audio *a, int channels, int rate, size_t frames, double freq, double amp) {
    for (size_t i = 0; i < frames; i++) {
        double v = amp * sin(2.0 * CAU_PI * freq * (double)i / (double)rate);
        for (int c = 0; c < channels; c++)
            a->data[i * (size_t)channels + (size_t)c] = (float)v;
    }
}

static double measure_rms(const Audio *a, size_t from, size_t to) {
    double sum = 0.0;
    size_t n = 0;
    if (to > a->frames)
        to = a->frames;
    for (size_t i = from; i < to; i++) {
        double v = a->data[i * (size_t)a->channels];
        sum += v * v;
        n++;
    }
    if (n == 0)
        return 0.0;
    return sqrt(sum / (double)n);
}

static int approx(double a, double b, double tol) {
    return fabs(a - b) <= tol;
}

static int run_selftest(void) {
    TestCount tc = {0, 0, 0};
    Audio a;
    Session s;
    char err[256];

    /* 1. buffer basics */
    audio_init(&a);
    check(&tc, audio_set(&a, 1, 48000, 100) && a.frames == 100 && a.data[50] == 0.0f, "buffer-init", NULL);
    check(&tc, dsp_peak(&a, 0, 100) == 0.0, "buffer-zeroed", NULL);
    audio_free(&a);

    /* 2. gain */
    audio_init(&a);
    audio_set(&a, 1, 1000, 8);
    for (int i = 0; i < 8; i++) a.data[i] = 0.5f;
    dsp_gain_db(&a, 0, 8, 6.0);
    check(&tc, approx(a.data[3], 0.99762, 1e-3), "gain-+6dB", NULL);
    for (int i = 0; i < 8; i++) a.data[i] = 0.5f;
    dsp_gain_db(&a, 0, 8, -6.0);
    check(&tc, approx(a.data[3], 0.25059, 1e-3), "gain--6dB", NULL);
    audio_free(&a);

    /* 3. silence */
    audio_init(&a);
    audio_set(&a, 2, 1000, 10);
    for (int i = 0; i < 20; i++) a.data[i] = 0.25f;
    dsp_silence(&a, 0, 5);
    check(&tc, dsp_peak(&a, 0, 5) == 0.0 && approx(a.data[10], 0.25, 1e-7), "silence-range", NULL);
    audio_free(&a);

    /* 4. normalize */
    audio_init(&a);
    audio_set(&a, 1, 48000, 4000);
    synth_tone(&a, 1, 48000, 4000, 440.0, 0.25);
    dsp_normalize(&a, 0, 4000, -6.0, NULL);
    check(&tc, approx(dsp_peak(&a, 0, 4000), 0.501187, 1e-3), "normalize--6dBFS", NULL);
    dsp_silence(&a, 0, 4000);
    check(&tc, dsp_normalize(&a, 0, 4000, -1.0, NULL) && dsp_peak(&a, 0, 4000) == 0.0, "normalize-silent", NULL);
    audio_free(&a);

    /* 5. fade in/out */
    audio_init(&a);
    audio_set(&a, 1, 1000, 100);
    for (int i = 0; i < 100; i++) a.data[i] = 1.0f;
    dsp_fade(&a, 0, 100, 1, 50);
    check(&tc, a.data[0] == 0.0f && approx(a.data[25], 0.5, 0.01) && a.data[50] == 1.0f, "fade-in-linear", NULL);
    for (int i = 0; i < 100; i++) a.data[i] = 1.0f;
    dsp_fade(&a, 0, 100, 0, 50);
    check(&tc, a.data[99] == 0.0f && approx(a.data[50], 0.98, 0.01) && a.data[49] == 1.0f, "fade-out-linear", NULL);
    audio_free(&a);

    /* 6. reverse */
    audio_init(&a);
    audio_set(&a, 2, 1000, 100);
    for (int i = 0; i < 100; i++) {
        a.data[i * 2] = (float)i / 100.0f;
        a.data[i * 2 + 1] = -(float)i / 100.0f;
    }
    dsp_reverse(&a, 0, 100);
    check(&tc, approx(a.data[0], 0.99, 1e-6) && approx(a.data[1], -0.99, 1e-6) && approx(a.data[198], 0.0, 1e-9) && approx(a.data[199], 0.0, 1e-9), "reverse-exact", NULL);
    audio_free(&a);

    /* 7. cut / insert / trim */
    audio_init(&a);
    audio_set(&a, 1, 1000, 100);
    for (int i = 0; i < 100; i++) a.data[i] = (float)i;
    dsp_delete(&a, 20, 30);
    check(&tc, a.frames == 90 && a.data[20] == 30.0f && a.data[89] == 99.0f, "cut-range", NULL);
    {
        float ins[5] = {500, 501, 502, 503, 504};
        int ok = dsp_insert(&a, 10, ins, 5, 1);
        check(&tc, ok && a.frames == 95 && a.data[10] == 500.0f && a.data[15] == 10.0f && a.data[94] == 99.0f, "insert-range", NULL);
    }
    dsp_trim(&a, 10, 20);
    check(&tc, a.frames == 10 && a.data[0] == 500.0f && a.data[4] == 504.0f && a.data[5] == 10.0f, "trim-range", NULL);
    audio_free(&a);

    /* 8. biquad filters */
    audio_init(&a);
    audio_set(&a, 1, 48000, 9600);
    synth_tone(&a, 1, 48000, 9600, 5000.0, 1.0);
    {
        Biquad q;
        double ref = measure_rms(&a, 4800, 9600);
        biquad_lowpass(&q, 48000.0, 400.0, 0.7071);
        dsp_biquad_apply(&a, 0, 9600, &q);
        double out = measure_rms(&a, 4800, 9600);
        check(&tc, out < ref * 0.05, "lowpass-attenuates-5kHz", NULL);
    }
    audio_free(&a);

    audio_init(&a);
    audio_set(&a, 1, 48000, 9600);
    synth_tone(&a, 1, 48000, 9600, 200.0, 1.0);
    {
        Biquad q;
        double ref = measure_rms(&a, 4800, 9600);
        biquad_lowpass(&q, 48000.0, 3000.0, 0.7071);
        dsp_biquad_apply(&a, 0, 9600, &q);
        double out = measure_rms(&a, 4800, 9600);
        check(&tc, out > ref * 0.85, "lowpass-passes-200Hz", NULL);
    }
    audio_free(&a);

    audio_init(&a);
    audio_set(&a, 1, 48000, 9600);
    synth_tone(&a, 1, 48000, 9600, 100.0, 1.0);
    {
        Biquad q;
        double ref = measure_rms(&a, 4800, 9600);
        biquad_highpass(&q, 48000.0, 1000.0, 0.7071);
        dsp_biquad_apply(&a, 0, 9600, &q);
        double out = measure_rms(&a, 4800, 9600);
        check(&tc, out < ref * 0.05, "highpass-attenuates-100Hz", NULL);
    }
    audio_free(&a);

    audio_init(&a);
    audio_set(&a, 1, 48000, 9600);
    synth_tone(&a, 1, 48000, 9600, 5000.0, 1.0);
    {
        Biquad q;
        double ref = measure_rms(&a, 4800, 9600);
        biquad_highpass(&q, 48000.0, 1000.0, 0.7071);
        dsp_biquad_apply(&a, 0, 9600, &q);
        double out = measure_rms(&a, 4800, 9600);
        check(&tc, out > ref * 0.85, "highpass-passes-5kHz", NULL);
    }
    audio_free(&a);

    /* EQ shelves + peak */
    audio_init(&a);
    audio_set(&a, 1, 48000, 19200);
    synth_tone(&a, 1, 48000, 19200, 100.0, 0.5);
    {
        Biquad q;
        double ref = measure_rms(&a, 14400, 19200);
        biquad_lowshelf(&q, 48000.0, 500.0, 6.0);
        dsp_biquad_apply(&a, 0, 19200, &q);
        double out = measure_rms(&a, 14400, 19200);
        check(&tc, approx(out / ref, 1.995, 0.1), "eq-low-shelf-+6dB", NULL);
    }
    audio_free(&a);

    audio_init(&a);
    audio_set(&a, 1, 48000, 19200);
    synth_tone(&a, 1, 48000, 19200, 8000.0, 0.5);
    {
        Biquad q;
        double ref = measure_rms(&a, 14400, 19200);
        biquad_highshelf(&q, 48000.0, 4000.0, -6.0);
        dsp_biquad_apply(&a, 0, 19200, &q);
        double out = measure_rms(&a, 14400, 19200);
        check(&tc, approx(out / ref, 0.501, 0.05), "eq-high-shelf--6dB", NULL);
    }
    audio_free(&a);

    audio_init(&a);
    audio_set(&a, 1, 48000, 19200);
    synth_tone(&a, 1, 48000, 19200, 1000.0, 0.5);
    {
        Biquad q;
        double ref = measure_rms(&a, 14400, 19200);
        biquad_peaking(&q, 48000.0, 1000.0, 1.0, 6.0);
        dsp_biquad_apply(&a, 0, 19200, &q);
        double out = measure_rms(&a, 14400, 19200);
        check(&tc, approx(out / ref, 1.995, 0.08), "eq-peaking-+6dB", NULL);
    }
    audio_free(&a);

    /* 9. channel conversion */
    audio_init(&a);
    audio_set(&a, 2, 1000, 4);
    a.data[0] = 0.2f; a.data[1] = 0.4f;
    a.data[2] = -0.2f; a.data[3] = 0.2f;
    dsp_convert_channels(&a, 1);
    check(&tc, a.channels == 1 && approx(a.data[0], 0.3, 1e-6) && approx(a.data[1], 0.0, 1e-6), "channels-stereo-to-mono", NULL);
    dsp_convert_channels(&a, 2);
    check(&tc, a.channels == 2 && approx(a.data[0], 0.3, 1e-6) && approx(a.data[1], 0.3, 1e-6), "channels-mono-to-stereo", NULL);
    audio_free(&a);

    /* 10. session undo/redo/copy/cut/paste */
    session_init(&s);
    audio_init(&a);
    audio_set(&a, 1, 1000, 10);
    for (int i = 0; i < 10; i++) a.data[i] = (float)i / 10.0f;
    session_set_audio(&s, &a, NULL);
    check(&tc, session_amplify(&s, 0, 10, 6.0), "session-amplify", NULL);
    {
        double loud = s.a.data[5];
        check(&tc, session_undo(&s) && approx(s.a.data[5], 0.5, 1e-6), "session-undo", NULL);
        check(&tc, session_redo(&s) && approx(s.a.data[5], loud, 1e-5), "session-redo", NULL);
    }
    session_undo(&s);
    check(&tc, session_copy(&s, 0, 5) && s.has_clip && s.clip.frames == 5, "session-copy", NULL);
    check(&tc, session_cut(&s, 0, 5) && s.a.frames == 5 && approx(s.a.data[0], 0.5, 1e-6), "session-cut", NULL);
    check(&tc, session_paste(&s, 5) && s.a.frames == 10 && approx(s.a.data[9], 0.4, 1e-6), "session-paste", NULL);
    check(&tc, !session_trim(&s, 5, 50) && !session_copy(&s, 0, 99) && !session_paste(&s, 99), "session-bounds-rejected", NULL);
    session_free(&s);

    /* 11. command language */
    session_init(&s);
    audio_init(&a);
    audio_set(&a, 1, 1000, 200);
    for (int i = 0; i < 200; i++) a.data[i] = 0.5f;
    session_set_audio(&s, &a, NULL);
    check(&tc, script_exec(&s, "select 0s 100s", err, sizeof(err)) != 0 && s.sel_active, "script-select", NULL);
    check(&tc, script_exec(&s, "amplify 6", err, sizeof(err)) != 0 && approx(s.a.data[10], 0.9976, 1e-3) && approx(s.a.data[150], 0.5, 1e-6), "script-selection-scope", NULL);
    check(&tc, script_exec(&s, "undo", err, sizeof(err)) != 0 && approx(s.a.data[10], 0.5, 1e-6), "script-undo", NULL);
    check(&tc, script_exec(&s, "fade in 0.02", err, sizeof(err)) != 0 && approx(s.a.data[0], 0.0, 1e-9), "script-fade", NULL);
    check(&tc, script_exec(&s, "select all", err, sizeof(err)) != 0 && !s.sel_active, "script-select-all", NULL);
    check(&tc, script_exec(&s, "trim 0.05 0.15", err, sizeof(err)) != 0 && s.a.frames == 100, "script-trim", NULL);
    check(&tc, !script_exec(&s, "fade sideways 0.1", err, sizeof(err)), "script-reject-direction", NULL);
    check(&tc, !script_exec(&s, "trim 0.5 0.1", err, sizeof(err)), "script-reject-backwards", NULL);
    check(&tc, !script_exec(&s, "normalize 3", err, sizeof(err)), "script-reject-peak", NULL);
    check(&tc, !script_exec(&s, "channels 0", err, sizeof(err)), "script-reject-channels", NULL);
    check(&tc, !script_exec(&s, "eq mid 0 1", err, sizeof(err)), "script-reject-eqfreq", NULL);
    check(&tc, !script_exec(&s, "paste", err, sizeof(err)), "script-reject-empty-clipboard", NULL);
    check(&tc, !script_exec(&s, "bogus 1", err, sizeof(err)), "script-reject-unknown-op", NULL);
    check(&tc, !script_exec(&s, "select 5 1", err, sizeof(err)), "script-reject-inverted-selection", NULL);
    session_free(&s);

    /* 12. file round trips */
    {
        Audio orig, back;
        char errbuf[256];
        char desc[64];
        char path[256];
        int fmts[6] = {CAU_FMT_WAV16, CAU_FMT_WAV24, CAU_FMT_WAV32, CAU_FMT_WAV32F, CAU_FMT_AIFF16, CAU_FMT_AIFF24};
        const char *names[6] = {"wav16", "wav24", "wav32", "wav32f", "aiff16", "aiff24"};
        audio_init(&orig);
        audio_set(&orig, 2, 44100, 300);
        synth_tone(&orig, 2, 44100, 300, 440.0, 0.5);
        for (int f = 0; f < 6; f++) {
            snprintf(path, sizeof(path), "/tmp/caudacity_selftest_%d_%d.%s", (int)getpid(), f,
                     (f >= 4) ? "aiff" : "wav");
            errbuf[0] = '\0';
            if (!audio_write_file(path, &orig, fmts[f], errbuf, sizeof(errbuf))) {
                check(&tc, 0, "roundtrip-write", errbuf);
                continue;
            }
            audio_init(&back);
            desc[0] = '\0';
            errbuf[0] = '\0';
            if (!audio_load(path, &back, desc, sizeof(desc), errbuf, sizeof(errbuf))) {
                check(&tc, 0, "roundtrip-read", errbuf);
            } else {
                double diff = 0.0;
                for (int i = 0; i < 300 * 2; i++) {
                    double d = fabs((double)back.data[i] - (double)orig.data[i]);
                    if (d > diff) diff = d;
                }
                check(&tc, back.channels == 2 && back.rate == 44100 && back.frames == 300 && diff < 0.001, names[f], desc);
            }
            audio_free(&back);
            remove(path);
        }
        audio_free(&orig);
    }

    /* 13. synthetic parser inputs (8-bit WAV, extensible WAV, AIFC sowt) */
    {
        unsigned char w8[48];
        Audio out;
        char desc[64];
        memset(w8, 0, sizeof(w8));
        memcpy(w8, "RIFF", 4);
        w8[4] = 40;
        memcpy(w8 + 8, "WAVEfmt ", 8);
        w8[16] = 16;
        w8[20] = 1; /* PCM */
        w8[22] = 1; /* mono */
        w8[24] = 0x44; w8[25] = 0xAC; /* 44100 */
        w8[28] = 0x88; w8[29] = 0x58; w8[30] = 1;
        w8[32] = 1; w8[34] = 8;
        memcpy(w8 + 36, "data", 4);
        w8[40] = 4;
        w8[44] = 0; w8[45] = 128; w8[46] = 255; w8[47] = 64;
        audio_init(&out);
        desc[0] = '\0';
        err[0] = '\0';
        if (audio_parse_wav(w8, sizeof(w8), &out, desc, sizeof(desc), err, sizeof(err))) {
            check(&tc, out.frames == 4 && approx(out.data[0], -1.0, 1e-6) && approx(out.data[1], 0.0, 1e-6) &&
                      approx(out.data[2], 127.0 / 128.0, 1e-6) && approx(out.data[3], -0.5, 1e-6), "wav-8bit-parse", desc);
        } else {
            check(&tc, 0, "wav-8bit-parse", err);
        }
        audio_free(&out);
    }
    {
        unsigned char w[72];
        Audio out;
        char desc[64];
        memset(w, 0, sizeof(w));
        memcpy(w, "RIFF", 4);
        cau_wr_u32le(w + 4, 64);
        memcpy(w + 8, "WAVEfmt ", 8);
        cau_wr_u32le(w + 16, 40);
        cau_wr_u16le(w + 20, 0xFFFE);
        cau_wr_u16le(w + 22, 1);
        cau_wr_u32le(w + 24, 44100);
        cau_wr_u32le(w + 28, 88200);
        cau_wr_u16le(w + 32, 2);
        cau_wr_u16le(w + 34, 16);
        cau_wr_u16le(w + 36, 22);
        cau_wr_u16le(w + 38, 16);
        cau_wr_u32le(w + 40, 4);
        cau_wr_u16le(w + 44, 1);
        memcpy(w + 60, "data", 4);
        cau_wr_u32le(w + 64, 4);
        cau_wr_u16le(w + 68, 0x4000);
        cau_wr_u16le(w + 70, 0xC000);
        audio_init(&out);
        err[0] = '\0';
        if (audio_parse_wav(w, sizeof(w), &out, desc, sizeof(desc), err, sizeof(err)))
            check(&tc, out.frames == 2 && approx(out.data[0], 0.5, 1e-4) && approx(out.data[1], -0.5, 1e-4), "wav-extensible-parse", desc);
        else
            check(&tc, 0, "wav-extensible-parse", err);
        audio_free(&out);
    }
    {
        /* AIFC with 'sowt' (little-endian) 16-bit, 22050 Hz, 2 frames */
        unsigned char z[62];
        Audio out;
        char desc[64];
        memset(z, 0, sizeof(z));
        memcpy(z, "FORM", 4);
        cau_wr_u32be(z + 4, 50);
        memcpy(z + 8, "AIFC", 4);
        memcpy(z + 12, "COMM", 4);
        cau_wr_u32be(z + 16, 22);
        cau_wr_u16be(z + 20, 1);
        cau_wr_u32be(z + 22, 2);
        cau_wr_u16be(z + 26, 16);
        z[28] = 0x40; z[29] = 0x0D; z[30] = 0xAC; z[31] = 0x44;
        memcpy(z + 38, "sowt", 4);
        memcpy(z + 42, "SSND", 4);
        cau_wr_u32be(z + 46, 12);
        cau_wr_u32be(z + 50, 0);
        cau_wr_u32be(z + 54, 0);
        cau_wr_u16le(z + 58, 0x4000);
        cau_wr_u16le(z + 60, 0xC000);
        audio_init(&out);
        err[0] = '\0';
        if (audio_parse_aiff(z, sizeof(z), &out, desc, sizeof(desc), err, sizeof(err)))
            check(&tc, out.channels == 1 && out.rate == 22050 && out.frames == 2 && approx(out.data[0], 0.5, 1e-4) && approx(out.data[1], -0.5, 1e-4), "aifc-sowt-parse", desc);
        else
            check(&tc, 0, "aifc-sowt-parse", err);
        audio_free(&out);
    }
    {
        /* negative parser inputs */
        unsigned char bad[64];
        Audio out;
        char desc[64];
        int r1, r2, r3, r4;
        memset(bad, 0, sizeof(bad));
        memcpy(bad, "RIFX", 4);
        r1 = audio_parse_wav(bad, 64, &out, desc, sizeof(desc), err, sizeof(err));
        memcpy(bad, "RIFF", 4);
        memcpy(bad + 8, "WAVEfmt ", 8);
        bad[16] = 16;
        bad[20] = 2; /* ADPCM (unsupported) */
        bad[22] = 1;
        bad[24] = 0x44; bad[25] = 0xAC;
        bad[32] = 1; bad[34] = 16;
        memcpy(bad + 36, "data", 4);
        r2 = audio_parse_wav(bad, 64, &out, desc, sizeof(desc), err, sizeof(err));
        memcpy(bad, "FORM", 4);
        memcpy(bad + 8, "AIFF", 4);
        memset(bad + 12, 0, 52);
        r3 = audio_parse_aiff(bad, 64, &out, desc, sizeof(desc), err, sizeof(err));
        r4 = audio_parse_wav(bad, 10, &out, desc, sizeof(desc), err, sizeof(err));
        check(&tc, !r1 && !r2 && !r3 && !r4, "negative-parsers", NULL);
    }

    printf("SELFTEST %s %d/%d\n", tc.fails == 0 ? "PASS" : "FAIL", tc.pass, tc.total);
    return tc.fails == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* benchmark                                                           */
/* ------------------------------------------------------------------ */

static double bench_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void bench_row(const char *name, size_t frames, int rate, double secs, double bytes_per_frame) {
    double xrt = ((double)frames / (double)rate) / (secs > 1e-12 ? secs : 1e-12);
    double mbps = (double)frames * bytes_per_frame / (secs > 1e-12 ? secs : 1e-12) / (1024.0 * 1024.0);
    printf("%-20s %8.2f ms  %8.1f xRT  %8.1f MB/s\n", name, secs * 1000.0, xrt, mbps);
}

static int run_bench(double seconds) {
    size_t frames = (size_t)(seconds * 44100.0 + 0.5);
    Audio src, work, mono;
    Biquad q;
    char err[256];
    double t0, t;
    size_t i;
    int c;
    uint32_t rng = 0x1234567u;
    if (seconds < 1.0)
        seconds = 1.0;
    if (seconds > 600.0)
        seconds = 600.0;
    frames = (size_t)(seconds * 44100.0 + 0.5);
    audio_init(&src);
    audio_init(&work);
    audio_init(&mono);
    audio_set(&src, 2, 44100, frames);
    for (i = 0; i < frames; i++) {
        double s1 = sin(2.0 * CAU_PI * 440.0 * (double)i / 44100.0);
        double s2 = sin(2.0 * CAU_PI * 660.0 * (double)i / 44100.0);
        rng = rng * 1664525u + 1013904223u;
        double nz = ((double)(int)(rng >> 8) / 8388608.0 - 1.0) * 0.05;
        src.data[i * 2] = (float)(0.6 * s1 + nz);
        src.data[i * 2 + 1] = (float)(0.6 * s2 - nz);
    }
    printf("caudacity bench: %zu frames, 2 ch, 44100 Hz (%.1f s)\n", frames, seconds);
    printf("%-20s %11s  %11s  %10s\n", "operation", "time", "throughput", "bandwidth");
    printf("frames=%zu channels=2 rate=44100\n", frames);

    audio_clone(&work, &src);
    t0 = bench_now();
    dsp_gain_db(&work, 0, frames, 3.0);
    t = bench_now() - t0;
    bench_row("gain +3 dB", frames, 44100, t, 8.0);
    audio_free(&work);

    audio_clone(&work, &src);
    t0 = bench_now();
    dsp_normalize(&work, 0, frames, -1.0, NULL);
    t = bench_now() - t0;
    bench_row("normalize -1 dB", frames, 44100, t, 8.0);
    audio_free(&work);

    audio_clone(&work, &src);
    t0 = bench_now();
    dsp_reverse(&work, 0, frames);
    t = bench_now() - t0;
    bench_row("reverse", frames, 44100, t, 8.0);
    audio_free(&work);

    audio_clone(&work, &src);
    t0 = bench_now();
    dsp_fade(&work, 0, frames, 1, frames / 10);
    t = bench_now() - t0;
    bench_row("fade in 10%", frames, 44100, t, 8.0);
    audio_free(&work);

    audio_clone(&work, &src);
    biquad_peaking(&q, 44100.0, 1000.0, 1.0, 3.0);
    t0 = bench_now();
    dsp_biquad_apply(&work, 0, frames, &q);
    t = bench_now() - t0;
    bench_row("eq peaking +3 dB", frames, 44100, t, 8.0);
    audio_free(&work);

    audio_clone(&work, &src);
    biquad_lowpass(&q, 44100.0, 4000.0, 0.7071);
    t0 = bench_now();
    dsp_biquad_apply(&work, 0, frames, &q);
    t = bench_now() - t0;
    bench_row("lowpass 4 kHz", frames, 44100, t, 8.0);
    audio_free(&work);

    audio_clone(&mono, &src);
    t0 = bench_now();
    dsp_convert_channels(&mono, 1);
    t = bench_now() - t0;
    bench_row("stereo->mono", frames, 44100, t, 8.0);
    audio_free(&mono);

    /* codecs */
    {
        char path[256];
        snprintf(path, sizeof(path), "/tmp/caudacity_bench_%d.wav", (int)getpid());
        err[0] = '\0';
        t0 = bench_now();
        if (!audio_write_wav(path, &src, CAU_FMT_WAV16, err, sizeof(err))) {
            fprintf(stderr, "bench: write failed: %s\n", err);
            return 1;
        }
        t = bench_now() - t0;
        bench_row("wav16 encode", frames, 44100, t, 8.0);

        {
            size_t len = 0;
            unsigned char *buf16 = cau_read_file(path, &len, err, sizeof(err));
            char desc[64];
            Audio back;
            audio_init(&back);
            t0 = bench_now();
            if (buf16 == NULL || !audio_parse_wav(buf16, len, &back, desc, sizeof(desc), err, sizeof(err))) {
                fprintf(stderr, "bench: read failed: %s\n", err);
                return 1;
            }
            t = bench_now() - t0;
            bench_row("wav16 decode", frames, 44100, t, 8.0);
            audio_free(&back);
            free(buf16);
        }

        t0 = bench_now();
        if (!audio_write_wav(path, &src, CAU_FMT_WAV32F, err, sizeof(err))) {
            fprintf(stderr, "bench: write failed: %s\n", err);
            return 1;
        }
        t = bench_now() - t0;
        bench_row("wav32f encode", frames, 44100, t, 8.0);
        {
            size_t len = 0;
            unsigned char *buf32 = cau_read_file(path, &len, err, sizeof(err));
            char desc[64];
            Audio back;
            audio_init(&back);
            t0 = bench_now();
            if (buf32 == NULL || !audio_parse_wav(buf32, len, &back, desc, sizeof(desc), err, sizeof(err))) {
                fprintf(stderr, "bench: read failed: %s\n", err);
                return 1;
            }
            t = bench_now() - t0;
            bench_row("wav32f decode", frames, 44100, t, 8.0);
            audio_free(&back);
            free(buf32);
        }
        remove(path);
    }
    printf("bench_done frames=%zu\n", frames);
    audio_free(&src);
    (void)c;
    return 0;
}

/* ------------------------------------------------------------------ */
/* CLI commands                                                        */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *input;
    const char *output;
    int fmt;
    int fmt_set;
} EditOpts;

static int is_option_start(const char *tok) {
    if (tok == NULL)
        return 0;
    if (strcmp(tok, "-o") == 0 || strcmp(tok, "--output") == 0 || strcmp(tok, "-f") == 0 || strcmp(tok, "--format") == 0)
        return 1;
    if (tok[0] == '-' && tok[1] == '-' && script_is_op(tok + 2))
        return 1;
    return 0;
}

/* Apply the argv slice from `index` as an edit chain. Returns 0 on success. */
static int run_edit_chain(const char *input, int argc, char **argv, int index) {
    Session s;
    Audio a;
    char info[96];
    char err[256];
    int rc = 0;
    int have_output = 0;
    int fmt_explicit = 0;
    int i;
    const char * CPLUS_NULLABLE out_path = NULL;
    session_init(&s);
    audio_init(&a);
    info[0] = '\0';
    err[0] = '\0';
    if (!audio_load(input, &a, info, sizeof(info), err, sizeof(err))) {
        fprintf(stderr, "caudacity: %s\n", err);
        session_free(&s);
        return 1;
    }
    session_set_audio(&s, &a, input);
    i = index;
    while (i < argc) {
        if (strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--output") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "caudacity: %s needs a path\n", argv[i]);
                rc = 2;
                break;
            }
            out_path = argv[i + 1];
            i += 2;
            continue;
        }
        if (strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--format") == 0) {
            int fmt = 0;
            if (i + 1 >= argc || !format_parse(argv[i + 1], &fmt)) {
                fprintf(stderr, "caudacity: invalid format (use wav16, wav24, wav32, wav32f, aiff16, aiff24)\n");
                rc = 2;
                break;
            }
            s.export_fmt = fmt;
            fmt_explicit = 1;
            i += 2;
            continue;
        }
        if (!is_option_start(argv[i])) {
            if (argv[i][0] == '-' && argv[i][1] == '-')
                fprintf(stderr, "caudacity: unknown operation '%.60s'\n", argv[i]);
            else
                fprintf(stderr, "caudacity: unexpected argument '%.60s' (operations start with --)\n", argv[i]);
            rc = 2;
            break;
        }
        {
            int j = i + 1;
            char *cmd[24];
            int n = 0;
            while (j < argc && !is_option_start(argv[j]) && n < 23)
                j++;
            cmd[n++] = argv[i];
            for (int k = i + 1; k < j && n < 23; k++)
                cmd[n++] = argv[k];
            if (!script_exec_argv(&s, n, cmd, err, sizeof(err))) {
                fprintf(stderr, "caudacity: %s\n", err);
                rc = 2;
                break;
            }
            if (strcmp(argv[i], "--export") == 0)
                have_output = 1;
            i = j;
        }
    }
    if (rc == 0 && out_path != NULL) {
        int ok;
        err[0] = '\0';
        if (fmt_explicit)
            ok = audio_write_file(out_path, &s.a, s.export_fmt, err, sizeof(err));
        else
            ok = script_export(&s, out_path, err, sizeof(err));
        if (!ok) {
            fprintf(stderr, "caudacity: %s\n", err);
            rc = 1;
        } else {
            have_output = 1;
        }
    }
    if (rc == 0 && !have_output) {
        fprintf(stderr, "caudacity: no output path given (use -o FILE or --export FILE)\n");
        rc = 2;
    }
    session_free(&s);
    return rc;
}

static int cmd_record(int argc, char **argv) {
    CauEngine eng;
    Audio rec;
    char err[256];
    double secs = 0.0;
    const char * CPLUS_NULLABLE out = NULL;
    int channels = 1;
    int rate = 44100;
    int fmt = CAU_FMT_WAV16;
    char * CPLUS_NULLABLE end = NULL;
    if (argc < 3) {
        fprintf(stderr, "caudacity: usage: record <seconds> -o <output> [--channels N] [--rate R]\n");
        return 2;
    }
    secs = strtod(argv[2], &end);
    if (end == argv[2] || end[0] != '\0' || secs <= 0.0) {
        fprintf(stderr, "caudacity: invalid duration '%.40s'\n", argv[2]);
        return 2;
    }
    for (int i = 3; i < argc; i++) {
        if ((strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--output") == 0) && i + 1 < argc)
            out = argv[++i];
        else if (strcmp(argv[i], "--channels") == 0 && i + 1 < argc)
            channels = atoi(argv[++i]);
        else if (strcmp(argv[i], "--rate") == 0 && i + 1 < argc)
            rate = atoi(argv[++i]);
        else if ((strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--format") == 0) && i + 1 < argc) {
            if (!format_parse(argv[++i], &fmt)) {
                fprintf(stderr, "caudacity: invalid format\n");
                return 2;
            }
        } else {
            fprintf(stderr, "caudacity: unknown record option '%.40s'\n", argv[i]);
            return 2;
        }
    }
    if (out == NULL) {
        fprintf(stderr, "caudacity: record needs -o FILE\n");
        return 2;
    }
    if (channels < 1 || channels > CAU_MAX_CHANNELS || rate < 1000 || rate > 192000) {
        fprintf(stderr, "caudacity: invalid channels/rate\n");
        return 2;
    }
    engine_init(&eng);
    audio_init(&rec);
    err[0] = '\0';
    if (!engine_record_blocking(&eng, secs, channels, rate, &rec, err, sizeof(err))) {
        fprintf(stderr, "caudacity: %s\n", err);
        engine_shutdown(&eng);
        audio_free(&rec);
        return 1;
    }
    if (!audio_write_file(out, &rec, fmt, err, sizeof(err))) {
        fprintf(stderr, "caudacity: %s\n", err);
        engine_shutdown(&eng);
        audio_free(&rec);
        return 1;
    }
    printf("recorded %zu frames (%d ch, %d Hz) via %s -> %s\n", rec.frames, channels, rate, engine_backend(&eng), out);
    engine_shutdown(&eng);
    audio_free(&rec);
    return 0;
}

static int cmd_play(int argc, char **argv) {
    CauEngine eng;
    Audio a;
    char info[96];
    char err[256];
    size_t from = 0;
    size_t to = 0;
    if (argc < 3) {
        fprintf(stderr, "caudacity: usage: play <file> [--from T] [--to T]\n");
        return 2;
    }
    audio_init(&a);
    info[0] = '\0';
    err[0] = '\0';
    if (!audio_load(argv[2], &a, info, sizeof(info), err, sizeof(err))) {
        fprintf(stderr, "caudacity: %s\n", err);
        return 1;
    }
    to = a.frames;
    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--from") == 0 && i + 1 < argc) {
            if (!script_parse_time(argv[++i], a.rate, &from, err, sizeof(err))) {
                fprintf(stderr, "caudacity: %s\n", err);
                audio_free(&a);
                return 2;
            }
        } else if (strcmp(argv[i], "--to") == 0 && i + 1 < argc) {
            if (!script_parse_time(argv[++i], a.rate, &to, err, sizeof(err))) {
                fprintf(stderr, "caudacity: %s\n", err);
                audio_free(&a);
                return 2;
            }
        } else {
            fprintf(stderr, "caudacity: unknown play option '%.40s'\n", argv[i]);
            audio_free(&a);
            return 2;
        }
    }
    if (from >= to || to > a.frames) {
        fprintf(stderr, "caudacity: playback range is empty or outside the file\n");
        audio_free(&a);
        return 2;
    }
    engine_init(&eng);
    err[0] = '\0';
    if (!engine_play_blocking(&eng, &a, from, to, err, sizeof(err))) {
        fprintf(stderr, "caudacity: %s\n", err);
        engine_shutdown(&eng);
        audio_free(&a);
        return 1;
    }
    printf("played %zu frames via %s\n", to - from, engine_backend(&eng));
    engine_shutdown(&eng);
    audio_free(&a);
    return 0;
}

static int cmd_gui(int argc, char **argv) {
    const char * CPLUS_NULLABLE file = NULL;
    const char * CPLUS_NULLABLE script = NULL;
    const char * CPLUS_NULLABLE shot = NULL;
    int fmt = CAU_FMT_WAV16;
    char err[512];
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--shot") == 0 && i + 1 < argc)
            shot = argv[++i];
        else if (strcmp(argv[i], "--script") == 0 && i + 1 < argc)
            script = argv[++i];
        else if ((strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--format") == 0) && i + 1 < argc) {
            if (!format_parse(argv[++i], &fmt)) {
                fprintf(stderr, "caudacity: invalid format\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_gui_help();
            return 0;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "caudacity: unknown gui option '%.40s'\n", argv[i]);
            return 2;
        } else if (file == NULL) {
            file = argv[i];
        } else {
            fprintf(stderr, "caudacity: unexpected argument '%.40s'\n", argv[i]);
            return 2;
        }
    }
    err[0] = '\0';
    if (!gui_run(file, script, shot, fmt, err, sizeof(err))) {
        fprintf(stderr, "caudacity: %s\n", err[0] ? err : "gui failed");
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_help(stderr);
        return 2;
    }
    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "help") == 0) {
        print_help(stdout);
        return 0;
    }
    if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-V") == 0) {
        printf("caudacity %s (C+ %s)\n", CAU_VERSION, "0.3.3-alpha");
        return 0;
    }
    if (strcmp(argv[1], "--selftest") == 0)
        return run_selftest();
    if (strcmp(argv[1], "--bench") == 0) {
        double secs = 30.0;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc)
                secs = atof(argv[++i]);
            else {
                fprintf(stderr, "caudacity: unknown bench option '%.40s'\n", argv[i]);
                return 2;
            }
        }
        return run_bench(secs);
    }
    if (strcmp(argv[1], "info") == 0) {
        if (argc != 3) {
            fprintf(stderr, "caudacity: usage: info <file>\n");
            return 2;
        }
        return cmd_info(argv[2]);
    }
    if (strcmp(argv[1], "gui") == 0)
        return cmd_gui(argc, argv);
    if (strcmp(argv[1], "record") == 0)
        return cmd_record(argc, argv);
    if (strcmp(argv[1], "play") == 0)
        return cmd_play(argc, argv);
    if (strcmp(argv[1], "convert") == 0 || strcmp(argv[1], "edit") == 0 || strcmp(argv[1], "process") == 0) {
        if (argc < 4) {
            fprintf(stderr, "caudacity: usage: %s <input> [ops...] -o <output>\n", argv[1]);
            return 2;
        }
        return run_edit_chain(argv[2], argc, argv, 3);
    }
    if (argv[1][0] == '-') {
        fprintf(stderr, "caudacity: unknown option '%.40s' (try --help)\n", argv[1]);
        return 2;
    }
    if (!file_exists(argv[1])) {
        fprintf(stderr, "caudacity: cannot open '%.200s': no such file\n", argv[1]);
        return 1;
    }
    return run_edit_chain(argv[1], argc, argv, 2);
}
