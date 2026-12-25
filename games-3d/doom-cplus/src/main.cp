/*
 * doom-cplus — a Doom-style software raycaster written in C+.
 *
 * Fixed-timestep simulation (1/60 s), DDA raycasting with shaded procedural
 * wall textures, billboard enemies, hitscan shooting, and a HUD. The exact same
 * game_step()/game_render() pair drives both the native window and the
 * deterministic headless modes used by tests and benchmarks.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include "cplus/cplus.h"
#include <cplus/stl.h>
#include "fb.hp"
#include "stage.hp"

#define W 960
#define H 600
#define MAPW 24
#define MAPH 24
#define MAX_ENEMIES 12
#define TEX 64
#define PI 3.14159265f
#define FOV_TAN 0.72f

class Input {
    float mf, ms, turn;
    int shoot, run;
};

static const char *MAP[MAPH] = {
    "111111111111111111111111",
    "1......................1",
    "1..2222........3333....1",
    "1..2...........3.......1",
    "1..2...........3...44..1",
    "1..............3...4...1",
    "1......2222....3...4...1",
    "1......2...........4...1",
    "1......2...............1",
    "1......................1",
    "1....3333.....4444.....1",
    "1....3........4........1",
    "1....3........4........1",
    "1....3........4444.....1",
    "1......................1",
    "1..4444.......2222.....1",
    "1..4..............2....1",
    "1..4..............2....1",
    "1..4..............2....1",
    "1..4444.......2222.....1",
    "1......................1",
    "1.....333333333333.....1",
    "1......................1",
    "111111111111111111111111"
};

static const float SPAWN[MAX_ENEMIES][3] = {
    { 9.5f,  1.5f, 0}, {15.5f,  1.7f, 1}, {20.5f,  1.5f, 2}, { 4.5f,  5.5f, 0},
    {11.5f,  5.5f, 1}, {16.5f,  8.5f, 0}, { 7.5f, 12.5f, 1}, { 3.5f, 16.5f, 1},
    {18.5f, 16.5f, 2}, {11.5f, 20.5f, 0}, {19.5f,  9.5f, 0}, { 8.5f, 15.5f, 1}
};

class Player {
    float x, y, ang, hp, ammo, kills, shots, hits, score;
    float bob, recoil, hurt_flash;
    int fire_cool, dead;
};

class Enemy {
    float x, y, hp, maxhp, flash, cooldown, alive, kind, wander_t, wx, wy;
};

/* The whole arena is one Modern C+ value: the tile map lives in a
 * std::vector<int, arena> and the game object owns it through drop(). */
class Game {
    Player pl;
    Enemy en[MAX_ENEMIES];
    std::vector<int, arena> tiles;
    uint64_t tick;
    uint32_t rng;
    float time;

    uint32_t rnd(void);
    float frnd(void);
    int tile_at(int mx, int my);
    int los(float x0, float y0, float x1, float y1);
    void player_shoot(void);
    void init(void);
    void step(float dt, float mf, float ms, float turn, int shoot, int run);
    void render_world(Framebuffer *fb);
    void render_hud(Framebuffer *fb);
    void render(Framebuffer *fb);
    Input scripted_input(int bot);
    void drop(void);
};

static uint32_t tex[TEX * TEX * 4];

uint32_t Game::rnd(void) {
    Game *g = this;
    uint32_t x = g->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g->rng = x;
    return x;
}
float Game::frnd(void) {
    Game *g = this;
    return (float)(g->rnd() & 0xFFFFu) / 65536.0f;
}

int Game::tile_at(int mx, int my) {
    if (mx < 0 || my < 0 || mx >= MAPW || my >= MAPH) return 1;
    return this->tiles.at(my * MAPW + mx);
}

