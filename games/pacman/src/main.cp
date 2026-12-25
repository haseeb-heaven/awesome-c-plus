/*
 * pacman — Pac-Man in Modern C+, a faithful port of floooh/pacman.c.
 *
 * The core (src/game.hp) is shared by the native SDL3 window and the
 * WebAssembly canvas build (src/core.cp + wasm/pacman_wasm.cp).
 *
 * Modes:
 *   pacman                      SDL3 window (arrows/WASD, P pause, R attract)
 *   pacman --selftest           headless deterministic self-test
 *   pacman --bench N            headless N-frame render benchmark (JSON)
 *   pacman --shot out.ppm ...   headless frame capture (--frames, --held,
 *                               --press, --autostart)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include "game.hp"
#include "../../common/stage.hp"
#ifndef PAC_NO_AUDIO
#include "stdlib/audio.hp"
#endif

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* ------------------------------------------------------------------ */
/* deterministic headless self-test                                    */
/* ------------------------------------------------------------------ */
static int g_sfails = 0;

static void sv(int ok, const char *msg) {
    if (ok) {
        printf("PASS %s\n", msg);
    } else {
        printf("FAIL %s\n", msg);
        g_sfails++;
    }
}

static int selftest(void) {
    g_sfails = 0;
    Framebuffer fb;
    if (!fb_init(&fb, PAC_W, PAC_H)) {
        printf("FAIL framebuffer allocation\n");
        return 1;
    }
    PacGame *g = (PacGame *)malloc(sizeof(PacGame));
    if (!g) {
        printf("FAIL game allocation\n");
        fb_free(&fb);
        return 1;
    }
    char buf[256];

    /* 1. the maze of pacman.c: 244 dots (240 + 4 energizers), walls, door, tunnel */
    g->reset();
    sv(g->pellets_left() == 244, "maze: 244 pellets (240 dots + 4 energizers)");
    sv(g->tile_ch(1, 6) == 'o' && g->tile_ch(26, 6) == 'o' && g->tile_ch(1, 26) == 'o' && g->tile_ch(26, 26) == 'o',
       "maze: energizers at (1,6) (26,6) (1,26) (26,26)");
    sv(g->wall_at(13, 15) && g->wall_at(14, 15), "maze: ghost-house door blocks at (13,15) and (14,15)");
    sv(g->wall_at(0, 4) && g->wall_at(27, 4) && g->wall_at(13, 3), "maze: border walls block");
    sv(!g->wall_at(0, 17) && !g->wall_at(27, 17), "maze: tunnel open on row 17 at x=0 and x=27");
    sv(g->wall_at(10, 16) && g->wall_at(17, 16) && !g->wall_at(11, 17) && !g->wall_at(16, 18), "maze: ghost house enclosed (interior free, walls left/right)");
    sv(g->redzone_at(13, 14) && g->redzone_at(14, 26) && !g->redzone_at(13, 13) && !g->redzone_at(10, 14),
       "ghost AI: red zones at (x 11..16, y 14 / 26)");
    sv(g->in_tunnel_at(3, 17) && g->in_tunnel_at(24, 17) && !g->in_tunnel_at(14, 17), "ghost AI: tunnel spans x<=5 and x>=22 on row 17");

    /* 2. attract screen -> press any key -> fade -> prelude -> READY -> round start */
    {
        g->reset();
        for (int i = 0; i < 200; i++) g->dbg_tick(0);
        int intro_ok = g->get_screen() == 0 && g->get_state() == 0;
        g->dbg_tick_press(0, PAC_KEY_ENTER);
        int game_at = -1, ready_at = -1, round_at = -1;
        int start_tick = g->get_tick();
        int snap_px = 0, snap_py = 0, snap_dir = -1, snap_lives = -1;
        int snap_b0 = 0, snap_b1 = 0, snap_b2 = 0, snap_b3 = 0;
        int s_g0x = 0, s_g0y = 0, s_g1x = 0, s_g1y = 0, s_g2x = 0, s_g2y = 0, s_g3x = 0, s_g3y = 0;
        for (int i = 0; i < 400; i++) {
            g->dbg_tick(0);
            int rel = g->get_tick() - start_tick;
            if (game_at < 0 && g->get_screen() == 1) game_at = rel;
            if (ready_at < 0 && (g->get_freeze() & F_READY)) {
                ready_at = rel;
                snap_px = g->get_px(); snap_py = g->get_py(); snap_dir = g->get_pdir();
                snap_lives = g->get_lives();
                snap_b0 = g->get_gstate(0); snap_b1 = g->get_gstate(1);
                snap_b2 = g->get_gstate(2); snap_b3 = g->get_gstate(3);
                s_g0x = g->get_gx(0); s_g0y = g->get_gy(0);
                s_g1x = g->get_gx(1); s_g1y = g->get_gy(1);
                s_g2x = g->get_gx(2); s_g2y = g->get_gy(2);
                s_g3x = g->get_gx(3); s_g3y = g->get_gy(3);
            }
            if (round_at < 0 && game_at >= 0 && g->get_freeze() == 0) {
                round_at = rel;
                break;
            }
        }
        snprintf(buf, sizeof(buf), "attract screen: any key -> game in %d ticks, READY at %d, round starts at %d (Pac-Man at 14,26.5 facing left, 2 reserve lives)",
                 game_at, ready_at, round_at);
        sv(intro_ok && game_at == 30 && ready_at == 150 && round_at == 280 &&
           snap_px == 112 && snap_py == 212 && snap_dir == D_LEFT && snap_lives == 2, buf);
        sv(snap_b0 == GS_SCATTER && s_g0x == 112 && s_g0y == 116 &&
           snap_b1 == GS_HOUSE && s_g1x == 112 && s_g1y == 140,
           "round start: Blinky at (112,116) scatter, Pinky in the house at (112,140)");
        sv(s_g2x == 96 && s_g2y == 140 && s_g3x == 128 && s_g3y == 140 &&
           snap_b2 == GS_HOUSE && snap_b3 == GS_HOUSE,
           "round start: Inky at (96,140) and Clyde at (128,140) wait in the ghost house");
    }

    /* 3. wall collision: Pac-Man cannot walk through walls */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_hold_house();
        g->dbg_place_pac(1 * 8 + 4, 4 * 8 + 4, D_LEFT);
        for (int i = 0; i < 120; i++) g->dbg_tick(PAC_KEY_LEFT);
        int blocked_left = g->get_px() == 12 && g->get_py() == 36;
        g->dbg_place_pac(26 * 8 + 4, 4 * 8 + 4, D_RIGHT);
        for (int i = 0; i < 120; i++) g->dbg_tick(PAC_KEY_RIGHT);
        int blocked_right = g->get_px() == 26 * 8 + 4 && g->get_py() == 36;
        int cant_up = g->dbg_can_move(12, 36, D_UP, 1) == 0;
        g->dbg_place_pac(12, 36, D_LEFT);
        for (int i = 0; i < 40; i++) g->dbg_tick(PAC_KEY_DOWN);
        int moved_down = g->get_py() > 60 && g->get_px() == 12;
        sv(blocked_left && blocked_right && cant_up && moved_down,
           "wall collision: blocked left at x=12, blocked right at x=212, no upward move into row 3 wall, turns down freely");
    }

    /* 4. pellet eating, score and the dot counter */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_hold_house();
        g->dbg_place_pac(1 * 8 + 4, 4 * 8 + 4, D_LEFT);
        int snd_before = g->take_sound();
        (void)snd_before;
        for (int i = 0; i < 120; i++) g->dbg_tick(PAC_KEY_LEFT);
        int snd_dot = 0;
        int s;
        while ((s = g->take_sound()) != 0) if (s == SND_DOT) snd_dot = 1;
        sv(g->get_score() == 10 && g->get_dots_eaten() == 1 && g->pellets_left() == 243 && snd_dot,
           "pellet: one dot eaten -> +10, dots_eaten=1, pellets-1, chomp sound queued");
        /* walk the row 4 corridor to the right: 12 more dots up to x=13 (wall at 14) */
        g->dbg_place_pac(1 * 8 + 4, 4 * 8 + 4, D_RIGHT);
        for (int i = 0; i < 400; i++) g->dbg_tick(PAC_KEY_RIGHT);
        sv(g->get_px() == 12 * 8 + 4 && g->get_score() == 10 + 11 * 10 && g->get_dots_eaten() == 12,
           "pellet: ran the row-4 corridor right, stopped at the wall at x=13 (pac at x=100, score 120)");
    }

    /* 5. cornering: Pac-Man turns while sliding into the next tile */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_hold_house();
        /* (6,8) is a junction: coming left through (7,8) and pressing up 3 px before
           the tile midpoint still turns onto the vertical corridor (Pac-Man cornering) */
        g->dbg_place_pac(6 * 8 + 5, 8 * 8 + 4, D_LEFT);
        int moved_up = 0;
        for (int i = 0; i < 40; i++) {
            g->dbg_tick(PAC_KEY_UP);
            if (g->get_py() < 8 * 8 + 4 - 8) moved_up = 1;
        }
        sv(moved_up && g->get_px() == 6 * 8 + 4,
           "cornering: turns up at (6,8) and is dragged onto the corridor centre line x=52");
    }

    /* 6. ghost personalities: targets in chase mode (pacman.c) */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_set_freeze(F_PRELUDE); /* hold actors while probing the AI directly */
        g->dbg_place_pac(10 * 8 + 4, 8 * 8 + 4, D_RIGHT); /* tile (10,8), moving right */
        g->dbg_place_ghost(0, 5 * 8 + 4, 8 * 8 + 4, D_RIGHT, GS_CHASE); /* Blinky at tile (5,8) */
        g->dbg_update_target(0);
        int b_ok = g->get_gtx(0) == 10 && g->get_gty(0) == 8;
        g->dbg_place_ghost(1, 20 * 8 + 4, 8 * 8 + 4, D_LEFT, GS_CHASE);
        g->dbg_update_target(1);
        int p_ok = g->get_gtx(1) == 14 && g->get_gty(1) == 8;
        g->dbg_place_ghost(2, 3 * 8 + 4, 20 * 8 + 4, D_UP, GS_CHASE);
        g->dbg_update_target(2);
        /* Inky: p = pac + 2*dir = (12,8); Blinky at (5,8); target = (5,8) + 2*((12,8)-(5,8)) = (19,8) */
        int i_ok = g->get_gtx(2) == 19 && g->get_gty(2) == 8;
        g->dbg_place_ghost(3, 25 * 8 + 4, 8 * 8 + 4, D_LEFT, GS_CHASE); /* far from Pac-Man */
        g->dbg_update_target(3);
        int c_far = g->get_gtx(3) == 10 && g->get_gty(3) == 8;
        g->dbg_place_ghost(3, 11 * 8 + 4, 8 * 8 + 4, D_LEFT, GS_CHASE); /* 1 tile from Pac-Man */
        g->dbg_update_target(3);
        int c_near = g->get_gtx(3) == 0 && g->get_gty(3) == 34;
        sv(b_ok && p_ok && i_ok && c_far && c_near,
           "ghost AI: Blinky chases Pac-Man, Pinky 4 tiles ahead (14,8), Inky vector (19,8), Clyde flees to (0,34) when close");
        /* scatter corners */
        for (int k = 0; k < 4; k++) g->dbg_place_ghost(k, 14 * 8 + 4, 8 * 8 + 4, D_LEFT, GS_SCATTER);
        for (int k = 0; k < 4; k++) g->dbg_update_target(k);
        sv(g->get_gtx(0) == 25 && g->get_gty(0) == 0 && g->get_gtx(1) == 2 && g->get_gty(1) == 0 &&
           g->get_gtx(2) == 27 && g->get_gty(2) == 34 && g->get_gtx(3) == 0 && g->get_gty(3) == 34,
           "ghost AI: scatter corners (25,0) (2,0) (27,34) (0,34)");
    }

    /* 7. ghost direction choice at junctions, red-zone rule */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_set_freeze(F_PRELUDE);
        g->dbg_place_pac(10 * 8 + 4, 8 * 8 + 4, D_RIGHT);
        /* 4-way junction tile (6,8): ghost heading left with target straight above -> turns up */
        g->dbg_place_ghost(0, 7 * 8 + 4, 8 * 8 + 4, D_LEFT, GS_CHASE);
        g->dbg_update_target(0);
        /* lookahead tile (6,8) is a 4-way junction, target Pac-Man at (10,8):
           left (5,8) 25; up (6,7) 17; down (6,9) 17 -> tie, UP is tried first */
        g->dbg_update_dir(0);
        int up_ok = g->get_gnext(0) == D_UP;
        /* reverse is never chosen: target directly behind */
        g->dbg_place_ghost(0, 6 * 8 + 4, 8 * 8 + 4, D_LEFT, GS_CHASE);
        g->dbg_place_pac(18 * 8 + 4, 8 * 8 + 4, D_RIGHT);
        g->dbg_update_target(0);
        g->dbg_update_dir(0);
        int no_rev = g->get_gnext(0) != D_RIGHT;
        /* red zone: ghost at (12,26) moving left, lookahead (11,26) is a red zone -> no upwards turn */
        g->dbg_place_pac(12 * 8 + 4, 4 * 8 + 4, D_RIGHT);
        g->dbg_place_ghost(0, 12 * 8 + 4, 26 * 8 + 4, D_LEFT, GS_CHASE);
        g->dbg_update_target(0);
        g->dbg_update_dir(0);
        int red_ok = g->get_gnext(0) != D_UP;
        sv(up_ok && no_rev && red_ok,
           "ghost AI: picks the closest direction at a junction (up on tie), never reverses, forbidden up in the red zone");
    }

    /* 8. scatter/chase timer phases (7s/20s/7s/20s/5s/20s/5s/forever, pacman.c) */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_set_freeze(F_PRELUDE);
        for (int i = 0; i < 7000; i++) g->dbg_tick(0);
        g->dbg_place_ghost(0, 6 * 8 + 4, 8 * 8 + 4, D_LEFT, GS_SCATTER);
        int phase_ok = 1;
        uint32_t times[8] = { 3 * 60, 10 * 60, 30 * 60, 40 * 60, 56 * 60, 65 * 60, 81 * 60, 100 * 60 };
        int states[8] = { GS_SCATTER, GS_CHASE, GS_SCATTER, GS_CHASE, GS_SCATTER, GS_CHASE, GS_SCATTER, GS_CHASE };
        for (int k = 0; k < 8; k++) {
            g->dbg_set_round_since(times[k] + 5);
            g->dbg_place_ghost(0, 6 * 8 + 4, 8 * 8 + 4, D_LEFT, GS_SCATTER);
            g->dbg_update_state(0);
            if (g->get_gstate(0) != states[k]) phase_ok = 0;
        }
        sv(phase_ok, "ghost AI: scatter/chase timer 7s scatter, 20s chase, 7s scatter, 20s chase, 5s scatter, 20s chase, 5s scatter, then chase");
    }

    /* 9. ghost speed: tunnel slow, frightened half speed, eyes faster */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_set_freeze(F_PRELUDE);
        int normal = 0, tunnel = 0, fright = 0, eyes = 0;
        for (int i = 0; i < 28; i++) {
            g->dbg_place_ghost(0, 6 * 8 + 4, 8 * 8 + 4, D_LEFT, GS_CHASE);
            normal += g->get_ghost_speed(0);
            g->dbg_place_ghost(0, 3 * 8 + 4, 17 * 8 + 4, D_LEFT, GS_CHASE);
            tunnel += g->get_ghost_speed(0);
            g->dbg_place_ghost(0, 6 * 8 + 4, 8 * 8 + 4, D_LEFT, GS_FRIGHT);
            fright += g->get_ghost_speed(0);
            g->dbg_place_ghost(0, 6 * 8 + 4, 8 * 8 + 4, D_LEFT, GS_EYES);
            eyes += g->get_ghost_speed(0);
            g->dbg_tick(0);
        }
        snprintf(buf, sizeof(buf), "ghost speed over 28 ticks: normal %d, tunnel %d, frightened %d, eyes %d", normal, tunnel, fright, eyes);
        sv(tunnel < normal && fright <= tunnel + 1 && eyes > normal && normal > fright, buf);
    }

    /* 10. ghost house: Pinky leaves at once, the 4s no-dot timer forces the next one */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_set_freeze(F_PRELUDE);
        g->dbg_place_all_ghosts_house();
        g->dbg_update_state(1);
        int pinky_leaves = g->get_gstate(1) == GS_LEAVE;
        g->dbg_update_state(2);
        int inky_waits = g->get_gstate(2) == GS_HOUSE;
        int snd0 = g->take_sound();
        (void)snd0;
        for (int i = 0; i < 241; i++) g->dbg_tick(0);
        g->dbg_update_state(2);
        int inky_forced = g->get_gstate(2) == GS_LEAVE;
        /* walk Inky out along the house-leave path: up, through the door, out at y=116 */
        int exit_y = -1;
        for (int i = 0; i < 400; i++) {
            g->dbg_update_dir(2);
            int d = g->get_gdir(2);
            int nx = 0, ny = 0;
            g->dbg_move(d, 0, g->get_gx(2), g->get_gy(2), &nx, &ny);
            g->dbg_place_ghost(2, nx, ny, d, GS_LEAVE);
            g->dbg_update_state(2);
            if (g->get_gstate(2) == GS_SCATTER) { exit_y = g->get_gy(2); break; }
        }
        sv(pinky_leaves && inky_waits && inky_forced && exit_y == 116,
           "ghost house: Pinky leaves at once (dot limit 0), Inky waits, 4s without dots forces it out at the door y=116 into scatter");
    }

    /* 11. eating an energizer: frightened window lasts levelspec(round).fright_ticks (360 on round 0) */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_hold_house();
        g->dbg_place_pac(1 * 8 + 4, 6 * 8 + 4, D_LEFT); /* energizer at (1,6) */
        int ate = 0;
        for (int i = 0; i < 16 && !ate; i++) {
            g->dbg_tick(PAC_KEY_LEFT);
            if (g->tile_ch(1, 6) == ' ') ate = 1;
        }
        int pill_tick = g->get_tick();
        int score_pill = g->get_score();
        g->dbg_set_freeze(F_PRELUDE);
        g->dbg_tick(0);
        int fr0 = g->dbg_is_fright(0) && g->dbg_is_fright(1) && g->dbg_is_fright(2) && g->dbg_is_fright(3);
        while (g->get_tick() < pill_tick + 360) g->dbg_tick(0);
        int still = g->dbg_is_fright(0) && g->dbg_is_fright(3);
        g->dbg_tick(0);
        int over = !g->dbg_is_fright(0) && !g->dbg_is_fright(1) && !g->dbg_is_fright(2) && !g->dbg_is_fright(3);
        snprintf(buf, sizeof(buf), "power mode: energizer +50 (score %d), all four frightened, still frightened %d ticks after eating, window closes after %d ticks (round 1 = %d)",
                 score_pill, 360, 360, g->get_fright_ticks());
        sv(ate && score_pill == 50 && fr0 && still && over && g->get_fright_ticks() == 360, buf);
        g->dbg_set_round(1);
        sv(g->get_fright_ticks() == 300, "power mode: fright window shrinks with the round (round 2 = 300 ticks)");
    }

    /* 12. frightened ghost is eaten -> 200, eyes return home, freezes 60 ticks */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_hold_house();
        g->dbg_place_pac(108, 212, D_UP);
        g->dbg_place_ghost(0, 108, 212, D_UP, GS_FRIGHT);
        g->dbg_set_fright(0, 10);
        int eaten = 0, coll_tick = 0, scored = 0;
        for (int i = 0; i < 16 && !eaten; i++) {
            g->dbg_tick(0);
            if (g->get_gstate(0) == GS_EYES) {
                eaten = 1;
                coll_tick = g->get_tick();
                scored = g->get_score();
            }
        }
        int frozen = (g->get_freeze() & F_EAT_GHOST) != 0 && g->get_ghosts_eaten() == 1;
        /* the freeze lasts 60 ticks */
        for (int i = 0; i < 61; i++) g->dbg_tick(0);
        int unfrozen = (g->get_freeze() & F_EAT_GHOST) == 0;
        /* eyes: faster than normal, reach the door, enter the house, leave into scatter */
        int saw_enter = 0, saw_leave = 0, saw_scatter = 0;
        for (int i = 0; i < 1500; i++) {
            g->dbg_tick(0);
            int st = g->get_gstate(0);
            if (st == GS_ENTER) saw_enter = 1;
            if (st == GS_LEAVE) saw_leave = 1;
            if (st == GS_SCATTER) { saw_scatter = 1; break; }
        }
        snprintf(buf, sizeof(buf), "frightened ghost: eaten for %d points, frozen 60 ticks, eyes re-enter the house and come back out (enter=%d leave=%d scatter=%d)",
                 scored, saw_enter, saw_leave, saw_scatter);
        sv(eaten && scored == 200 && frozen && unfrozen && saw_enter && saw_leave && saw_scatter, buf);
        (void)coll_tick;
        /* second ghost in the same pill: 400 points */
        g->reset();
        g->dbg_start_play();
        g->dbg_hold_house();
        g->dbg_place_pac(108, 212, D_UP);
        g->dbg_place_ghost(0, 108, 212, D_UP, GS_FRIGHT);
        g->dbg_place_ghost(1, 108, 212, D_UP, GS_FRIGHT);
        g->dbg_set_fright(0, 10);
        g->dbg_set_fright(1, 10);
        for (int i = 0; i < 16; i++) g->dbg_tick(0);
        sv(g->get_ghosts_eaten() == 2 && g->get_score() == 200 + 400,
           "frightened ghosts: second ghost of the same energizer is worth 400");
    }

    /* 13. death and lives: ghost collision -> 60+150 tick freeze -> next life */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_hold_house();
        g->dbg_place_pac(108, 212, D_UP);
        g->dbg_place_ghost(0, 108, 212, D_UP, GS_CHASE);
        int dead = 0, dead_tick = 0;
        for (int i = 0; i < 16 && !dead; i++) {
            g->dbg_tick(0);
            if (g->get_freeze() & F_DEAD) { dead = 1; dead_tick = g->get_tick(); }
        }
        int lives_before = g->get_lives();
        g->dbg_place_ghost(0, 108, 212, D_UP, GS_CHASE);
        for (int i = 0; i < 100; i++) g->dbg_tick(0);
        int still_dead = (g->get_freeze() & F_DEAD) != 0 && g->get_state() == 2;
        int death_snd = 0;
        int q;
        while ((q = g->take_sound()) != 0) if (q == SND_DEATH) death_snd = 1;
        while (g->get_tick() < dead_tick + 210) g->dbg_tick(0);
        g->dbg_tick(0);
        int respawned = (g->get_freeze() & F_READY) != 0 && g->get_lives() == lives_before - 1 &&
                        g->get_px() == 112 && g->get_py() == 212;
        snprintf(buf, sizeof(buf), "death: collision freezes the game, death animation + sound, life %d -> %d, actors reset at round start", lives_before, g->get_lives());
        sv(dead && still_dead && death_snd && respawned, buf);
        /* lose the remaining lives -> GAME OVER -> back to the attract screen */
        int game_over = 0, back_intro = 0;
        for (int life = 0; life < 3 && !game_over; life++) {
            /* wait for the round to become playable again */
            int guard = 0;
            while (g->get_freeze() != 0 && guard++ < 400) g->dbg_tick(0);
            int dtick = 0;
            g->dbg_place_ghost(0, g->get_px(), g->get_py(), D_UP, GS_CHASE);
            for (int i = 0; i < 16; i++) {
                g->dbg_tick(0);
                if (g->get_freeze() & F_DEAD) { dtick = g->get_tick(); break; }
            }
            int guard2 = 0;
            while (g->get_tick() < dtick + 215 && guard2++ < 400) g->dbg_tick(0);
            if (g->get_state() == 4) game_over = 1;
        }
        for (int i = 0; i < 240; i++) {
            g->dbg_tick(0);
            if (g->get_screen() == 0) { back_intro = 1; break; }
        }
        sv(game_over && back_intro && g->get_lives() == 0,
           "death: third Pac-Man ends in GAME OVER, then the attract screen returns");
    }

    /* 14. level up: eating the 244th pellet clears the round, next round = strawberry */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_hold_house();
        g->dbg_force_dots(1, 243);
        g->dbg_place_pac(1 * 8 + 4, 4 * 8 + 4, D_LEFT);
        sv(g->pellets_left() == 1, "level: 243 dots eaten, 1 left on the board");
        int won = 0;
        for (int i = 0; i < 16; i++) {
            g->dbg_tick(PAC_KEY_LEFT);
            if (g->get_freeze() & F_WON) { won = 1; break; }
        }
        int won_tick = g->get_tick();
        while (g->get_tick() < won_tick + 240) g->dbg_tick(0);
        g->dbg_tick(0);
        snprintf(buf, sizeof(buf), "level up: last pellet -> round won, after 4s round %d, 244 pellets back, bonus fruit strawberry (2)", g->get_round());
        sv(won && g->get_round() == 1 && g->get_dots_eaten() == 0 && g->pellets_left() == 244 && g->get_fruit_of_round(1) == 2, buf);
        /* the next round starts with READY again */
        for (int i = 0; i < 140; i++) g->dbg_tick(0);
        sv(g->get_freeze() == 0 && g->get_screen() == 1 && g->get_round() == 1,
           "level up: round 2 starts after READY");
    }

    /* 15. bonus fruit appears at 70 dots and is eaten at (14,20) */
    {
        g->reset();
        g->dbg_start_play();
        g->dbg_hold_house();
        g->dbg_force_dots(2, 69);
        g->dbg_set_tile(1, 4, '.');
        g->dbg_place_pac(1 * 8 + 4, 4 * 8 + 4, D_LEFT);
        for (int i = 0; i < 16; i++) g->dbg_tick(PAC_KEY_LEFT);
        int fruit_on = 0;
        for (int i = 0; i < 8 && !fruit_on; i++) {
            g->dbg_tick(0);
            if (g->get_fruit() == 1) fruit_on = 1;
        }
        g->dbg_place_pac(14 * 8 + 4, 20 * 8 + 4, D_RIGHT);
        int sc0 = g->get_score();
        for (int i = 0; i < 16; i++) g->dbg_tick(PAC_KEY_LEFT);
        sv(fruit_on && g->get_fruit() == 0 && g->get_score() == sc0 + 100,
           "fruit: appears as cherries after 70 dots, eaten at (14,20) for 100 points");
    }

    /* 16. ghost speed in the tunnel (imported original rule) and deterministic frame hashes */
    {
        uint32_t h[2];
        for (int run = 0; run < 2; run++) {
            g->reset();
            for (int i = 0; i < 10; i++) g->step(1.0f / 60.0f, 0, 0);
            g->step(1.0f / 60.0f, 0, PAC_KEY_RIGHT);
            for (int i = 0; i < 500; i++) g->step(1.0f / 60.0f, PAC_KEY_LEFT, 0);
            g->step(1.0f / 60.0f, PAC_KEY_UP, 0);
            for (int i = 0; i < 900; i++) g->step(1.0f / 60.0f, PAC_KEY_UP, 0);
            if (g->get_screen() == 0) { g->step(1.0f / 60.0f, 0, PAC_KEY_ENTER); for (int i = 0; i < 300; i++) g->step(1.0f / 60.0f, 0, 0); }
            g->render(&fb);
            h[run] = fb_hash(&fb);
        }
        snprintf(buf, sizeof(buf), "determinism: identical tick/input script -> identical frame hash %08x, score %d, pac at (%d,%d)", h[0], g->get_score(), g->get_px(), g->get_py());
        sv(h[0] == h[1] && g->get_score() > 0 && g->get_px() != 112, buf);
        g->render(&fb);
        uint32_t hs = fb_hash(&fb);
        sv(hs != 0, "renderer: produces a non-empty framebuffer");
    }

    /* 17. controls: P pauses the clock, P resumes, R goes back to the attract screen */
    {
        g->reset();
        g->step(1.0f / 60.0f, 0, PAC_KEY_P);
        int paused_ok = g->is_paused() == 1;
        int t0 = g->get_tick();
        for (int i = 0; i < 30; i++) g->step(1.0f / 60.0f, 0, 0);
        int frozen_tick = g->get_tick() == t0;
        g->step(1.0f / 60.0f, 0, PAC_KEY_P);
        for (int i = 0; i < 30; i++) g->step(1.0f / 60.0f, 0, 0);
        int advanced = g->get_tick() > t0 && g->is_paused() == 0;
        g->step(1.0f / 60.0f, 0, PAC_KEY_R);
        int restarted = g->get_screen() == 0 && g->get_score() == 0 && g->get_lives() == PAC_LIVES && g->is_paused() == 0;
        sv(paused_ok && frozen_tick && advanced && restarted,
           "controls: P pauses the 60 Hz clock, P resumes, R returns to the attract screen");
    }

    free(g);
    fb_free(&fb);
    if (g_sfails == 0) {
        printf("SELFTEST PASSED\n");
        return 0;
    }
    printf("SELFTEST FAILED (%d)\n", g_sfails);
    return 1;
}

