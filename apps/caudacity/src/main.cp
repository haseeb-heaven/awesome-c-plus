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
#include <cplus/cplus.h>
#include <cplus/vector.h>
#include <cplus/string.h>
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

/* ------------------------------------------------------------------ */
/* selftest                                                            */
/* ------------------------------------------------------------------ */

class SelfTest {
    int pass;
    int total;
    int fails;

    SelfTest() {
        this->pass = 0;
        this->total = 0;
        this->fails = 0;
    }

    void check(int cond, const char *name, CPLUS_NULLABLE const char *detail) {
        this->total++;
        if (cond) {
            this->pass++;
            printf("ok   %s\n", name);
        } else {
            this->fails++;
            printf("FAIL %s%s%s\n", name, detail != NULL ? ": " : "", detail != NULL ? detail : "");
        }
    }

    int approx(double a, double b, double tol) {
        return fabs(a - b) <= tol;
    }

    void synth_tone(Audio *a, int channels, int rate, size_t frames, double freq, double amp) {
        for (size_t i = 0; i < frames; i++) {
            double v = amp * sin(2.0 * CAU_PI * freq * (double)i / (double)rate);
            for (int c = 0; c < channels; c++)
                a->put_sample(i * (size_t)channels + (size_t)c, (float)v);
        }
    }

    double measure_rms(Audio *a, size_t from, size_t to) {
        double sum = 0.0;
        size_t n = 0;
        if (to > a->frames)
            to = a->frames;
        for (size_t i = from; i < to; i++) {
            double v = a->sample(i * (size_t)a->channels);
            sum += v * v;
            n++;
        }
        if (n == 0)
            return 0.0;
        return sqrt(sum / (double)n);
    }

