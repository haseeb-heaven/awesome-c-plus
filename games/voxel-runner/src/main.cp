/*
 * voxel-runner — C+ port of Goose "voxel_runner": 3D endless cyber-highway
 * runner rendered with a real OpenGL 3.3 core batch (one indexed draw of the
 * whole world), GLSL directional + hemisphere lighting, distance fog, and an
 * alpha-blended 5x7 HUD overlay.
 *
 * Modes:
 *   voxel-runner                                   SDL3 + OpenGL window
 *   voxel-runner --demo [--frames N] [--size WxH]  autopilot demo
 *   voxel-runner --test                            headless deterministic selftest
 *   voxel-runner --bench N                         headless N-frame GPU benchmark (JSON)
 *   voxel-runner --screenshot out.ppm [...]        headless PPM frame capture
 */
#define GL_SILENCE_DEPRECATION
#include <SDL3/SDL.h>
#ifdef __APPLE__
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#ifndef CPLUS_NULLABLE
#define CPLUS_NULLABLE
#endif

#include "game.hp"
#include "hud.hp"

/* ---- GLSL shaders (same lighting + fog math as the Goose original) ---- */

static const char *VS_SRC =
    "#version 330 core\n"
    "layout(location = 0) in vec3 a_pos;\n"
    "layout(location = 1) in vec3 a_normal;\n"
    "layout(location = 2) in vec4 a_color;\n"
    "uniform mat4 u_view_proj;\n"
    "out vec3 v_normal;\n"
    "out vec4 v_color;\n"
    "out float v_dist;\n"
    "void main() {\n"
    "    v_normal = a_normal;\n"
    "    v_color = a_color;\n"
    "    vec4 clip = u_view_proj * vec4(a_pos, 1.0);\n"
    "    v_dist = clip.w;\n"
    "    gl_Position = clip;\n"
    "}\n";

static const char *FS_SRC =
    "#version 330 core\n"
    "in vec3 v_normal;\n"
    "in vec4 v_color;\n"
    "in float v_dist;\n"
    "uniform vec4 u_fog_color;\n"
    "out vec4 result;\n"
    "void main() {\n"
    "    vec3 n = normalize(v_normal);\n"
    "    vec3 sun = normalize(vec3(0.45, 0.85, 0.35));\n"
    "    float diff = max(dot(n, sun), 0.0);\n"
    "    float hemi = 0.32 + 0.14 * n.y;\n"
    "    vec3 lit = v_color.rgb * (hemi + 0.68 * diff);\n"
    "    float fog = clamp((v_dist - 24.0) / 68.0, 0.0, 1.0);\n"
    "    result = vec4(mix(lit, u_fog_color.rgb, fog), 1.0);\n"
    "}\n";

static const char *HUD_VS_SRC =
    "#version 330 core\n"
    "layout(location = 0) in vec2 a_pos;\n"
    "layout(location = 1) in vec2 a_uv;\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    v_uv = a_uv;\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

static const char *HUD_FS_SRC =
    "#version 330 core\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_hud;\n"
    "out vec4 result;\n"
    "void main() {\n"
    "    result = texture(u_hud, v_uv);\n"
    "}\n";

/* ---- GL helpers ------------------------------------------------------- */

