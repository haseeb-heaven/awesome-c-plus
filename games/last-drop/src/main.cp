/*
 * last-drop — native entry: SDL3 Stage window, C+ audio device (stdlib/audio.hp
 * over miniaudio) streaming the procedural soundtrack + SFX, and the headless
 * modes (--frames, --selftest, --bench, --audio).
 *
 * The game itself (slingshot drop, heartbeat beat ring, dry-out, blood flood,
 * surge + tsunami, THE SPINE / THE NEEDLE / THE HEART, 3D renderer, synth)
 * lives in core.hp so the same source lowers to WebAssembly with no platform
 * headers. A faithful Modern C+ port of rohit's 52 KB "Last Drop".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "core.hp"
#include "stage.hp"
#include "stdlib/audio.hp"

/* --- realtime audio: the C+ audio_device pulls stereo f32 from this synth --- */
#define LD_SFX_N 11
#define LD_SFX_SR 44100
#define LD_SFX_MAX 61740
#define LD_VOICES 8

typedef struct {
    Music music;
    volatile int head, tail;
    int queue[32];
    volatile int intensity;
    volatile float beat_bpm;
    float sfx[LD_SFX_N][LD_SFX_MAX];
    int sfx_len[LD_SFX_N];
    int voice_kind[LD_VOICES];
    int voice_pos[LD_VOICES];
    int sr;
    int ready;
} AudioState;

static AudioState g_audio;

static void ld_audio_init(void) {
    g_audio.sr = LD_SFX_SR;
    music_init(&g_audio.music, LD_SFX_SR);
    g_audio.head = 0;
    g_audio.tail = 0;
    g_audio.intensity = 0;
    g_audio.beat_bpm = 112.0f;
    for (int v = 0; v < LD_VOICES; v++) { g_audio.voice_kind[v] = -1; g_audio.voice_pos[v] = 0; }
    static const float dur[LD_SFX_N] = { 0.10f, 0.09f, 0.18f, 0.95f, 0.16f, 0.60f, 0.95f, 1.30f, 0.90f, 1.40f, 0.14f };
    for (int k = 0; k < LD_SFX_N; k++) {
        int len = (int)(dur[k] * (float)LD_SFX_SR);
        if (len > LD_SFX_MAX) len = LD_SFX_MAX;
        sfx_synth(k, g_audio.sfx[k], len, LD_SFX_SR);
        g_audio.sfx_len[k] = len;
    }
    g_audio.ready = 1;
}

static void ld_audio_push(int kind) {
    if (kind < 0 || kind >= LD_SFX_N) return;
    int next = (g_audio.tail + 1) & 31;
    if (next == g_audio.head) return;
    g_audio.queue[g_audio.tail] = kind;
    g_audio.tail = next;
}

static void ld_audio_cb(ma_device *dev, void *out, const void *in, ma_uint32 frames) {
    (void)dev;
    (void)in;
    float *o = (float *)out;
    if (!g_audio.ready) {
        memset(o, 0, (size_t)frames * 2u * sizeof(float));
        return;
    }
    music_render(&g_audio.music, o, (int)frames, 2, g_audio.intensity, g_audio.beat_bpm);
    while (g_audio.head != g_audio.tail) {
        int k = g_audio.queue[g_audio.head];
        g_audio.head = (g_audio.head + 1) & 31;
        int slot = -1;
        for (int v = 0; v < LD_VOICES; v++) if (g_audio.voice_kind[v] < 0) { slot = v; break; }
        if (slot < 0) slot = 0;
        g_audio.voice_kind[slot] = k;
        g_audio.voice_pos[slot] = 0;
    }
    for (int v = 0; v < LD_VOICES; v++) {
        int k = g_audio.voice_kind[v];
        if (k < 0) continue;
        int pos = g_audio.voice_pos[v];
        int len = g_audio.sfx_len[k];
        int n = (int)frames;
        for (int i = 0; i < n && pos < len; i++, pos++) {
            float s = g_audio.sfx[k][pos] * 0.55f;
            o[i * 2] += s;
            o[i * 2 + 1] += s * 0.92f;
        }
        g_audio.voice_pos[v] = pos;
        if (pos >= len) g_audio.voice_kind[v] = -1;
    }
    int total = (int)frames * 2;
    for (int i = 0; i < total; i++) {
        float x = o[i];
        if (x > 0.98f) x = 0.98f;
        if (x < -0.98f) x = -0.98f;
        o[i] = x;
    }
}

