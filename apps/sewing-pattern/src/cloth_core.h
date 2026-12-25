/*
 * cloth_core.h — public API of the sewing-pattern C+ core: an arena-backed
 * structure-of-arrays cloth solver with SVG/JSON pattern export and the
 * GUI bridge used by sew_run_gui() on the C+ stdlib SDL3 facade.
 */
#ifndef CLOTH_CORE_H
#define CLOTH_CORE_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "cplus/cplus.h"

#define SEW_ARENA_BYTES (2u * 1024u * 1024u)
#define SEW_MAX_COLS 40
#define SEW_MAX_ROWS 28
#define SEW_MAX_PARTICLES (SEW_MAX_COLS * SEW_MAX_ROWS)
#define SEW_MAX_CONSTRAINTS (SEW_MAX_PARTICLES * 3)
#define SEW_FIXED_DT (1.0f / 60.0f)
#define SEW_GRAVITY 900.0f
#define SEW_DAMPING 0.985f
#define SEW_DEFAULT_ITERS 8
#define SEW_HANDLES 3

typedef struct {
    /* particle SoA */
    float *px;
    float *py;
    float *ox;
    float *oy;
    float *pinx;
    float *piny;
    uint8_t *pinned;
    /* constraint SoA */
    int *ca;
    int *cb;
    float *crest;
    float *cstiff;
    int n;
    int nc;
    int cols;
    int rows;
    float spacing;
    float margin;
    float floor_y;
    int *handles;
    int nhandles;
    int iterations;
    float wind_base;
    float wind;
    float time;
    int paused;
    long steps;
    double acc;
    /* fixed arena */
    unsigned char *arena;
    size_t arena_used;
    size_t arena_cap;
} Cloth;

int sew_init(Cloth *c, int cols, int rows, float spacing, int iterations);
void sew_step(Cloth *c, float dt);
int sew_advance(Cloth *c, double frame_dt);
void sew_stats(const Cloth *c, float *max_stretch, float *avg_stretch, float *energy, uint64_t *checksum);
void sew_move_handle(Cloth *c, int handle, float x, float y);
void sew_handle_pos(const Cloth *c, int handle, float *x, float *y);
void sew_gust(Cloth *c);
void sew_reset(Cloth *c);
int sew_gui_particle_count(void);
int sew_gui_constraint_count(void);
int sew_gui_cols(void);
int sew_gui_rows(void);
int sew_gui_handle_count(void);
float sew_gui_px(int i);
float sew_gui_py(int i);
int sew_gui_ca(int k);
int sew_gui_cb(int k);
void sew_gui_handle(int h, float *x, float *y);
void sew_gui_move_handle(int h, float x, float y);
int sew_gui_steps(void);
int sew_gui_paused(void);
float sew_gui_floor(void);
float sew_gui_scene_w(void);
float sew_gui_scene_h(void);
void sew_gui_toggle_pause(void);
void sew_gui_gust(void);
void sew_gui_reset(void);
int sew_gui_step_advance(double dt);
int sew_gui_export(const char *dir);
int sew_run_gui(int cols, int rows, int steps_before_show);

#endif
