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

#define CHIME_RATE 48000
#define CHIME_SAMPLES 24000

/* The focus timer / stopwatch state machine. */
class PomodoroTimer {
public:
    int mode;
    int running;
    double remaining;
    double duration;
    double elapsed;
    int sessions;
    int just_finished;

    PomodoroTimer();
    double mode_duration(int which);
    const char *mode_name(int which);
    void fmt_mmss(double secs_f, char *out, int out_sz);
    void set_mode(int which);
    void reset_timer(void);
    void add_minute(void);
    void tick(double dt);
    double clock_seconds(void);
};

PomodoroTimer::PomodoroTimer() {
    this->mode = MODE_FOCUS;
    this->running = 0;
    this->remaining = 25.0 * 60.0;
    this->duration = 25.0 * 60.0;
    this->elapsed = 0.0;
    this->sessions = 0;
    this->just_finished = 0;
}

double PomodoroTimer::mode_duration(int which) {
    if (which == MODE_FOCUS) return 25.0 * 60.0;
    if (which == MODE_SHORT) return 5.0 * 60.0;
    if (which == MODE_LONG) return 15.0 * 60.0;
    return 0.0;
}

const char *PomodoroTimer::mode_name(int which) {
    if (which == MODE_FOCUS) return "DEEP FOCUS";
    if (which == MODE_SHORT) return "SHORT BREAK";
    if (which == MODE_LONG) return "LONG BREAK";
    return "STOPWATCH";
}

void PomodoroTimer::fmt_mmss(double secs_f, char *out, int out_sz) {
    long total = (long)ceil(secs_f);
    if (total < 0) total = 0;
    long mins = total / 60;
    long secs = total % 60;
    snprintf(out, (size_t)out_sz, "%02ld:%02ld", mins, secs);
}

void PomodoroTimer::set_mode(int which) {
    this->mode = which;
    this->running = 0;
    this->just_finished = 0;
    this->duration = this->mode_duration(which);
    this->remaining = this->duration;
    this->elapsed = 0.0;
}

void PomodoroTimer::reset_timer(void) {
    this->running = 0;
    this->just_finished = 0;
    this->remaining = this->duration;
    this->elapsed = 0.0;
}

void PomodoroTimer::add_minute(void) {
    if (this->mode == MODE_STOPWATCH)
        return;
    this->remaining += 60.0;
    if (this->remaining > this->duration)
        this->duration = this->remaining;
}

void PomodoroTimer::tick(double dt) {
    this->just_finished = 0;
    if (!this->running || dt <= 0.0)
        return;
    if (this->mode == MODE_STOPWATCH) {
        this->elapsed += dt;
        return;
    }
    this->remaining -= dt;
    if (this->remaining <= 0.0) {
        this->remaining = 0.0;
        this->running = 0;
        this->just_finished = 1;
        if (this->mode == MODE_FOCUS) {
            this->sessions++;
            if (this->sessions % 4 == 0)
                this->set_mode(MODE_LONG);
            else
                this->set_mode(MODE_SHORT);
            this->just_finished = 1;
        } else {
            this->set_mode(MODE_FOCUS);
            this->just_finished = 1;
        }
    }
}

double PomodoroTimer::clock_seconds(void) {
    if (this->mode == MODE_STOPWATCH)
        return this->elapsed;
    return this->remaining;
}

/* Completion chime: a fading three-note sine chord on an SDL3 audio stream. */
class Chime {
public:
    SDL_AudioStream *stream;
    int ok;

    Chime();
    void synthesize(float *pcm);
    void open(void);
    void play(void);
    void close(void);
};

Chime::Chime() {
    this->stream = NULL;
    this->ok = 0;
}

void Chime::synthesize(float *pcm) {
    for (int i = 0; i < CHIME_SAMPLES; i++) {
        double t = (double)i / (double)CHIME_RATE;
        double u = (double)i / (double)CHIME_SAMPLES;
        double env = (1.0 - u) * (1.0 - u);
        double s = 0.5 * sin(2.0 * M_PI * 523.25 * t) + 0.35 * sin(2.0 * M_PI * 659.25 * t) +
                   0.25 * sin(2.0 * M_PI * 783.99 * t);
        pcm[i] = (float)(s * 0.25 * env);
    }
}

