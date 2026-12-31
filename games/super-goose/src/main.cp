/*
 * super-goose — Super Goose Bros, a 2D Mario-style platformer in Modern C+,
 * a faithful port of haseeb-heaven/awesome-goose
 * src/games2d/super_goose/super_goose.goose.
 *
 * Modes:
 *   super-goose                       SDL3 window (Move, jump, pause, retry, 1-4)
 *   super-goose --demo                SDL3 window driven by the demo AI
 *   super-goose --selftest | --test   headless deterministic self-test
 *   super-goose --bench N             headless N-frame demo benchmark (JSON)
 *   super-goose --shot out.ppm [...]  headless frame capture
 *   super-goose --screenshot out.png  headless PNG capture (same flags)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include "types.hp"
#include "stdlib/ctl/vector.hp"
#include "game.hp"
#include "../../common/png.hp"
#include "../../common/stage.hp"

#define SG_KEY_UP (1u << 0)
#define SG_KEY_DOWN (1u << 1)
#define SG_KEY_LEFT (1u << 2)
#define SG_KEY_RIGHT (1u << 3)
#define SG_KEY_A (1u << 5)
#define SG_KEY_D (1u << 7)
#define SG_KEY_SPACE (1u << 8)
#define SG_KEY_R (1u << 12)
#define SG_KEY_P (1u << 21)

static double sg_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static int g_fails = 0;
static int g_checks = 0;

static void chk(int ok, const char *msg) {
    g_checks++;
    if (ok) {
        printf("PASS %s\n", msg);
    } else {
        printf("FAIL %s\n", msg);
        g_fails++;
    }
}

static void default_save_path(string *out) {
    const char *home = getenv("HOME");
    if (home != NULL && home[0] != '\0') {
        out->append(home);
        out->append("/.cplus_super_goose_save.json");
    } else {
        out->append("super_goose_save.json");
    }
}

/* the original's --demo setup: powered-up hero with a stocked HUD */
static void setup_demo(PlatformGame *g, uint64_t seed) {
    g->reset(seed);
    g->big = 1;
    g->score = 1250;
    g->coins = 7;
}