    int run(void) {
        Audio a = Audio();
        Audio *stap = &a;
        Audio ins = Audio();
        Audio *stip = &ins;
        Audio orig = Audio();
        Audio *storigp = &orig;
        Audio back = Audio();
        Audio *stbp = &back;
        Audio out = Audio();
        Audio *stoutp = &out;
        Biquad q = Biquad();
        Biquad *stqp = &q;
        Session s = Session();
        Session *stsesp = &s;
        char err[256];

        /* 1. buffer basics */
        stap->clear();
        this->check(stap->set(1, 48000, 100) && stap->frames == 100 && stap->sample(50) == 0.0f, "buffer-init", NULL);
        this->check(stap->peak(0, 100) == 0.0, "buffer-zeroed", NULL);
        stap->clear();

        /* 2. gain */
        stap->clear();
        stap->set(1, 1000, 8);
        for (int i = 0; i < 8; i++) stap->put_sample(i, 0.5f);
        stap->gain_db(0, 8, 6.0);
        this->check(this->approx(stap->sample(3), 0.99762, 1e-3), "gain-+6dB", NULL);
        for (int i = 0; i < 8; i++) stap->put_sample(i, 0.5f);
        stap->gain_db(0, 8, -6.0);
        this->check(this->approx(stap->sample(3), 0.25059, 1e-3), "gain--6dB", NULL);
        stap->clear();

        /* 3. silence */
        stap->clear();
        stap->set(2, 1000, 10);
        for (int i = 0; i < 20; i++) stap->put_sample(i, 0.25f);
        stap->silence(0, 5);
        this->check(stap->peak(0, 5) == 0.0 && this->approx(stap->sample(10), 0.25, 1e-7), "silence-range", NULL);
        stap->clear();

        /* 4. normalize */
        stap->clear();
        stap->set(1, 48000, 4000);
        this->synth_tone(stap, 1, 48000, 4000, 440.0, 0.25);
        stap->normalize(0, 4000, -6.0, NULL);
        this->check(this->approx(stap->peak(0, 4000), 0.501187, 1e-3), "normalize--6dBFS", NULL);
        stap->silence(0, 4000);
        this->check(stap->normalize(0, 4000, -1.0, NULL) && stap->peak(0, 4000) == 0.0, "normalize-silent", NULL);
        stap->clear();

        /* 5. fade in/out */
        stap->clear();
        stap->set(1, 1000, 100);
        for (int i = 0; i < 100; i++) stap->put_sample(i, 1.0f);
        stap->fade(0, 100, 1, 50);
        this->check(stap->sample(0) == 0.0f && this->approx(stap->sample(25), 0.5, 0.01) && stap->sample(50) == 1.0f, "fade-in-linear", NULL);
        for (int i = 0; i < 100; i++) stap->put_sample(i, 1.0f);
        stap->fade(0, 100, 0, 50);
        this->check(stap->sample(99) == 0.0f && this->approx(stap->sample(50), 0.98, 0.01) && stap->sample(49) == 1.0f, "fade-out-linear", NULL);
        stap->clear();

        /* 6. reverse */
        stap->clear();
        stap->set(2, 1000, 100);
        for (int i = 0; i < 100; i++) {
            stap->put_sample(i * 2, (float)i / 100.0f);
            stap->put_sample(i * 2 + 1, -(float)i / 100.0f);
        }
        stap->reverse(0, 100);
        this->check(this->approx(stap->sample(0), 0.99, 1e-6) && this->approx(stap->sample(1), -0.99, 1e-6) && this->approx(stap->sample(198), 0.0, 1e-9) && this->approx(stap->sample(199), 0.0, 1e-9), "reverse-exact", NULL);
        stap->clear();

        /* 7. cut / insert / trim */
        stap->clear();
        stap->set(1, 1000, 100);
        for (int i = 0; i < 100; i++) stap->put_sample(i, (float)i);
        stap->erase_range(20, 30);
        this->check(stap->frames == 90 && stap->sample(20) == 30.0f && stap->sample(89) == 99.0f, "cut-range", NULL);
        {
            int ok;
            stip->set(1, 1000, 5);
            stip->put_sample(0, 500.0f);
            stip->put_sample(1, 501.0f);
            stip->put_sample(2, 502.0f);
            stip->put_sample(3, 503.0f);
            stip->put_sample(4, 504.0f);
            ok = stap->insert_audio(10, stip);
            this->check(ok && stap->frames == 95 && stap->sample(10) == 500.0f && stap->sample(15) == 10.0f && stap->sample(94) == 99.0f, "insert-range", NULL);
            stip->clear();
        }
        stap->trim(10, 20);
        this->check(stap->frames == 10 && stap->sample(0) == 500.0f && stap->sample(4) == 504.0f && stap->sample(5) == 10.0f, "trim-range", NULL);
        stap->clear();

        /* 8. biquad filters */
        stap->clear();
        stap->set(1, 48000, 9600);
        this->synth_tone(stap, 1, 48000, 9600, 5000.0, 1.0);
        {
            double ref = this->measure_rms(stap, 4800, 9600);
            double out;
            stqp->lowpass(48000.0, 400.0, 0.7071);
            stqp->apply(stap, 0, 9600);
            out = this->measure_rms(stap, 4800, 9600);
            this->check(out < ref * 0.05, "lowpass-attenuates-5kHz", NULL);
        }
        stap->clear();

        stap->clear();
        stap->set(1, 48000, 9600);
        this->synth_tone(stap, 1, 48000, 9600, 200.0, 1.0);
        {
            double ref = this->measure_rms(stap, 4800, 9600);
            double out;
            stqp->lowpass(48000.0, 3000.0, 0.7071);
            stqp->apply(stap, 0, 9600);
            out = this->measure_rms(stap, 4800, 9600);
            this->check(out > ref * 0.85, "lowpass-passes-200Hz", NULL);
        }
        stap->clear();

        stap->clear();
        stap->set(1, 48000, 9600);
        this->synth_tone(stap, 1, 48000, 9600, 100.0, 1.0);
        {
            double ref = this->measure_rms(stap, 4800, 9600);
            double out;
            stqp->highpass(48000.0, 1000.0, 0.7071);
            stqp->apply(stap, 0, 9600);
            out = this->measure_rms(stap, 4800, 9600);
            this->check(out < ref * 0.05, "highpass-attenuates-100Hz", NULL);
        }
        stap->clear();

        stap->clear();
        stap->set(1, 48000, 9600);
        this->synth_tone(stap, 1, 48000, 9600, 5000.0, 1.0);
        {
            double ref = this->measure_rms(stap, 4800, 9600);
            double out;
            stqp->highpass(48000.0, 1000.0, 0.7071);
            stqp->apply(stap, 0, 9600);
            out = this->measure_rms(stap, 4800, 9600);
            this->check(out > ref * 0.85, "highpass-passes-5kHz", NULL);
        }
        stap->clear();

        /* EQ shelves + peak */
        stap->clear();
        stap->set(1, 48000, 19200);
        this->synth_tone(stap, 1, 48000, 19200, 100.0, 0.5);
        {
            double ref = this->measure_rms(stap, 14400, 19200);
            double out;
            stqp->lowshelf(48000.0, 500.0, 6.0);
            stqp->apply(stap, 0, 19200);
            out = this->measure_rms(stap, 14400, 19200);
            this->check(this->approx(out / ref, 1.995, 0.1), "eq-low-shelf-+6dB", NULL);
        }
        stap->clear();

        stap->clear();
        stap->set(1, 48000, 19200);
        this->synth_tone(stap, 1, 48000, 19200, 8000.0, 0.5);
        {
            double ref = this->measure_rms(stap, 14400, 19200);
            double out;
            stqp->highshelf(48000.0, 4000.0, -6.0);
            stqp->apply(stap, 0, 19200);
            out = this->measure_rms(stap, 14400, 19200);
            this->check(this->approx(out / ref, 0.501, 0.05), "eq-high-shelf--6dB", NULL);
        }
        stap->clear();

        stap->clear();
        stap->set(1, 48000, 19200);
        this->synth_tone(stap, 1, 48000, 19200, 1000.0, 0.5);
        {
            double ref = this->measure_rms(stap, 14400, 19200);
            double out;
            stqp->peaking(48000.0, 1000.0, 1.0, 6.0);
            stqp->apply(stap, 0, 19200);
            out = this->measure_rms(stap, 14400, 19200);
            this->check(this->approx(out / ref, 1.995, 0.08), "eq-peaking-+6dB", NULL);
        }
        stap->clear();

        /* 9. channel conversion */
        stap->clear();
        stap->set(2, 1000, 4);
        stap->put_sample(0, 0.2f); stap->put_sample(1, 0.4f);
        stap->put_sample(2, -0.2f); stap->put_sample(3, 0.2f);
        stap->convert_channels(1);
        this->check(stap->channels == 1 && this->approx(stap->sample(0), 0.3, 1e-6) && this->approx(stap->sample(1), 0.0, 1e-6), "channels-stereo-to-mono", NULL);
        stap->convert_channels(2);
        this->check(stap->channels == 2 && this->approx(stap->sample(0), 0.3, 1e-6) && this->approx(stap->sample(1), 0.3, 1e-6), "channels-mono-to-stereo", NULL);
        stap->clear();

        /* 10. session undo/redo/copy/cut/paste */
        stsesp->reset();
        stap->clear();
        stap->set(1, 1000, 10);
        for (int i = 0; i < 10; i++) stap->put_sample(i, (float)i / 10.0f);
        stsesp->set_audio(stap, NULL);
        this->check(stsesp->amplify(0, 10, 6.0), "session-amplify", NULL);
        {
            double loud = stsesp->sample_at(5);
            this->check(stsesp->undo() && this->approx(stsesp->sample_at(5), 0.5, 1e-6), "session-undo", NULL);
            this->check(stsesp->redo() && this->approx(stsesp->sample_at(5), loud, 1e-5), "session-redo", NULL);
        }
        stsesp->undo();
        this->check(stsesp->copy(0, 5) && stsesp->has_clip && stsesp->clip.frames == 5, "session-copy", NULL);
        this->check(stsesp->cut(0, 5) && stsesp->a.frames == 5 && this->approx(stsesp->sample_at(0), 0.5, 1e-6), "session-cut", NULL);
        this->check(stsesp->paste(5) && stsesp->a.frames == 10 && this->approx(stsesp->sample_at(9), 0.4, 1e-6), "session-paste", NULL);
        this->check(!stsesp->trim(5, 50) && !stsesp->copy(0, 99) && !stsesp->paste(99), "session-bounds-rejected", NULL);
        stsesp->reset();

        /* 11. command language */
        stsesp->reset();
        stap->clear();
        stap->set(1, 1000, 200);
        for (int i = 0; i < 200; i++) stap->put_sample(i, 0.5f);
        stsesp->set_audio(stap, NULL);
        this->check(script_exec(stsesp, "select 0s 100s", err, sizeof(err)) != 0 && stsesp->sel_active, "script-select", NULL);
        this->check(script_exec(stsesp, "amplify 6", err, sizeof(err)) != 0 && this->approx(stsesp->sample_at(10), 0.9976, 1e-3) && this->approx(stsesp->sample_at(150), 0.5, 1e-6), "script-selection-scope", NULL);
        this->check(script_exec(stsesp, "undo", err, sizeof(err)) != 0 && this->approx(stsesp->sample_at(10), 0.5, 1e-6), "script-undo", NULL);
        this->check(script_exec(stsesp, "fade in 0.02", err, sizeof(err)) != 0 && this->approx(stsesp->sample_at(0), 0.0, 1e-9), "script-fade", NULL);
        this->check(script_exec(stsesp, "select all", err, sizeof(err)) != 0 && !stsesp->sel_active, "script-select-all", NULL);
        this->check(script_exec(stsesp, "trim 0.05 0.15", err, sizeof(err)) != 0 && stsesp->a.frames == 100, "script-trim", NULL);
        this->check(!script_exec(stsesp, "fade sideways 0.1", err, sizeof(err)), "script-reject-direction", NULL);
        this->check(!script_exec(stsesp, "trim 0.5 0.1", err, sizeof(err)), "script-reject-backwards", NULL);
        this->check(!script_exec(stsesp, "normalize 3", err, sizeof(err)), "script-reject-peak", NULL);
        this->check(!script_exec(stsesp, "channels 0", err, sizeof(err)), "script-reject-channels", NULL);
        this->check(!script_exec(stsesp, "eq mid 0 1", err, sizeof(err)), "script-reject-eqfreq", NULL);
        this->check(!script_exec(stsesp, "paste", err, sizeof(err)), "script-reject-empty-clipboard", NULL);
        this->check(!script_exec(stsesp, "bogus 1", err, sizeof(err)), "script-reject-unknown-op", NULL);
        this->check(!script_exec(stsesp, "select 5 1", err, sizeof(err)), "script-reject-inverted-selection", NULL);
        stsesp->reset();

        /* 12. file round trips */
        {
            char errbuf[256];
            char desc[64];
            char path[256];
            int fmts[6] = {CAU_FMT_WAV16, CAU_FMT_WAV24, CAU_FMT_WAV32, CAU_FMT_WAV32F, CAU_FMT_AIFF16, CAU_FMT_AIFF24};
            const char *names[6] = {"wav16", "wav24", "wav32", "wav32f", "aiff16", "aiff24"};
            storigp->clear();
            storigp->set(2, 44100, 300);
            this->synth_tone(storigp, 2, 44100, 300, 440.0, 0.5);
            for (int f = 0; f < 6; f++) {
                snprintf(path, sizeof(path), "/tmp/caudacity_selftest_%d_%d.%s", (int)getpid(), f,
                         (f >= 4) ? "aiff" : "wav");
                errbuf[0] = '\0';
                if (!audio_write_file(path, storigp, fmts[f], errbuf, sizeof(errbuf))) {
                    this->check(0, "roundtrip-write", errbuf);
                    continue;
                }
                stbp->clear();
                desc[0] = '\0';
                errbuf[0] = '\0';
                if (!audio_load(path, stbp, desc, sizeof(desc), errbuf, sizeof(errbuf))) {
                    this->check(0, "roundtrip-read", errbuf);
                } else {
                    double diff = 0.0;
                    for (int i = 0; i < 300 * 2; i++) {
                        double d = fabs((double)stbp->sample(i) - (double)storigp->sample(i));
                        if (d > diff) diff = d;
                    }
                    this->check(stbp->channels == 2 && stbp->rate == 44100 && stbp->frames == 300 && diff < 0.001, names[f], desc);
                }
                stbp->clear();
                remove(path);
            }
            storigp->clear();
        }

        /* 13. synthetic parser inputs (8-bit WAV, extensible WAV, AIFC sowt) */
        {
            ByteBuffer w8 = ByteBuffer();
            char desc[64];
            cau_bb_size(&w8, 48);
            cau_wr_bytes(&w8, 0, "RIFF");
            cau_wr_u32le_b(&w8, 4, 40);
            cau_wr_bytes(&w8, 8, "WAVEfmt ");
            cau_wr_u32le_b(&w8, 16, 16);
            cau_wr_u16le_b(&w8, 20, 1); /* PCM */
            cau_wr_u16le_b(&w8, 22, 1); /* mono */
            cau_wr_u32le_b(&w8, 24, 44100);
            cau_wr_u32le_b(&w8, 28, 88200);
            cau_wr_u16le_b(&w8, 32, 1);
            cau_wr_u16le_b(&w8, 34, 8);
            cau_wr_bytes(&w8, 36, "data");
            cau_wr_u32le_b(&w8, 40, 4);
            cau_wr_u16le_b(&w8, 44, 0x8000);
            cau_wr_u16le_b(&w8, 46, 0x40FF);
            stoutp->clear();
            desc[0] = '\0';
            err[0] = '\0';
            if (audio_parse_wav(&w8, stoutp, desc, sizeof(desc), err, sizeof(err))) {
                this->check(stoutp->frames == 4 && this->approx(stoutp->sample(0), -1.0, 1e-6) && this->approx(stoutp->sample(1), 0.0, 1e-6) &&
                            this->approx(stoutp->sample(2), 127.0 / 128.0, 1e-6) && this->approx(stoutp->sample(3), -0.5, 1e-6), "wav-8bit-parse", desc);
            } else {
                this->check(0, "wav-8bit-parse", err);
            }
            stoutp->clear();
        }
        {
            ByteBuffer w = ByteBuffer();
            char desc[64];
            cau_bb_size(&w, 72);
            cau_wr_bytes(&w, 0, "RIFF");
            cau_wr_u32le_b(&w, 4, 64);
            cau_wr_bytes(&w, 8, "WAVEfmt ");
            cau_wr_u32le_b(&w, 16, 40);
            cau_wr_u16le_b(&w, 20, 0xFFFE);
            cau_wr_u16le_b(&w, 22, 1);
            cau_wr_u32le_b(&w, 24, 44100);
            cau_wr_u32le_b(&w, 28, 88200);
            cau_wr_u16le_b(&w, 32, 2);
            cau_wr_u16le_b(&w, 34, 16);
            cau_wr_u16le_b(&w, 36, 22);
            cau_wr_u16le_b(&w, 38, 16);
            cau_wr_u32le_b(&w, 40, 4);
            cau_wr_u16le_b(&w, 44, 1);
            cau_wr_bytes(&w, 60, "data");
            cau_wr_u32le_b(&w, 64, 4);
            cau_wr_u16le_b(&w, 68, 0x4000);
            cau_wr_u16le_b(&w, 70, 0xC000);
            stoutp->clear();
            err[0] = '\0';
            if (audio_parse_wav(&w, stoutp, desc, sizeof(desc), err, sizeof(err)))
                this->check(stoutp->frames == 2 && this->approx(stoutp->sample(0), 0.5, 1e-4) && this->approx(stoutp->sample(1), -0.5, 1e-4), "wav-extensible-parse", desc);
            else
                this->check(0, "wav-extensible-parse", err);
            stoutp->clear();
        }
        {
            /* AIFC with 'sowt' (little-endian) 16-bit, 22050 Hz, 2 frames */
            ByteBuffer z = ByteBuffer();
            char desc[64];
            cau_bb_size(&z, 62);
            cau_wr_bytes(&z, 0, "FORM");
            cau_wr_u32be_b(&z, 4, 50);
            cau_wr_bytes(&z, 8, "AIFC");
            cau_wr_bytes(&z, 12, "COMM");
            cau_wr_u32be_b(&z, 16, 22);
            cau_wr_u16be_b(&z, 20, 1);
            cau_wr_u32be_b(&z, 22, 2);
            cau_wr_u16be_b(&z, 26, 16);
            cau_wr_u32be_b(&z, 28, 0x400DAC44);
            cau_wr_bytes(&z, 38, "sowt");
            cau_wr_bytes(&z, 42, "SSND");
            cau_wr_u32be_b(&z, 46, 12);
            cau_wr_u32be_b(&z, 50, 0);
            cau_wr_u32be_b(&z, 54, 0);
            cau_wr_u16le_b(&z, 58, 0x4000);
            cau_wr_u16le_b(&z, 60, 0xC000);
            stoutp->clear();
            err[0] = '\0';
            if (audio_parse_aiff(&z, stoutp, desc, sizeof(desc), err, sizeof(err)))
                this->check(stoutp->channels == 1 && stoutp->rate == 22050 && stoutp->frames == 2 && this->approx(stoutp->sample(0), 0.5, 1e-4) && this->approx(stoutp->sample(1), -0.5, 1e-4), "aifc-sowt-parse", desc);
            else
                this->check(0, "aifc-sowt-parse", err);
            stoutp->clear();
        }
        {
            /* negative parser inputs */
            ByteBuffer bad = ByteBuffer();
            ByteBuffer cut = ByteBuffer();
            char desc[64];
            int r1, r2, r3, r4;
            cau_bb_size(&bad, 64);
            cau_wr_bytes(&bad, 0, "RIFX");
            r1 = audio_parse_wav(&bad, stoutp, desc, sizeof(desc), err, sizeof(err));
            cau_wr_bytes(&bad, 0, "RIFF");
            cau_wr_bytes(&bad, 8, "WAVEfmt ");
            cau_wr_u16le_b(&bad, 16, 16);
            cau_wr_u16le_b(&bad, 20, 2); /* ADPCM (unsupported) */
            cau_wr_u16le_b(&bad, 22, 1);
            cau_wr_u16le_b(&bad, 24, 0xAC44);
            cau_wr_u16le_b(&bad, 32, 1);
            cau_wr_u16le_b(&bad, 34, 16);
            cau_wr_bytes(&bad, 36, "data");
            r2 = audio_parse_wav(&bad, stoutp, desc, sizeof(desc), err, sizeof(err));
            cau_wr_bytes(&bad, 0, "FORM");
            cau_wr_bytes(&bad, 8, "AIFF");
            cau_bb_fill(&bad, 12, 52, 0);
            r3 = audio_parse_aiff(&bad, stoutp, desc, sizeof(desc), err, sizeof(err));
            cau_bb_copy(&cut, &bad, 10);
            r4 = audio_parse_wav(&cut, stoutp, desc, sizeof(desc), err, sizeof(err));
            this->check(!r1 && !r2 && !r3 && !r4, "negative-parsers", NULL);
            stoutp->clear();
        }

        printf("SELFTEST %s %d/%d\n", this->fails == 0 ? "PASS" : "FAIL", this->pass, this->total);
        stap->clear();
        stsesp->drop();
        return this->fails == 0 ? 0 : 1;
    }
};

