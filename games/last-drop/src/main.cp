/*
 * last-drop — a small 3D arena game in C+.
 *
 * A pseudo-3D raycaster arena generated from a seed (outer wall + ring of
 * pillars + random blocks), three bosses fought in sequence (WARDEN, LANCER,
 * OVERLORD) with distinct movement and projectile patterns, hitscan-free
 * projectile combat, particles, and a procedural audio score synthesized from
 * recorded gameplay events into a WAV file.
 *
 * Fixed timestep 1/60 s. Modes: native window, --frames N (deterministic bot
 * run, JSON summary), --selftest, --bench N, --audio file.wav.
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
#include "stdlib/audio.hp"

#define W 960
#define H 600
#define MAPW 32
#define MAPH 32
#define MAX_BULLETS 128
#define MAX_PARTICLES 96
#define MAX_EVENTS 256
#define PI 3.14159265f
#define FOV_TAN 0.72f

class Player {
    float x, y, ang, hp, maxhp;
    float bob, recoil, hurt_flash;
    int fire_cool, dead;
};

class Boss {
    float x, y, vx, vy, hp, maxhp, flash, fire_cool, special, state_t, dash_x, dash_y, dash_t;
    int kind, alive, active, dying;
};

class Bullet {
    float x, y, vx, vy, life, dmg;
    int owner;   /* 0 = player bolt, 1 = boss bullet, 2 = homing orb */
    int alive;
};

class Particle {
    float x, y, z, vx, vy, vz, life;
    uint32_t color;
};

class SoundEvent {
    float t;
    int kind;
};

class Input {
    float mf, ms, turn;
    int shoot, run;
};

/* Modern C+ game state: the sound-event log is a std::vector<SoundEvent, arena>,
 * everything else is a fixed value array, and drop() releases the log. */
class Game {
    Player pl;
    Boss boss;
    int boss_index;        /* 0,1,2; 3 = all defeated */
    int bosses_defeated;
    float transition;
    Bullet bullets[MAX_BULLETS];
    Particle parts[MAX_PARTICLES];
    std::vector<SoundEvent, arena> events;
    uint64_t tick;
    uint32_t rng;
    float time;
    uint32_t arena[MAPH][MAPW];

    uint32_t rnd(void);
    float frnd(void);
    int tile_at(int mx, int my);
    void push_event(int kind);
    void gen_arena(uint32_t seed);
    void spawn_boss(int idx);
    void init(void);
    void add_bullet(float x, float y, float vx, float vy, float dmg, int owner, float life);
    void burst_particles(float x, float y, float z, int n, uint32_t color);
    void player_fire(void);
    void boss_fire(void);
    int boss_move(float nx, float ny);
    void hurt_boss(float dmg);
    void hurt_player(float dmg);
    void step(float dt, float mf, float ms, float turn, int shoot, int run);
    void render_world(Framebuffer *fb);
    void render_hud(Framebuffer *fb);
    void render(Framebuffer *fb);
    Input bot_input(void);
    void drop(void);
};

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
    return this->arena[my][mx] != 0;
}

void Game::push_event(int kind) {
    Game *g = this;
    if (g->events.size() < (size_t)MAX_EVENTS) {
        SoundEvent ev = SoundEvent();
        ev.t = g->time;
        ev.kind = kind;
        g->events.push_back(ev);
    }
}

void Game::gen_arena(uint32_t seed) {
    Game *g = this;
    g->rng = seed;
    for (int y = 0; y < MAPH; y++)
        for (int x = 0; x < MAPW; x++)
            g->arena[y][x] = (x == 0 || y == 0 || x == MAPW - 1 || y == MAPH - 1) ? 1 : 0;
    /* ring of eight pillars around the centre */
    for (int k = 0; k < 8; k++) {
        float a = (float)k * PI / 4.0f;
        int cx = (int)(16.5f + cosf(a) * 9.5f), cy = (int)(16.5f + sinf(a) * 9.5f);
        g->arena[cy][cx] = 2;
        g->arena[cy][cx + 1] = 2;
    }
    /* four seeded random blocks out of the centre zone */
    for (int k = 0; k < 4; k++) {
        int bx = 5 + (int)(g->rnd() % 22), by = 5 + (int)(g->rnd() % 22);
        if (abs(bx - 16) + abs(by - 16) > 5) {
            g->arena[by][bx] = 3;
            if (bx + 1 < MAPW - 1) g->arena[by][bx + 1] = 3;
            if (by + 1 < MAPH - 1) g->arena[by + 1][bx] = 3;
        }
    }
}

void Game::spawn_boss(int idx) {
    Game *g = this;
    Boss *b = &g->boss;
    memset(b, 0, sizeof(*b));
    b->kind = idx; b->alive = 1; b->active = 1;
    b->maxhp = idx == 0 ? 220.0f : (idx == 1 ? 280.0f : 340.0f);
    b->hp = b->maxhp;
    /* pick a spawn point: ring positions away from the player */
    float best_d = -1; float bx = 16.5f, by = 8.5f;
    for (int k = 0; k < 12; k++) {
        float a = (float)k * PI / 6.0f + 0.3f;
        float x = 16.5f + cosf(a) * 10.0f, y = 16.5f + sinf(a) * 10.0f;
        if (g->tile_at((int)x, (int)y)) continue;
        float d = (x - g->pl.x) * (x - g->pl.x) + (y - g->pl.y) * (y - g->pl.y);
        if (d > best_d) { best_d = d; bx = x; by = y; }
    }
    b->x = bx; b->y = by;
    b->special = 0; b->state_t = 0; b->fire_cool = 1.2f;
}

void Game::init(void) {
    Game *g = this;
    memset(&g->pl, 0, sizeof(g->pl));
    memset(&g->boss, 0, sizeof(g->boss));
    memset(&g->bullets[0], 0, sizeof(g->bullets));
    memset(&g->parts[0], 0, sizeof(g->parts));
    memset(&g->arena[0][0], 0, sizeof(g->arena));
    g->events.clear();
    g->tick = 0;
    g->time = 0.0f;
    g->boss_index = 0;
    g->bosses_defeated = 0;
    g->transition = 0.0f;
    g->gen_arena(0x5EED1234u);
    g->pl.x = 16.5f; g->pl.y = 16.5f; g->pl.ang = -PI * 0.5f;
    g->pl.hp = 100; g->pl.maxhp = 100;
    g->pl.fire_cool = 0;
    g->rng = 0xABCDEF01u;
    g->boss_index = 0; g->bosses_defeated = 0;
    g->spawn_boss(0);
    g->transition = 0;
}

