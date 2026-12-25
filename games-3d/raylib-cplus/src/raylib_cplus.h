/*
 * raylib_cplus.h — thin, zero-cost C+ bindings over raylib's C ABI.
 *
 * Everything here lowers to plain calls into raylib: no wrapper structs are
 * allocated and no indirect calls are introduced. The only additions are
 * deterministic RAII guards built on the cleanup attribute, so resources are
 * released on every exit path (early return, error, or normal end of scope):
 *
 *     RL_WINDOW(win, 960, 600, "title") { ... }   // InitWindow/CloseWindow
 *     RL_AUDIO(audio) { ... }                     // InitAudioDevice/CloseAudioDevice
 *     RL_TEXTURE(tex, image)                      // LoadTextureFromImage/UnloadTexture
 *     RL_RENDER_TARGET(rt, 320, 240)              // LoadRenderTexture/UnloadRenderTexture
 *     RL_MODEL(model, mesh)                       // LoadModelFromMesh/UnloadModel
 */
#ifndef RAYLIB_CPLUS_H
#define RAYLIB_CPLUS_H
#include "raylib.h"
#include "cplus/cplus.h"

#define RL_CLEANUP(fn) __attribute__((cleanup(fn)))

/* ---- window guard ----------------------------------------------------- */
typedef struct { int active; } RlWindow;
static inline void rl_window_release(RlWindow *w) {
    if (w->active) { CloseWindow(); w->active = 0; }
}
static inline RlWindow rl_window_acquire(int width, int height, const char *title) {
    RlWindow g = { 1 };
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(width, height, title);
    SetTargetFPS(60);
    return g;
}
#define RL_WINDOW(name, w, h, title) \
    RlWindow name RL_CLEANUP(rl_window_release) = rl_window_acquire((w), (h), (title))

/* ---- audio device guard ----------------------------------------------- */
typedef struct { int active; } RlAudio;
static inline void rl_audio_release(RlAudio *a) {
    if (a->active) { CloseAudioDevice(); a->active = 0; }
}
static inline RlAudio rl_audio_acquire(void) {
    RlAudio g = { 1 };
    InitAudioDevice();
    return g;
}
#define RL_AUDIO(name) RlAudio name RL_CLEANUP(rl_audio_release) = rl_audio_acquire()

/* ---- texture guard ---------------------------------------------------- */
typedef struct { Texture2D tex; int loaded; } RlTexture;
static inline void rl_texture_release(RlTexture *t) {
    if (t->loaded) { UnloadTexture(t->tex); t->loaded = 0; }
}
static inline RlTexture rl_texture_acquire(Image image) {
    RlTexture t;
    t.tex = LoadTextureFromImage(image);   /* takes ownership of image pixels */
    t.loaded = t.tex.id != 0;
    return t;
}
static inline RlTexture rl_texture_alias(Texture2D tex) {
    RlTexture t;
    t.tex = tex;
    t.loaded = 1;                           /* guard owns the alias */
    return t;
}
#define RL_TEXTURE(name, image) \
    RlTexture name RL_CLEANUP(rl_texture_release) = rl_texture_acquire((image))

/* ---- render target guard ---------------------------------------------- */
typedef struct { RenderTexture2D rt; int loaded; } RlRenderTarget;
static inline void rl_rt_release(RlRenderTarget *t) {
    if (t->loaded) { UnloadRenderTexture(t->rt); t->loaded = 0; }
}
static inline RlRenderTarget rl_rt_acquire(int w, int h) {
    RlRenderTarget t;
    t.rt = LoadRenderTexture(w, h);
    t.loaded = t.rt.id != 0;
    return t;
}
#define RL_RENDER_TARGET(name, w, h) \
    RlRenderTarget name RL_CLEANUP(rl_rt_release) = rl_rt_acquire((w), (h))

/* ---- model guard ------------------------------------------------------ */
typedef struct { Model model; int loaded; } RlModel;
static inline void rl_model_release(RlModel *m) {
    if (m->loaded) { UnloadModel(m->model); m->loaded = 0; }
}
static inline RlModel rl_model_acquire(Mesh mesh) {
    RlModel m;
    m.model = LoadModelFromMesh(mesh);
    m.loaded = m.model.meshCount > 0;
    return m;
}
#define RL_MODEL(name, mesh) \
    RlModel name RL_CLEANUP(rl_model_release) = rl_model_acquire((mesh))

/* ---- zero-cost call aliases ------------------------------------------- */
static inline Color rl_rgba(int r, int g, int b, int a) { Color c = { (unsigned char)r, (unsigned char)g, (unsigned char)b, (unsigned char)a }; return c; }
static inline Color rl_rgb(int r, int g, int b) { return rl_rgba(r, g, b, 255); }
static inline Color rl_mix(Color a, Color b, float t) {
    if (t < 0) t = 0; if (t > 1) t = 1;
    return rl_rgba((int)(a.r + (b.r - a.r) * t), (int)(a.g + (b.g - a.g) * t),
                   (int)(a.b + (b.b - a.b) * t), (int)(a.a + (b.a - a.a) * t));
}
static inline Rectangle rl_rect(float x, float y, float w, float h) { Rectangle r = { x, y, w, h }; return r; }
static inline Vector2 rl_vec2(float x, float y) { Vector2 v = { x, y }; return v; }

/* Optional pkg-config probe: set RL_USE_SYSTEM_RAYLIB=1 at build time to link
 * the system library instead of the vendored macOS arm64 static archive. */

#endif