static GLuint compile_shader(GLenum type, const char *src) {
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, NULL);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(sh, sizeof(log), NULL, log);
        fprintf(stderr, "voxel-runner: shader compile failed: %s\n", log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static GLuint link_program(const char *vs_src, const char *fs_src) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    if (!vs) return 0;
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    if (!fs) { glDeleteShader(vs); return 0; }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    glDeleteShader(vs);
    glDeleteShader(fs);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(prog, sizeof(log), NULL, log);
        fprintf(stderr, "voxel-runner: program link failed: %s\n", log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

/* ---- audio: procedural pickup/jump tones through an SDL3 audio stream --- */

#define VR_AUDIO_RATE 48000
#define VR_TONE_MAX 8192

typedef struct {
    SDL_AudioStream *stream;
    float pickup[VR_TONE_MAX];
    int pickup_n;
    float jump[VR_TONE_MAX];
    int jump_n;
    int ready;
} Sfx;

static int sfx_make_tone(float *dst, int cap, double freq0, double freq1, double dur_s, double gain) {
    int n = (int)(dur_s * VR_AUDIO_RATE);
    if (n > cap) n = cap;
    for (int i = 0; i < n; i++) {
        double f_frac = (double)i / (double)n;
        double freq = freq0 + (freq1 - freq0) * f_frac;
        double t = (double)i / (double)VR_AUDIO_RATE;
        double env = 1.0 - f_frac;
        dst[i] = (float)(sin(6.283185307179586 * freq * t) * 0.22 * env * gain);
    }
    return n;
}

static void sfx_init(Sfx *s) {
    memset(s, 0, sizeof(*s));
    s->pickup_n = sfx_make_tone(s->pickup, VR_TONE_MAX, 620.0, 980.0, 0.11, 0.5);
    s->jump_n = sfx_make_tone(s->jump, VR_TONE_MAX, 260.0, 520.0, 0.10, 0.35);
    SDL_AudioSpec spec;
    spec.format = SDL_AUDIO_F32;
    spec.channels = 1;
    spec.freq = VR_AUDIO_RATE;
    s->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (s->stream) {
        SDL_ResumeAudioStreamDevice(s->stream);
        s->ready = 1;
    }
}

static void sfx_play(Sfx *s, int which) {
    if (!s->ready || !s->stream) return;
    if (which == 0) SDL_PutAudioStreamData(s->stream, s->pickup, s->pickup_n * (int)sizeof(float));
    else SDL_PutAudioStreamData(s->stream, s->jump, s->jump_n * (int)sizeof(float));
}

static void sfx_close(Sfx *s) {
    if (s->stream) {
        SDL_DestroyAudioStream(s->stream);
        s->stream = NULL;
    }
    s->ready = 0;
}

/* ---- renderer --------------------------------------------------------- */

typedef struct {
    SDL_Window *window;
    SDL_GLContext glctx;
    GLuint program;
    GLuint vao, vbo, ibo;
    GLint u_view_proj;
    GLint u_fog_color;
    GLuint hud_program;
    GLuint hud_vao, hud_vbo, hud_tex;
    GLint u_hud;
    int hud_tex_w, hud_tex_h;
    Mesh mesh;
    Hud hud;
    int vp_w, vp_h;
    int ready;
} App;

static int app_init(App *a, const char *title, int width, int height, int hidden, int high_dpi) {
    memset(a, 0, sizeof(*a));
    a->mesh.verts = (Vertex3D *)malloc(sizeof(Vertex3D) * VR_MAX_VERTS);
    a->mesh.indices = (uint16_t *)malloc(sizeof(uint16_t) * VR_MAX_INDICES);
    if (!a->mesh.verts || !a->mesh.indices) {
        fprintf(stderr, "voxel-runner: out of memory\n");
        return 0;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

    SDL_WindowFlags flags = SDL_WINDOW_OPENGL;
    if (hidden) flags |= SDL_WINDOW_HIDDEN;
    else flags |= SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    a->window = SDL_CreateWindow(title, width, height, flags);
    if (!a->window) {
        fprintf(stderr, "voxel-runner: SDL_CreateWindow failed: %s\n", SDL_GetError());
        return 0;
    }
    a->glctx = SDL_GL_CreateContext(a->window);
    if (!a->glctx) {
        fprintf(stderr, "voxel-runner: SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        return 0;
    }
    if (hidden) SDL_GL_SetSwapInterval(0);
    else SDL_GL_SetSwapInterval(1);

    a->program = link_program(VS_SRC, FS_SRC);
    if (!a->program) return 0;
    a->u_view_proj = glGetUniformLocation(a->program, "u_view_proj");
    a->u_fog_color = glGetUniformLocation(a->program, "u_fog_color");

    glGenVertexArrays(1, &a->vao);
    glGenBuffers(1, &a->vbo);
    glGenBuffers(1, &a->ibo);
    glBindVertexArray(a->vao);
    glBindBuffer(GL_ARRAY_BUFFER, a->vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(Vertex3D) * VR_MAX_VERTS), NULL, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, a->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(sizeof(uint16_t) * VR_MAX_INDICES), NULL, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(Vertex3D), (const void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(Vertex3D), (const void *)(sizeof(float) * 3));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, (GLsizei)sizeof(Vertex3D), (const void *)(sizeof(float) * 6));
    glBindVertexArray(0);

    a->hud_program = link_program(HUD_VS_SRC, HUD_FS_SRC);
    if (!a->hud_program) return 0;
    a->u_hud = glGetUniformLocation(a->hud_program, "u_hud");

    /* Fullscreen quad for the HUD: x, y, u, v. */
    static const float quad[16] = {
        -1.0f, -1.0f, 0.0f, 1.0f,
         1.0f, -1.0f, 1.0f, 1.0f,
        -1.0f,  1.0f, 0.0f, 0.0f,
         1.0f,  1.0f, 1.0f, 0.0f
    };
    glGenVertexArrays(1, &a->hud_vao);
    glGenBuffers(1, &a->hud_vbo);
    glBindVertexArray(a->hud_vao);
    glBindBuffer(GL_ARRAY_BUFFER, a->hud_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(quad), quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (const void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (const void *)(sizeof(float) * 2));
    glBindVertexArray(0);

    glGenTextures(1, &a->hud_tex);
    glBindTexture(GL_TEXTURE_2D, a->hud_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    a->ready = 1;
    return 1;
}

static void app_close(App *a) {
    if (a->hud.px) free(a->hud.px);
    if (a->mesh.verts) free(a->mesh.verts);
    if (a->mesh.indices) free(a->mesh.indices);
    if (a->glctx) {
        if (a->hud_tex) glDeleteTextures(1, &a->hud_tex);
        if (a->hud_vbo) glDeleteBuffers(1, &a->hud_vbo);
        if (a->hud_vao) glDeleteVertexArrays(1, &a->hud_vao);
        if (a->hud_program) glDeleteProgram(a->hud_program);
        if (a->ibo) glDeleteBuffers(1, &a->ibo);
        if (a->vbo) glDeleteBuffers(1, &a->vbo);
        if (a->vao) glDeleteVertexArrays(1, &a->vao);
        if (a->program) glDeleteProgram(a->program);
        SDL_GL_DestroyContext(a->glctx);
    }
    if (a->window) SDL_DestroyWindow(a->window);
    a->window = NULL;
    a->glctx = NULL;
    a->ready = 0;
}

static void render_frame(App *a, const RunnerGame *game) {
    int w = a->vp_w, h = a->vp_h;
    if (w <= 0 || h <= 0) return;

    build_scene_mesh(game, &a->mesh);

    glViewport(0, 0, w, h);
    glClearColor(0.05f, 0.06f, 0.12f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glDisable(GL_BLEND);

    if (a->mesh.vcount > 0 && a->mesh.icount > 0) {
        glUseProgram(a->program);
        glBindVertexArray(a->vao);
        glBindBuffer(GL_ARRAY_BUFFER, a->vbo);
        glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(sizeof(Vertex3D) * (size_t)a->mesh.vcount), a->mesh.verts);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, a->ibo);
        glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, (GLsizeiptr)(sizeof(uint16_t) * (size_t)a->mesh.icount), a->mesh.indices);
        float aspect = (float)w / (float)(h > 0 ? h : 1);
        Mat4 vp = runner_view_proj(game, aspect);
        glUniformMatrix4fv(a->u_view_proj, 1, GL_FALSE, vp.m);
        glUniform4f(a->u_fog_color, 0.05f, 0.06f, 0.12f, 1.0f);
        glDrawElements(GL_TRIANGLES, a->mesh.icount, GL_UNSIGNED_SHORT, (const void *)0);
    }

    /* HUD overlay. */
    if (hud_ensure(&a->hud, w, h)) {
        hud_draw_game(&a->hud, game);
        glBindTexture(GL_TEXTURE_2D, a->hud_tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        if (a->hud_tex_w != w || a->hud_tex_h != h) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, a->hud.px);
            a->hud_tex_w = w;
            a->hud_tex_h = h;
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, a->hud.px);
        }
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(a->hud_program);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, a->hud_tex);
        glUniform1i(a->u_hud, 0);
        glBindVertexArray(a->hud_vao);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glBindVertexArray(0);
        glDisable(GL_BLEND);
    }
}