/* ------------------------------------------------------------------ */
/* headless bench / frame capture                                      */
/* ------------------------------------------------------------------ */
static int run_bench(int n) {
    Framebuffer fb;
    if (!fb_init(&fb, PAC_W, PAC_H)) return 1;
    PacGame *g = (PacGame *)malloc(sizeof(PacGame));
    if (!g) { fb_free(&fb); return 1; }
    g->reset();
    /* fixed scripted play: start the game, hold left, then up, then right */
    double t0 = now_sec();
    for (int i = 0; i < n; i++) {
        unsigned held = 0, pressed = 0;
        if (i == 2) pressed = PAC_KEY_ENTER;
        else if (i > 40 && i < 600) held = PAC_KEY_LEFT;
        else if (i >= 600 && i < 1100) held = PAC_KEY_UP;
        else if (i >= 1100) held = PAC_KEY_RIGHT;
        g->step(1.0f / 60.0f, held, pressed);
        g->render(&fb);
    }
    double ms = (now_sec() - t0) * 1000.0 / (double)n;
    printf("{\"frames\": %d, \"ms_per_frame\": %.3f, \"fps\": %.1f, \"hash\": \"%08x\", \"score\": %d}\n",
           n, ms, 1000.0 / ms, fb_hash(&fb), g->get_score());
    free(g);
    fb_free(&fb);
    return 0;
}