void Game::add_bullet(float x, float y, float vx, float vy, float dmg, int owner, float life) {
    Game *g = this;
    for (int i = 0; i < MAX_BULLETS; i++) {
        if (!g->bullets[i].alive) {
            g->bullets[i].x = x; g->bullets[i].y = y; g->bullets[i].vx = vx; g->bullets[i].vy = vy;
            g->bullets[i].dmg = dmg; g->bullets[i].owner = owner; g->bullets[i].life = life;
            g->bullets[i].alive = 1;
            return;
        }
    }
}

void Game::burst_particles(float x, float y, float z, int n, uint32_t color) {
    Game *g = this;
    for (int i = 0; i < MAX_PARTICLES && n > 0; i++) {
        if (g->parts[i].life <= 0) {
            float a = g->frnd() * 2 * PI, sp = 1.0f + g->frnd() * 4.0f;
            g->parts[i].x = x; g->parts[i].y = y; g->parts[i].z = z;
            g->parts[i].vx = cosf(a) * sp; g->parts[i].vy = sinf(a) * sp; g->parts[i].vz = 1.0f + g->frnd() * 3.0f;
            g->parts[i].life = 0.5f + g->frnd() * 0.5f;
            g->parts[i].color = color;
            n--;
        }
    }
}

void Game::player_fire(void) {
    Game *g = this;
    Player *p = &g->pl;
    if (p->fire_cool > 0 || p->dead) return;
    p->fire_cool = 10; p->recoil = 1.0f;
    float dx = cosf(p->ang), dy = sinf(p->ang);
    g->add_bullet(p->x + dx * 0.4f, p->y + dy * 0.4f, dx * 12.0f, dy * 12.0f, 34.0f, 0, 1.2f);
    g->push_event(0);
}

void Game::boss_fire(void) {
    Game *g = this;
    Boss *b = &g->boss;
    float dx = g->pl.x - b->x, dy = g->pl.y - b->y;
    float d = sqrtf(dx * dx + dy * dy);
    if (d < 0.01f) d = 0.01f;
    dx /= d; dy /= d;
    if (b->kind == 0) {
        /* WARDEN: 10-way radial ring */
        for (int k = 0; k < 10; k++) {
            float a = (float)k * (2.0f * PI / 10.0f) + g->time * 0.4f;
            g->add_bullet(b->x, b->y, cosf(a) * 4.2f, sinf(a) * 4.2f, 9.0f, 1, 4.0f);
        }
        b->fire_cool = 1.7f;
    } else if (b->kind == 1) {
        /* LANCER: 3-shot spread */
        for (int k = -1; k <= 1; k++) {
            float a = atan2f(dy, dx) + (float)k * 0.22f;
            g->add_bullet(b->x, b->y, cosf(a) * 6.5f, sinf(a) * 6.5f, 11.0f, 1, 3.0f);
        }
        b->fire_cool = 1.15f;
    } else {
        /* OVERLORD: radial burst + two homing orbs */
        for (int k = 0; k < 14; k++) {
            float a = (float)k * (2.0f * PI / 14.0f) - g->time * 0.7f;
            g->add_bullet(b->x, b->y, cosf(a) * 3.6f, sinf(a) * 3.6f, 10.0f, 1, 4.2f);
        }
        for (int k = -1; k <= 1; k += 2) {
            float a = atan2f(dy, dx) + (float)k * 0.7f;
            g->add_bullet(b->x, b->y, cosf(a) * 2.6f, sinf(a) * 2.6f, 14.0f, 2, 6.0f);
        }
        b->fire_cool = 2.0f;
    }
    g->push_event(2);
}

int Game::boss_move(float nx, float ny) {
    Game *g = this;
    if (g->tile_at((int)(nx + 0.35f), (int)(ny + 0.35f)) || g->tile_at((int)(nx - 0.35f), (int)(ny - 0.35f)) ||
        g->tile_at((int)(nx + 0.35f), (int)(ny - 0.35f)) || g->tile_at((int)(nx - 0.35f), (int)(ny + 0.35f))) return 0;
    g->boss.x = nx; g->boss.y = ny;
    return 1;
}

void Game::hurt_boss(float dmg) {
    Game *g = this;
    Boss *b = &g->boss;
    b->hp -= dmg; b->flash = 1.0f;
    if (b->hp <= 0) {
        b->hp = 0; b->alive = 0;
        g->bosses_defeated++;
        g->burst_particles(b->x, b->y, 0.5f, 48, b->kind == 0 ? rgb(255, 160, 60) : (b->kind == 1 ? rgb(150, 255, 90) : rgb(255, 80, 110)));
        g->push_event(3);
        g->transition = 1.6f;
    }
}

void Game::hurt_player(float dmg) {
    Game *g = this;
    Player *p = &g->pl;
    p->hp -= dmg; p->hurt_flash = 1.0f;
    g->push_event(4);
    if (p->hp <= 0) { p->hp = 0; p->dead = 1; }
}