static void build_textures(void) {
    for (int t = 0; t < 4; t++) {
        for (int y = 0; y < TEX; y++) {
            for (int x = 0; x < TEX; x++) {
                uint32_t h = (uint32_t)(x * 73856093u ^ y * 19349663u ^ (uint32_t)(t + 1) * 83492791u);
                h ^= h >> 13; h *= 2654435761u; h ^= h >> 16;
                int noise = (int)(h & 31) - 16;
                uint32_t c;
                if (t == 0) { /* grey stone bricks */
                    int mortar = (y % 16 < 2) || ((x + (y / 16) * 8) % 32 < 2);
                    c = mortar ? rgb(52, 52, 58) : rgb(128 + noise, 126 + noise, 130 + noise);
                } else if (t == 1) { /* red brick */
                    int mortar = (y % 12 < 2) || ((x + (y / 12) * 8) % 24 < 2);
                    c = mortar ? rgb(46, 22, 22) : rgb(150 + noise, 48 + noise / 2, 40 + noise / 2);
                } else if (t == 2) { /* tech panel */
                    int seam = (x % 16 == 0) || (y % 16 == 0);
                    int light = (y % 16 == 7) && ((x % 16) > 4) && ((x % 16) < 11);
                    c = seam ? rgb(22, 28, 46) : (light ? rgb(70, 220, 240) : rgb(42 + noise / 2, 58 + noise / 2, 98 + noise / 2));
                } else { /* acid / moss */
                    int vein = ((x * 3 + y * 5) % 29) < 2;
                    c = vein ? rgb(20, 60, 26) : rgb(46 + noise / 2, 150 + noise, 58 + noise / 2);
                }
                tex[t * TEX * TEX + y * TEX + x] = c;
            }
        }
    }
}

void Game::init(void) {
    Game *g = this;
    memset(&g->pl, 0, sizeof(g->pl));
    memset(&g->en[0], 0, sizeof(g->en));
    g->tick = 0;
    g->time = 0.0f;
    g->rng = 0x12345678u;
    g->pl.x = 2.5f; g->pl.y = 1.5f; g->pl.ang = 0.0f;
    g->pl.hp = 100; g->pl.ammo = 48;
    for (int i = 0; i < MAX_ENEMIES; i++) {
        g->en[i].x = SPAWN[i][0]; g->en[i].y = SPAWN[i][1];
        g->en[i].kind = SPAWN[i][2];
        g->en[i].maxhp = SPAWN[i][2] == 0 ? 60.0f : (SPAWN[i][2] == 1 ? 90.0f : 70.0f);
        g->en[i].hp = g->en[i].maxhp;
        g->en[i].alive = 1;
    }
    g->tiles.clear();
    for (int y = 0; y < MAPH; y++) {
        for (int x = 0; x < MAPW; x++) {
            char c = MAP[y][x];
            g->tiles.push_back(c == '.' ? 0 : c - '0');
        }
    }
}

int Game::los(float x0, float y0, float x1, float y1) {
    Game *g = this;
    float dx = x1 - x0, dy = y1 - y0;
    float dist = sqrtf(dx * dx + dy * dy);
    if (dist < 0.001f) return 1;
    int steps = (int)(dist / 0.12f) + 1;
    for (int i = 1; i < steps; i++) {
        float t = (float)i / (float)steps;
        if (g->tile_at((int)(x0 + dx * t), (int)(y0 + dy * t)) > 0) return 0;
    }
    return 1;
}

static int try_move(Game *g, float *x, float *y, float nx, float ny) {
    const float R = 0.26f;
    int blocked = 0;
    if (g->tile_at((int)(nx + (nx > *x ? R : -R)), (int)*y) == 0 &&
        g->tile_at((int)(nx + (nx > *x ? R : -R)), (int)(*y + R)) == 0 &&
        g->tile_at((int)(nx + (nx > *x ? R : -R)), (int)(*y - R)) == 0) *x = nx; else blocked = 1;
    if (g->tile_at((int)*x, (int)(ny + (ny > *y ? R : -R))) == 0 &&
        g->tile_at((int)(*x + R), (int)(ny + (ny > *y ? R : -R))) == 0 &&
        g->tile_at((int)(*x - R), (int)(ny + (ny > *y ? R : -R))) == 0) *y = ny; else blocked = 1;
    return !blocked;
}

void Game::player_shoot(void) {
    Game *g = this;
    Player *p = &g->pl;
    if (p->ammo <= 0 || p->fire_cool > 0 || p->dead) return;
    p->ammo -= 1; p->shots += 1; p->recoil = 1.0f; p->fire_cool = 12;
    float dx = cosf(p->ang), dy = sinf(p->ang);
    int best = -1; float best_d = 1e9f;
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy *e = &g->en[i];
        if (!e->alive) continue;
        float ex = e->x - p->x, ey = e->y - p->y;
        float d = sqrtf(ex * ex + ey * ey);
        if (d > 16.0f) continue;
        float dot = (ex * dx + ey * dy) / (d > 0.001f ? d : 0.001f);
        float spread = 0.09f + 0.25f / (d + 1.0f);
        if (dot < 1.0f - spread) continue;
        if (!g->los(p->x, p->y, e->x, e->y)) continue;
        if (d < best_d) { best_d = d; best = i; }
    }
    if (best >= 0) {
        Enemy *e = &g->en[best];
        float dmg = 30.0f + g->frnd() * 14.0f;
        e->hp -= dmg; e->flash = 1.0f; p->hits += 1;
        if (e->hp <= 0) { e->alive = 0; p->kills += 1; p->score += 100; }
        else p->score += 10;
    }
}