static int run_shot(const char *path, int frames, unsigned held, unsigned pressed, int autostart, const char *sched, const char *scenario) {
    Framebuffer fb;
    if (!fb_init(&fb, PAC_W, PAC_H)) return 1;
    PacGame *g = (PacGame *)malloc(sizeof(PacGame));
    if (!g) { fb_free(&fb); return 1; }
    g->reset();
    int scen = 0;
    if (scenario) {
        if (!strcmp(scenario, "eaten")) {
            g->dbg_start_play(); g->dbg_hold_house();
            g->dbg_place_pac(108, 212, D_UP);
            g->dbg_place_ghost(0, 108, 212, D_UP, GS_FRIGHT);
            g->dbg_set_fright(0, 10);
            scen = 1;
        } else if (!strcmp(scenario, "death")) {
            g->dbg_start_play(); g->dbg_hold_house();
            g->dbg_place_pac(108, 212, D_UP);
            g->dbg_place_ghost(0, 108, 212, D_UP, GS_CHASE);
            scen = 2;
        } else if (!strcmp(scenario, "gameover")) {
            g->dbg_start_play(); g->dbg_hold_house();
            g->dbg_set_lives(0);
            g->dbg_place_pac(108, 212, D_UP);
            g->dbg_place_ghost(0, 108, 212, D_UP, GS_CHASE);
            scen = 3;
        } else if (!strcmp(scenario, "play")) {
            g->dbg_start_play(); g->dbg_hold_house();
            g->dbg_place_pac(108, 212, D_UP);
            scen = 4;
        }
    }
    int sf[64], sh[64], sn = 0;
    if (sched) {
        const char *p = sched;
        while (*p && sn < 64) {
            int f = atoi(p);
            const char *colon = strchr(p, ':');
            if (!colon) break;
            unsigned h = (unsigned)strtoul(colon + 1, NULL, 10);
            sf[sn] = f; sh[sn] = (int)h; sn++;
            const char *comma = strchr(p, ',');
            if (!comma) break;
            p = comma + 1;
        }
    }
    for (int i = 0; i < frames; i++) {
        if (scen > 0) {
            g->dbg_tick(held);
            continue;
        }
        unsigned pr = (i == 0) ? pressed : 0;
        unsigned h = held;
        if (autostart && i == 1) pr |= PAC_KEY_ENTER;
        for (int k = 0; k < sn; k++) if (i >= sf[k]) h = (unsigned)sh[k];
        g->step(1.0f / 60.0f, h, pr);
    }
    g->render(&fb);
    int ok = fb_ppm(&fb, path);
    printf("{\"shot\": \"%s\", \"ok\": %d, \"frames\": %d, \"score\": %d, \"state\": %d, \"screen\": %d, \"pac\": [%d, %d], \"dir\": %d, \"round\": %d, \"lives\": %d, \"dots\": %d, \"freeze\": %d, \"fruit\": %d, \"paused\": %d, \"hash\": \"%08x\", \"ghosts\": [[%d, %d, %d], [%d, %d, %d], [%d, %d, %d], [%d, %d, %d]]}\n",
           path, ok, frames, g->get_score(), g->get_state(), g->get_screen(), g->get_px(), g->get_py(), g->get_pdir(),
           g->get_round(), g->get_lives(), g->get_dots_eaten(), g->get_freeze(), g->get_fruit(), g->is_paused(), fb_hash(&fb),
           g->get_gx(0), g->get_gy(0), g->get_gstate(0), g->get_gx(1), g->get_gy(1), g->get_gstate(1),
           g->get_gx(2), g->get_gy(2), g->get_gstate(2), g->get_gx(3), g->get_gy(3), g->get_gstate(3));
    free(g);
    fb_free(&fb);
    return ok ? 0 : 1;
}