static int selftest(void) {
    g_fails = 0;
    g_checks = 0;
    Framebuffer fb;
    if (!fb_init(&fb, SG_W, SG_H)) {
        printf("FAIL framebuffer allocation\n");
        return 1;
    }

    PlatformGame g = PlatformGame();
    g.reset(42);
    chk(g.world_num == 1 && g.lives == 3, "initial game state: world 1-1, 3 lives");
    g.step(0.016f, 0.0f, 0, 0, 0);
    chk(g.on_ground, "hero rests solidly on the ground tile");
    g.step(0.016f, 1.0f, 1, 1, 0);
    chk(g.sfx_jump && !g.on_ground && g.vy < 0.0f, "jump launches the hero upward (vy < 0)");
    g.drop();

    /* head-bonking '?' gives a coin and turns the block into 'U' */
    PlatformGame g2 = PlatformGame();
    g2.reset(7);
    chk(g2.tile_at(11, 9) == '?', "world 1-1 has a '?' block at (11,9)");
    g2.px = 11.0f * SG_TILE + 4.0f;
    g2.py = 10.0f * SG_TILE - 4.0f;
    g2.vy = -120.0f;
    g2.step(0.016f, 0.0f, 0, 1, 0);
    chk(g2.tile_at(11, 9) == 'U' && g2.coins == 1 && g2.sfx_coin,
        "head-bonking '?' block awards a coin and turns into 'U'");
    g2.drop();

    /* 'M' block releases the Golden Feather */
    PlatformGame gm = PlatformGame();
    gm.reset(8);
    chk(gm.tile_at(16, 9) == 'M', "world 1-1 has an 'M' feather block at (16,9)");
    gm.px = 16.0f * SG_TILE + 4.0f;
    gm.py = 10.0f * SG_TILE - 4.0f;
    gm.vy = -120.0f;
    gm.step(0.016f, 0.0f, 0, 1, 0);
    chk(gm.tile_at(16, 9) == 'U' && gm.feather.active && gm.sfx_power,
        "head-bonking 'M' block releases the Golden Feather power-up");
    gm.feather.active = 1;
    gm.feather.x = gm.px + 2.0f;
    gm.feather.y = gm.py + 2.0f;
    gm.feather.vx = 0.0f;
    gm.feather.vy = 0.0f;
    int score_before = gm.score;
    gm.step(0.016f, 0.0f, 0, 0, 0);
    chk(!gm.feather.active && gm.big && gm.score == score_before + 500 && gm.sfx_power,
        "collecting the feather makes Super Goose big (+500)");
    gm.drop();

    /* enemy stomp kill & upward bounce */
    PlatformGame g3 = PlatformGame();
    g3.reset(9);
    SgEnemy g3_f = SgEnemy();
    g3_f.place(200.0f, 12.0f * SG_TILE, -70.0f, 30.0f, 28.0f);
    g3.set_enemy(0, g3_f);
    g3.px = 202.0f;
    g3.py = 12.0f * SG_TILE - g3.player_h() - 2.0f;
    g3.vy = 220.0f;
    g3.step(0.016f, 0.0f, 0, 0, 0);
    chk(!g3.enemy(0).alive && g3.sfx_stomp && g3.vy < 0.0f && g3.score >= 200,
        "stomping an enemy from above kills it and bounces the hero (-380, +200)");
    g3.drop();

    /* standing jump apex clears a 3-tile pipe */
    PlatformGame gj = PlatformGame();
    gj.reset(1);
    float start_y = gj.py;
    float min_y = start_y;
    gj.step(1.0f / 60.0f, 0.0f, 1, 1, 0);
    for (int f = 0; f < 45; f++) {
        gj.step(1.0f / 60.0f, 0.0f, 0, 1, 0);
        if (gj.py < min_y) min_y = gj.py;
    }
    chk(start_y - min_y >= 3.8f * SG_TILE, "standing jump apex easily clears a 3-tile pipe (>= 3.8 tiles)");
    gj.drop();

    /* coyote time and jump buffer exist */
    PlatformGame gcoy = PlatformGame();
    gcoy.reset(3);
    gcoy.on_ground = 0;
    gcoy.coyote_t = 0.05f;
    gcoy.vy = 0.0f;
    gcoy.py = 7.0f * SG_TILE;
    gcoy.step(0.016f, 0.0f, 1, 1, 0);
    chk(gcoy.vy < -300.0f && gcoy.sfx_jump, "coyote time allows a jump in the air window (0.10s)");
    gcoy.drop();

    /* validate all 4 worlds: spawn ground, flagpole, pipe height, pit width, checkpoint */
    for (int w = 1; w < 5; w++) {
        PlatformGame gw = PlatformGame();
        gw.reset((uint64_t)(w * 11));
        gw.load_level(w);
        chk(gw.world_num == w, "world_num matches the requested stage");
        chk(gw.tile_at(3, 13) == 'G', "spawn ground exists at (3,13)");
        int has_flag = 0;
        for (int tx = 96; tx <= 101; tx++)
            if (gw.tile_at(tx, 6) == 'F') has_flag = 1;
        int pit_run = 0, max_pit = 0, min_pipe_top = 99;
        for (int tx = 0; tx < 98; tx++) {
            if (gw.tile_at(tx, 13) == '.') {
                pit_run++;
                if (pit_run > max_pit) max_pit = pit_run;
            } else {
                pit_run = 0;
            }
            for (int ty = 0; ty < SG_MAP_H; ty++) {
                if (gw.tile_at(tx, ty) == '[' && ty < min_pipe_top) min_pipe_top = ty;
            }
        }
        chk(has_flag, "flagpole present near the end of the stage");
        chk(min_pipe_top >= 10, "no pipe taller than 3 tiles in the stage");
        chk(max_pit <= 3, "no contiguous pit wider than 3 tiles");
        chk(gw.checkpoint_tx >= 45 && gw.checkpoint_tx <= 65, "checkpoint tx in range 45..65");
        chk(gw.tile_at(gw.checkpoint_tx, 13) == 'G', "checkpoint sits on ground");
        chk(gw.tile_at(gw.checkpoint_tx, 11) == 'K', "checkpoint flag tiles present");
        int quads = gw.render(&fb);
        chk(quads > 150 && quads <= 16384 / 6, "world tilemap render batch valid");
        gw.drop();
    }

    /* world 1-4 specifics: lava moat + stone bridge, checkpoint at 59 */
    {
        PlatformGame g4 = PlatformGame();
        g4.reset(4);
        g4.load_level(4);
        chk(g4.tile_at(54, 13) == '.' && g4.tile_at(55, 13) == '.' &&
            g4.tile_at(53, 9) == 'S' && g4.tile_at(58, 9) == 'S' && g4.checkpoint_tx == 59,
            "world 1-4: lava moat at x 54..55, stone bridge x 53..58 at row 9, checkpoint 59");
        g4.drop();
    }

    /* running jump pipe clearance: worlds 1-2 (x=38), 1-3 (x=60), 1-4 (x=48) */
    {
        vector<int> pipe_worlds;
        pipe_worlds.push(2);
        pipe_worlds.push(3);
        pipe_worlds.push(4);
        vector<double> pipe_starts;
        pipe_starts.push(36.0);
        pipe_starts.push(58.0);
        pipe_starts.push(46.0);
        vector<double> pipe_goals;
        pipe_goals.push(40.2);
        pipe_goals.push(62.2);
        pipe_goals.push(50.2);
        for (int k = 0; k < 3; k++) {
            PlatformGame gp = PlatformGame();
            gp.reset((uint64_t)(5 + k));
            gp.load_level(pipe_worlds.at((size_t)k));
            gp.clear_enemies();
            gp.px = (float)pipe_starts.at((size_t)k) * SG_TILE;
            for (int f = 0; f < 90; f++) {
                if (gp.px > (float)pipe_goals.at((size_t)k) * SG_TILE) break;
                int want_j = gp.on_ground;
                gp.step(1.0f / 60.0f, 1.0f, want_j, 1, 0);
            }
            chk(gp.px > (float)pipe_goals.at((size_t)k) * SG_TILE && !gp.game_over && gp.lives == 3,
                "hero clears the pipe cleanly in world 1-2, 1-3 and 1-4");
            gp.drop();
        }
        pipe_worlds.drop();
        pipe_starts.drop();
        pipe_goals.drop();
    }

    /* progression 1 -> 2 -> 3 -> 4 -> won_game */
    {
        PlatformGame gprog = PlatformGame();
        gprog.reset(99);
        int seq_ok = 1;
        int flag_ok = 1;
        for (int w = 1; w < 5; w++) {
            if (!(gprog.world_num == w && !gprog.won_game)) seq_ok = 0;
            float ftx = (w == 1) ? 98.0f : 99.0f;
            gprog.px = ftx * SG_TILE - 12.0f;
            gprog.py = 11.0f * SG_TILE;
            gprog.vx = 120.0f;
            gprog.step(0.05f, 1.0f, 0, 0, 0);
            if (!gprog.won_level) flag_ok = 0;
            for (int j = 0; j < 40; j++) gprog.step(0.1f, 0.0f, 0, 0, 0);
        }
        chk(seq_ok, "worlds progress sequentially 1 -> 2 -> 3 -> 4");
        chk(flag_ok, "flagpole marks every stage as won");
        chk(gprog.won_game, "completing World 1-4 sets won_game = true");
        gprog.drop();
    }

    /* per-level retry in 1-3 never resets to 1-1 */
    {
        PlatformGame g13 = PlatformGame();
        g13.reset(55);
        g13.load_level(3);
        chk(g13.world_num == 3 && !g13.checkpoint_reached && g13.lives == 3, "world 1-3 init valid");
        for (int i = 0; i < 3; i++) {
            g13.py = (float)SG_H + 80.0f;
            g13.step(0.016f, 0.0f, 0, 0, 0);
        }
        chk(g13.game_over && g13.world_num == 3 && !g13.checkpoint_reached,
            "3 pit deaths in world 1-3 trigger game over on world 1-3");
        g13.retry_current_world();
        chk(g13.world_num == 3 && g13.lives == 3 && !g13.game_over && g13.px == 3.0f * SG_TILE,
            "retrying world 1-3 before the checkpoint resumes its start");
        g13.drop();
    }

    /* checkpoint activation, respawn, game over continue in world 1-3 */
    PlatformGame gcp = PlatformGame();
    gcp.reset(77);
    gcp.load_level(3);
    gcp.px = (float)gcp.checkpoint_tx * SG_TILE;
    gcp.py = 12.0f * SG_TILE;
    gcp.step(0.016f, 1.0f, 0, 0, 0);
    chk(gcp.checkpoint_reached && gcp.save_dirty && gcp.sfx_checkpoint,
        "crossing the checkpoint flag activates it and triggers a save");
    gcp.coins = 5;
    gcp.big = 1;
    float cp_x = (float)gcp.checkpoint_tx * SG_TILE;
    gcp.py = (float)SG_H + 80.0f;
    gcp.step(0.016f, 0.0f, 0, 0, 0);
    chk(gcp.lives == 2 && !gcp.game_over && gcp.world_num == 3 && gcp.checkpoint_reached &&
        gcp.px == cp_x, "dying after the checkpoint respawns at the world 1-3 checkpoint");
    for (int i = 0; i < 2; i++) {
        gcp.py = (float)SG_H + 80.0f;
        gcp.step(0.016f, 0.0f, 0, 0, 0);
    }
    chk(gcp.game_over && gcp.world_num == 3 && gcp.checkpoint_reached,
        "losing all lives preserves world 3 and the checkpoint for retry");
    gcp.retry_current_world();
    chk(gcp.world_num == 3 && gcp.lives == 3 && !gcp.game_over && gcp.checkpoint_reached &&
        gcp.px == cp_x, "continuing after game over resumes the world 1-3 checkpoint");
    gcp.drop();

    /* persistent atomic JSON save/load & resume in 1-3 at the checkpoint */
    const char *tmp_save = "/tmp/cplus_super_goose_save_test.json";
    remove(tmp_save);
    {
        SgSaveData sd_out = SgSaveData();
        gcp.make_save_data(&sd_out);
        chk(sd_out.world_num == 3 && sd_out.checkpoint && sd_out.coins == 5 && sd_out.score >= 300,
            "make_save_data fields match the current progress");
        chk(sd_out.save_file(tmp_save), "save_progress_file writes the JSON atomically");
        SgSaveData sd_in = SgSaveData();
        sd_in.defaults();
        int load_ok = sd_in.load_file(tmp_save);
        remove(tmp_save);
        chk(load_ok && sd_in.world_num == 3 && sd_in.checkpoint && sd_in.coins == 5 &&
            sd_in.score == sd_out.score, "load_progress_file round-trips every field");
        PlatformGame gres = PlatformGame();
        gres.reset(123);
        gres.apply_save_data(&sd_in);
        chk(gres.world_num == 3 && gres.checkpoint_reached &&
            gres.px == (float)gres.checkpoint_tx * SG_TILE && gres.coins == 5 &&
            gres.score == sd_out.score && gres.lives == 3,
            "apply_save_data resumes world 1-3 at the checkpoint");
        Text enc = Text();
        sd_out.encode(&enc);
        chk(strstr(enc.c_str(), "\"version\":1") != NULL && strstr(enc.c_str(), "\"world_num\":3") != NULL &&
            strstr(enc.c_str(), "\"checkpoint\":true") != NULL && strstr(enc.c_str(), "\"big\":false") != NULL,
            "save JSON uses the Goose schema (version, world_num, checkpoint, big)");
        enc.drop();
        gres.drop();
    }
    {
        SgSaveData bad_sd = SgSaveData();
        bad_sd.defaults();
        bad_sd.world_num = 4;
        bad_sd.unlocked_world = 4;
        bad_sd.checkpoint = 1;
        bad_sd.score = 99;
        bad_sd.coins = 9;
        bad_sd.big = 1;
        int ok = bad_sd.decode("{\"world_num\":");
        chk(!ok && bad_sd.world_num == 1 && !bad_sd.checkpoint && bad_sd.score == 0,
            "corrupt save JSON fails cleanly and resets the defaults");
    }

    /* big form absorbs one hit instead of losing a life */
    {
        PlatformGame gb = PlatformGame();
        gb.reset(21);
        gb.clear_enemies();
        gb.big = 1;
        SgEnemy gb_f = SgEnemy();
        gb_f.place(gb.px, gb.py + 4.0f, 0.0f, 30.0f, 28.0f);
        gb.set_enemy(0, gb_f);
        gb.vy = 0.0f;
        gb.step(0.016f, 0.0f, 0, 0, 0);
        chk(!gb.big && gb.invuln_t > 1.0f && gb.lives == 3 && !gb.game_over,
            "Super Goose loses the power-up and gains 1.4s invulnerability instead of a life");
        gb.drop();
    }

    /* cliff-aware patrolling enemy turns around at a ledge */
    {
        PlatformGame ge = PlatformGame();
        ge.reset(31);
        ge.clear_enemies();
        SgEnemy ge_f = SgEnemy();
        ge_f.place((float)(32) * SG_TILE, 12.0f * SG_TILE, 120.0f, 30.0f, 28.0f);
        ge.set_enemy(0, ge_f);
        ge.px = 100.0f;
        ge.py = 300.0f;
        for (int i = 0; i < 6; i++) ge.step(0.016f, 0.0f, 0, 0, 0);
        chk(ge.enemy(0).alive && ge.enemy(0).vx < 0.0f, "patrolling foe reverses at the cliff edge");
        ge.drop();
    }

    /* demo autopilot plays the level for 10 seconds without dying */
    PlatformGame gd = PlatformGame();
    setup_demo(&gd, 2026);
    for (int i = 0; i < 600; i++) gd.step(1.0f / 60.0f, 0.0f, 0, 0, 1);
    chk(!gd.game_over && gd.world_num == 1 && gd.px > 3.0f * SG_TILE,
        "demo controller runs, jumps and bonks blocks for 10 seconds");
    int quads = gd.render(&fb);
    gd.draw_hud(&fb);
    vector<int> seen;
    for (int i = 0; i < 32768; i++) {
        seen.push(0);
    }
    int colors = 0;
    for (int i = 0; i < SG_W * SG_H; i++) {
        uint32_t c = fb.pixels()[i];
        uint32_t k = (((c >> 16) & 0xF8u) << 7) | (((c >> 8) & 0xF8u) << 2) | ((c & 0xF8u) >> 3);
        if (seen.at(k) == 0) { seen.set(k, 1); colors++; }
    }
    seen.drop();
    chk(quads > 200 && quads <= 16384 / 6, "vertex batch valid for the platformer frame");
    chk(colors > 16, "renderer produces a colourful non-empty framebuffer");
    gd.drop();

    /* determinism: same seeded 600-frame demo -> same state and frame hash */
    vector<uint32_t> hashes;
    vector<int> scores;
    vector<double> pxs;
    for (int run = 0; run < 2; run++) {
        PlatformGame rg = PlatformGame();
        rg.reset(2026);
        for (int i = 0; i < 600; i++) {
            rg.step(1.0f / 60.0f, 0.0f, 0, 0, 1);
            rg.render(&fb);
            rg.draw_hud(&fb);
        }
        hashes.push(fb_hash(&fb));
        scores.push(rg.score);
        pxs.push((double)rg.px);
        rg.drop();
    }
    chk(hashes.at(0) != 0 && hashes.at(0) == hashes.at(1) && scores.at(0) == scores.at(1) && pxs.at(0) == pxs.at(1),
        "scripted 600-frame demo run is deterministic");
    hashes.drop();
    scores.drop();
    pxs.drop();

    fb_free(&fb);
    if (g_fails == 0) printf("SELFTEST PASSED (%d checks)\n", g_checks);
    return g_fails == 0 ? 0 : 1;
}