void Game::step(float dt, float mf, float ms, float turn, int shoot, int run) {
    Game *g = this;
    Player *p = &g->pl;
    g->tick += 1; g->time += dt;
    if (p->dead) return;
    float speed = run ? 4.6f : 3.0f;
    float ca = cosf(p->ang), sa = sinf(p->ang);
    float nx = p->x + (ca * mf - sa * ms) * speed * dt;
    float ny = p->y + (sa * mf + ca * ms) * speed * dt;
    try_move(g, &p->x, &p->y, nx, ny);
    p->ang += turn * 2.4f * dt;
    if (p->ang > PI) p->ang -= 2 * PI;
    if (p->ang < -PI) p->ang += 2 * PI;
    p->bob += (mf != 0 || ms != 0) ? dt * (run ? 11.0f : 8.0f) : 0;
    if (p->fire_cool > 0) p->fire_cool--;
    if (p->recoil > 0) p->recoil -= dt * 6.0f; if (p->recoil < 0) p->recoil = 0;
    if (p->hurt_flash > 0) p->hurt_flash -= dt * 2.5f; if (p->hurt_flash < 0) p->hurt_flash = 0;
    if (shoot) g->player_shoot();

    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy *e = &g->en[i];
        if (e->flash > 0) { e->flash -= dt * 5.0f; if (e->flash < 0) e->flash = 0; }
        if (!e->alive) continue;
        if (e->cooldown > 0) e->cooldown -= dt;
        float ex = p->x - e->x, ey = p->y - e->y;
        float d = sqrtf(ex * ex + ey * ey);
        int sees = d < 11.0f && g->los(e->x, e->y, p->x, p->y);
        float espd = e->kind == 0 ? 1.25f : (e->kind == 1 ? 1.75f : 0.95f);
        if (sees || d < 3.0f) {
            if (d > 0.85f) {
                e->x += ex / d * espd * dt; e->y += ey / d * espd * dt;
                if (g->tile_at((int)e->x, (int)e->y) > 0) { e->x -= ex / d * espd * dt; e->y -= ey / d * espd * dt; }
            } else if (e->cooldown <= 0) {
                p->hp -= 5.0f + g->frnd() * 7.0f;
                p->hurt_flash = 1.0f; e->cooldown = 1.05f;
                if (p->hp <= 0) { p->hp = 0; p->dead = 1; }
            }
        } else {
            e->wander_t -= dt;
            if (e->wander_t <= 0) { e->wander_t = 1.5f + g->frnd() * 2.0f; e->wx = g->frnd() * 2 - 1; e->wy = g->frnd() * 2 - 1; }
            float tx = e->x + e->wx * 0.8f * dt, ty = e->y + e->wy * 0.8f * dt;
            if (g->tile_at((int)tx, (int)ty) == 0) { e->x = tx; e->y = ty; }
        }
    }
}

/* --- rendering ---------------------------------------------------------- */