/* ------------------------------------------------------------------ */
/* native audio: square-wave voices for the pacman.c sound effects      */
/* (std == budget-arcade style chip tones; the browser harness plays    */
/*  the same event ids through WebAudio in web/game.js)                 */
/* ------------------------------------------------------------------ */
#ifndef PAC_NO_AUDIO
#define PAC_SR 44100
#define PAC_VOICES 4

typedef struct {
    int kind;
    int seen;
    double n;
    double phase;
} PacVoice;

static PacVoice g_pv[PAC_VOICES];
static int g_chomp = 0;
static int g_pv_seq = 0;

/* the classic Pac-Man start tune (B5/F#5/D#5 ... the arcade prelude) */
static const double PAC_JINGLE_F[32] = {
    493.88, 987.77, 739.99, 622.25, 987.77, 739.99, 622.25,
    523.25, 1046.50, 783.99, 659.25, 1046.50, 783.99, 659.25,
    493.88, 987.77, 739.99, 622.25, 987.77, 739.99, 622.25,
    622.25, 659.25, 698.46, 698.46, 739.99, 783.99, 783.99, 830.61, 880.00, 987.77, 0.0
};
static const double PAC_JINGLE_D[32] = {
    0.105, 0.105, 0.105, 0.105, 0.105, 0.105, 0.21,
    0.105, 0.105, 0.105, 0.105, 0.105, 0.105, 0.21,
    0.105, 0.105, 0.105, 0.105, 0.105, 0.105, 0.21,
    0.085, 0.085, 0.085, 0.085, 0.085, 0.085, 0.085, 0.085, 0.085, 0.34, 0.0
};

