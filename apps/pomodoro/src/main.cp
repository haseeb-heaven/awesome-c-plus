/*
 * pomodoro — Modern C+ port of awesome-goose src/gui/pomodoro (Goose).
 *
 * Focus timer & stopwatch with a HiDPI AA progress ring, four modes
 * (Focus 25:00, Short 05:00, Long 15:00, Stopwatch), session tracker and a
 * synthesized completion chime (sine chord via SDL3 audio stream).
 *
 *   pomodoro                        open the SDL3 window
 *   pomodoro --selftest             headless timer/format/chime checks
 *   pomodoro --demo                 start at 18:42 focus with 2 sessions
 *   pomodoro --frames N             render N frames then exit
 *   pomodoro --shot FILE            save a PNG of the final frame
 *   pomodoro --script FILE          drive real input events from a script
 *   pomodoro --bench N              time N rendered frames (JSON row)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../../common/cui.hp"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define MODE_FOCUS 0
#define MODE_SHORT 1
#define MODE_LONG 2
#define MODE_STOPWATCH 3

typedef struct {
    int mode;
    int running;
    double remaining;
    double duration;
    double elapsed;
    int sessions;
    int just_finished;
} TimerState;

static double mode_duration(int mode) {
    if (mode == MODE_FOCUS) return 25.0 * 60.0;
    if (mode == MODE_SHORT) return 5.0 * 60.0;
    if (mode == MODE_LONG) return 15.0 * 60.0;
    return 0.0;
}

static const char *mode_name(int mode) {
    if (mode == MODE_FOCUS) return "DEEP FOCUS";
    if (mode == MODE_SHORT) return "SHORT BREAK";
    if (mode == MODE_LONG) return "LONG BREAK";
    return "STOPWATCH";
}

static void set_mode(TimerState *st, int mode) {
    st->mode = mode;
    st->running = 0;
    st->just_finished = 0;
    st->duration = mode_duration(mode);
    st->remaining = st->duration;
    st->elapsed = 0.0;
}

static void reset_timer(TimerState *st) {
    st->running = 0;
    st->just_finished = 0;
    st->remaining = st->duration;
    st->elapsed = 0.0;
}

static void add_minute(TimerState *st) {
    if (st->mode == MODE_STOPWATCH)
        return;
    st->remaining += 60.0;
    if (st->remaining > st->duration)
        st->duration = st->remaining;
}

static void tick_timer(TimerState *st, double dt) {
    st->just_finished = 0;
    if (!st->running || dt <= 0.0)
        return;
    if (st->mode == MODE_STOPWATCH) {
        st->elapsed += dt;
        return;
    }
    st->remaining -= dt;
    if (st->remaining <= 0.0) {
        st->remaining = 0.0;
        st->running = 0;
        st->just_finished = 1;
        if (st->mode == MODE_FOCUS) {
            st->sessions++;
            if (st->sessions % 4 == 0)
                set_mode(st, MODE_LONG);
            else
                set_mode(st, MODE_SHORT);
            st->just_finished = 1;
        } else {
            set_mode(st, MODE_FOCUS);
            st->just_finished = 1;
        }
    }
}

static void fmt_mmss(double secs_f, char *out, int out_sz) {
    long total = (long)ceil(secs_f);
    if (total < 0) total = 0;
    long mins = total / 60;
    long secs = total % 60;
    snprintf(out, (size_t)out_sz, "%02ld:%02ld", mins, secs);
}

/* ---------------- chime synthesis ---------------- */

#define CHIME_RATE 48000
#define CHIME_SAMPLES 24000

static void build_chime(float *pcm) {
    for (int i = 0; i < CHIME_SAMPLES; i++) {
        double t = (double)i / (double)CHIME_RATE;
        double u = (double)i / (double)CHIME_SAMPLES;
        double env = (1.0 - u) * (1.0 - u);
        double s = 0.5 * sin(2.0 * M_PI * 523.25 * t) + 0.35 * sin(2.0 * M_PI * 659.25 * t) +
                   0.25 * sin(2.0 * M_PI * 783.99 * t);
        pcm[i] = (float)(s * 0.25 * env);
    }
}

typedef struct {
    SDL_AudioStream *stream;
    int ok;
} ChimeOut;

static void chime_open(ChimeOut *o) {
    o->stream = NULL;
    o->ok = 0;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        return;
    SDL_AudioSpec spec;
    SDL_zero(spec);
    spec.format = SDL_AUDIO_F32;
    spec.channels = 1;
    spec.freq = CHIME_RATE;
    o->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (o->stream == NULL)
        return;
    SDL_ResumeAudioStreamDevice(o->stream);
    o->ok = 1;
}