/* ------------------------------------------------------------------ */
/* benchmark                                                           */
/* ------------------------------------------------------------------ */

class Bench {
    Bench() {
    }

    double now(void) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
    }

    void row(const char *name, size_t frames, int rate, double secs, double bytes_per_frame) {
        double xrt = ((double)frames / (double)rate) / (secs > 1e-12 ? secs : 1e-12);
        double mbps = (double)frames * bytes_per_frame / (secs > 1e-12 ? secs : 1e-12) / (1024.0 * 1024.0);
        printf("%-20s %8.2f ms  %8.1f xRT  %8.1f MB/s\n", name, secs * 1000.0, xrt, mbps);
    }

    int run(double seconds) {
        size_t frames = (size_t)(seconds * 44100.0 + 0.5);
        Audio src = Audio();
        Audio *bsrcp = &src;
        Audio work = Audio();
        Audio *bworkp = &work;
        Audio mono = Audio();
        Audio *bmonop = &mono;
        Biquad q = Biquad();
        Biquad *bqp = &q;
        ByteBuffer buf16 = ByteBuffer();
        ByteBuffer *bbuf = &buf16;
        char desc[64];
        Audio back = Audio();
        Audio *bback = &back;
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
        bsrcp->clear();
        bworkp->clear();
        bmonop->clear();
        bsrcp->set(2, 44100, frames);
        for (i = 0; i < frames; i++) {
            double s1 = sin(2.0 * CAU_PI * 440.0 * (double)i / 44100.0);
            double s2 = sin(2.0 * CAU_PI * 660.0 * (double)i / 44100.0);
            double nz;
            rng = rng * 1664525u + 1013904223u;
            nz = ((double)(int)(rng >> 8) / 8388608.0 - 1.0) * 0.05;
            bsrcp->put_sample(i * 2, (float)(0.6 * s1 + nz));
            bsrcp->put_sample(i * 2 + 1, (float)(0.6 * s2 - nz));
        }
        printf("caudacity bench: %zu frames, 2 ch, 44100 Hz (%.1f s)\n", frames, seconds);
        printf("%-20s %11s  %11s  %10s\n", "operation", "time", "throughput", "bandwidth");
        printf("frames=%zu channels=2 rate=44100\n", frames);

        bworkp->clone_from(bsrcp);
        t0 = this->now();
        bworkp->gain_db(0, frames, 3.0);
        t = this->now() - t0;
        this->row("gain +3 dB", frames, 44100, t, 8.0);
        bworkp->clear();

        bworkp->clone_from(bsrcp);
        t0 = this->now();
        bworkp->normalize(0, frames, -1.0, NULL);
        t = this->now() - t0;
        this->row("normalize -1 dB", frames, 44100, t, 8.0);
        bworkp->clear();

        bworkp->clone_from(bsrcp);
        t0 = this->now();
        bworkp->reverse(0, frames);
        t = this->now() - t0;
        this->row("reverse", frames, 44100, t, 8.0);
        bworkp->clear();

        bworkp->clone_from(bsrcp);
        t0 = this->now();
        bworkp->fade(0, frames, 1, frames / 10);
        t = this->now() - t0;
        this->row("fade in 10%", frames, 44100, t, 8.0);
        bworkp->clear();

        bworkp->clone_from(bsrcp);
        bqp->peaking(44100.0, 1000.0, 1.0, 3.0);
        t0 = this->now();
        bqp->apply(bworkp, 0, frames);
        t = this->now() - t0;
        this->row("eq peaking +3 dB", frames, 44100, t, 8.0);
        bworkp->clear();

        bworkp->clone_from(bsrcp);
        bqp->lowpass(44100.0, 4000.0, 0.7071);
        t0 = this->now();
        bqp->apply(bworkp, 0, frames);
        t = this->now() - t0;
        this->row("lowpass 4 kHz", frames, 44100, t, 8.0);
        bworkp->clear();

        bmonop->clone_from(bsrcp);
        t0 = this->now();
        bmonop->convert_channels(1);
        t = this->now() - t0;
        this->row("stereo->mono", frames, 44100, t, 8.0);
        bmonop->clear();

        /* codecs */
        {
            char path[256];
            snprintf(path, sizeof(path), "/tmp/caudacity_bench_%d.wav", (int)getpid());
            err[0] = '\0';
            t0 = this->now();
            if (!audio_write_wav(path, bsrcp, CAU_FMT_WAV16, err, sizeof(err))) {
                fprintf(stderr, "bench: write failed: %s\n", err);
                return 1;
            }
            t = this->now() - t0;
            this->row("wav16 encode", frames, 44100, t, 8.0);

            bback->clear();
            if (!cau_read_file(path, bbuf, err, sizeof(err))) {
                fprintf(stderr, "bench: read failed: %s\n", err);
                return 1;
            }
            t0 = this->now();
            if (!audio_parse_wav(bbuf, bback, desc, sizeof(desc), err, sizeof(err))) {
                fprintf(stderr, "bench: read failed: %s\n", err);
                return 1;
            }
            t = this->now() - t0;
            this->row("wav16 decode", frames, 44100, t, 8.0);
            bback->clear();
            bbuf->clear();

            t0 = this->now();
            if (!audio_write_wav(path, bsrcp, CAU_FMT_WAV32F, err, sizeof(err))) {
                fprintf(stderr, "bench: write failed: %s\n", err);
                return 1;
            }
            t = this->now() - t0;
            this->row("wav32f encode", frames, 44100, t, 8.0);

            bback->clear();
            bbuf->clear();
            if (!cau_read_file(path, bbuf, err, sizeof(err))) {
                fprintf(stderr, "bench: read failed: %s\n", err);
                return 1;
            }
            t0 = this->now();
            if (!audio_parse_wav(bbuf, bback, desc, sizeof(desc), err, sizeof(err))) {
                fprintf(stderr, "bench: read failed: %s\n", err);
                return 1;
            }
            t = this->now() - t0;
            this->row("wav32f decode", frames, 44100, t, 8.0);
            bback->clear();
            bbuf->clear();
            remove(path);
        }
        printf("bench_done frames=%zu\n", frames);
        bsrcp->clear();
        (void)c;
        return 0;
    }
};