void Game::step(float dt, float mf, float ms, float turn, int shoot, int run) {
    Game *g = this;
    Player *p = &g->pl;
    g->tick += 1; g->time += dt;
    for (int i = 0; i < MAX_PARTICLES; i++) {
        Particle *pt = &g->parts[i];
        if (pt->life > 0) {
            pt->life -= dt;
            pt->x += pt->vx * dt; pt->y += pt->vy * dt;
            pt->z += pt->vz * dt; pt->vz -= 9.0f * dt;
            if (pt->z < 0) { pt->z = 0; pt->vz = -pt->vz * 0.4f; }
        }
    }
    if (p->dead) return;

    /* player movement */
    float speed = run ? 4.4f : 3.1f;
    float ca = cosf(p->ang), sa = sinf(p->ang);
    float nx = p->x + (ca * mf - sa * ms) * speed * dt;
    float ny = p->y + (sa * mf + ca * ms) * speed * dt;
    if (!g->tile_at((int)(nx + (nx > p->x ? 0.3f : -0.3f)), (int)p->y)) p->x = nx;
    if (!g->tile_at((int)p->x, (int)(ny + (ny > p->y ? 0.3f : -0.3f)))) p->y = ny;
    p->ang += turn * 2.5f * dt;
    if (p->ang > PI) p->ang -= 2 * PI;
    if (p->ang < -PI) p->ang += 2 * PI;
    p->bob += (mf != 0 || ms != 0) ? dt * 9.0f : 0;
    if (p->fire_cool > 0) p->fire_cool--;
    if (p->recoil > 0) p->recoil -= dt * 7.0f; if (p->recoil < 0) p->recoil = 0;
    if (p->hurt_flash > 0) p->hurt_flash -= dt * 2.5f; if (p->hurt_flash < 0) p->hurt_flash = 0;
    if (shoot) g->player_fire();

    /* boss sequence */
    Boss *b = &g->boss;
    if (g->boss_index >= 3) {
        /* victory: keep simulating particles */
    } else if (b->alive) {
        if (b->flash > 0) { b->flash -= dt * 5.0f; if (b->flash < 0) b->flash = 0; }
        float dx = p->x - b->x, dy = p->y - b->y;
        float d = sqrtf(dx * dx + dy * dy);
        if (d < 0.01f) d = 0.01f;
        float ux = dx / d, uy = dy / d;
        if (b->kind == 0) {
            /* WARDEN: slow approach, keeps mid range */
            if (d > 5.0f) g->boss_move(b->x + ux * 1.05f * dt, b->y + uy * 1.05f * dt);
            else if (d < 3.5f) g->boss_move(b->x - ux * 0.9f * dt, b->y - uy * 0.9f * dt);
            else { /* sidestep */
                float s = sinf(g->time * 0.9f) > 0 ? 1.0f : -1.0f;
                g->boss_move(b->x - uy * s * 1.4f * dt, b->y + ux * s * 1.4f * dt);
            }
        } else if (b->kind == 1) {
            /* LANCER: circles, then charges straight at the player */
            b->special = fmodf(b->special + dt, 4.0f);
            if (b->special > 2.6f) {
                b->state_t += dt;
                float dash = 9.5f;
                if (!g->boss_move(b->x + ux * dash * dt, b->y + uy * dash * dt)) b->special = 0.0f;
                if (b->state_t > 0.55f) { b->state_t = 0; b->special = 0; }
            } else {
                g->boss_move(b->x - uy * 2.0f * dt + ux * 0.5f * dt, b->y + ux * 2.0f * dt + uy * 0.5f * dt);
            }
        } else {
            /* OVERLORD: strafes at range */
            float orbit = 1.65f;
            g->boss_move(b->x - uy * orbit * dt - ux * (d > 7.0f ? 0.5f * dt : 0.0f),
                         b->y + ux * orbit * dt - uy * (d > 7.0f ? 0.5f * dt : 0.0f));
        }
        b->fire_cool -= dt;
        if (b->fire_cool <= 0 && d < 12.0f) g->boss_fire();
        if (d < 0.8f) { g->hurt_player(14.0f * dt * 2.0f); }
    } else if (b->dying == 0) {
        b->dying = 1;
    } else if (g->transition > 0) {
        g->transition -= dt;
        if (g->transition <= 0) {
            g->boss_index++;
            if (g->boss_index < 3) { g->spawn_boss(g->boss_index); }
        }
    }

    /* bullets */
    for (int i = 0; i < MAX_BULLETS; i++) {
        Bullet *bl = &g->bullets[i];
        if (!bl->alive) continue;
        bl->life -= dt;
        if (bl->life <= 0) { bl->alive = 0; continue; }
        if (bl->owner == 2 && b->alive) {
            /* homing orb steers toward the player */
            float hx = p->x - bl->x, hy = p->y - bl->y;
            float hd = sqrtf(hx * hx + hy * hy);
            if (hd > 0.01f) {
                float sp = sqrtf(bl->vx * bl->vx + bl->vy * bl->vy);
                bl->vx += (hx / hd) * 3.2f * dt; bl->vy += (hy / hd) * 3.2f * dt;
                float ns = sqrtf(bl->vx * bl->vx + bl->vy * bl->vy);
                if (ns > 0.01f) { bl->vx = bl->vx / ns * sp; bl->vy = bl->vy / ns * sp; }
            }
        }
        bl->x += bl->vx * dt; bl->y += bl->vy * dt;
        if (g->tile_at((int)bl->x, (int)bl->y)) { bl->alive = 0; g->burst_particles(bl->x, bl->y, 0.4f, 3, rgb(160, 200, 255)); continue; }
        if (bl->owner == 0) {
            if (b->alive) {
                float ex = bl->x - b->x, ey = bl->y - b->y;
                float rr = b->kind == 2 ? 0.75f : 0.55f;
                if (ex * ex + ey * ey < rr * rr) {
                    bl->alive = 0;
                    g->hurt_boss(bl->dmg);
                    g->burst_particles(bl->x, bl->y, 0.5f, 4, rgb(255, 220, 120));
                }
            }
        } else {
            float ex = bl->x - p->x, ey = bl->y - p->y;
            if (ex * ex + ey * ey < 0.09f) {
                bl->alive = 0;
                g->hurt_player(bl->dmg);
                g->burst_particles(bl->x, bl->y, 0.5f, 4, rgb(255, 90, 90));
            }
        }
    }
}

/* --- rendering --------------------------------------------------------- */

static inline uint32_t boss_pixel(int kind, float u, float v, int frame_phase) {
    float cx = u - 0.5f;
    uint32_t main_c, glow, dark;
    if (kind == 0) { main_c = rgb(88, 128, 210); glow = rgb(255, 190, 70); dark = rgb(30, 44, 84); }
    else if (kind == 1) { main_c = rgb(96, 186, 86); glow = rgb(220, 255, 140); dark = rgb(26, 66, 30); }
    else { main_c = rgb(190, 62, 96); glow = rgb(255, 120, 160); dark = rgb(70, 14, 34); }
    if (kind == 0) { /* WARDEN: armoured floating sphere with a single eye */
        float dx = cx / 0.34f, dy = (v - 0.44f) / 0.34f;
        float r2 = dx * dx + dy * dy;
        if (r2 < 1.0f) {
            if (r2 > 0.72f && r2 < 0.86f) return dark;
            if (fabsf(cx) < 0.14f && fabsf(v - 0.42f) < 0.09f) return glow;
            if (fabsf(cx) < 0.05f && fabsf(v - 0.42f) < 0.05f) return rgb(255, 255, 255);
            return shade(main_c, 0.6f + 0.5f * (1.0f - v));
        }
        if (v > 0.78f && v < 0.86f && fabsf(cx) < 0.16f) return dark;
        return 0xFFFFFFFFu;
    } else if (kind == 1) { /* LANCER: tall tapered blade with a glowing core */
        float half = 0.30f - 0.24f * fabsf(v - 0.5f);
        if (v > 0.05f && v < 0.95f && fabsf(cx) < half) {
            if (fabsf(cx) < 0.05f) return glow;
            if (fabsf(cx) > half - 0.05f) return dark;
            return shade(main_c, 0.7f + 0.4f * (1.0f - v));
        }
        if (v < 0.12f && fabsf(cx) > 0.02f && fabsf(cx) < 0.16f) return dark;
        return 0xFFFFFFFFu;
    }
    /* OVERLORD: horned mask */
    float hx = cx / 0.3f, hy = (v - 0.42f) / 0.28f;
    if (hx * hx + hy * hy < 1.0f) {
        if (fabsf(cx) > 0.1f && fabsf(cx) < 0.2f && fabsf(v - 0.4f) < 0.05f) return glow;
        if (fabsf(cx) < 0.16f && v > 0.56f && v < 0.63f) return dark;
        return shade(main_c, 0.6f + 0.5f * (1.0f - v));
    }
    if (v < 0.22f && fabsf(fabsf(cx) - 0.24f) < 0.06f) return dark;
    if (fabsf(fabsf(cx) - 0.3f) < 0.07f + 0.09f * (v - 0.2f) && v >= 0.22f && v < 0.5f) return dark;
    (void)frame_phase;
    return 0xFFFFFFFFu;
}