void Chime::open(void) {
    this->stream = NULL;
    this->ok = 0;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        return;
    SDL_AudioSpec spec;
    SDL_zero(spec);
    spec.format = SDL_AUDIO_F32;
    spec.channels = 1;
    spec.freq = CHIME_RATE;
    this->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (this->stream == NULL)
        return;
    SDL_ResumeAudioStreamDevice(this->stream);
    this->ok = 1;
}

void Chime::play(void) {
    if (!this->ok || this->stream == NULL)
        return;
    float pcm[CHIME_SAMPLES];
    this->synthesize(pcm);
    SDL_PutAudioStreamData(this->stream, pcm, (int)sizeof(pcm));
}

void Chime::close(void) {
    if (this->stream != NULL) {
        SDL_DestroyAudioStream(this->stream);
        this->stream = NULL;
    }
    this->ok = 0;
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
    PomodoroTimer t;
    t.set_mode(MODE_FOCUS);
    char buf[32];

    t.fmt_mmss(1500.0, buf, sizeof(buf));
    check(strcmp(buf, "25:00") == 0, "fmt 1500 -> 25:00");
    t.fmt_mmss(65.0, buf, sizeof(buf));
    check(strcmp(buf, "01:05") == 0, "fmt 65 -> 01:05");
    t.fmt_mmss(0.0, buf, sizeof(buf));
    check(strcmp(buf, "00:00") == 0, "fmt 0 -> 00:00");

    t.running = 1;
    t.tick(1500.0);
    check(t.just_finished && t.sessions == 1 && t.mode == MODE_SHORT,
          "focus completion increments sessions and enters short break");

    for (int i = 0; i < 3; i++)
        t.sessions = i + 1;
    t.set_mode(MODE_FOCUS);
    t.sessions = 3;
    t.running = 1;
    t.tick(1500.0);
    check(t.sessions == 4 && t.mode == MODE_LONG, "fourth focus enters long break");

    t.set_mode(MODE_LONG);
    t.running = 1;
    t.tick(t.duration + 1.0);
    check(t.mode == MODE_FOCUS, "long break returns to focus");

    t.set_mode(MODE_FOCUS);
    t.add_minute();
    check(fabs(t.remaining - 1560.0) < 1e-6, "add_minute adds 60s");
    t.reset_timer();
    check(fabs(t.remaining - t.duration) < 1e-6 && fabs(t.duration - 1560.0) < 1e-6 && !t.running, "reset restores duration");

    t.set_mode(MODE_STOPWATCH);
    t.running = 1;
    t.tick(12.5);
    check(fabs(t.elapsed - 12.5) < 1e-6, "stopwatch tick");

    Chime probe;
    float pcm[CHIME_SAMPLES];
    probe.synthesize(pcm);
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

/* ---------------- app ---------------- */

class PomodoroApp {
public:
    PomodoroTimer timer;
    int demo;
    double dt;

    PomodoroApp();
    void command(char **tok, int nt);
    void update(double delta);
    int ui(Cui *c, Chime *chime);
};

PomodoroApp::PomodoroApp() {
    this->demo = 0;
    this->dt = 0.0;
    this->timer = PomodoroTimer();
    this->timer.set_mode(MODE_FOCUS);
}

void PomodoroApp::command(char **tok, int nt) {
    if (nt >= 1 && strcmp(tok[0], "state") == 0) {
        char buf[32];
        this->timer.fmt_mmss(this->timer.clock_seconds(), buf, sizeof(buf));
        printf("STATE {\"mode\":\"%s\",\"time\":\"%s\",\"running\":%s,\"sessions\":%d,\"remaining\":%.3f}\n",
               this->timer.mode_name(this->timer.mode), buf, this->timer.running ? "true" : "false",
               this->timer.sessions, this->timer.remaining);
        fflush(stdout);
    }
}

void PomodoroApp::update(double delta) {
    if (this->demo)
        return;
    this->timer.tick(delta > 0.25 ? 0.25 : delta);
}

int PomodoroApp::ui(Cui *c, Chime *chime) {
    CuiButtonStyle tab_idle;
    tab_idle.set(cui_rgb(35, 42, 56), cui_rgb(48, 57, 76), cui_rgb(28, 33, 44),
                 cui_rgb(152, 168, 190), cui_rgb(255, 255, 255));
    CuiButtonStyle tab_active;
    tab_active.set(cui_rgb(62, 78, 108), cui_rgb(78, 96, 130), cui_rgb(52, 66, 92),
                   cui_rgb(248, 250, 252), cui_rgb(255, 255, 255));
    CuiButtonStyle start_btn;
    start_btn.set(cui_rgb(16, 165, 114), cui_rgb(24, 192, 134), cui_rgb(12, 135, 92),
                  cui_rgb(248, 250, 252), cui_rgb(255, 255, 255));
    CuiButtonStyle pause_btn;
    pause_btn.set(cui_rgb(217, 119, 6), cui_rgb(245, 158, 11), cui_rgb(180, 83, 9),
                  cui_rgb(248, 250, 252), cui_rgb(255, 255, 255));
    CuiButtonStyle sec_btn;
    sec_btn.set(cui_rgb(48, 56, 74), cui_rgb(64, 74, 96), cui_rgb(36, 42, 56),
                cui_rgb(248, 250, 252), cui_rgb(255, 255, 255));
    CuiColor white = cui_rgb(248, 250, 252);
    CuiColor dim = cui_rgb(152, 168, 190);

    c->clear(cui_rgb(18, 22, 31));

    double px = 16.0, py = 14.0, gapx = 8.0, gapy = 10.0;
    double w = (double)c->lw - px * 2.0;
    double content_h = (double)c->lh - py * 2.0;
    double y = py;

    /* Mode selector */
    double tab_w = (w - gapx * 3.0) / 4.0;
    double tab_h = 36.0;
    const char *tabs[4];
    tabs[0] = "Focus";
    tabs[1] = "Short";
    tabs[2] = "Long";
    tabs[3] = "Watch";
    CuiColor tab_ring[4];
    tab_ring[0] = cui_rgb(244, 94, 94);
    tab_ring[1] = cui_rgb(52, 211, 153);
    tab_ring[2] = cui_rgb(96, 165, 250);
    tab_ring[3] = cui_rgb(250, 204, 21);
    for (int i = 0; i < 4; i++) {
        CuiButtonStyle *bst = this->timer.mode == i ? &tab_active : &tab_idle;
        if (c->button(px + (double)i * (tab_w + gapx), y, tab_w, tab_h, tabs[i], 16, bst))
            this->timer.set_mode(i);
    }
    /* active mode underline accent */
    c->rrect(px + (double)this->timer.mode * (tab_w + gapx), y + tab_h - 3.0, tab_w, 3.0, 1.5,
             tab_ring[this->timer.mode], 255);
    y += tab_h + gapy;

    CuiColor accent = tab_ring[this->timer.mode];

    /* Status header */
    double head_h = 28.0;
    c->text((int)px, (int)(y + 5.0), 16, this->timer.mode_name(this->timer.mode), accent);
    char sess[48];
    snprintf(sess, sizeof(sess), "Sessions: %d", this->timer.sessions);
    c->text_r((int)(px + w), (int)(y + 5.0), 16, sess, dim);
    y += head_h + gapy;

    /* Ring canvas */
    double ring_h = content_h - (y - py) - (44.0 + 38.0 + gapy * 2.0);
    if (ring_h < 180.0) ring_h = 180.0;
    double cx = px + w * 0.5;
    double cy = y + ring_h * 0.5;
    double radius = (w < ring_h ? w : ring_h) * 0.36;
    if (radius > 130.0) radius = 130.0;
    c->circle(cx, cy, radius, cui_rgb(24, 29, 41), 255);
    c->arc(cx, cy, radius, 10.0, 0.0, 2.0 * M_PI, cui_rgb(42, 50, 68), 255);

    double frac = 0.0;
    if (this->timer.mode == MODE_STOPWATCH) {
        frac = fmod(this->timer.elapsed / 60.0, 1.0);
        if (frac < 0.0) frac = 0.0;
    } else if (this->timer.duration > 0.0) {
        frac = (this->timer.duration - this->timer.remaining) / this->timer.duration;
        if (frac < 0.0) frac = 0.0;
        if (frac > 1.0) frac = 1.0;
    }
    double start_ang = -M_PI * 0.5;
    if (frac > 0.005)
        c->arc(cx, cy, radius, 10.0, start_ang, start_ang + 2.0 * M_PI * frac, accent, 255);

    char tbuf[32];
    this->timer.fmt_mmss(this->timer.clock_seconds(), tbuf, sizeof(tbuf));
    int time_px = (int)(radius * 0.42);
    if (time_px < 28) time_px = 28;
    if (time_px > 48) time_px = 48;
    c->text_c((int)cx, (int)(cy - (double)time_px * 0.62), time_px, tbuf, white);
    c->text_c((int)cx, (int)(cy + radius * 0.22), 14, this->timer.running ? "RUNNING" : "PAUSED", accent);

    y += ring_h + gapy;

    /* Controls */
    double bw = (w - gapx) / 2.0;
    double bh = 44.0;
    if (this->timer.running) {
        if (c->button(px, y, bw, bh, "Pause", 18, &pause_btn))
            this->timer.running = 0;
    } else {
        if (c->button(px, y, bw, bh, "Start", 18, &start_btn))
            this->timer.running = 1;
    }
    if (c->button(px + bw + gapx, y, bw, bh, "Reset", 18, &sec_btn))
        this->timer.reset_timer();
    y += bh + gapy;

    double bh2 = 38.0;
    if (c->button(px, y, bw, bh2, "+1 Min", 16, &sec_btn))
        this->timer.add_minute();
    if (c->button(px + bw + gapx, y, bw, bh2, "Next Mode", 16, &sec_btn))
        this->timer.set_mode((this->timer.mode + 1) % 4);

    /* Keyboard shortcuts */
    if (c->key_pressed(SDLK_ESCAPE))
        c->quit = 1;
    if (c->key_pressed(SDLK_SPACE))
        this->timer.running = !this->timer.running;
    if (c->key_pressed(SDLK_R))
        this->timer.reset_timer();

    /* Tick with wall-clock dt (clamped) */
    if (this->dt > 0.0) {
        int was_running = this->timer.running;
        this->update(this->dt);
        if (was_running && this->timer.just_finished && chime != NULL)
            chime->play();
    }
    return 0;
}

static void pom_cmd(void *ctx, char **tok, int nt) {
    PomodoroApp *app = (PomodoroApp *)ctx;
    app->command(tok, nt);
}

int main(int argc, char **argv) {
    PomodoroApp app;
    app.timer.set_mode(MODE_FOCUS);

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

    Cui c = Cui();
    if (!c.open_mode("C+ Pomodoro", 420, 520, 1, bench > 0 ? 0 : 1)) {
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
        c.script_load(script);

    Chime chime;
    if (!shot && !script && !mute && !bench)
        chime.open();

    Uint64 bench_start = SDL_GetPerformanceCounter();
    double prev_time = 0.0;
    while (!c.quit) {
        c.begin_frame();
        if (c.script_active)
            c.script_step();
        c.pump();
        c.sync_size();
        app.dt = c.now - prev_time;
        prev_time = c.now;
        app.ui(&c, &chime);
        if (shot != nullptr && !c.script_active && c.frame_count == c.frames_limit - 1)
            c.shot_pending = 1;
        c.end_frame();
        if (c.frames_limit > 0 && c.frame_count >= c.frames_limit)
            break;
    }
    double bench_sec = (double)(SDL_GetPerformanceCounter() - bench_start) / (double)c.freq;
    if (bench > 0) {
        int rendered = c.frame_count > 0 ? c.frame_count : 1;
        double ms = bench_sec * 1000.0 / (double)rendered;
        printf("{\"frames\":%d,\"ms_per_frame\":%.4f,\"fps\":%.2f}\n", rendered, ms, 1000.0 / ms);
    }
    chime.close();
    c.close();
    return 0;
}