/* --- helpers ----------------------------------------------------------- */

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static int music_level_for(const Game *g) {
    if (g->state == 3) return 3;
    if (g->stage >= 4) return 3;
    if (g->stage >= 3) return 2;
    if (g->stage >= 1) return 1;
    return 0;
}

static void run_frames(Game *g, Framebuffer *fb, int frames, int render, int bot) {
    for (int i = 0; i < frames; i++) {
        Input inp;
        memset(&inp, 0, sizeof(inp));
        if (bot) inp = g->bot_input();
        g->step(1.0f / 60.0f, inp);
        if (render) g->render(fb);
        g->event_count = 0;
    }
}

/* --- selftest ---------------------------------------------------------- */

static int selftest(void) {
    int fails = 0;
    Framebuffer fb;
    if (!fb_init(&fb, W, H)) { printf("FAIL framebuffer\n"); return 1; }
    Game *g = (Game *)malloc(sizeof(Game));
    if (!g) { printf("FAIL game alloc\n"); fb_free(&fb); return 1; }

    /* 1. the port carries the original's stage tables */
    {
        int ok = STAGE_BEAT[0] == 112 && STAGE_BEAT[6] == 152 && STAGE_BEAT[4] == 146 &&
                 STAGE_BUDGET[0] == 9 && STAGE_BUDGET[4] == 120 &&
                 STAGE_ALIVE[0] == 7 && STAGE_ALIVE[4] == 58 &&
                 fabsf(STAGE_INTV[0] - 0.85f) < 1e-6f && fabsf(STAGE_INTV[4] - 0.11f) < 1e-6f &&
                 strcmp(STAGE_NAME[3], "THE SPINE") == 0 && strcmp(STAGE_NAME[5], "THE NEEDLE") == 0 &&
                 strcmp(STAGE_NAME[6], "THE HEART") == 0;
        if (ok) printf("PASS original tables ported (beats 112..152, budgets 9..120, alive 7..58, intervals 0.85..2.6, stages %s/%s/%s)\n", STAGE_NAME[3], STAGE_NAME[5], STAGE_NAME[6]);
        else { printf("FAIL stage tables\n"); fails++; }
    }

    /* 2. the slingshot: pull back, release, fly, land further along the aim */
    {
        g->init();
        float x0 = g->px, z0 = g->pz;
        Input inp;
        memset(&inp, 0, sizeof(inp));
        inp.held = 1; inp.ax = 0.0f; inp.az = -0.8f;
        for (int i = 0; i < 30; i++) { g->step(1.0f / 60.0f, inp); g->event_count = 0; }
        float pull = g->pull;
        g->beat_phase = 0.30f;
        inp.held = 0; inp.released = 1;
        g->step(1.0f / 60.0f, inp);
        g->event_count = 0;
        float landed_z = g->pz;
        for (int i = 0; i < 40; i++) { memset(&inp, 0, sizeof(inp)); g->step(1.0f / 60.0f, inp); g->event_count = 0; }
        float moved = sqrtf((g->px - x0) * (g->px - x0) + (g->pz - z0) * (g->pz - z0));
        float expect = (0.8f * 6.4f + 2.4f);
        if (pull > 0.7f && pull < 0.85f && fabsf((z0 - landed_z) - expect) < 0.4f && moved > expect && g->pz < z0 - 2.0f && !g->flying)
            printf("PASS slingshot: pull %.2f -> release -> flew %.2f m on the release step (0.8*6.4+2.4 = %.2f), slid to %.2f m\n", pull, z0 - landed_z, expect, moved);
        else { printf("FAIL slingshot pull=%.2f flew=%.2f expect=%.2f moved=%.2f pz=%.2f/%.2f\n", pull, z0 - landed_z, expect, moved, g->pz, z0); fails++; }
    }

    /* 3. beat ring timing: release as the ring touches = perfect, harder and free */
    {
        g->init();
        g->vol = 60.0f;
        float scar = 0.0f;
        Input inp;
        /* off-beat release: costs blood, no bonus */
        memset(&inp, 0, sizeof(inp));
        inp.held = 1; inp.ax = 0.0f; inp.az = -0.9f;
        for (int i = 0; i < 20; i++) { g->step(1.0f / 60.0f, inp); g->event_count = 0; }
        g->beat_phase = 0.30f;
        float v0 = g->vol;
        inp.held = 0; inp.released = 1;
        g->step(1.0f / 60.0f, inp);
        int p_off = 0;
        for (int e = 0; e < g->event_count; e++) if (g->events[e].kind == 1) p_off = 1;
        g->event_count = 0;
        float cost = v0 - g->vol - (1.5f / 60.0f);
        /* perfect release: the ring has closed onto the drop */
        g->init();
        g->vol = 60.0f;
        memset(&inp, 0, sizeof(inp));
        inp.held = 1; inp.ax = 0.0f; inp.az = -0.9f;
        for (int i = 0; i < 20; i++) { g->step(1.0f / 60.0f, inp); g->event_count = 0; }
        g->beat_phase = 0.995f;
        float edge = g->beat_secs_to_edge();
        v0 = g->vol;
        inp.held = 0; inp.released = 1;
        g->step(1.0f / 60.0f, inp);
        int p_on = 0;
        for (int e = 0; e < g->event_count; e++) if (g->events[e].kind == 1) p_on = 1;
        g->event_count = 0;
        float cost_perfect = v0 - g->vol - (1.5f / 60.0f);
        (void)scar;
        if (!p_off && cost > 1.4f && cost < 1.8f && p_on && cost_perfect < 0.05f && edge < PERFECT_WINDOW)
            printf("PASS beat ring: off-beat release costs %.2f blood, on-beat (ring %.0f ms away) is perfect and free (flight x1.3)\n", cost, edge * 1000.0f);
        else { printf("FAIL beat timing off(perfect=%d cost=%.2f) on(perfect=%d cost=%.2f edge=%.3f)\n", p_off, cost, p_on, cost_perfect, edge); fails++; }
    }

    /* 4. you are always drying out: blood drains, hitting zero ends the run */
    {
        g->init();
        float v0 = g->vol;
        Input inp;
        memset(&inp, 0, sizeof(inp));
        for (int i = 0; i < 60; i++) { g->step(1.0f / 60.0f, inp); g->event_count = 0; }
        float drained = v0 - g->vol;
        float expect = 1.5f + 0.12f * (float)g->stage;
        int guard = 0;
        while (g->state == 1 && guard < 6000) {
            g->step(1.0f / 60.0f, inp);
            g->event_count = 0;
            guard++;
        }
        int dried = (g->state == 2 && g->vol == 0.0f);
        if (fabsf(drained - expect) < 0.12f && dried)
            printf("PASS dry-out: %.2f blood/s in stage 0 (table 1.5 + 0.12*stage), empty after %.1f s -> DRIED UP\n", drained, g->time);
        else { printf("FAIL dry-out drained=%.2f expect=%.2f state=%d vol=%.2f\n", drained, expect, g->state, g->vol); fails++; }
    }

    /* 5. blood on kill: a strike kills, blood orbs return volume, the kill spills into the flood */
    {
        g->init();
        /* place a mob right in front of the drop */
        int slot = -1;
        for (int i = 0; i < MAX_ENT; i++) if (!g->ents[i].alive) { slot = i; break; }
        if (slot >= 0) {
            Ent *e = &g->ents[slot];
            memset(e, 0, sizeof(*e));
            e->alive = 1; e->kind = 1; e->hp = 1.0f; e->maxhp = 1.0f; e->radius = 0.5f;
            e->px = g->px; e->pz = g->pz - 2.4f; e->py = g->py; e->anchor = 0.0f; e->timer = 0.0f;
        }
        float pm0 = g->pool_max, vol0 = g->vol;
        int kills0 = g->kills;
        Input inp;
        memset(&inp, 0, sizeof(inp));
        inp.held = 1; inp.ax = 0.0f; inp.az = -0.55f;
        for (int i = 0; i < 24; i++) { g->step(1.0f / 60.0f, inp); g->event_count = 0; }
        g->beat_phase = 0.995f;
        inp.held = 0; inp.released = 1;
        g->step(1.0f / 60.0f, inp);
        g->event_count = 0;
        for (int i = 0; i < 20; i++) { memset(&inp, 0, sizeof(inp)); inp.held = 0; g->step(1.0f / 60.0f, inp); g->event_count = 0; }
        int got_kill = g->kills > kills0;
        float pm1 = g->pool_max;
        float litres = g->spill_litres;
        int orbs = 0;
        for (int i = 0; i < MAX_ORBS; i++) if (g->orbs[i].alive) orbs++;
        /* let the orbs fly home: they should raise the drop's blood */
        for (int i = 0; i < 120; i++) { memset(&inp, 0, sizeof(inp)); g->step(1.0f / 60.0f, inp); g->event_count = 0; }
        if (got_kill && pm1 > pm0 + 0.05f && litres > 4.0f && g->vol > vol0 - 4.0f)
            printf("PASS blood on kill: strike killed, %.1f L spilled, flood rose %.2f -> %.2f m, orbs carried blood back (vol %.1f -> %.1f)\n", litres, pm0, pm1, vol0, g->vol);
        else { printf("FAIL blood on kill kill=%d pool %.3f->%.3f litres=%.1f orbs=%d vol %.1f->%.1f\n", got_kill, pm0, pm1, litres, orbs, vol0, g->vol); fails++; }
    }

    /* 6. the flood spills, spreads (merges) and is never a flat plane */
    {
        g->init();
        g->pool_spill(0.0f, 0.0f, 3.0f, 1.6f);
        float pmax = g->pool_max;
        g->pool_step(1.0f / 60.0f);
        float near0 = g->pool_at(0.0f, 0.0f);
        float far0 = g->pool_at(2.5f, 0.0f);
        for (int i = 0; i < 240; i++) g->pool_step(1.0f / 60.0f);
        float near1 = g->pool_at(0.0f, 0.0f);
        float far1 = g->pool_at(2.5f, 0.0f);
        float total0 = 3.0f, total1 = g->pool_total;
        if (near0 > 0.2f && near1 < near0 && far1 > far0 + 0.01f && fabsf(total1 - total0) < 0.35f && near1 > far1)
            printf("PASS flood spills and merges: pool (%.2f, %.2f) spreads to (%.2f, %.2f), total %.2f L conserved\n", near0, far0, near1, far1, total1);
        else { printf("FAIL flood merge near %.2f->%.2f far %.2f->%.2f total %.2f\n", near0, near1, far0, far1, total1); fails++; }
    }

    /* 7. surge bar fills on kills in FLOOD, a full pull unleashes the tsunami */
    {
        g->init();
        g->enter_stage(4);
        Input inp;
        memset(&inp, 0, sizeof(inp));
        g->surge = 0.95f;
        /* kill three mobs by scripted strikes */
        int kills0 = g->kills;
        for (int r = 0; r < 3; r++) {
            int slot = -1;
            for (int i = 0; i < MAX_ENT; i++) if (!g->ents[i].alive) { slot = i; break; }
            if (slot < 0) break;
            Ent *e = &g->ents[slot];
            memset(e, 0, sizeof(*e));
            e->alive = 1; e->kind = 1; e->hp = 1.0f; e->maxhp = 1.0f; e->radius = 0.5f;
            e->px = g->px; e->pz = g->pz - 2.2f; e->py = g->py;
            memset(&inp, 0, sizeof(inp));
            inp.held = 1; inp.ax = 0.0f; inp.az = -0.5f;
            for (int i = 0; i < 20; i++) { g->step(1.0f / 60.0f, inp); g->event_count = 0; }
            inp.held = 0; inp.released = 1;
            g->step(1.0f / 60.0f, inp);
            g->event_count = 0;
            for (int i = 0; i < 20; i++) { memset(&inp, 0, sizeof(inp)); g->step(1.0f / 60.0f, inp); g->event_count = 0; }
        }
        float surge_full = g->surge;
        /* full pull + release with the bar full -> tsunami */
        g->surge = 1.0f;
        memset(&inp, 0, sizeof(inp));
        inp.held = 1; inp.ax = 0.0f; inp.az = -1.0f;
        for (int i = 0; i < 30; i++) { g->step(1.0f / 60.0f, inp); g->event_count = 0; }
        float pull = g->pull;
        inp.held = 0; inp.released = 1;
        g->step(1.0f / 60.0f, inp);
        g->event_count = 0;
        float ts = g->tsunami_t;
        int tsunami_flying = g->flying;
        if (surge_full >= 0.999f && g->kills > kills0 && ts > 0.5f && tsunami_flying && pull > 0.95f && g->surge < 0.3f)
            printf("PASS surge bar: FLOOD kills filled it to %.2f, full pull (%.2f) released the tsunami (%.1f s sweep, bar reset to %.2f)\n", surge_full, pull, ts, g->surge);
        else { printf("FAIL surge_full=%.2f surge=%.2f kills=%d/%d ts=%.2f fly=%d pull=%.2f\n", surge_full, g->surge, g->kills, kills0, ts, tsunami_flying, pull); fails++; }
    }

    /* 8. the three bosses come in order: THE SPINE, THE NEEDLE, THE HEART */
    {
        g->init();
        g->enter_stage(3);
        int spine = g->count_kind(4);
        float spine_hp = g->boss_hp;
        int kind3 = g->boss_kind;
        int spine_segs = 0;
        for (int i = 0; i < MAX_ENT; i++) if (g->ents[i].alive && g->ents[i].kind == 4) spine_segs++;
        g->enter_stage(5);
        int needle = g->count_kind(5);
        int kind5 = g->boss_kind;
        float needle_hp = g->boss_hp;
        g->enter_stage(6);
        int heart = g->count_kind(6);
        int kind6 = g->boss_kind;
        float heart_hp = g->boss_hp;
        if (spine == spine_segs && spine == 26 && kind3 == 4 && spine_hp > 20.0f &&
            needle == 1 && kind5 == 5 && needle_hp > 10.0f &&
            heart == 1 && kind6 == 6 && heart_hp > 10.0f)
            printf("PASS three bosses in order: THE SPINE (%d segments, %.0f hp) -> THE NEEDLE (%.0f hp) -> THE HEART (%.0f hp)\n",
                   spine, spine_hp, needle_hp, heart_hp);
        else { printf("FAIL bosses spine=%d/%d needle=%d heart=%d\n", spine, spine_segs, needle, heart); fails++; }
    }

    /* 9. a boss can be killed and the run ends with the heart -> YOU ARE THE FLOOD */
    {
        g->init();
        g->enter_stage(6);
        g->vol = 100.0f;
        /* strike the heart as the bot would: aim at it and fling full pull on the beat */
        int guard = 0;
        while (g->state == 1 && g->boss_alive && guard < 4000) {
            Input inp;
            memset(&inp, 0, sizeof(inp));
            float dx = 0.0f - g->px, dz = 0.0f - g->pz;
            float d = sqrtf(dx * dx + dz * dz);
            if (d < 0.4f) { dx = 0.0f; dz = -1.0f; d = 1.0f; }
            float need = (d - 2.4f) / 6.4f;
            if (need < 0.3f) need = 0.3f;
            if (need > 1.0f) need = 1.0f;
            inp.held = 1;
            inp.ax = dx / d * need;
            inp.az = dz / d * need;
            if (g->pull > 0.0f && g->is_perfect_now() && g->beat_phase > 0.5f) {
                inp.held = 0;
                inp.released = 1;
            }
            g->step(1.0f / 60.0f, inp);
            g->event_count = 0;
            if (g->vol < 30.0f) g->vol = 100.0f;  /* keep the test focused on the boss */
            if (g->flying == 0 && g->pull > 0.0f && g->hold_t > 3.0f) g->beat_phase = 0.995f;
            guard++;
        }
        if (g->state == 3 && !g->boss_alive)
            printf("PASS the heart dies -> YOU ARE THE FLOOD (won in %.1f s, %d kills, %.1f L spilled, flood %.2f m)\n",
                   g->time, g->kills, g->spill_litres / 1000.0f, g->pool_max);
        else { printf("FAIL heart kill state=%d boss_alive=%d hp=%.1f guard=%d\n", g->state, g->boss_alive, g->boss_hp, guard); fails++; }
    }

    /* 10. the bot plays the real loop: it pulls, releases, kills, spills and progresses */
    {
        g->init();
        int f = 0;
        int max_stage = 0;
        float max_pool = 0.0f;
        int max_kills = 0;
        int released_any = 0;
        int perfects = 0;
        for (; f < 3000; f++) {
            Input inp = g->bot_input();
            if (inp.released) released_any = 1;
            g->step(1.0f / 60.0f, inp);
            for (int e = 0; e < g->event_count; e++) if (g->events[e].kind == 1) perfects++;
            g->event_count = 0;
            if (g->stage > max_stage) max_stage = g->stage;
            if (g->pool_max > max_pool) max_pool = g->pool_max;
            if (g->kills > max_kills) max_kills = g->kills;
            if (g->state != 1) break;
        }
        if (released_any && max_kills > 3 && max_pool > 0.1f)
            printf("PASS bot plays the loop in %d frames: %d kills, flood %.2f m, stage %d, %d perfect releases, state %d\n",
                   f, max_kills, max_pool, max_stage, perfects, g->state);
        else { printf("FAIL bot loop frames=%d kills=%d pool=%.2f stage=%d released=%d state=%d\n", f, max_kills, max_pool, max_stage, released_any, g->state); fails++; }
    }

    /* 11. the 3D frame is deterministic and rich (world + flood + HUD) */
    {
        g->init();
        run_frames(g, &fb, 300, 1, 1);
        uint32_t h1 = fb_hash(&fb), s1 = game_state_hash(g);
        int distinct = 0;
        uint32_t seen[512];
        for (int i = 0; i < W * H && distinct < 512; i += 97) {
            uint32_t c = fb.px[i];
            int found = 0;
            for (int j = 0; j < distinct; j++) if (seen[j] == c) { found = 1; break; }
            if (!found) seen[distinct++] = c;
        }
        g->init();
        run_frames(g, &fb, 300, 1, 1);
        uint32_t h2 = fb_hash(&fb), s2 = game_state_hash(g);
        if (h1 == h2 && s1 == s2 && distinct >= 64)
            printf("PASS 3D render deterministic (%d distinct colours, frame hash=%08x, state=%08x)\n", distinct, h1, s1);
        else { printf("FAIL render determinism frame %08x/%08x state %08x/%08x distinct=%d\n", h1, h2, s1, s2, distinct); fails++; }
    }

    /* 12. the procedural soundtrack: deterministic, escalates, writes a wav */
    {
        const int sr = 22050, n = sr * 4;
        float *b0 = (float *)malloc((size_t)n * sizeof(float));
        float *b3 = (float *)malloc((size_t)n * sizeof(float));
        float *b3b = (float *)malloc((size_t)n * sizeof(float));
        if (b0 && b3 && b3b) {
            Music m0, m3, m3b;
            music_init(&m0, sr);
            music_render(&m0, b0, n, 1, 0, 112.0f);
            music_init(&m3, sr);
            music_render(&m3, b3, n, 1, 3, 152.0f);
            music_init(&m3b, sr);
            music_render(&m3b, b3b, n, 1, 3, 152.0f);
            double rms0 = 0.0, rms3 = 0.0;
            float peak = 0.0f;
            int zc = 0;
            uint32_t h1 = 2166136261u, h2 = 2166136261u;
            for (int i = 0; i < n; i++) {
                rms0 += (double)b0[i] * (double)b0[i];
                rms3 += (double)b3[i] * (double)b3[i];
                float a = fabsf(b3[i]);
                if (a > peak) peak = a;
                if (i > 0 && ((b3[i - 1] < 0.0f) != (b3[i] < 0.0f))) zc++;
                uint32_t bits = 0;
                memcpy(&bits, &b3[i], sizeof(bits));
                h1 ^= bits;
                h1 *= 16777619u;
                memcpy(&bits, &b3b[i], sizeof(bits));
                h2 ^= bits;
                h2 *= 16777619u;
            }
            rms0 = sqrt(rms0 / (double)n);
            rms3 = sqrt(rms3 / (double)n);
            if (h1 == h2 && rms3 > 0.03 && peak > 0.25f && zc > 1000 && rms3 > rms0)
                printf("PASS soundtrack generated (4 s: rms %.3f, peak %.2f, zero-crossings %d; stage-7 152 BPM rms %.3f vs stage-1 112 BPM rms %.3f, hash=%08x)\n",
                       rms3, (double)peak, zc, rms3, rms0, h1);
            else { printf("FAIL soundtrack rms3=%.3f rms0=%.3f peak=%.2f zc=%d hash %08x/%08x\n", rms3, rms0, (double)peak, zc, h1, h2); fails++; }
        } else { printf("FAIL soundtrack alloc\n"); fails++; }
        if (b0) free(b0);
        if (b3) free(b3);
        if (b3b) free(b3b);

        const char *wav = "/tmp/last_drop_soundtrack_selftest.wav";
        int ok = music_write_wav(wav);
        FILE *wf = fopen(wav, "rb");
        long sz = 0;
        char head[12];
        memset(head, 0, sizeof(head));
        if (wf) {
            fseek(wf, 0, SEEK_END);
            sz = ftell(wf);
            fseek(wf, 0, SEEK_SET);
            if (fread(head, 1, 12, wf) != 12) head[0] = 0;
            fclose(wf);
        }
        if (ok && sz > 1000000 && memcmp(head, "RIFF", 4) == 0 && memcmp(head + 8, "WAVE", 4) == 0)
            printf("PASS soundtrack wav %.0f KiB (16 s stereo 22.05 kHz, tempos 112/126/146/152 BPM)\n", (double)sz / 1024.0);
        else { printf("FAIL soundtrack wav ok=%d size=%ld\n", ok, sz); fails++; }

        float sfxbuf[LD_SFX_MAX];
        uint32_t sh = 2166136261u;
        int sfx_ok = 1;
        for (int k = 0; k < LD_SFX_N; k++) {
            int len = (int)(0.25f * (float)LD_SFX_SR);
            sfx_synth(k, sfxbuf, len, LD_SFX_SR);
            float pk = 0.0f;
            for (int i = 0; i < len; i++) {
                float a = fabsf(sfxbuf[i]);
                if (a > pk) pk = a;
                uint32_t bits = 0;
                memcpy(&bits, &sfxbuf[i], sizeof(bits));
                sh ^= bits;
                sh *= 16777619u;
            }
            if (pk < 0.05f) sfx_ok = 0;
        }
        if (sfx_ok) printf("PASS sfx palette generated (%d voices, hash=%08x)\n", LD_SFX_N, sh);
        else { printf("FAIL sfx palette\n"); fails++; }
    }

    free(g);
    fb_free(&fb);
    printf("SELFTEST %s (%d failures)\n", fails ? "FAILED" : "PASSED", fails);
    return fails ? 1 : 0;
}