static inline uint32_t enemy_pixel(int kind, float u, float v) {
    /* u,v in [0,1], v=0 top. Returns 0xFFFFFFFF for transparent. */
    float cx = u - 0.5f;
    uint32_t body, dark, eye;
    if (kind == 0) { body = rgb(196, 84, 40); dark = rgb(110, 36, 20); eye = rgb(255, 226, 90); }
    else if (kind == 1) { body = rgb(128, 62, 190); dark = rgb(66, 26, 104); eye = rgb(140, 255, 120); }
    else { body = rgb(44, 132, 168); dark = rgb(18, 58, 84); eye = rgb(255, 255, 255); }
    /* horns */
    if (v < 0.18f && (fabsf(cx - 0.22f) < 0.05f || fabsf(cx + 0.22f) < 0.05f)) return dark;
    /* head */
    float hx = cx / 0.24f, hy = (v - 0.30f) / 0.15f;
    if (hx * hx + hy * hy < 1.0f) {
        if (fabsf(cx - 0.10f) < 0.04f && fabsf(v - 0.28f) < 0.025f) return eye;
        if (fabsf(cx + 0.10f) < 0.04f && fabsf(v - 0.28f) < 0.025f) return eye;
        if (fabsf(cx) < 0.09f && v > 0.35f && v < 0.39f) return dark;
        return shade(body, v < 0.2f ? 1.1f : 0.95f);
    }
    /* torso */
    float bx = cx / (0.32f - 0.06f * v), by = (v - 0.66f) / 0.27f;
    if (bx * bx + by * by < 1.0f) {
        if (fabsf(cx) < 0.02f) return dark;
        return shade(body, 0.85f - 0.2f * (v - 0.5f));
    }
    /* arms */
    if (v > 0.44f && v < 0.82f && (fabsf(cx - 0.36f) < 0.07f || fabsf(cx + 0.36f) < 0.07f)) return shade(body, 0.7f);
    return 0xFFFFFFFFu;
}