/* ---- framebuffer readback -------------------------------------------- */

static uint32_t fnv1a_rgb(const uint8_t *rgba, int w, int h) {
    uint32_t hash = 2166136261u;
    for (int y = 0; y < h; y++) {
        const uint8_t *row = rgba + (size_t)y * (size_t)w * 4u;
        for (int x = 0; x < w; x++) {
            for (int c = 0; c < 3; c++) {
                hash ^= row[x * 4 + c];
                hash *= 16777619u;
            }
        }
    }
    return hash;
}

static uint8_t *read_framebuffer(int w, int h) {
    size_t n = (size_t)w * (size_t)h * 4u;
    uint8_t *px = (uint8_t *)malloc(n);
    if (!px) return NULL;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    return px;
}

static int write_ppm(const char *path, const uint8_t *rgba, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = h - 1; y >= 0; y--) {
        const uint8_t *row = rgba + (size_t)y * (size_t)w * 4u;
        for (int x = 0; x < w; x++) {
            uint8_t rgb[3] = { row[x * 4], row[x * 4 + 1], row[x * 4 + 2] };
            if (fwrite(rgb, 1, 3, f) != 3) { fclose(f); return 0; }
        }
    }
    fclose(f);
    return 1;
}

static double now_sec(void) {
    return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
}