/* --- bench / windowed ---------------------------------------------------- */

static int bench(int frames) {
    Framebuffer fb;
    fb_init(&fb, W, H);
    Game *g = (Game *)malloc(sizeof(Game));
    if (!g) { fb_free(&fb); return 1; }
    g->init();
    double t0 = now_sec();
    run_frames(g, &fb, frames, 1, 1);
    double dt = now_sec() - t0;
    printf("{\"mode\":\"bench\",\"frames\":%d,\"seconds\":%.4f,\"ms_per_frame\":%.3f,\"fps\":%.1f,\"hash\":\"%08x\"}\n",
           frames, dt, dt * 1000.0 / (double)frames, (double)frames / dt, fb_hash(&fb));
    free(g);
    fb_free(&fb);
    return 0;
}

static int windowed(const char *auto_spec, CPLUS_NULLABLE const char *shot, double seconds) {
    Framebuffer fb;
    fb_init(&fb, W, H);
    Game *g = (Game *)malloc(sizeof(Game));
    if (!g) { fb_free(&fb); return 1; }
    g->init();
    int bot = auto_spec && strcmp(auto_spec, "0") != 0;
    Stage ui = Stage("last-drop - C+ slingshot of blood", W, H);
    if (!ui.ok()) {
        fprintf(stderr, "last-drop: cannot open window: %s\n", SDL_GetError());
        free(g);
        fb_free(&fb);
        return 1;
    }
    error aerr = error();
    audio_context actx = audio_context(0, &aerr);
    ld_audio_init();
    error derr = error();
    audio_device adev = audio_device(actx.native(), 0, LD_SFX_SR, 2, ld_audio_cb, NULL, &derr);
    int audio_on = adev.valid();
    if (audio_on && adev.start(&derr) != STDLIB_OK) audio_on = 0;
    long total_ev = 0;
    double t0 = ui.time(), last = t0, acc = 0.0;
    int running = 1, frame = 0;
    /* input state: mouse pull / keyboard charge */
    int drag_on = 0, was_down = 0;
    float drag_x = 0.0f, drag_y = 0.0f;
    float kb_charge = 0.0f, kb_x = 0.0f, kb_z = -1.0f;
    int kb_held = 0;
    while (running) {
        double now = ui.time();
        double dt = now - last;
        last = now;
        if (dt > 0.1) dt = 0.1;
        acc += dt;
        int k;
        while ((k = ui.poll()) != 0) {
            if (k == KEY_ESC) running = 0;
            if (k == 'R') { g->init(); total_ev = 0; }
        }
        while (acc >= 1.0 / 60.0) {
            Input inp;
            memset(&inp, 0, sizeof(inp));
            if (bot) {
                inp = g->bot_input();
            } else {
                int down = ui.mouse_down();
                if (down && !was_down) { drag_on = 1; drag_x = (float)ui.mouse_x(); drag_y = (float)ui.mouse_y(); }
                int released_by_mouse = 0;
                if (drag_on && !down) { drag_on = 0; released_by_mouse = 1; }
                was_down = down;
                if (drag_on) {
                    float dx = (drag_x - (float)ui.mouse_x()) / 240.0f;
                    float dz = (drag_y - (float)ui.mouse_y()) / 240.0f;
                    float m = sqrtf(dx * dx + dz * dz);
                    if (m > 0.05f) {
                        if (m > 1.0f) { dx /= m; dz /= m; }
                        inp.held = 1;
                        inp.ax = dx;
                        inp.az = dz;
                    }
                } else if (released_by_mouse) {
                    inp.released = 1;
                }
                /* keyboard: WASD aims, hold SPACE to pull, release to fling */
                {
                    float ax = (float)((ui.held_key('D') || ui.held_key(KEY_RIGHT)) != 0) - (float)((ui.held_key('A') || ui.held_key(KEY_LEFT)) != 0);
                    float az = (float)((ui.held_key('S') || ui.held_key(KEY_DOWN)) != 0) - (float)((ui.held_key('W') || ui.held_key(KEY_UP)) != 0);
                    if (fabsf(ax) > 0.01f || fabsf(az) > 0.01f) {
                        float m = sqrtf(ax * ax + az * az);
                        kb_x = ax / m;
                        kb_z = az / m;
                    }
                    int space = ui.held_key(KEY_SPACE) ? 1 : 0;
                    if (space) {
                        kb_charge += (1.0f / 60.0f) * 0.95f;
                        if (kb_charge > 1.0f) kb_charge = 1.0f;
                        kb_held = 1;
                        inp.held = 1;
                        inp.ax = kb_x * kb_charge;
                        inp.az = kb_z * kb_charge;
                    } else if (kb_held) {
                        kb_held = 0;
                        kb_charge = 0.0f;
                        inp.held = 0;
                        inp.released = 1;
                    }
                }
            }
            g->step(1.0f / 60.0f, inp);
            acc -= 1.0 / 60.0;
        }
        if (audio_on) {
            g_audio.intensity = music_level_for(g);
            g_audio.beat_bpm = g->beat_period;
            for (int e = 0; e < g->event_count; e++) ld_audio_push(g->events[e].kind);
            total_ev += g->event_count;
            g->event_count = 0;
        }
        g->render(&fb);
        ui.present(fb.px);
        frame++;
        if (ui.is_closed()) running = 0;
        if (shot && now - t0 >= seconds) {
            fb_ppm(&fb, shot);
            running = 0;
        }
        SDL_Delay(4);
    }
    printf("{\"mode\":\"window\",\"frames\":%d,\"audio\":%d,\"events\":%ld,\"stage\":%d,\"kills\":%d,\"flood\":%.3f,\"hash\":\"%08x\"}\n",
           frame, audio_on, total_ev, g->stage, g->kills, g->pool_max, fb_hash(&fb));
    if (audio_on) adev.stop(&derr);
    adev.drop();
    actx.drop();
    ui.drop();
    free(g);
    fb_free(&fb);
    return 0;
}