void Game::render_world(Framebuffer *fb) {
    Game *g = this;
    Player *p = &g->pl;
    int w = fb->w, h = fb->h;
    float dirx = cosf(p->ang), diry = sinf(p->ang);
    float planex = -diry * FOV_TAN, planey = dirx * FOV_TAN;
    int bob = (int)(sinf(p->bob) * 3.0f);
    float horizon = h * 0.5f + bob;
    static float zbuf[W];

    for (int x = 0; x < w; x++) {
        float camx = 2.0f * (float)x / (float)w - 1.0f;
        float rdx = dirx + planex * camx, rdy = diry + planey * camx;
        int mapx = (int)p->x, mapy = (int)p->y;
        float ddX = rdx == 0 ? 1e30f : fabsf(1.0f / rdx);
        float ddY = rdy == 0 ? 1e30f : fabsf(1.0f / rdy);
        int stepx = rdx < 0 ? -1 : 1, stepy = rdy < 0 ? -1 : 1;
        float sdx = (rdx < 0 ? (p->x - mapx) : (mapx + 1 - p->x)) * ddX;
        float sdy = (rdy < 0 ? (p->y - mapy) : (mapy + 1 - p->y)) * ddY;
        int side = 0, tile = 0, guard = 0;
        while (guard++ < 64) {
            if (sdx < sdy) { sdx += ddX; mapx += stepx; side = 0; }
            else { sdy += ddY; mapy += stepy; side = 1; }
            tile = g->tile_at(mapx, mapy);
            if (tile > 0) break;
        }
        float dist = side == 0 ? (sdx - ddX) : (sdy - ddY);
        if (dist < 0.05f) dist = 0.05f;
        zbuf[x] = dist;
        int lineH = (int)(h / dist);
        int y0 = (int)(horizon - lineH * 0.5f), y1 = (int)(horizon + lineH * 0.5f);
        float wallX = side == 0 ? p->y + dist * rdy : p->x + dist * rdx;
        wallX -= floorf(wallX);
        int texX = (int)(wallX * TEX);
        if ((side == 0 && rdx > 0) || (side == 1 && rdy < 0)) texX = TEX - 1 - texX;
        int t = tile - 1; if (t < 0) t = 0; if (t > 3) t = 3;
        float shade_f = (side == 1 ? 0.72f : 1.0f) * (1.0f / (1.0f + dist * dist * 0.02f));
        float step = (float)TEX / (float)lineH;

        /* ceiling + floor */
        int ys = y0 < 0 ? 0 : y0;
        int ye = y1 > h ? h : y1;
        for (int y = 0; y < ys; y++) {
            float t2 = horizon > 0 ? (float)y / horizon : 0;
            fb->px[(size_t)y * (size_t)w + (size_t)x] = mixc(rgb(12, 12, 20), rgb(58, 56, 66), t2);
        }
        for (int y = (ye < h ? ye : h); y < h; y++) {
            float t2 = (float)(y - horizon) / (float)(h - horizon + 1);
            fb->px[(size_t)y * (size_t)w + (size_t)x] = mixc(rgb(46, 43, 40), rgb(86, 78, 66), t2);
        }
        float texpos = ((float)ys - horizon + lineH * 0.5f) * step;
        for (int y = ys; y < ye; y++) {
            int ty = (int)texpos & (TEX - 1);
            texpos += step;
            uint32_t c = tex[t * TEX * TEX + ty * TEX + texX];
            fb->px[(size_t)y * (size_t)w + (size_t)x] = shade(c, shade_f);
        }
    }

    /* sprites (enemies), far to near */
    int order[MAX_ENEMIES];
    float edist[MAX_ENEMIES];
    for (int i = 0; i < MAX_ENEMIES; i++) { order[i] = i; float dx = g->en[i].x - p->x, dy = g->en[i].y - p->y; edist[i] = dx * dx + dy * dy; }
    for (int i = 0; i < MAX_ENEMIES; i++)
        for (int j = i + 1; j < MAX_ENEMIES; j++)
            if (edist[order[j]] > edist[order[i]]) { int t = order[i]; order[i] = order[j]; order[j] = t; }

    float invdet = 1.0f / (planex * diry - dirx * planey);
    for (int oi = 0; oi < MAX_ENEMIES; oi++) {
        Enemy *e = &g->en[order[oi]];
        if (!e->alive) continue;
        float sx = e->x - p->x, sy = e->y - p->y;
        float tx = invdet * (diry * sx - dirx * sy);
        float ty = invdet * (-planey * sx + planex * sy);
        if (ty < 0.15f) continue;
        int screenX = (int)((float)w * 0.5f * (1.0f + tx / ty));
        float size = e->kind == 1 ? 1.15f : 0.92f;
        int spriteH = (int)fabsf((float)h / ty) * (int)(size * 100) / 100;
        int spriteW = spriteH;
        int dsx = screenX - spriteW / 2, dsy = (int)(horizon - spriteH * 0.5f);
        int x0 = dsx < 0 ? 0 : dsx, x1 = dsx + spriteW > w ? w : dsx + spriteW;
        int y0 = dsy < 0 ? 0 : dsy, y1 = dsy + spriteH > h ? h : dsy + spriteH;
        float fogshade = 1.0f / (1.0f + ty * ty * 0.02f);
        for (int x = x0; x < x1; x++) {
            if (zbuf[x] <= ty) continue;
            float u = (float)(x - dsx) / (float)spriteW;
            for (int y = y0; y < y1; y++) {
                float v = (float)(y - dsy) / (float)spriteH;
                uint32_t c = enemy_pixel((int)e->kind, u, v);
                if (c == 0xFFFFFFFFu) continue;
                if (e->flash > 0) c = mixc(c, rgb(255, 255, 255), e->flash * 0.75f);
                fb->px[(size_t)y * (size_t)w + (size_t)x] = shade(c, fogshade);
            }
        }
    }

    /* crosshair */
    uint32_t ch = rgb(220, 240, 220);
    fb_rect(fb, w / 2 - 9, h / 2 - 1, 7, 2, ch); fb_rect(fb, w / 2 + 3, h / 2 - 1, 7, 2, ch);
    fb_rect(fb, w / 2 - 1, h / 2 - 9, 2, 7, ch); fb_rect(fb, w / 2 - 1, h / 2 + 3, 2, 7, ch);

    /* weapon */
    int gx = w / 2, gy = h - 26 + (int)(sinf(p->bob * 0.5f) * 4.0f) + (int)(p->recoil * 18.0f);
    uint32_t metal = rgb(74, 78, 88), metal2 = rgb(52, 56, 66), grip = rgb(34, 30, 28);
    fb_rect(fb, gx - 16, gy - 60, 32, 70, metal2);
    fb_rect(fb, gx - 12, gy - 86, 24, 34, metal);
    fb_rect(fb, gx - 6, gy - 120, 12, 40, metal);
    fb_rect(fb, gx - 22, gy - 16, 44, 40, grip);
    fb_rect(fb, gx - 4, gy - 124, 8, 6, rgb(120, 124, 136));
    if (p->recoil > 0.55f) {
        int fy = gy - 128, r = 14 + (int)(p->recoil * 12);
        fb_circle(fb, gx, fy, r, rgb(255, 190, 60));
        fb_circle(fb, gx, fy, r / 2, rgb(255, 250, 210));
        fb_rect(fb, gx - r, fy - 2, 2 * r, 4, rgb(255, 200, 80));
        fb_rect(fb, gx - 2, fy - r, 4, 2 * r, rgb(255, 200, 80));
    }
}