/* ---- deterministic selftest ------------------------------------------ */

static int g_fails = 0;

static void chk(int ok, const char *msg) {
    if (ok) printf("PASS %s\n", msg);
    else { printf("FAIL %s\n", msg); g_fails++; }
}

static int run_selftest(void) {
    g_fails = 0;

    RunnerGame g;
    runner_init(&g, 42, 0);
    int active = 0;
    for (int i = 0; i < VR_MAX_OBS; i++) if (g.objs[i].active) active++;
    chk(g.lane == 1 && g.speed == 19.0f && active == 12 && g.score == 0 && g.on_ground,
        "fresh run starts in the centre lane at 19 m/s with 12 seeded road objects");
    int seeded_ok = 1;
    float z = -22.0f;
    for (int i = 0; i < 12; i++) {
        int l = (i * 2 + 1) % 3;
        int k = (i % 3 == 1) ? 2 : ((i % 3 == 2) ? 1 : 0);
        if (g.objs[i].lane != l || g.objs[i].kind != k || fabsf(g.objs[i].z - z) > 1e-4f) seeded_ok = 0;
        z -= 14.0f;
    }
    chk(seeded_ok, "seeded obstacles follow the Goose lane/kind/14m spacing pattern");

    g.lane = 0;
    for (int i = 0; i < 30; i++) step_runner(&g, 1.0f / 60.0f, 0);
    chk(fabsf(g.player_x - lane_to_x(0)) < 0.15f, "lane steering moves player_x toward the left lane");

    trigger_jump(&g);
    int lifted = (!g.on_ground && g.jumped);
    step_runner(&g, 0.08f, 0);
    int rose = g.player_y > 0.3f;
    for (int i = 0; i < 60; i++) step_runner(&g, 1.0f / 60.0f, 0);
    chk(lifted && rose && g.on_ground && g.player_y == 0.0f,
        "jump lifts the craft and gravity lands it back on the deck");

    RunnerGame g2;
    runner_init(&g2, 7, 0);
    for (int i = 0; i < VR_MAX_OBS; i++) g2.objs[i].active = 0;
    g2.objs[0].active = 1; g2.objs[0].lane = 1; g2.objs[0].z = -0.2f; g2.objs[0].kind = 2; g2.objs[0].scored = 0;
    step_runner(&g2, 0.016f, 0);
    chk(g2.picked_up && g2.bonus_score == 100 && !g2.objs[0].active,
        "golden pickup awards +100 bonus and deactivates");

    RunnerGame g3;
    runner_init(&g3, 7, 0);
    for (int i = 0; i < VR_MAX_OBS; i++) g3.objs[i].active = 0;
    g3.objs[0].active = 1; g3.objs[0].lane = 1; g3.objs[0].z = -0.2f; g3.objs[0].kind = 0; g3.objs[0].scored = 0;
    step_runner(&g3, 0.016f, 0);
    chk(g3.game_over, "tall neon monolith crashes the craft");

    RunnerGame g4;
    runner_init(&g4, 7, 0);
    for (int i = 0; i < VR_MAX_OBS; i++) g4.objs[i].active = 0;
    g4.objs[0].active = 1; g4.objs[0].lane = 1; g4.objs[0].z = -3.0f; g4.objs[0].kind = 1; g4.objs[0].scored = 0;
    trigger_jump(&g4);
    float max_y = 0.0f;
    for (int i = 0; i < 30; i++) {
        step_runner(&g4, 1.0f / 60.0f, 0);
        if (g4.player_y > max_y) max_y = g4.player_y;
    }
    chk(!g4.game_over && max_y > 0.72f, "timed jump clears the low amber barrier");

    RunnerGame g5;
    runner_init(&g5, 7, 0);
    for (int i = 0; i < VR_MAX_OBS; i++) g5.objs[i].active = 0;
    g5.distance = 100.0f;
    step_runner(&g5, 0.016f, 0);
    float s100 = g5.speed;
    g5.distance = 1000.0f;
    step_runner(&g5, 0.016f, 0);
    chk(s100 > 19.0f && g5.speed == 42.0f, "speed ramps with distance and caps at 42 m/s");

    RunnerGame g6;
    runner_init(&g6, 2026, 0);
    for (int i = 0; i < 600; i++) step_runner(&g6, 1.0f / 60.0f, 1);
    chk(!g6.game_over && g6.score > 0 && g6.distance > 100.0f,
        "demo autopilot survives a 10 s run and scores");

    Mesh *m = (Mesh *)malloc(sizeof(Mesh));
    m->verts = (Vertex3D *)malloc(sizeof(Vertex3D) * VR_MAX_VERTS);
    m->indices = (uint16_t *)malloc(sizeof(uint16_t) * VR_MAX_INDICES);
    m->vcount = 0; m->icount = 0;
    build_scene_mesh(&g, m);
    int idx_ok = 1;
    for (int i = 0; i < m->icount; i++) if (m->indices[i] >= m->vcount) idx_ok = 0;
    chk(m->vcount > 200 && m->icount > 300 && (m->vcount % 24) == 0 && (m->icount % 36) == 0 && idx_ok,
        "3D mesh batch builds 24-vertex boxes with valid indices");
    free(m->verts);
    free(m->indices);
    free(m);

    RunnerGame d1, d2;
    runner_init(&d1, 2026, 0);
    runner_init(&d2, 2026, 0);
    for (int i = 0; i < 300; i++) {
        step_runner(&d1, 1.0f / 60.0f, 1);
        step_runner(&d2, 1.0f / 60.0f, 1);
    }
    chk(d1.score == d2.score && d1.distance == d2.distance && d1.player_x == d2.player_x && d1.time_s == d2.time_s,
        "identical seeds and inputs replay deterministically");

    if (g_fails == 0) printf("SELFTEST PASSED (11 checks)\n");
    return g_fails == 0 ? 0 : 1;
}