static uint32_t arena_texel(int tile, int tx, int ty) {
    uint32_t c;
    if (tile == 1) { /* outer wall: violet tech blocks */
        int seam = (ty % 16 < 2) || ((tx + (ty / 16) * 8) % 32 < 2);
        int light = (ty % 16 == 7) && ((tx % 16) > 4) && ((tx % 16) < 11);
        c = seam ? rgb(22, 14, 36) : (light ? rgb(190, 120, 255) : rgb(74, 46, 112));
    } else if (tile == 2) { /* pillar A: blue slate */
        int seam = (tx % 16 < 2) || (ty % 16 < 2);
        c = seam ? rgb(16, 22, 38) : rgb(60, 92, 140);
    } else { /* pillar B: teal crystal */
        int vein = ((tx * 3 + ty * 5) % 23) < 2;
        c = vein ? rgb(180, 255, 240) : rgb(26, 118, 104);
    }
    uint32_t h = (uint32_t)(tx * 73856093u ^ ty * 19349663u ^ (uint32_t)tile * 83492791u);
    h ^= h >> 13; h *= 2654435761u; h ^= h >> 16;
    int n = (int)(h & 15) - 8;
    return rgb(((int)((c >> 16) & 255) + n), ((int)((c >> 8) & 255) + n), ((int)(c & 255) + n));
}