static int run_bench(int n) {
    Framebuffer fb;
    if (!fb_init(&fb, SG_W, SG_H)) return 1;
    PlatformGame g = PlatformGame();
    setup_demo(&g, 2026);
    double t0 = sg_now();
    for (int i = 0; i < n; i++) {
        g.step(1.0f / 60.0f, 0.0f, 0, 0, 1);
        g.render(&fb);
        g.draw_hud(&fb);
    }
    double ms = (sg_now() - t0) * 1000.0 / (double)n;
    printf("{\"frames\": %d, \"ms_per_frame\": %.3f, \"fps\": %.1f, \"hash\": \"%08x\", "
           "\"score\": %d, \"coins\": %d, \"world\": %d, \"lives\": %d, \"px\": %.1f}\n",
           n, ms, 1000.0 / ms, fb_hash(&fb), g.score, g.coins, g.world_num, g.lives, g.px);
    g.drop();
    fb_free(&fb);
    return 0;
}

static int run_shot(const char *path, int frames, int demo, int world, uint64_t seed) {
    Framebuffer fb;
    if (!fb_init(&fb, SG_W, SG_H)) return 1;
    PlatformGame g = PlatformGame();
    if (demo) setup_demo(&g, seed);
    else g.reset(seed);
    if (world >= 1 && world <= SG_MAX_WORLDS) g.load_level(world);
    for (int i = 0; i < frames; i++) {
        g.step(1.0f / 60.0f, 0.0f, 0, 0, demo);
        g.render(&fb);
        g.draw_hud(&fb);
    }
    int ok = 0;
    size_t len = strlen(path);
    if (len >= 4 && strcmp(path + len - 4, ".png") == 0) ok = fb_png(&fb, path);
    else ok = fb_ppm(&fb, path);
    printf("{\"shot\": \"%s\", \"ok\": %d, \"frames\": %d, \"hash\": \"%08x\", \"score\": %d, "
           "\"coins\": %d, \"world\": %d, \"lives\": %d, \"px\": %.1f, \"py\": %.1f, "
           "\"big\": %d, \"checkpoint\": %d, \"won_level\": %d, \"game_over\": %d}\n",
           path, ok, frames, fb_hash(&fb), g.score, g.coins, g.world_num, g.lives,
           g.px, g.py, g.big, g.checkpoint_reached, g.won_level, g.game_over);
    g.drop();
    fb_free(&fb);
    return ok ? 0 : 1;
}