/* ---- benchmark -------------------------------------------------------- */

static int run_bench(int frames) {
    App a;
    if (!app_init(&a, "Voxel Runner 3D (bench)", 960, 600, 1, 0)) {
        app_close(&a);
        return 1;
    }
    a.vp_w = 960; a.vp_h = 600;
    RunnerGame g;
    runner_init(&g, 2026, 0);

    double t0 = now_sec();
    for (int i = 0; i < frames; i++) {
        step_runner(&g, 1.0f / 60.0f, 1);
        render_frame(&a, &g);
    }
    glFinish();
    double ms = (now_sec() - t0) * 1000.0 / (double)(frames > 0 ? frames : 1);

    uint8_t *px = read_framebuffer(a.vp_w, a.vp_h);
    uint32_t hash = px ? fnv1a_rgb(px, a.vp_w, a.vp_h) : 0u;
    if (px) free(px);
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    printf("{\"frames\": %d, \"ms_per_frame\": %.3f, \"fps\": %.1f, \"hash\": \"%08x\", \"score\": %d, \"distance\": %d, \"best\": %d, \"speed\": %d, \"verts\": %d, \"indices\": %d, \"renderer\": \"%s\"}\n",
           frames, ms, 1000.0 / (ms > 0.0 ? ms : 1.0), hash,
           g.score, (int)g.distance, g.best, (int)g.speed, a.mesh.vcount, a.mesh.icount,
           renderer ? renderer : "unknown");
    app_close(&a);
    return 0;
}