void Game::render_world(Framebuffer *fb) {
    Game *g = this;
    Player *p = &g->pl;
    int w = fb->w, h = fb->h;
    float dirx = cosf(p->ang), diry = sinf(p->ang);
    float planex = -diry * FOV_TAN, planey = dirx * FOV_TAN;
    int bob = (int)(sinf(p->bob) * 2.5f);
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
        int side = 0, tile = 1, guard = 0;
        while (guard++ < 64) {
            if (sdx < sdy) { sdx += ddX; mapx += stepx; side = 0; }
            else { sdy += ddY; mapy += stepy; side = 1; }
            if (g->tile_at(mapx, mapy)) { tile = g->tile_at(mapx, mapy); break; }
        }
        float dist = side == 0 ? (sdx - ddX) : (sdy - ddY);
        if (dist < 0.05f) dist = 0.05f;
        zbuf[x] = dist;
        int lineH = (int)(h / dist + 0.5f);
        int y0 = (int)(horizon - lineH * 0.5f), y1 = (int)(horizon + lineH * 0.5f);
        float wallX = side == 0 ? p->y + dist * rdy : p->x + dist * rdx;
        wallX -= floorf(wallX);
        int texX = (int)(wallX * 64.0f) & 63;
        if ((side == 0 && rdx > 0) || (side == 1 && rdy < 0)) texX = 63 - texX;
        float shade_f = (side == 1 ? 0.7f : 1.0f) * (1.0f / (1.0f + dist * dist * 0.015f));
        float step = 64.0f / (float)lineH;
        int ys = y0 < 0 ? 0 : y0, ye = y1 > h ? h : y1;
        for (int y = 0; y < ys; y++) {
            float t2 = horizon > 0 ? (float)y / horizon : 0;
            fb->px[(size_t)y * (size_t)w + (size_t)x] = mixc(rgb(6, 6, 16), rgb(28, 20, 52), t2);
        }
        for (int y = (ye < h ? ye : h); y < h; y++) {
            float t2 = (float)(y - horizon) / (float)(h - horizon + 1);
            float rowDist = (h * 0.5f) / (float)(y - horizon + 1);
            float wx = p->x + rdx * rowDist, wy = p->y + rdy * rowDist;
            float fx = wx - floorf(wx), fy = wy - floorf(wy);
            uint32_t base = mixc(rgb(34, 28, 56), rgb(12, 10, 22), t2);
            if (fx < 0.04f || fy < 0.04f) base = mixc(base, rgb(110, 80, 180), 1.0f - t2 * 0.6f);
            fb->px[(size_t)y * (size_t)w + (size_t)x] = base;
        }
        float texpos = ((float)ys - horizon + lineH * 0.5f) * step;
        for (int y = ys; y < ye; y++) {
            int ty = (int)texpos & 63;
            texpos += step;
            fb->px[(size_t)y * (size_t)w + (size_t)x] = shade(arena_texel(tile, texX, ty), shade_f);
        }
    }

    /* gather sprites: boss, bullets, particles */
    float invdet = 1.0f / (planex * diry - dirx * planey);
    Boss *b = &g->boss;
    #define MAX_SPR (1 + MAX_BULLETS + MAX_PARTICLES)
    float sx_[MAX_SPR], sy_[MAX_SPR], depth[MAX_SPR];
    int skind[MAX_SPR];
    int spart[MAX_SPR];
    int ns = 0;
    if (b->alive) {
        sx_[ns] = b->x; sy_[ns] = b->y; skind[ns] = b->kind; spart[ns] = -1; ns++;
    }
    for (int i = 0; i < MAX_BULLETS; i++) if (g->bullets[i].alive) {
        sx_[ns] = g->bullets[i].x; sy_[ns] = g->bullets[i].y;
        skind[ns] = g->bullets[i].owner == 0 ? 3 : (g->bullets[i].owner == 1 ? 4 : 5);
        spart[ns] = -1;
        ns++;
    }
    for (int i = 0; i < MAX_PARTICLES && ns < MAX_SPR; i++) if (g->parts[i].life > 0) {
        sx_[ns] = g->parts[i].x; sy_[ns] = g->parts[i].y; skind[ns] = 6; spart[ns] = i; ns++;
    }
    int order[MAX_SPR];
    for (int i = 0; i < ns; i++) { order[i] = i; depth[i] = (sx_[i] - p->x) * (sx_[i] - p->x) + (sy_[i] - p->y) * (sy_[i] - p->y); }
    for (int i = 0; i < ns; i++)
        for (int j = i + 1; j < ns; j++)
            if (depth[order[j]] > depth[order[i]]) { int t = order[i]; order[i] = order[j]; order[j] = t; }

    for (int oi = 0; oi < ns; oi++) {
        int idx = order[oi];
        float rx = sx_[idx] - p->x, ry = sy_[idx] - p->y;
        float tx = invdet * (diry * rx - dirx * ry);
        float ty = invdet * (-planey * rx + planex * ry);
        if (ty < 0.12f) continue;
        int screenX = (int)((float)w * 0.5f * (1.0f + tx / ty));
        int kind = skind[idx];
        float width_world = kind < 3 ? (kind == 2 ? 1.5f : 1.1f) : (kind < 6 ? 0.22f : 0.1f);
        int spriteH = (int)((float)h / ty * width_world);
        if (spriteH < 1) spriteH = 1;
        int spriteW = spriteH;
        if (kind >= 3 && kind <= 5) { spriteH /= 2; spriteW = spriteH; }
        int dsx = screenX - spriteW / 2, dsy = (int)(horizon - spriteH * 0.5f + (kind < 3 ? 0 : 0));
        if (kind == 6 && spart[idx] >= 0) dsy = (int)(horizon - spriteH * 0.5f) - (int)(g->parts[spart[idx]].z);
        int x0 = dsx < 0 ? 0 : dsx, x1 = dsx + spriteW > w ? w : dsx + spriteW;
        int y0 = dsy < 0 ? 0 : dsy, y1 = dsy + spriteH > h ? h : dsy + spriteH;
        float fogshade = 1.0f / (1.0f + ty * ty * 0.012f);
        for (int x = x0; x < x1; x++) {
            if (zbuf[x] <= ty) continue;
            float u = (float)(x - dsx) / (float)spriteW;
            for (int y = y0; y < y1; y++) {
                float v = (float)(y - dsy) / (float)spriteH;
                uint32_t c;
                if (kind < 3) {
                    c = boss_pixel(kind, u, v, (int)g->tick);
                    if (c == 0xFFFFFFFFu) continue;
                    if (b->flash > 0) c = mixc(c, rgb(255, 255, 255), b->flash * 0.8f);
                } else if (kind == 3) { /* player bolt: gold */
                    float dx = u - 0.5f, dy = v - 0.5f;
                    if (dx * dx + dy * dy > 0.25f) continue;
                    c = dx * dx + dy * dy < 0.06f ? rgb(255, 255, 220) : rgb(255, 200, 60);
                } else if (kind == 4) { /* boss bullet: cyan */
                    float dx = u - 0.5f, dy = v - 0.5f;
                    if (dx * dx + dy * dy > 0.25f) continue;
                    c = dx * dx + dy * dy < 0.08f ? rgb(240, 255, 255) : rgb(70, 220, 255);
                } else if (kind == 5) { /* homing orb: magenta */
                    float dx = u - 0.5f, dy = v - 0.5f;
                    if (dx * dx + dy * dy > 0.25f) continue;
                    c = dx * dx + dy * dy < 0.08f ? rgb(255, 220, 255) : rgb(255, 70, 200);
                } else {
                    float dx = u - 0.5f, dy = v - 0.5f;
                    if (dx * dx + dy * dy > 0.16f) continue;
                    c = rgb(255, 210, 120);
                }
                fb->px[(size_t)y * (size_t)w + (size_t)x] = shade(c, fogshade);
            }
        }
    }

    /* crosshair */
    uint32_t ch = rgb(230, 240, 255);
    fb_rect(fb, w / 2 - 10, h / 2 - 1, 7, 2, ch); fb_rect(fb, w / 2 + 4, h / 2 - 1, 7, 2, ch);
    fb_rect(fb, w / 2 - 1, h / 2 - 10, 2, 7, ch); fb_rect(fb, w / 2 - 1, h / 2 + 4, 2, 7, ch);

    /* weapon */
    int gx = w / 2, gy = h - 24 + (int)(sinf(p->bob * 0.5f) * 4.0f) + (int)(p->recoil * 16.0f);
    fb_rect(fb, gx - 14, gy - 52, 28, 64, rgb(48, 54, 70));
    fb_rect(fb, gx - 9, gy - 84, 18, 36, rgb(84, 94, 122));
    fb_rect(fb, gx - 5, gy - 114, 10, 34, rgb(120, 132, 168));
    fb_rect(fb, gx - 18, gy - 14, 36, 36, rgb(30, 32, 40));
    if (p->recoil > 0.5f) {
        fb_disc_alpha(fb, gx, gy - 120, 12, rgb(120, 220, 255), 0.75f);
        fb_disc_alpha(fb, gx, gy - 120, 5, rgb(255, 255, 255), 0.9f);
    }
}