static void chime_play(ChimeOut *o) {
    if (!o->ok || o->stream == NULL)
        return;
    float pcm[CHIME_SAMPLES];
    build_chime(pcm);
    SDL_PutAudioStreamData(o->stream, pcm, (int)sizeof(pcm));
}

static void chime_close(ChimeOut *o) {
    if (o->stream != NULL) {
        SDL_DestroyAudioStream(o->stream);
        o->stream = NULL;
    }
    o->ok = 0;
}

/* ---------------- selftest ---------------- */

static int g_pass = 0, g_fail = 0;

static void check(int ok, const char *name) {
    if (ok) {
        g_pass++;
        printf("PASS %s\n", name);
    } else {
        g_fail++;
        printf("FAIL %s\n", name);
    }
}

static int run_selftest(void) {
    TimerState t;
    memset(&t, 0, sizeof(t));
    set_mode(&t, MODE_FOCUS);
    char buf[32];

    fmt_mmss(1500.0, buf, sizeof(buf));
    check(strcmp(buf, "25:00") == 0, "fmt 1500 -> 25:00");
    fmt_mmss(65.0, buf, sizeof(buf));
    check(strcmp(buf, "01:05") == 0, "fmt 65 -> 01:05");
    fmt_mmss(0.0, buf, sizeof(buf));
    check(strcmp(buf, "00:00") == 0, "fmt 0 -> 00:00");

    t.running = 1;
    tick_timer(&t, 1500.0);
    check(t.just_finished && t.sessions == 1 && t.mode == MODE_SHORT,
          "focus completion increments sessions and enters short break");

    for (int i = 0; i < 3; i++)
        t.sessions = i + 1;
    set_mode(&t, MODE_FOCUS);
    t.sessions = 3;
    t.running = 1;
    tick_timer(&t, 1500.0);
    check(t.sessions == 4 && t.mode == MODE_LONG, "fourth focus enters long break");

    set_mode(&t, MODE_LONG);
    t.running = 1;
    tick_timer(&t, t.duration + 1.0);
    check(t.mode == MODE_FOCUS, "long break returns to focus");

    set_mode(&t, MODE_FOCUS);
    add_minute(&t);
    check(fabs(t.remaining - 1560.0) < 1e-6, "add_minute adds 60s");
    reset_timer(&t);
    check(fabs(t.remaining - t.duration) < 1e-6 && fabs(t.duration - 1560.0) < 1e-6 && !t.running, "reset restores duration");

    set_mode(&t, MODE_STOPWATCH);
    t.running = 1;
    tick_timer(&t, 12.5);
    check(fabs(t.elapsed - 12.5) < 1e-6, "stopwatch tick");

    float pcm[CHIME_SAMPLES];
    build_chime(pcm);
    double peak = 0.0;
    for (int i = 0; i < CHIME_SAMPLES; i++) {
        double a = fabs((double)pcm[i]);
        if (a > peak) peak = a;
    }
    check(peak > 0.05 && peak <= 0.3, "chime buffer has audible bounded samples");

    printf("SELFTEST %s (%d checks, %d passed, %d failed)\n",
           g_fail == 0 ? "PASSED" : "FAILED", g_pass + g_fail, g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

/* ---------------- UI ---------------- */

typedef struct {
    TimerState timer;
    int demo;
    double dt;
} PomApp;

static void pom_cmd(void *ctx, char **tok, int nt) {
    PomApp *app = (PomApp *)ctx;
    if (nt >= 1 && strcmp(tok[0], "state") == 0) {
        char buf[32];
        if (app->timer.mode == MODE_STOPWATCH)
            fmt_mmss(app->timer.elapsed, buf, sizeof(buf));
        else
            fmt_mmss(app->timer.remaining, buf, sizeof(buf));
        printf("STATE {\"mode\":\"%s\",\"time\":\"%s\",\"running\":%s,\"sessions\":%d,\"remaining\":%.3f}\n",
               mode_name(app->timer.mode), buf, app->timer.running ? "true" : "false",
               app->timer.sessions, app->timer.remaining);
        fflush(stdout);
    }
}

static void pom_update(PomApp *app, double dt) {
    if (app->demo)
        return;
    tick_timer(&app->timer, dt > 0.25 ? 0.25 : dt);
}

static int ui_run(PomApp *app, Cui *c, ChimeOut *chime) {
    CuiBtn tab_idle = cui_btn_make(cui_rgb(35, 42, 56), cui_rgb(48, 57, 76), cui_rgb(28, 33, 44),
                                   cui_rgb(152, 168, 190), cui_rgb(255, 255, 255));
    CuiBtn tab_active = cui_btn_make(cui_rgb(62, 78, 108), cui_rgb(78, 96, 130), cui_rgb(52, 66, 92),
                                     cui_rgb(248, 250, 252), cui_rgb(255, 255, 255));
    CuiBtn start_btn = cui_btn_make(cui_rgb(16, 165, 114), cui_rgb(24, 192, 134), cui_rgb(12, 135, 92),
                                    cui_rgb(248, 250, 252), cui_rgb(255, 255, 255));
    CuiBtn pause_btn = cui_btn_make(cui_rgb(217, 119, 6), cui_rgb(245, 158, 11), cui_rgb(180, 83, 9),
                                    cui_rgb(248, 250, 252), cui_rgb(255, 255, 255));
    CuiBtn sec_btn = cui_btn_make(cui_rgb(48, 56, 74), cui_rgb(64, 74, 96), cui_rgb(36, 42, 56),
                                  cui_rgb(248, 250, 252), cui_rgb(255, 255, 255));
    CuColor white = cui_rgb(248, 250, 252);
    CuColor dim = cui_rgb(152, 168, 190);

    cui_clear(c, cui_rgb(18, 22, 31));

    double px = 16.0, py = 14.0, gapx = 8.0, gapy = 10.0;
    double w = (double)c->lw - px * 2.0;
    double content_h = (double)c->lh - py * 2.0;
    double y = py;

    /* Mode selector */
    double tab_w = (w - gapx * 3.0) / 4.0;
    double tab_h = 36.0;
    const char *tabs[4] = {"Focus", "Short", "Long", "Watch"};
    CuColor tab_ring[4] = {cui_rgb(244, 94, 94), cui_rgb(52, 211, 153), cui_rgb(96, 165, 250), cui_rgb(250, 204, 21)};
    for (int i = 0; i < 4; i++) {
        const CuiBtn *bst = app->timer.mode == i ? &tab_active : &tab_idle;
        if (cui_button(c, px + (double)i * (tab_w + gapx), y, tab_w, tab_h, tabs[i], 16, bst)) {
            set_mode(&app->timer, i);
        }
    }
    /* active mode underline accent */
    cui_rrect(c, px + (double)app->timer.mode * (tab_w + gapx), y + tab_h - 3.0, tab_w, 3.0, 1.5,
              tab_ring[app->timer.mode], 255);
    y += tab_h + gapy;

    CuColor accent = tab_ring[app->timer.mode];

    /* Status header */
    double head_h = 28.0;
    cui_text(c, (int)px, (int)(y + 5.0), 16, mode_name(app->timer.mode), accent);
    char sess[48];
    snprintf(sess, sizeof(sess), "Sessions: %d", app->timer.sessions);
    cui_text_r(c, (int)(px + w), (int)(y + 5.0), 16, sess, dim);
    y += head_h + gapy;

    /* Ring canvas */
    double ring_h = content_h - (y - py) - (44.0 + 38.0 + gapy * 2.0);
    if (ring_h < 180.0) ring_h = 180.0;
    double cx = px + w * 0.5;
    double cy = y + ring_h * 0.5;
    double radius = (w < ring_h ? w : ring_h) * 0.36;
    if (radius > 130.0) radius = 130.0;
    cui_circle(c, cx, cy, radius, cui_rgb(24, 29, 41), 255);
    cui_arc(c, cx, cy, radius, 10.0, 0.0, 2.0 * M_PI, cui_rgb(42, 50, 68), 255);

    double frac = 0.0;
    if (app->timer.mode == MODE_STOPWATCH) {
        frac = fmod(app->timer.elapsed / 60.0, 1.0);
        if (frac < 0.0) frac = 0.0;
    } else if (app->timer.duration > 0.0) {
        frac = (app->timer.duration - app->timer.remaining) / app->timer.duration;
        if (frac < 0.0) frac = 0.0;
        if (frac > 1.0) frac = 1.0;
    }
    double start_ang = -M_PI * 0.5;
    if (frac > 0.005)
        cui_arc(c, cx, cy, radius, 10.0, start_ang, start_ang + 2.0 * M_PI * frac, accent, 255);

    char tbuf[32];
    if (app->timer.mode == MODE_STOPWATCH)
        fmt_mmss(app->timer.elapsed, tbuf, sizeof(tbuf));
    else
        fmt_mmss(app->timer.remaining, tbuf, sizeof(tbuf));
    int time_px = (int)(radius * 0.42);
    if (time_px < 28) time_px = 28;
    if (time_px > 48) time_px = 48;
    cui_text_c(c, (int)cx, (int)(cy - (double)time_px * 0.62), time_px, tbuf, white);
    cui_text_c(c, (int)cx, (int)(cy + radius * 0.22), 14, app->timer.running ? "RUNNING" : "PAUSED", accent);

    y += ring_h + gapy;

    /* Controls */
    double bw = (w - gapx) / 2.0;
    double bh = 44.0;
    if (app->timer.running) {
        if (cui_button(c, px, y, bw, bh, "Pause", 18, &pause_btn))
            app->timer.running = 0;
    } else {
        if (cui_button(c, px, y, bw, bh, "Start", 18, &start_btn))
            app->timer.running = 1;
    }
    if (cui_button(c, px + bw + gapx, y, bw, bh, "Reset", 18, &sec_btn))
        reset_timer(&app->timer);
    y += bh + gapy;

    double bh2 = 38.0;
    if (cui_button(c, px, y, bw, bh2, "+1 Min", 16, &sec_btn))
        add_minute(&app->timer);
    if (cui_button(c, px + bw + gapx, y, bw, bh2, "Next Mode", 16, &sec_btn)) {
        set_mode(&app->timer, (app->timer.mode + 1) % 4);
    }

    /* Keyboard shortcuts */
    if (cui_key_pressed(c, SDLK_ESCAPE))
        c->quit = 1;
    if (cui_key_pressed(c, SDLK_SPACE))
        app->timer.running = !app->timer.running;
    if (cui_key_pressed(c, SDLK_R))
        reset_timer(&app->timer);

    /* Tick with wall-clock dt (clamped) */
    if (app->dt > 0.0) {
        int was_running = app->timer.running;
        pom_update(app, app->dt);
        if (was_running && app->timer.just_finished && chime != NULL)
            chime_play(chime);
    }
    return 0;
}

int main(int argc, char **argv) {
    PomApp app;
    memset(&app, 0, sizeof(app));
    set_mode(&app.timer, MODE_FOCUS);

    int selftest = 0;
    CPLUS_NULLABLE const char *shot = nullptr;
    CPLUS_NULLABLE const char *script = nullptr;
    int frames = -1;
    int bench = 0;
    int mute = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0 || strcmp(argv[i], "--test") == 0) {
            selftest = 1;
        } else if (strcmp(argv[i], "--demo") == 0) {
            app.demo = 1;
        } else if (strcmp(argv[i], "--mute") == 0) {
            mute = 1;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if ((strcmp(argv[i], "--shot") == 0 || strcmp(argv[i], "--screenshot") == 0) && i + 1 < argc) {
            shot = argv[++i];
        } else if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) {
            script = argv[++i];
        } else if (strcmp(argv[i], "--bench") == 0 && i + 1 < argc) {
            bench = atoi(argv[++i]);
            frames = bench;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("usage: pomodoro [--selftest] [--demo] [--mute] [--frames N] [--shot FILE] [--script FILE] [--bench N]\n");
            return 0;
        }
    }
    if (selftest)
        return run_selftest();

    if (app.demo) {
        app.timer.sessions = 2;
        app.timer.remaining = 18.0 * 60.0 + 42.0;
        app.timer.running = 1;
    }

    Cui c;
    if (!cui_open_mode(&c, "C+ Pomodoro", 420, 520, 1, bench > 0 ? 0 : 1)) {
        fprintf(stderr, "pomodoro: failed to open the SDL3 window\n");
        return 1;
    }
    c.frames_limit = frames > 0 ? frames : -1;
    c.bench = bench > 0 ? 1 : 0;
    c.on_command = pom_cmd;
    c.cmd_ctx = &app;
    if (shot != nullptr)
        snprintf(c.shot_path, sizeof(c.shot_path), "%s", shot);
    if (script != nullptr)
        cui_script_load(&c, script);

    ChimeOut chime;
    chime.stream = NULL;
    chime.ok = 0;
    if (!shot && !script && !mute && !bench)
        chime_open(&chime);

    Uint64 bench_start = SDL_GetPerformanceCounter();
    double prev_time = 0.0;
    while (!c.quit) {
        cui_begin_frame(&c);
        if (c.script_active)
            cui_script_step(&c);
        cui_pump(&c);
        cui_sync_size(&c);
        app.dt = c.now - prev_time;
        prev_time = c.now;
        ui_run(&app, &c, &chime);
        if (shot != nullptr && !c.script_active && c.frame_count == c.frames_limit - 1)
            c.shot_pending = 1;
        cui_end_frame(&c);
        if (c.frames_limit > 0 && c.frame_count >= c.frames_limit)
            break;
    }
    double bench_sec = (double)(SDL_GetPerformanceCounter() - bench_start) / (double)c.freq;
    if (bench > 0) {
        int rendered = c.frame_count > 0 ? c.frame_count : 1;
        double ms = bench_sec * 1000.0 / (double)rendered;
        printf("{\"frames\":%d,\"ms_per_frame\":%.4f,\"fps\":%.2f}\n", rendered, ms, 1000.0 / ms);
    }
    chime_close(&chime);
    cui_close(&c);
    return 0;
}