static int run_play(int frames, int demo, const char *save_path, int persist, uint64_t seed) {
    PlatformGame g = PlatformGame();
    if (demo) setup_demo(&g, seed);
    else g.reset(seed);
    int resumed = 0;
    if (persist) {
        SgSaveData saved = SgSaveData();
        if (saved.load_file(save_path)) {
            g.apply_save_data(&saved);
            resumed = 1;
        }
    }
    int saves = 0;
    for (int i = 0; i < frames; i++) {
        g.step(1.0f / 60.0f, 0.0f, 0, 0, demo);
        if (persist && g.save_dirty) {
            SgSaveData sd = SgSaveData();
            g.make_save_data(&sd);
            sd.save_file(save_path);
            saves++;
        }
    }
    printf("{\"frames\": %d, \"resumed\": %d, \"world\": %d, \"unlocked\": %d, \"checkpoint\": %d, "
           "\"score\": %d, \"coins\": %d, \"lives\": %d, \"px\": %.1f, \"py\": %.1f, "
           "\"big\": %d, \"won_level\": %d, \"won_game\": %d, \"game_over\": %d, \"saves\": %d}\n",
           frames, resumed, g.world_num, g.unlocked_world, g.checkpoint_reached, g.score,
           g.coins, g.lives, g.px, g.py, g.big, g.won_level, g.won_game, g.game_over, saves);
    g.drop();
    return 0;
}