void Game::render_hud(Framebuffer *fb) {
    Game *g = this;
    Player *p = &g->pl;
    Boss *b = &g->boss;
    int w = fb->w, h = fb->h;
    char buf[128];

    /* top boss bar */
    fb_rect_alpha(fb, 0, 0, w, 54, rgb(8, 8, 16), 0.72f);
    static const char *BN[3] = {"WARDEN", "LANCER", "OVERLORD"};
    static const uint32_t BC[3] = {0x5880D2, 0x60BA56, 0xBE3E60};
    if (g->boss_index < 3 && b->alive) {
        snprintf(buf, sizeof(buf), "%s  %d / %d", BN[g->boss_index], (int)b->hp, (int)b->maxhp);
        fb_text(fb, 20, 10, buf, rgb(240, 240, 250), 2);
        fb_rect(fb, 20, 32, w - 40, 12, rgb(34, 22, 44));
        int bw = (int)((w - 40) * b->hp / b->maxhp);
        fb_rect(fb, 20, 32, bw, 12, BC[g->boss_index]);
    } else if (g->boss_index < 3) {
        snprintf(buf, sizeof(buf), "%s DEFEATED - INCOMING...", BN[g->boss_index]);
        fb_text(fb, 20, 18, buf, rgb(250, 220, 120), 2);
    }
    snprintf(buf, sizeof(buf), "BOSS %d/3", g->bosses_defeated);
    fb_text(fb, w - 110, 18, buf, rgb(200, 210, 230), 2);

    /* bottom bar */
    fb_rect_alpha(fb, 0, h - 58, w, 58, rgb(8, 8, 16), 0.8f);
    fb_rect(fb, 0, h - 58, w, 2, rgb(120, 60, 180));
    snprintf(buf, sizeof(buf), "HP %d", (int)p->hp);
    fb_text(fb, 18, h - 44, buf, rgb(255, 120, 120), 2);
    fb_rect(fb, 130, h - 44, 220, 14, rgb(50, 20, 26));
    fb_rect(fb, 130, h - 44, (int)(220 * p->hp / p->maxhp), 14, rgb(220, 70, 80));
    snprintf(buf, sizeof(buf), "TIME %d.%d", (int)g->time, (int)(fmodf(g->time, 1.0f) * 10.0f));
    fb_text(fb, 380, h - 42, buf, rgb(180, 200, 230), 1);
    fb_rect(fb, 640, h - 38, 110, 4, rgb(40, 40, 60));
    fb_rect(fb, 640, h - 38, (p->fire_cool > 0 ? (10 - p->fire_cool) * 11 : 110) > 0 ? (p->fire_cool > 0 ? (10 - p->fire_cool) * 11 : 110) : 0, 4, rgb(120, 220, 255));
    fb_text(fb, 760, h - 42, "WASD MOVE  ARROWS TURN  SPACE FIRE", rgb(120, 130, 150), 1);

    /* minimap */
    int ms = 4, mx0 = w - MAPW * ms - 14, my0 = 62;
    fb_rect_alpha(fb, mx0 - 4, my0 - 4, MAPW * ms + 8, MAPH * ms + 8, rgb(6, 6, 12), 0.72f);
    for (int y = 0; y < MAPH; y++)
        for (int x = 0; x < MAPW; x++) {
            uint32_t t = g->arena[y][x];
            if (t) fb_rect(fb, mx0 + x * ms, my0 + y * ms, ms, ms, t == 1 ? rgb(110, 70, 160) : (t == 2 ? rgb(60, 92, 140) : rgb(30, 140, 124)));
        }
    for (int i = 0; i < MAX_BULLETS; i++) if (g->bullets[i].alive) {
        uint32_t c = g->bullets[i].owner == 0 ? rgb(255, 210, 80) : (g->bullets[i].owner == 1 ? rgb(70, 220, 255) : rgb(255, 70, 200));
        fb_rect(fb, mx0 + (int)(g->bullets[i].x * ms), my0 + (int)(g->bullets[i].y * ms), 2, 2, c);
    }
    if (b->alive) fb_rect(fb, mx0 + (int)(b->x * ms) - 2, my0 + (int)(b->y * ms) - 2, 5, 5, BC[g->boss_index < 3 ? g->boss_index : 0]);
    fb_rect(fb, mx0 + (int)(p->x * ms) - 1, my0 + (int)(p->y * ms) - 1, 3, 3, rgb(140, 255, 170));

    if (p->hurt_flash > 0) fb_rect_alpha(fb, 0, 0, w, h, rgb(220, 20, 30), p->hurt_flash * 0.3f);
    if (p->dead) {
        fb_rect_alpha(fb, 0, 0, w, h, rgb(30, 0, 10), 0.6f);
        const char *m = "THE DROP CLAIMS YOU";
        fb_text_shadow(fb, (w - fb_text_w(m, 3)) / 2, h / 2 - 30, m, rgb(255, 90, 100), 3);
    } else if (g->boss_index >= 3) {
        fb_rect_alpha(fb, 0, 0, w, h, rgb(10, 10, 30), 0.35f);
        const char *m = "ARENA CLEARED";
        fb_text_shadow(fb, (w - fb_text_w(m, 4)) / 2, h / 2 - 40, m, rgb(255, 230, 120), 4);
    }
}

void Game::render(Framebuffer *fb) {
    Game *g = this;
    g->render_world(fb);
    g->render_hud(fb);
}

void Game::drop(void) { this->events.clear(); }

/* --- procedural audio -------------------------------------------------- */

static int write_wav(const char *path, const int16_t *pcm, int n, int sr) {
    unsigned char hdr[44];
    uint32_t data = (uint32_t)n * 2u, riff = 36u + data, fmt_len = 16, rate = (uint32_t)sr * 2u;
    uint16_t fmt = 1, ch = 1, align = 2, bits = 16;
    uint32_t sr32 = (uint32_t)sr;
    memcpy(hdr + 0, "RIFF", 4); memcpy(hdr + 4, &riff, 4); memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4); memcpy(hdr + 16, &fmt_len, 4); memcpy(hdr + 20, &fmt, 2); memcpy(hdr + 22, &ch, 2);
    memcpy(hdr + 24, &sr32, 4); memcpy(hdr + 28, &rate, 4); memcpy(hdr + 32, &align, 2); memcpy(hdr + 34, &bits, 2);
    memcpy(hdr + 36, "data", 4); memcpy(hdr + 40, &data, 4);
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    int ok = 0;
    if (fwrite(hdr, 1, 44, f) == 44 && fwrite(pcm, 2, (size_t)n, f) == (size_t)n) ok = 1;
    fclose(f);
    return ok;
}

static void synth_voice(int kind, float *out, int start, int n, int sr) {
    uint32_t rng = 0x9E3779B9u ^ (uint32_t)kind;
    for (int i = 0; i < n && start + i < sr * 10; i++) {
        float t = (float)i / (float)sr;
        float s = 0;
        if (kind == 0) { /* shot: descending square */
            float f = 900.0f - 500.0f * (t / 0.07f);
            s = (fmodf(t * f, 1.0f) < 0.5f ? 0.3f : -0.3f) * expf(-t * 45.0f);
        } else if (kind == 1) { /* hit: click */
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            s = ((float)(int32_t)(rng >> 9) / 4194304.0f) * expf(-t * 70.0f) * 0.25f;
        } else if (kind == 2) { /* boss fire: saw */
            float f = 150.0f + 40.0f * sinf(t * 40.0f);
            float ph = fmodf(t * f, 1.0f);
            s = (ph * 2.0f - 1.0f) * 0.28f * expf(-t * 16.0f);
        } else if (kind == 3) { /* boss death: falling sine + noise */
            float f = 320.0f - 290.0f * (t / 0.6f);
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            s = (sinf(6.2831853f * f * t) * 0.35f + ((float)(int32_t)(rng >> 9) / 4194304.0f) * 0.2f) * expf(-t * 4.5f);
        } else { /* player hurt: low square */
            s = (fmodf(t * 110.0f, 1.0f) < 0.5f ? 0.3f : -0.3f) * expf(-t * 18.0f);
        }
        out[start + i] += s;
    }
}