void Game::render_hud(Framebuffer *fb) {
    Game *g = this;
    Player *p = &g->pl;
    int w = fb->w, h = fb->h;
    fb_rect_alpha(fb, 0, h - 64, w, 64, rgb(10, 10, 14), 0.82f);
    fb_rect(fb, 0, h - 64, w, 2, rgb(150, 40, 30));
    char buf[96];
    snprintf(buf, sizeof(buf), "HEALTH %d", (int)p->hp);
    fb_text(fb, 18, h - 52, buf, rgb(240, 90, 70), 2);
    fb_rect(fb, 214, h - 52, 180, 14, rgb(50, 20, 20));
    fb_rect(fb, 214, h - 52, (int)(180 * p->hp / 100.0f), 14, rgb(214, 62, 48));
    snprintf(buf, sizeof(buf), "AMMO %d", (int)p->ammo);
    fb_text(fb, 420, h - 52, buf, rgb(250, 210, 90), 2);
    fb_rect(fb, 620, h - 52, 120, 14, rgb(46, 40, 18));
    fb_rect(fb, 620, h - 52, (int)(120 * p->ammo / 48.0f), 14, rgb(232, 190, 60));
    snprintf(buf, sizeof(buf), "KILLS %d/%d", (int)p->kills, MAX_ENEMIES);
    fb_text(fb, 18, h - 26, buf, rgb(160, 200, 160), 1);
    snprintf(buf, sizeof(buf), "SCORE %d   TICK %llu", (int)p->score, (unsigned long long)g->tick);
    fb_text(fb, 220, h - 26, buf, rgb(160, 170, 200), 1);
    fb_text(fb, w - 360, h - 26, "WASD MOVE  ARROWS TURN  SPACE FIRE", rgb(130, 140, 150), 1);

    /* minimap */
    int ms = 5, mx0 = w - MAPW * ms - 16, my0 = 14;
    fb_rect_alpha(fb, mx0 - 4, my0 - 4, MAPW * ms + 8, MAPH * ms + 8, rgb(8, 8, 12), 0.72f);
    for (int y = 0; y < MAPH; y++)
        for (int x = 0; x < MAPW; x++) {
            int t = g->tile_at(x, y);
            if (t > 0) fb_rect(fb, mx0 + x * ms, my0 + y * ms, ms, ms, t == 1 ? rgb(96, 96, 104) : (t == 2 ? rgb(140, 52, 44) : (t == 3 ? rgb(40, 84, 120) : rgb(48, 110, 56))));
        }
    for (int i = 0; i < MAX_ENEMIES; i++) if (g->en[i].alive)
        fb_rect(fb, mx0 + (int)(g->en[i].x * ms) - 1, my0 + (int)(g->en[i].y * ms) - 1, 3, 3, rgb(250, 80, 60));
    fb_rect(fb, mx0 + (int)(p->x * ms) - 1, my0 + (int)(p->y * ms) - 1, 3, 3, rgb(120, 255, 140));
    fb_rect(fb, mx0 + (int)((p->x + cosf(p->ang) * 0.8f) * ms), my0 + (int)((p->y + sinf(p->ang) * 0.8f) * ms), 2, 2, rgb(120, 255, 140));

    if (p->hurt_flash > 0) fb_rect_alpha(fb, 0, 0, w, h, rgb(200, 20, 10), p->hurt_flash * 0.35f);
    if (p->dead) {
        fb_rect_alpha(fb, 0, 0, w, h, rgb(40, 0, 0), 0.6f);
        const char *m = "YOU DIED";
        fb_text_shadow(fb, (w - fb_text_w(m, 4)) / 2, h / 2 - 40, m, rgb(240, 70, 60), 4);
    } else if (p->kills >= MAX_ENEMIES) {
        const char *m = "ARENA CLEARED";
        fb_text_shadow(fb, (w - fb_text_w(m, 3)) / 2, 40, m, rgb(250, 220, 90), 3);
    }
}

void Game::render(Framebuffer *fb) {
    Game *g = this;
    g->render_world(fb);
    g->render_hud(fb);
}

void Game::drop(void) { this->tiles.clear(); }

/* --- input scripts ------------------------------------------------------ */