/* ---- screenshot ------------------------------------------------------- */

static int run_screenshot(const char *path, int frames, int demo, int width, int height) {
    if (frames <= 0) frames = 1;
    App a;
    if (!app_init(&a, "Voxel Runner 3D (shot)", width, height, 1, 0)) {
        app_close(&a);
        return 1;
    }
    a.vp_w = width; a.vp_h = height;
    RunnerGame g;
    runner_init(&g, demo ? 2026 : 4242, 0);

    for (int i = 0; i < frames; i++) {
        step_runner(&g, 1.0f / 60.0f, demo);
        render_frame(&a, &g);
    }
    glFinish();
    uint8_t *px = read_framebuffer(a.vp_w, a.vp_h);
    int ok = px ? write_ppm(path, px, a.vp_w, a.vp_h) : 0;
    uint32_t hash = px ? fnv1a_rgb(px, a.vp_w, a.vp_h) : 0u;
    if (px) free(px);
    printf("{\"shot\": \"%s\", \"ok\": %d, \"frames\": %d, \"width\": %d, \"height\": %d, \"hash\": \"%08x\", \"score\": %d, \"distance\": %d}\n",
           path, ok, frames, width, height, hash, g.score, (int)g.distance);
    app_close(&a);
    return ok ? 0 : 1;
}

/* ---- interactive window ---------------------------------------------- */

static void print_help(void) {
    printf("voxel-runner — 3D endless cyber-highway runner (Modern C+ port of Goose voxel_runner)\n");
    printf("Controls: A/D or Left/Right switch lane · Space/W/Up jump · R restart · Esc quit\n");
    printf("  --demo               autopilot demo (deterministic seed 2026)\n");
    printf("  --frames N           run N frames then exit\n");
    printf("  --size WxH           window/capture size (default 960x600)\n");
    printf("  --screenshot PATH    headless PPM capture (alias: --shot)\n");
    printf("  --test               headless deterministic selftest\n");
    printf("  --bench N            headless N-frame GPU benchmark (JSON)\n");
    printf("  --help               this help\n");
}

static uint64_t random_seed(void) {
    uint64_t t = (uint64_t)time(NULL);
    uint64_t c = (uint64_t)SDL_GetPerformanceCounter();
    return t * 6364136223846793005ULL ^ (c + 0x9e3779b97f4a7c15ULL);
}