static int pac_snd_len(int kind) {
    switch (kind) {
    case SND_DOT: return (int)(0.055 * PAC_SR);
    case SND_PILL: return (int)(0.22 * PAC_SR);
    case SND_GHOST: return (int)(0.30 * PAC_SR);
    case SND_DEATH: return (int)(1.10 * PAC_SR);
    case SND_CLEAR: return (int)(0.66 * PAC_SR);
    case SND_FRUIT: return (int)(0.18 * PAC_SR);
    case SND_PRELUDE: return (int)(3.6 * PAC_SR);
    case SND_WEEOOH: return (int)(1.1 * PAC_SR);
    case SND_FRIGHT: return (int)(0.9 * PAC_SR);
    default: return 0;
    }
}

static double pac_snd_freq(int kind, double t) {
    if (kind == SND_DOT) return (g_chomp & 1) ? 225.0 : 305.0;
    if (kind == SND_PILL) return 230.0 - 100.0 * (t / 0.22);
    if (kind == SND_GHOST) return 320.0 + 900.0 * (t / 0.30);
    if (kind == SND_DEATH) return 760.0 - 640.0 * (t / 1.10) + 25.0 * sin(t * 55.0);
    if (kind == SND_CLEAR) {
        static const double n[5] = { 523.25, 659.25, 783.99, 1046.50, 1318.51 };
        int k = (int)(t / 0.11);
        if (k > 4) k = 4;
        return n[k];
    }
    if (kind == SND_FRUIT) return 880.0 + 520.0 * (t / 0.18);
    if (kind == SND_WEEOOH) return (((int)(t / 0.16)) & 1) ? 300.0 : 385.0;
    if (kind == SND_FRIGHT) return (((int)(t / 0.09)) & 1) ? 185.0 : 150.0;
    if (kind == SND_PRELUDE) {
        double acc = 0.0;
        for (int i = 0; i < 32; i++) {
            acc += PAC_JINGLE_D[i];
            if (t < acc) return PAC_JINGLE_F[i];
        }
        return 0.0;
    }
    return 0.0;
}