Input Game::scripted_input(int bot) {
    Game *g = this;
    Input in = {0, 0, 0, 0, 0};
    if (!bot) return in;
    int t = (int)(g->tick % 480);
    in.mf = (t < 60) ? 1.0f : ((t >= 200 && t < 300) ? 1.0f : 0.0f);
    in.ms = (t >= 140 && t < 180) ? 1.0f : 0.0f;
    in.turn = (t >= 60 && t < 110) ? -0.9f : ((t >= 300 && t < 360) ? 0.7f : 0.0f);
    in.shoot = ((int)g->tick % 10 == 0);
    in.run = 0;
    return in;
}

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void run_frames(Game *g, Framebuffer *fb, int frames, int render, int bot, CPLUS_NULLABLE const char *ppm) {
    for (int i = 0; i < frames; i++) {
        Input in = g->scripted_input(bot);
        g->step(1.0f / 60.0f, in.mf, in.ms, in.turn, in.shoot, in.run);
        if (render) g->render(fb);
    }
    if (ppm && render) fb_ppm(fb, ppm);
}

static void print_summary(const Game *g, const Framebuffer *fb, long frames, double fps) {
    const Player *p = &g->pl;
    int alive = 0;
    for (int i = 0; i < MAX_ENEMIES; i++) if (g->en[i].alive) alive++;
    printf("{\"mode\":\"frames\",\"frames\":%ld,\"kills\":%d,\"alive\":%d,\"shots\":%d,\"hits\":%d,"
           "\"hp\":%.1f,\"ammo\":%.0f,\"x\":%.3f,\"y\":%.3f,\"ang\":%.3f,\"hash\":\"%08x\",\"fps\":%.1f}\n",
           frames, (int)p->kills, alive, (int)p->shots, (int)p->hits, p->hp, p->ammo, p->x, p->y,
           p->ang, fb_hash(fb), fps);
}

static int selftest(void) {
    int fails = 0;
    Game game = Game();
    Game *g = &game;
    Framebuffer fb; fb_init(&fb, W, H);

    g->init();
    /* 1. wall collision: run west for 120 frames, x must stay >= 1 */
    for (int i = 0; i < 120; i++) g->step(1.0f / 60.0f, -1, 0, 0, 0, 1);
    if (g->pl.x < 1.0f) { printf("FAIL collision x=%.2f\n", g->pl.x); fails++; } else printf("PASS collision x=%.2f\n", g->pl.x);

    /* 2. shooting an enemy in line of sight reduces its hp */
    g->init();
    float hp0 = g->en[0].hp;
    g->pl.ammo = 10;
    for (int i = 0; i < 4; i++) { g->step(1.0f / 60.0f, 0, 0, 0, 1, 0); for (int k = 0; k < 15; k++) g->step(1.0f / 60.0f, 0, 0, 0, 0, 0); }
    if (!(g->en[0].hp < hp0 || !g->en[0].alive) || g->pl.hits < 1) { printf("FAIL shooting hp=%.1f hits=%.0f\n", g->en[0].hp, g->pl.hits); fails++; }
    else printf("PASS shooting hits=%.0f enemy_hp=%.1f->%.1f\n", g->pl.hits, hp0, g->en[0].alive ? g->en[0].hp : 0.0f);

    /* 3. deterministic 300-frame bot run twice produces identical framebuffer hash */
    uint32_t h1, h2;
    g->init(); run_frames(g, &fb, 300, 1, 1, NULL); h1 = fb_hash(&fb);
    g->init(); run_frames(g, &fb, 300, 1, 1, NULL); h2 = fb_hash(&fb);
    if (h1 != h2) { printf("FAIL determinism %08x != %08x\n", h1, h2); fails++; } else printf("PASS determinism hash=%08x\n", h1);

    /* 4. rendering produced non-uniform image (more than 64 distinct colors) */
    g->init(); run_frames(g, &fb, 30, 1, 1, NULL);
    int distinct = 0; uint32_t seen[512];
    for (int i = 0; i < W * H && distinct < 512; i++) {
        int found = 0;
        for (int j = 0; j < distinct; j++) if (seen[j] == fb.px[i]) { found = 1; break; }
        if (!found) seen[distinct++] = fb.px[i];
    }
    if (distinct < 64) { printf("FAIL render distinct_colors=%d\n", distinct); fails++; }
    else printf("PASS render distinct_colors>=64 (%d sampled cap 512)\n", distinct);

    /* 5. enemies can be killed by long bot run, kills > 0 */
    g->init(); run_frames(g, &fb, 3600, 0, 1, NULL);
    if (g->pl.kills < 1) { printf("FAIL bot kills=%d\n", (int)g->pl.kills); fails++; }
    else printf("PASS bot killed=%d/12 hp=%.0f shots=%d hits=%d\n", (int)g->pl.kills, g->pl.hp, (int)g->pl.shots, (int)g->pl.hits);

    fb_free(&fb);
    printf("SELFTEST %s (%d failures)\n", fails ? "FAILED" : "PASSED", fails);
    return fails ? 1 : 0;
}

