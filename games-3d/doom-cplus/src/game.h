#ifndef DOOM_GAME_H
#define DOOM_GAME_H
#include <stdint.h>
#include "fb.h"

#define MAPW 24
#define MAPH 24
#define MAX_ENEMIES 12
#define TEX_W 64

typedef struct {
    float x, y, hp, maxhp, flash, cooldown, alive, kind, hurt;
    float vx, vy;
} Enemy;

typedef struct {
    float x, y, ang;
    float hp, ammo, kills, shots, hits, score;
    float bob, recoil, hurt_flash;
    int fire_cool;
} Player;

typedef struct {
    Player pl;
    Enemy en[MAX_ENEMIES];
    int nenemies;
    uint64_t tick;
    uint32_t rng;
    float time;
} Game;

void game_init(Game *g, const char *map[MAPH]);
void game_step(Game *g, float dt, float mv_fwd, float mv_strafe, float turn, int shoot, int run);
void game_render(Game *g, Framebuffer *fb);
#endif