static void pac_audio_init(void) {
    for (int v = 0; v < PAC_VOICES; v++) { g_pv[v].kind = 0; g_pv[v].seen = 0; g_pv[v].n = 0.0; g_pv[v].phase = 0.0; }
    g_chomp = 0;
    g_pv_seq = 0;
}

static void pac_audio_trigger(int id) {
    if (pac_snd_len(id) <= 0) return;
    if (id == SND_DOT) g_chomp ^= 1;
    int slot = -1;
    for (int v = 0; v < PAC_VOICES; v++) if (g_pv[v].kind == 0) { slot = v; break; }
    if (slot < 0) {
        for (int v = 0; v < PAC_VOICES; v++) {
            if (slot < 0 || g_pv[v].seen < g_pv[slot].seen) slot = v;
        }
    }
    g_pv[slot].kind = id;
    g_pv[slot].n = 0.0;
    g_pv[slot].phase = 0.0;
    g_pv[slot].seen = ++g_pv_seq;
}

static void pac_audio_cb(ma_device *dev, void *out, const void *in, ma_uint32 frames) {
    (void)dev;
    (void)in;
    float *o = (float *)out;
    for (ma_uint32 i = 0; i < frames; i++) {
        float s = 0.0f;
        for (int v = 0; v < PAC_VOICES; v++) {
            if (g_pv[v].kind <= 0) continue;
            int kind = g_pv[v].kind;
            double t = g_pv[v].n / (double)PAC_SR;
            int len = pac_snd_len(kind);
            if (len <= 0 || g_pv[v].n >= (double)len) { g_pv[v].kind = 0; continue; }
            double f = pac_snd_freq(kind, t);
            double dt = f / (double)PAC_SR;
            g_pv[v].phase += dt;
            if (g_pv[v].phase >= 1.0) g_pv[v].phase -= floor(g_pv[v].phase);
            float sq = (g_pv[v].phase < 0.5) ? 1.0f : -1.0f;
            double att = g_pv[v].n / 150.0;
            if (att > 1.0) att = 1.0;
            double rel = (double)(len - g_pv[v].n) / 500.0;
            if (rel > 1.0) rel = 1.0;
            float amp = 0.16f * (float)(att * rel);
            if (kind == SND_DOT || kind == SND_WEEOOH || kind == SND_FRIGHT || kind == SND_PRELUDE) amp *= 1.0f;
            if (kind == SND_DEATH) amp *= 1.2f;
            s += sq * amp;
            g_pv[v].n += 1.0;
        }
        if (s > 0.95f) s = 0.95f;
        if (s < -0.95f) s = -0.95f;
        o[i * 2] = s;
        o[i * 2 + 1] = s;
    }
}