/* ------------------------------------------------------------------ */
/* CLI commands                                                        */
/* ------------------------------------------------------------------ */

class Cli {
    Cli() {
    }

    void print_help(FILE *out) {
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

    void print_gui_help(void) {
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

    int file_exists(const char *path) {
        struct stat st;
        return path != NULL && stat(path, &st) == 0;
    }

    int ends_with(const char *s, const char *suffix) {
        size_t n, m;
        if (s == NULL || suffix == NULL)
            return 0;
        n = strlen(s);
        m = strlen(suffix);
        return n >= m && strcmp(s + n - m, suffix) == 0;
    }

    int infer_format(const char *path) {
        if (this->ends_with(path, ".aiff") || this->ends_with(path, ".aif") || this->ends_with(path, ".aifc"))
            return CAU_FMT_AIFF16;
        return CAU_FMT_WAV16;
    }

    /* -------------------------------------------------------------- */
    /* info                                                            */
    /* -------------------------------------------------------------- */

    int cmd_info(const char *path) {
        Audio a = Audio();
        Audio *cinfoa = &a;
        char info[96];
        char err[256];
        cinfoa->clear();
        info[0] = '\0';
        err[0] = '\0';
        if (!audio_load(path, cinfoa, info, sizeof(info), err, sizeof(err))) {
            fprintf(stderr, "caudacity: %s\n", err);
            return 1;
        }
        printf("file: %s\n", path);
        printf("format: %s\n", info);
        printf("channels: %d\n", cinfoa->channels);
        printf("sample_rate: %d\n", cinfoa->rate);
        printf("frames: %zu\n", cinfoa->frames);
        printf("duration: %.6f\n", (double)cinfoa->frames / (double)cinfoa->rate);
        printf("peak_db: %.2f\n", cinfoa->peak_db(0, cinfoa->frames));
        printf("rms_db: %.2f\n", cinfoa->rms_db(0, cinfoa->frames));
        cinfoa->clear();
        return 0;
    }

    int is_option_start(const char *tok) {
        if (tok == NULL)
            return 0;
        if (strcmp(tok, "-o") == 0 || strcmp(tok, "--output") == 0 || strcmp(tok, "-f") == 0 || strcmp(tok, "--format") == 0)
            return 1;
        if (tok[0] == '-' && tok[1] == '-' && script_is_op(tok + 2))
            return 1;
        return 0;
    }

    /* Apply the argv slice from `index` as an edit chain. Returns 0 on success. */
    int run_edit_chain(const char *input, int argc, char **argv, int index) {
        Session s = Session();
        Session *csesp = &s;
        Audio a = Audio();
        Audio *cedita = &a;
        char info[96];
        char err[256];
        int rc = 0;
        int have_output = 0;
        int fmt_explicit = 0;
        int i;
        const char * CPLUS_NULLABLE out_path = NULL;
        csesp->reset();
        cedita->clear();
        info[0] = '\0';
        err[0] = '\0';
        if (!audio_load(input, cedita, info, sizeof(info), err, sizeof(err))) {
            fprintf(stderr, "caudacity: %s\n", err);
            csesp->reset();
            return 1;
        }
        csesp->set_audio(cedita, input);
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
                csesp->export_fmt = fmt;
                fmt_explicit = 1;
                i += 2;
                continue;
            }
            if (!this->is_option_start(argv[i])) {
                if (argv[i][0] == '-' && argv[i][1] == '-')
                    fprintf(stderr, "caudacity: unknown operation '%.60s'\n", argv[i]);
                else
                    fprintf(stderr, "caudacity: unexpected argument '%.60s' (operations start with --)\n", argv[i]);
                rc = 2;
                break;
            }
            {
                int j = i + 1;
                ArgList cmd = ArgList();
                ArgList *cmdp = &cmd;
                int n = 0;
                while (j < argc && !this->is_option_start(argv[j]) && n < 23)
                    j++;
                cmdp->push(argv[i]);
                n++;
                for (int k = i + 1; k < j && n < 23; k++) {
                    cmdp->push(argv[k]);
                    n++;
                }
                if (!script_exec_argv(csesp, cmdp, err, sizeof(err))) {
                    fprintf(stderr, "caudacity: %s\n", err);
                    rc = 2;
                    cmdp->drop();
                    break;
                }
                if (strcmp(argv[i], "--export") == 0)
                    have_output = 1;
                cmdp->drop();
                i = j;
            }
        }
        if (rc == 0 && out_path != NULL) {
            int ok;
            err[0] = '\0';
            if (fmt_explicit)
                ok = audio_write_file(out_path, &s.a, csesp->export_fmt, err, sizeof(err));
            else
                ok = script_export(csesp, out_path, err, sizeof(err));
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
        csesp->drop();
        return rc;
    }

    int cmd_record(int argc, char **argv) {
        CauEngine eng = CauEngine();
        CauEngine *creceng = &eng;
        Audio rec = Audio();
        Audio *creca = &rec;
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
        creceng->init();
        creca->clear();
        err[0] = '\0';
        if (!creceng->record_blocking(secs, channels, rate, creca, err, sizeof(err))) {
            fprintf(stderr, "caudacity: %s\n", err);
            creceng->shutdown();
            creca->clear();
            return 1;
        }
        if (!audio_write_file(out, creca, fmt, err, sizeof(err))) {
            fprintf(stderr, "caudacity: %s\n", err);
            creceng->shutdown();
            creca->clear();
            return 1;
        }
        printf("recorded %zu frames (%d ch, %d Hz) via %s -> %s\n", rec.frames, channels, rate, creceng->backend_name(), out);
        creceng->shutdown();
        creca->clear();
        return 0;
    }

    int cmd_play(int argc, char **argv) {
        CauEngine eng = CauEngine();
        CauEngine *cplayeng = &eng;
        Audio a = Audio();
        Audio *cplaya = &a;
        char info[96];
        char err[256];
        size_t from = 0;
        size_t to = 0;
        if (argc < 3) {
            fprintf(stderr, "caudacity: usage: play <file> [--from T] [--to T]\n");
            return 2;
        }
        cplaya->clear();
        info[0] = '\0';
        err[0] = '\0';
        if (!audio_load(argv[2], cplaya, info, sizeof(info), err, sizeof(err))) {
            fprintf(stderr, "caudacity: %s\n", err);
            return 1;
        }
        to = a.frames;
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--from") == 0 && i + 1 < argc) {
                if (!script_parse_time(argv[++i], a.rate, &from, err, sizeof(err))) {
                    fprintf(stderr, "caudacity: %s\n", err);
                    cplaya->clear();
                    return 2;
                }
            } else if (strcmp(argv[i], "--to") == 0 && i + 1 < argc) {
                if (!script_parse_time(argv[++i], a.rate, &to, err, sizeof(err))) {
                    fprintf(stderr, "caudacity: %s\n", err);
                    cplaya->clear();
                    return 2;
                }
            } else {
                fprintf(stderr, "caudacity: unknown play option '%.40s'\n", argv[i]);
                cplaya->clear();
                return 2;
            }
        }
        if (from >= to || to > a.frames) {
            fprintf(stderr, "caudacity: playback range is empty or outside the file\n");
            cplaya->clear();
            return 2;
        }
        cplayeng->init();
        err[0] = '\0';
        if (!cplayeng->play_blocking(cplaya, from, to, err, sizeof(err))) {
            fprintf(stderr, "caudacity: %s\n", err);
            cplayeng->shutdown();
            cplaya->clear();
            return 1;
        }
        printf("played %zu frames via %s\n", to - from, cplayeng->backend_name());
        cplayeng->shutdown();
        cplaya->clear();
        return 0;
    }

    int cmd_gui(int argc, char **argv) {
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
                this->print_gui_help();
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

    int run(int argc, char **argv) {
        if (argc < 2) {
            this->print_help(stderr);
            return 2;
        }
        if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "help") == 0) {
            this->print_help(stdout);
            return 0;
        }
        if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-V") == 0) {
            printf("caudacity %s (C+ %s)\n", CAU_VERSION, "0.3.3-alpha");
            return 0;
        }
        if (strcmp(argv[1], "--selftest") == 0) {
            SelfTest st = SelfTest();
            SelfTest *stp = &st;
            return stp->run();
        }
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
            {
                Bench b = Bench();
                Bench *benchp = &b;
                return benchp->run(secs);
            }
        }
        if (strcmp(argv[1], "info") == 0) {
            if (argc != 3) {
                fprintf(stderr, "caudacity: usage: info <file>\n");
                return 2;
            }
            return this->cmd_info(argv[2]);
        }
        if (strcmp(argv[1], "gui") == 0)
            return this->cmd_gui(argc, argv);
        if (strcmp(argv[1], "record") == 0)
            return this->cmd_record(argc, argv);
        if (strcmp(argv[1], "play") == 0)
            return this->cmd_play(argc, argv);
        if (strcmp(argv[1], "convert") == 0 || strcmp(argv[1], "edit") == 0 || strcmp(argv[1], "process") == 0) {
            if (argc < 4) {
                fprintf(stderr, "caudacity: usage: %s <input> [ops...] -o <output>\n", argv[1]);
                return 2;
            }
            return this->run_edit_chain(argv[2], argc, argv, 3);
        }
        if (argv[1][0] == '-') {
            fprintf(stderr, "caudacity: unknown option '%.40s' (try --help)\n", argv[1]);
            return 2;
        }
        if (!this->file_exists(argv[1])) {
            fprintf(stderr, "caudacity: cannot open '%.200s': no such file\n", argv[1]);
            return 1;
        }
        return this->run_edit_chain(argv[1], argc, argv, 2);
    }
};

int main(int argc, char **argv) {
    Cli cli = Cli();
    Cli *maincli = &cli;
    return maincli->run(argc, argv);
}