static int bench(int frames) {
    Game game = Game();
    Game *g = &game;
    Framebuffer fb; fb_init(&fb, W, H);
    g->init();
    double t0 = now_sec();
    run_frames(g, &fb, frames, 1, 1, NULL);
    double dt = now_sec() - t0;
    double fps = (double)frames / dt;
    printf("{\"mode\":\"bench\",\"frames\":%d,\"seconds\":%.4f,\"ms_per_frame\":%.3f,\"fps\":%.1f,\"hash\":\"%08x\"}\n",
           frames, dt, dt * 1000.0 / (double)frames, fps, fb_hash(&fb));
    fb_free(&fb);
    return 0;
}

static int windowed(CPLUS_NULLABLE const char *auto_spec, CPLUS_NULLABLE const char *shot, double seconds) {
    Game game = Game();
    Game *g = &game;
    Framebuffer fb; fb_init(&fb, W, H);
    g->init();
    int bot = auto_spec && strcmp(auto_spec, "0") != 0;
    Stage ui = Stage("doom-cplus - C+ raycaster", W, H);
    if (!ui.ok()) { fprintf(stderr, "doom-cplus: cannot open window: %s\n", SDL_GetError()); fb_free(&fb); return 1; }
    double t0 = ui.time(), last = t0, acc = 0;
    int running = 1, frame = 0;
    while (running) {
        double now = ui.time();
        double dt = now - last; last = now;
        if (dt > 0.1) dt = 0.1;
        acc += dt;
        int k;
        while ((k = ui.poll()) != 0) {
            if (k == KEY_ESC) running = 0;
            if (k == 'R') g->init();
        }
        while (acc >= 1.0 / 60.0) {
            Input in = g->scripted_input(bot);
            if (!bot) {
                in.mf = (ui.held_key('W') || ui.held_key(KEY_UP)) - (ui.held_key('S') || ui.held_key(KEY_DOWN));
                in.ms = (ui.held_key('D')) - (ui.held_key('A'));
                in.turn = (ui.held_key(KEY_RIGHT)) - (ui.held_key(KEY_LEFT));
                in.shoot = ui.held_key(KEY_SPACE) || ui.held_key('F');
                in.run = ui.held_key(KEY_SHIFT);
            }
            g->step(1.0f / 60.0f, in.mf, in.ms, in.turn, in.shoot, in.run);
            acc -= 1.0 / 60.0;
        }
        g->render(&fb);
        ui.present(fb.px);
        frame++;
        if (ui.is_closed()) running = 0;
        if (shot && now - t0 >= seconds) { fb_ppm(&fb, shot); running = 0; }
        SDL_Delay(6);
    }
    print_summary(g, &fb, frame, 0);
    fb_free(&fb);
    return 0;
}

int main(int argc, char **argv) {
    build_textures();
    int frames = -1, bench_n = -1, self = 0;
    CPLUS_NULLABLE const char *ppm = NULL;
    const char *auto_spec = "default";
    CPLUS_NULLABLE const char *shot = NULL;
    double seconds = 2.0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--bench") && i + 1 < argc) bench_n = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--selftest")) self = 1;
        else if (!strcmp(argv[i], "--ppm") && i + 1 < argc) ppm = argv[++i];
        else if (!strcmp(argv[i], "--auto") && i + 1 < argc) auto_spec = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
    }
    if (self) return selftest();
    if (bench_n > 0) return bench(bench_n);
    if (frames >= 0) {
        Game game = Game();
    Game *g = &game;
        Framebuffer fb; fb_init(&fb, W, H);
        g->init();
        double t0 = now_sec();
        run_frames(g, &fb, frames, 1, 1, ppm);
        double dt = now_sec() - t0;
        print_summary(g, &fb, frames, dt > 0 ? frames / dt : 0.0);
        fb_free(&fb);
        return 0;
    }
    return windowed(auto_spec, shot, seconds);
}