#else
#define PAC_SR 44100
static void pac_audio_init(void) {}
static void pac_audio_trigger(int id) { (void)id; }
static void pac_audio_cb(void *dev, void *out, const void *in, unsigned frames) { (void)dev; (void)out; (void)in; (void)frames; }
#endif

/* ------------------------------------------------------------------ */
/* native SDL3 window                                                  */
/* ------------------------------------------------------------------ */
static int run_window(void) {
    Framebuffer fb;
    if (!fb_init(&fb, PAC_W, PAC_H)) { fprintf(stderr, "pacman: out of memory\n"); return 1; }
    PacGame *g = (PacGame *)malloc(sizeof(PacGame));
    if (!g) { fb_free(&fb); return 1; }
    g->reset();
    Stage ui = Stage("C+ Pac-Man", PAC_W, PAC_H);
    if (!ui.ok()) {
        fprintf(stderr, "pacman: cannot open window: %s\n", SDL_GetError());
        free(g);
        fb_free(&fb);
        return 1;
    }
    pac_audio_init();
#ifndef PAC_NO_AUDIO
    error aerr = error();
    audio_context actx = audio_context(0, &aerr);
    error derr = error();
    audio_device adev = audio_device(actx.native(), 0, PAC_SR, 2, pac_audio_cb, NULL, &derr);
    int audio_on = adev.valid();
    if (audio_on && adev.start(&derr) != STDLIB_OK) audio_on = 0;
#else
    int audio_on = 0;
#endif
    double last = ui.time();
    int running = 1;
    while (running) {
        unsigned pressed = 0;
        int k;
        while ((k = ui.poll()) != 0) {
            if (k == KEY_ESC) running = 0;
            if (k == 'R') pressed |= PAC_KEY_R;
            if (k == 'P') pressed |= PAC_KEY_P;
            if (k == KEY_ENTER || k == KEY_SPACE) pressed |= (1u << 23);
            if (k == KEY_UP || k == 'W') pressed |= PAC_KEY_UP;
            if (k == KEY_DOWN || k == 'S') pressed |= PAC_KEY_DOWN;
            if (k == KEY_LEFT || k == 'A') pressed |= PAC_KEY_LEFT;
            if (k == KEY_RIGHT || k == 'D') pressed |= PAC_KEY_RIGHT;
        }
        unsigned held = 0;
        if (ui.held_key(KEY_UP) || ui.held_key('W')) held |= PAC_KEY_UP;
        if (ui.held_key(KEY_DOWN) || ui.held_key('S')) held |= PAC_KEY_DOWN;
        if (ui.held_key(KEY_LEFT) || ui.held_key('A')) held |= PAC_KEY_LEFT;
        if (ui.held_key(KEY_RIGHT) || ui.held_key('D')) held |= PAC_KEY_RIGHT;
        double now = ui.time();
        float dt = (float)(now - last);
        last = now;
        g->step(dt, held, pressed);
        int snd;
        while ((snd = g->take_sound()) != 0) if (audio_on) pac_audio_trigger(snd);
        g->render(&fb);
        ui.present(fb.px);
        if (ui.is_closed()) running = 0;
        SDL_Delay(4);
    }
#ifndef PAC_NO_AUDIO
    if (audio_on) adev.stop(&derr);
    adev.drop();
    actx.drop();
#endif
    ui.drop();
    free(g);
    fb_free(&fb);
    return 0;
}