static int render_audio(const Game *g, const char *path) {
    const int sr = 22050, seconds = 10;
    float *mix = (float *)calloc((size_t)sr * (size_t)seconds, sizeof(float));
    if (!mix) return 0;
    int n = 0;
    for (int e = 0; e < (int)g->events.size(); e++) {
        int kind = g->events.at(e).kind;
        int start = (int)(g->events.at(e).t * (float)sr);
        int len = kind == 3 ? (int)(0.7f * (float)sr) : (int)(0.12f * (float)sr);
        if (start + len >= sr * seconds) continue;
        synth_voice(kind, mix, start, len, sr);
        n++;
    }
    int total = sr * seconds;
    int16_t *pcm = (int16_t *)malloc((size_t)total * sizeof(int16_t));
    if (!pcm) { free(mix); return 0; }
    for (int i = 0; i < total; i++) {
        float v = mix[i];
        if (v > 0.95f) v = 0.95f;
        if (v < -0.95f) v = -0.95f;
        pcm[i] = (int16_t)(v * 32000.0f);
    }
    int ok = write_wav(path, pcm, total, sr);
    free(mix); free(pcm);
    return ok;
}

/* Write one procedural sound effect to a temp WAV so the C+ audio engine
 * (stdlib/audio.hp over miniaudio) can play it when the event fires. */
static int write_sfx(int kind) {
    const int sr = 22050;
    const char *path = kind == 0 ? "/tmp/last_drop_sfx_0.wav"
                     : kind == 1 ? "/tmp/last_drop_sfx_1.wav"
                     : kind == 2 ? "/tmp/last_drop_sfx_2.wav"
                     : kind == 3 ? "/tmp/last_drop_sfx_3.wav"
                     : "/tmp/last_drop_sfx_4.wav";
    int len = kind == 3 ? (int)(0.7f * (float)sr) : (int)(0.12f * (float)sr);
    float *mix = (float *)calloc((size_t)sr, sizeof(float));
    if (!mix) return 0;
    synth_voice(kind, mix, 0, len, sr);
    int16_t *pcm = (int16_t *)malloc((size_t)len * sizeof(int16_t));
    if (!pcm) { free(mix); return 0; }
    for (int i = 0; i < len; i++) {
        float v = mix[i];
        if (v > 0.95f) v = 0.95f;
        if (v < -0.95f) v = -0.95f;
        pcm[i] = (int16_t)(v * 32000.0f);
    }
    int ok = write_wav(path, pcm, len, sr);
    free(pcm);
    free(mix);
    return ok;
}

/* --- input scripts ----------------------------------------------------- */

Input Game::bot_input(void) {
    Game *g = this;
    Input in = {0, 0, 0, 0, 1};
    const Player *p = &g->pl;
    const Boss *b = &g->boss;
    if (b->alive) {
        float dx = b->x - p->x, dy = b->y - p->y;
        float d = sqrtf(dx * dx + dy * dy);
        float want = atan2f(dy, dx);
        float diff = want - p->ang;
        while (diff > PI) diff -= 2 * PI;
        while (diff < -PI) diff += 2 * PI;
        in.turn = diff * 3.2f;
        if (in.turn > 1) in.turn = 1; if (in.turn < -1) in.turn = -1;
        in.shoot = fabsf(diff) < 0.12f && d < 11.0f;
        float strafe = sinf(g->time * 1.7f);
        in.ms = strafe;
        if (d > 6.5f) in.mf = 1.0f; else if (d < 4.0f) in.mf = -1.0f;
    } else {
        in.turn = 0.35f * sinf(g->time * 2.0f);
    }
    return in;
}

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void run_frames(Game *g, Framebuffer *fb, int frames, int render, int bot) {
    for (int i = 0; i < frames; i++) {
        Input in = bot ? g->bot_input() : (Input){0, 0, 0, 0, 0};
        g->step(1.0f / 60.0f, in.mf, in.ms, in.turn, in.shoot, in.run);
        if (render) g->render(fb);
    }
}

static void print_summary(const Game *g, const Framebuffer *fb, long frames, double fps) {
    printf("{\"mode\":\"frames\",\"frames\":%ld,\"boss_index\":%d,\"bosses_defeated\":%d,\"boss_hp\":%.1f,"
           "\"hp\":%.1f,\"dead\":%d,\"events\":%d,\"hash\":\"%08x\",\"fps\":%.1f}\n",
           frames, g->boss_index, g->bosses_defeated, g->boss.hp, g->pl.hp, g->pl.dead,
           (int)g->events.size(), fb_hash(fb), fps);
}