static void usage(void) {
    printf("usage: super-goose [--demo] [--save path] [--selftest|--test] [--bench N]\n"
           "                   [--shot out.ppm|--screenshot out.png --frames N --demo] [--world 1-4]\n"
           "                   [--play N --demo --save path]  headless demo run with save/resume\n");
}

int main(int argc, char **argv) {
    int bench_n = 0;
    int demo = 0;
    int frames = 1;
    int world = 0;
    int play_frames = 0;
    int save_explicit = 0;
    uint64_t seed = 2026;
    int seed_set = 0;
    CPLUS_NULLABLE const char *shot = NULL;
    string save_path = string("");
    default_save_path(&save_path);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest") || !strcmp(argv[i], "--test")) {
            return selftest();
        } else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage();
            return 0;
        } else if (!strcmp(argv[i], "--demo")) {
            demo = 1;
        } else if (!strcmp(argv[i], "--bench") && i + 1 < argc) {
            bench_n = atoi(argv[++i]);
        } else if ((!strcmp(argv[i], "--shot") || !strcmp(argv[i], "--screenshot")) && i + 1 < argc) {
            shot = argv[++i];
        } else if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--world") && i + 1 < argc) {
            world = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--play") && i + 1 < argc) {
            play_frames = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--save") && i + 1 < argc) {
            save_path.clear();
            save_path.append(argv[++i]);
            save_explicit = 1;
        } else if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
            seed = (uint64_t)strtoull(argv[++i], NULL, 10);
            seed_set = 1;
        }
    }
    if (bench_n > 0) return run_bench(bench_n);
    if (play_frames > 0) {
        if (!seed_set) seed = demo ? 2026 : 42;
        return run_play(play_frames, demo, save_path.c_str(), save_explicit, seed);
    }
    if (shot) {
        if (!seed_set) seed = demo ? 2026 : 42;
        return run_shot(shot, frames, demo, world, seed);
    }

    Framebuffer fb;
    if (!fb_init(&fb, SG_W, SG_H)) {
        fprintf(stderr, "super-goose: out of memory\n");
        return 1;
    }
    PlatformGame game = PlatformGame();
    if (!seed_set) seed = (uint64_t)time(NULL) ^ 0x5bd1e995u;
    if (demo) setup_demo(&game, seed);
    else game.reset(seed);
    if (world >= 1 && world <= SG_MAX_WORLDS) game.load_level(world);

    int persist_save = !demo && shot == NULL;
    if (persist_save) {
        SgSaveData saved = SgSaveData();
        if (saved.load_file(save_path.c_str())) game.apply_save_data(&saved);
    }

    Stage ui = Stage("Super Goose Bros - C+", SG_W, SG_H);
    if (!ui.ok()) {
        fprintf(stderr, "super-goose: cannot open window: %s\n", SDL_GetError());
        game.drop();
        fb_free(&fb);
        return 1;
    }
    double last = ui.time();
    int running = 1;
    while (running) {
        int jump_p = 0;
        int k;
        while ((k = ui.poll()) != 0) {
            if (k == KEY_ESC) running = 0;
            else if (k == 'P' && !game.game_over && !game.won_level) game.paused = !game.paused;
            else if (k == 'N') {
                uint64_t ns = (uint64_t)time(NULL) ^ 0x1234u;
                if (demo) setup_demo(&game, ns);
                else game.reset(ns);
                if (persist_save) {
                    SgSaveData sd = SgSaveData();
                    game.make_save_data(&sd);
                    sd.save_file(save_path.c_str());
                }
            } else if (k == 'R') {
                if (game.won_game) {
                    int max_u = game.unlocked_world;
                    if (demo) setup_demo(&game, seed);
                    else game.reset((uint64_t)time(NULL));
                    game.unlocked_world = max_u;
                } else {
                    game.retry_current_world();
                }
                if (persist_save) {
                    SgSaveData sd = SgSaveData();
                    game.make_save_data(&sd);
                    sd.save_file(save_path.c_str());
                }
            } else if (k == '1' || k == '2' || k == '3' || k == '4') {
                int pick = k - '0';
                game.load_level_at(pick, 0);
                game.lives = 3;
                game.game_over = 0;
                game.paused = 0;
                if (persist_save) {
                    SgSaveData sd = SgSaveData();
                    game.make_save_data(&sd);
                    sd.save_file(save_path.c_str());
                }
            } else if (k == KEY_SPACE || k == KEY_UP || k == 'W') {
                jump_p = 1;
            }
        }
        float move_x = 0.0f;
        if (ui.held_key(KEY_LEFT) || ui.held_key('A')) move_x -= 1.0f;
        if (ui.held_key(KEY_RIGHT) || ui.held_key('D')) move_x += 1.0f;
        int jump_h = (ui.held_key(KEY_SPACE) || ui.held_key('W') || ui.held_key(KEY_UP)) ? 1 : 0;

        if (game.won_game && jump_p) {
            int max_u = game.unlocked_world;
            if (demo) setup_demo(&game, seed);
            else game.reset((uint64_t)time(NULL));
            game.unlocked_world = max_u;
            jump_p = 0;
            jump_h = 0;
        } else if (game.game_over && jump_p) {
            game.retry_current_world();
            jump_p = 0;
            jump_h = 0;
        }

        double now = ui.time();
        float dt = (float)(now - last);
        last = now;
        if (demo) dt = 1.0f / 60.0f;
        if (dt > 0.04f) dt = 0.04f;
        game.step(dt, move_x, jump_p, jump_h, demo);
        if (persist_save && game.save_dirty) {
            SgSaveData sd = SgSaveData();
            game.make_save_data(&sd);
            sd.save_file(save_path.c_str());
        }
        game.render(&fb);
        game.draw_hud(&fb);
        ui.present(fb.pixels());
        if (ui.is_closed()) running = 0;
        if (!demo) SDL_Delay(6);
    }
    ui.drop();
    game.drop();
    save_path.drop();
    fb_free(&fb);
    return 0;
}