int main(int argc, char **argv) {
    int frames = 0, autostart = 0;
    unsigned held = 0, pressed = 0;
    CPLUS_NULLABLE const char *shot_path = NULL;
    CPLUS_NULLABLE const char *sched = NULL;
    CPLUS_NULLABLE const char *scenario = NULL;
    int bench_n = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest")) {
            return selftest();
        } else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("pacman — Pac-Man in Modern C+ (port of floooh/pacman.c)\n");
            printf("usage: pacman [--selftest] [--bench N] [--shot file.ppm --frames N --held B --press B --autostart --sched \"f:h,...\" --scenario eaten|death|gameover|play]\n");
            printf("controls: arrows/WASD move, P pause, R attract screen, Esc quit\n");
            return 0;
        } else if (!strcmp(argv[i], "--bench") && i + 1 < argc) {
            bench_n = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--shot") && i + 1 < argc) {
            shot_path = argv[++i];
        } else if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--held") && i + 1 < argc) {
            held = (unsigned)strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--press") && i + 1 < argc) {
            pressed = (unsigned)strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--autostart")) {
            autostart = 1;
        } else if (!strcmp(argv[i], "--sched") && i + 1 < argc) {
            sched = argv[++i];
        } else if (!strcmp(argv[i], "--scenario") && i + 1 < argc) {
            scenario = argv[++i];
        }
    }
    if (bench_n > 0) return run_bench(bench_n);
    if (shot_path) return run_shot(shot_path, frames, held, pressed, autostart, sched, scenario);
    return run_window();
}