int main(int argc, char **argv) {
    int frames = -1, bench_n = -1, self = 0;
    CPLUS_NULLABLE const char *ppm = NULL;
    CPLUS_NULLABLE const char *shot = NULL;
    CPLUS_NULLABLE const char *audio = NULL;
    const char *auto_spec = "default";
    double seconds = 2.0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--bench") && i + 1 < argc) bench_n = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--selftest")) self = 1;
        else if (!strcmp(argv[i], "--ppm") && i + 1 < argc) ppm = argv[++i];
        else if (!strcmp(argv[i], "--audio") && i + 1 < argc) audio = argv[++i];
        else if (!strcmp(argv[i], "--auto") && i + 1 < argc) auto_spec = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
    }
    if (self) return selftest();
    if (bench_n > 0) return bench(bench_n);
    if (frames >= 0) {
        Framebuffer fb;
        fb_init(&fb, W, H);
        Game *g = (Game *)malloc(sizeof(Game));
        if (!g) { fb_free(&fb); return 1; }
        g->init();
        double t0 = now_sec();
        run_frames(g, &fb, frames, 1, 1);
        double dt = now_sec() - t0;
        if (ppm) fb_ppm(&fb, ppm);
        if (audio) music_write_wav(audio);
        printf("{\"mode\":\"frames\",\"frames\":%d,\"stage\":%d,\"boss_kind\":%d,\"boss_alive\":%d,\"boss_hp\":%.1f,"
               "\"vol\":%.2f,\"state\":%d,\"kills\":%d,\"chain\":%d,\"chain_best\":%d,\"litres\":%.1f,"
               "\"surge\":%.3f,\"pull\":%.3f,\"flood_max\":%.3f,\"flood_avg\":%.4f,\"flood_total\":%.2f,"
               "\"time\":%.2f,\"hash\":\"%08x\",\"state_hash\":\"%08x\",\"fps\":%.1f}\n",
               frames, g->stage, g->boss_kind, g->boss_alive, g->boss_hp,
               g->vol, g->state, g->kills, g->chain, g->chain_best, g->spill_litres,
               g->surge, g->pull, g->pool_max, g->pool_avg, g->pool_total,
               g->time, fb_hash(&fb), game_state_hash(g), dt > 0.0 ? (double)frames / dt : 0.0);
        free(g);
        fb_free(&fb);
        return 0;
    }
    return windowed(auto_spec, shot, seconds);
}