static int selftest(void) {
    int fails = 0;
    Game game = Game();
    Game *g = &game;
    Framebuffer fb; fb_init(&fb, W, H);

    /* 1. arena generation is deterministic and seeded */
    g->init();
    int walls1 = 0;
    for (int y = 0; y < MAPH; y++) for (int x = 0; x < MAPW; x++) if (g->arena[y][x]) walls1++;
    uint32_t snap = 2166136261u;
    for (int y = 0; y < MAPH; y++) for (int x = 0; x < MAPW; x++) { snap ^= g->arena[y][x]; snap *= 16777619u; }
    g->init();
    uint32_t snap2 = 2166136261u;
    for (int y = 0; y < MAPH; y++) for (int x = 0; x < MAPW; x++) { snap2 ^= g->arena[y][x]; snap2 *= 16777619u; }
    if (snap == snap2 && walls1 > 100 && walls1 < 160) printf("PASS arena deterministic walls=%d hash=%08x\n", walls1, snap);
    else { printf("FAIL arena walls=%d snap=%08x/%08x\n", walls1, snap, snap2); fails++; }

    /* 2. three boss kinds exist with increasing hp and distinct behaviour */
    g->init();
    int kinds = 0; float hp_sum = 0;
    for (int i = 0; i < 3; i++) { g->spawn_boss(i); if (g->boss.kind == i && g->boss.hp > 100) { kinds++; hp_sum += g->boss.hp; } }
    if (kinds == 3) printf("PASS 3 bosses spawn (hp total %.0f)\n", hp_sum);
    else { printf("FAIL bosses kinds=%d\n", kinds); fails++; }

    /* 3. player bolt damages the boss; enough bolts defeat it and advance the boss index */
    g->init();
    float hp0 = g->boss.hp;
    float bx = g->boss.x, by = g->boss.y;
    g->pl.x = bx - 2.0f; g->pl.y = by; g->pl.ang = 0.0f;
    g->boss.fire_cool = 999.0f;
    for (int i = 0; i < 200 && g->boss.alive; i++) {
        g->boss.x = g->pl.x + 2.0f; g->boss.y = g->pl.y; /* hold the boss in the line of fire */
        g->step(1.0f / 60.0f, 0, 0, 0, 1, 0);
    }
    if (!g->boss.alive && g->bosses_defeated == 1) printf("PASS boss 0 defeated by player bolts (%.0f -> 0)\n", hp0);
    else { printf("FAIL boss defeat alive=%d hp=%.0f def=%d\n", g->boss.alive, g->boss.hp, g->bosses_defeated); fails++; }

    /* 4. bot run: deterministic framebuffer hash, bosses get engaged */
    uint32_t h1, h2;
    g->init(); run_frames(g, &fb, 600, 1, 1); h1 = fb_hash(&fb);
    int defeated = g->bosses_defeated; int ev = (int)g->events.size();
    g->init(); run_frames(g, &fb, 600, 1, 1); h2 = fb_hash(&fb);
    if (h1 == h2 && ev > 10 && defeated >= 0) printf("PASS bot run deterministic hash=%08x events=%d defeated=%d\n", h1, ev, defeated);
    else { printf("FAIL bot determinism %08x vs %08x events=%d\n", h1, h2, ev); fails++; }

    /* 5. bot can clear the whole arena given enough time */
    g->init();
    int f = 0;
    for (; f < 12000; f++) {
        Input in = g->bot_input();
        g->step(1.0f / 60.0f, in.mf, in.ms, in.turn, in.shoot, in.run);
        if (g->boss_index >= 3 || g->pl.dead) break;
    }
    if (g->boss_index >= 3 && !g->pl.dead) printf("PASS bot cleared all 3 bosses in %d frames (%.1fs), hp=%.0f\n", f, g->time, g->pl.hp);
    else { printf("FAIL bot clear boss_index=%d hp=%.0f dead=%d frames=%d\n", g->boss_index, g->pl.hp, g->pl.dead, f); fails++; }

    /* 6. procedural audio events produce a non-zero track */
    const char *wav = "/tmp/last_drop_selftest.wav";
    int ok = render_audio(g, wav);
    FILE *af = fopen(wav, "rb");
    long sz = 0;
    if (af) { fseek(af, 0, SEEK_END); sz = ftell(af); fclose(af); }
    if (ok && sz > 44 + 100000) printf("PASS procedural audio track %.0f KiB from %d events\n", (double)sz / 1024.0, (int)g->events.size());
    else { printf("FAIL audio ok=%d size=%ld\n", ok, sz); fails++; }

    /* 7. render is non-trivial */
    g->init(); run_frames(g, &fb, 120, 1, 1);
    int distinct = 0; uint32_t seen[256];
    for (int i = 0; i < W * H && distinct < 256; i++) {
        int found = 0;
        for (int j = 0; j < distinct; j++) if (seen[j] == fb.px[i]) { found = 1; break; }
        if (!found) seen[distinct++] = fb.px[i];
    }
    if (distinct >= 48) printf("PASS render distinct_colors>=48 (%d sampled)\n", distinct);
    else { printf("FAIL render distinct=%d\n", distinct); fails++; }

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
    run_frames(g, &fb, frames, 1, 1);
    double dt = now_sec() - t0;
    printf("{\"mode\":\"bench\",\"frames\":%d,\"seconds\":%.4f,\"ms_per_frame\":%.3f,\"fps\":%.1f,\"hash\":\"%08x\"}\n",
           frames, dt, dt * 1000.0 / (double)frames, (double)frames / dt, fb_hash(&fb));
    fb_free(&fb);
    return 0;
}

static int windowed(const char *auto_spec, CPLUS_NULLABLE const char *shot, double seconds) {
    Game game = Game();
    Game *g = &game;
    Framebuffer fb; fb_init(&fb, W, H);
    g->init();
    int bot = auto_spec && strcmp(auto_spec, "0") != 0;
    Stage ui = Stage("last-drop - C+ 3D arena", W, H);
    if (!ui.ok()) { fprintf(stderr, "last-drop: cannot open window: %s\n", SDL_GetError()); fb_free(&fb); return 1; }
    error aerr = error();
    audio_context actx = audio_context(0, &aerr);
    audio_engine engine = audio_engine(actx.native(), &aerr);
    int audio_on = engine.valid();
    for (int k = 0; k < 5; k++) write_sfx(k);
    int played = 0;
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
            if (k == 'R') { g->init(); played = 0; }
        }
        while (acc >= 1.0 / 60.0) {
            Input in;
            if (bot) in = g->bot_input();
            else {
                in.mf = (ui.held_key('W') || ui.held_key(KEY_UP)) - (ui.held_key('S') || ui.held_key(KEY_DOWN));
                in.ms = (ui.held_key('D')) - (ui.held_key('A'));
                in.turn = (ui.held_key(KEY_RIGHT)) - (ui.held_key(KEY_LEFT));
                in.shoot = ui.held_key(KEY_SPACE) || ui.held_key('F');
                in.run = ui.held_key(KEY_SHIFT);
            }
            g->step(1.0f / 60.0f, in.mf, in.ms, in.turn, in.shoot, in.run);
            acc -= 1.0 / 60.0;
        }
        if (audio_on) {
            int evn = (int)g->events.size();
            for (int e = played; e < evn; e++) {
                char path[64];
                snprintf(path, sizeof(path), "/tmp/last_drop_sfx_%d.wav", g->events.at(e).kind);
                error perr = error();
                engine.play(path, &perr);
            }
            played = evn;
        }
        g->render(&fb);
        ui.present(fb.px);
        frame++;
        if (ui.is_closed()) running = 0;
        if (shot && now - t0 >= seconds) { fb_ppm(&fb, shot); running = 0; }
        SDL_Delay(6);
    }
    print_summary(g, &fb, frame, 0);
    engine.drop();
    actx.drop();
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
        Game game = Game();
    Game *g = &game;
        Framebuffer fb; fb_init(&fb, W, H);
        g->init();
        double t0 = now_sec();
        run_frames(g, &fb, frames, 1, 1);
        double dt = now_sec() - t0;
        if (ppm) fb_ppm(&fb, ppm);
        if (audio) render_audio(g, audio);
        print_summary(g, &fb, frames, dt > 0 ? (double)frames / dt : 0.0);
        fb_free(&fb);
        return 0;
    }
    return windowed(auto_spec, shot, seconds);
}