int main(int argc, char **argv) {
    int demo = 0;
    int frames = -1;
    int test_mode = 0;
    int bench_n = -1;
    CPLUS_NULLABLE const char *shot = NULL;
    int width = 960, height = 600;

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (strcmp(arg, "--test") == 0 || strcmp(arg, "--selftest") == 0) {
            test_mode = 1;
        } else if (strcmp(arg, "--demo") == 0) {
            demo = 1;
        } else if (strcmp(arg, "--frames") == 0 && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if ((strcmp(arg, "--screenshot") == 0 || strcmp(arg, "--shot") == 0) && i + 1 < argc) {
            shot = argv[++i];
        } else if (strcmp(arg, "--bench") == 0 && i + 1 < argc) {
            bench_n = atoi(argv[++i]);
        } else if (strcmp(arg, "--size") == 0 && i + 1 < argc) {
            int sw = 0, sh = 0;
            if (sscanf(argv[++i], "%dx%d", &sw, &sh) == 2 && sw > 0 && sh > 0) {
                width = sw;
                height = sh;
            }
        } else if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            print_help();
            return 0;
        }
    }

    if (test_mode) return run_selftest();
    if (bench_n > 0) {
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            fprintf(stderr, "voxel-runner: SDL_Init failed: %s\n", SDL_GetError());
            return 1;
        }
        int rc = run_bench(bench_n);
        SDL_Quit();
        return rc;
    }
    if (shot) {
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            fprintf(stderr, "voxel-runner: SDL_Init failed: %s\n", SDL_GetError());
            return 1;
        }
        int rc = run_screenshot(shot, frames > 0 ? frames : 120, demo, width, height);
        SDL_Quit();
        return rc;
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        fprintf(stderr, "voxel-runner: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    App a;
    if (!app_init(&a, "Voxel Runner 3D", width, height, 0, 1)) {
        app_close(&a);
        SDL_Quit();
        return 1;
    }
    SDL_GetWindowSizeInPixels(a.window, &a.vp_w, &a.vp_h);

    Sfx sfx;
    int use_audio = demo || frames < 0;
    if (use_audio) {
        sfx_init(&sfx);
        if (!sfx.ready) use_audio = 0;
    }

    RunnerGame g;
    runner_init(&g, demo ? 2026 : random_seed(), 0);

    int running = 1;
    int drawn = 0;
    double last = now_sec();
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = 0;
            } else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                SDL_Scancode sc = ev.key.scancode;
                if (sc == SDL_SCANCODE_ESCAPE) running = 0;
                if (demo) continue;
                if (sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_A) {
                    if (g.lane > 0) g.lane--;
                }
                if (sc == SDL_SCANCODE_RIGHT || sc == SDL_SCANCODE_D) {
                    if (g.lane < 2) g.lane++;
                }
                if (sc == SDL_SCANCODE_SPACE || sc == SDL_SCANCODE_UP || sc == SDL_SCANCODE_W) {
                    if (g.game_over) runner_init(&g, random_seed(), g.best);
                    else trigger_jump(&g);
                }
                if (sc == SDL_SCANCODE_R) runner_init(&g, random_seed(), g.best);
            }
        }
        double now = now_sec();
        double dt = now - last;
        last = now;
        if (demo) dt = 1.0 / 60.0;
        if (dt > 0.04) dt = 0.04;
        if (dt < 0.0) dt = 0.0;

        step_runner(&g, (float)dt, demo);
        if (use_audio) {
            if (g.picked_up) sfx_play(&sfx, 0);
            if (g.jumped) sfx_play(&sfx, 1);
        }

        SDL_GetWindowSizeInPixels(a.window, &a.vp_w, &a.vp_h);
        render_frame(&a, &g);
        SDL_GL_SwapWindow(a.window);

        drawn++;
        if (frames > 0 && drawn >= frames) break;
    }

    if (use_audio) sfx_close(&sfx);
    app_close(&a);
    SDL_Quit();
    return 0;
}
