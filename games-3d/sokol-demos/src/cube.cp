/* C+ sokol demo: a spinning, colored 3D cube.
 *
 * Ported from floooh/sokol-samples glfw/cube-glfw.c (MIT, Andre
 * Weissflog).  The GLFW window/context glue is replaced by sokol_app, and
 * the handful of vecmath helpers the sample uses are reimplemented below
 * with the same row-major formulas as sokol-samples' vecmath.h.
 *
 *   sh examples/sokol_demos/run.sh cube
 *   (proof mode renders a few frames, saves screenshots/sokol_cube.png
 *    and exits)
 */
#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_log.h"
#include "sokol_glue.h"
#include "stb_image_write.h"
#include <stdio.h>
#include <stdlib.h>

#define WINDOW_WIDTH 640
#define WINDOW_HEIGHT 480
#define PROOF_FRAMES 3
#define PROOF_PNG "screenshots/sokol_cube.png"

/* Declared directly: pulling in the OpenGL SDK headers would drag the whole
 * framework through the C+ diagnostics.  These signatures match the macOS
 * OpenGL ABI. */
extern void glReadPixels(int x, int y, int width, int height,
                        unsigned int format, unsigned int type, void *pixels);
extern void glBindFramebuffer(unsigned int target, unsigned int framebuffer);
extern float sinf(float x);
extern float cosf(float x);
extern float tanf(float x);
extern float sqrtf(float x);

#define GL_RGBA 0x1908u
#define GL_UNSIGNED_BYTE 0x1401u
#define GL_FRAMEBUFFER 0x8D40u
#define PI 3.14159265358979323846f

/* Row-major 4x4 matrix math, matching sokol-samples' vecmath.h formulas. */
typedef struct {
    float x, y, z, w;
} vec4_t;

typedef struct {
    vec4_t x, y, z, w; /* rows */
} mat44_t;

static vec4_t vec4(float x, float y, float z, float w) {
    vec4_t out;
    out.x = x;
    out.y = y;
    out.z = z;
    out.w = w;
    return out;
}

static mat44_t mat44(vec4_t x, vec4_t y, vec4_t z, vec4_t w) {
    mat44_t out;
    out.x = x;
    out.y = y;
    out.z = z;
    out.w = w;
    return out;
}

static float radians(float degrees) {
    return degrees * (PI / 180.0f);
}

static float vec3_dot(float ax, float ay, float az, float bx, float by,
                      float bz) {
    return ax * bx + ay * by + az * bz;
}

static mat44_t mat44_mul(mat44_t a, mat44_t b) {
    mat44_t out;
    vec4_t a_rows[4];
    vec4_t out_rows[4];
    a_rows[0] = a.x; a_rows[1] = a.y; a_rows[2] = a.z; a_rows[3] = a.w;
    for (int row = 0; row < 4; row++) {
        vec4_t result;
        float *fields = &result.x;
        const float *left = &a_rows[row].x;
        for (int column = 0; column < 4; column++) {
            float sum = 0.0f;
            for (int step = 0; step < 4; step++) {
                float right = 0.0f;
                if (step == 0) right = (&b.x)[column].x;
                else if (step == 1) right = (&b.x)[column].y;
                else if (step == 2) right = (&b.x)[column].z;
                else right = (&b.x)[column].w;
                sum += left[step] * right;
            }
            fields[column] = sum;
        }
        out_rows[row] = result;
    }
    out.x = out_rows[0];
    out.y = out_rows[1];
    out.z = out_rows[2];
    out.w = out_rows[3];
    return out;
}

static mat44_t mat44_look_at_rh(float ex, float ey, float ez, float atx,
                               float aty, float atz, float upx, float upy,
                               float upz) {
    // zaxis = normalize(eye - at)
    float zx = ex - atx, zy = ey - aty, zz = ez - atz;
    float zl = sqrtf(zx * zx + zy * zy + zz * zz);
    if (zl <= 0.0f) zl = 1.0f;
    zx /= zl; zy /= zl; zz /= zl;
    // xaxis = normalize(cross(up, zaxis))
    float xx = upy * zz - upz * zy;
    float xy = upz * zx - upx * zz;
    float xz = upx * zy - upy * zx;
    float xl = sqrtf(xx * xx + xy * xy + xz * xz);
    if (xl <= 0.0f) xl = 1.0f;
    xx /= xl; xy /= xl; xz /= xl;
    // yaxis = cross(zaxis, xaxis)
    float yx = zy * xz - zz * xy;
    float yy = zz * xx - zx * xz;
    float yz = zx * xy - zy * xx;
    return mat44(vec4(xx, yx, zx, 0.0f),
                 vec4(xy, yy, zy, 0.0f),
                 vec4(xz, yz, zz, 0.0f),
                 vec4(-vec3_dot(xx, xy, xz, ex, ey, ez),
                      -vec3_dot(yx, yy, yz, ex, ey, ez),
                      -vec3_dot(zx, zy, zz, ex, ey, ez), 1.0f));
}

static mat44_t mat44_perspective_fov_rh(float fovy, float aspect, float zn,
                                       float zf) {
    float yscale = 1.0f / tanf(fovy * 0.5f);
    float xscale = yscale / aspect;
    return mat44(vec4(xscale, 0.0f, 0.0f, 0.0f),
                 vec4(0.0f, yscale, 0.0f, 0.0f),
                 vec4(0.0f, 0.0f, zf / (zn - zf), -1.0f),
                 vec4(0.0f, 0.0f, zn * zf / (zn - zf), 0.0f));
}

static mat44_t mat44_rotation_x(float angle) {
    float s = sinf(angle), c = cosf(angle);
    return mat44(vec4(1.0f, 0.0f, 0.0f, 0.0f),
                 vec4(0.0f, c, s, 0.0f),
                 vec4(0.0f, -s, c, 0.0f),
                 vec4(0.0f, 0.0f, 0.0f, 1.0f));
}

static mat44_t mat44_rotation_y(float angle) {
    float s = sinf(angle), c = cosf(angle);
    return mat44(vec4(c, 0.0f, -s, 0.0f),
                 vec4(0.0f, 1.0f, 0.0f, 0.0f),
                 vec4(s, 0.0f, c, 0.0f),
                 vec4(0.0f, 0.0f, 0.0f, 1.0f));
}

typedef struct {
    mat44_t mvp;
} vs_params_t;

static mat44_t compute_mvp(float rx, float ry, int width, int height) {
    float aspect = height > 0 ? (float)width / (float)height : 1.0f;
    mat44_t proj = mat44_perspective_fov_rh(radians(60.0f), aspect, 0.01f,
                                           10.0f);
    mat44_t view = mat44_look_at_rh(0.0f, 1.5f, 4.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                   1.0f, 0.0f);
    mat44_t view_proj = mat44_mul(view, proj);
    mat44_t rxm = mat44_rotation_x(radians(rx));
    mat44_t rym = mat44_rotation_y(radians(ry));
    mat44_t model = mat44_mul(rym, rxm);
    return mat44_mul(model, view_proj);
}

static struct {
    sg_pipeline pip;
    sg_bindings bind;
    sg_pass_action pass_action;
    float rotation_x;
    float rotation_y;
    int frame_count;
} state;

static int proof_mode(void) {
    return getenv("SOKOL_PROOF") != NULL;
}

/* Reads the default framebuffer and writes it as a PNG (rows flipped:
 * OpenGL's origin is bottom-left, PNG's is top-left). */
static void capture_frame(int width, int height) {
    if (width <= 0 || height <= 0)
        return;
    size_t row_bytes = (size_t)width * 4u;
    unsigned char *pixels = (unsigned char *)malloc(row_bytes * (size_t)height);
    if (pixels == NULL)
        return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (int row = 0; row < height / 2; row++) {
        int mirror = height - 1 - row;
        for (size_t at = 0; at < row_bytes; at++) {
            unsigned char held = pixels[(size_t)row * row_bytes + at];
            pixels[(size_t)row * row_bytes + at] =
                pixels[(size_t)mirror * row_bytes + at];
            pixels[(size_t)mirror * row_bytes + at] = held;
        }
    }
    stbi_write_png(PROOF_PNG, width, height, 4, pixels, (int)row_bytes);
    fprintf(stderr, "SOKOL_CUBE png=%s width=%d height=%d\n", PROOF_PNG, width,
            height);
    free(pixels);
}

static void init(void) {
    sg_setup(&(sg_desc){
        .environment = sglue_environment(),
        .logger.func = slog_func,
    });

    // cube vertex buffer
    float vertices[] = {
        -1.0f, -1.0f, -1.0f,   1.0f, 0.0f, 0.0f, 1.0f,
         1.0f, -1.0f, -1.0f,   1.0f, 0.0f, 0.0f, 1.0f,
         1.0f,  1.0f, -1.0f,   1.0f, 0.0f, 0.0f, 1.0f,
        -1.0f,  1.0f, -1.0f,   1.0f, 0.0f, 0.0f, 1.0f,

        -1.0f, -1.0f,  1.0f,   0.0f, 1.0f, 0.0f, 1.0f,
         1.0f, -1.0f,  1.0f,   0.0f, 1.0f, 0.0f, 1.0f,
         1.0f,  1.0f,  1.0f,   0.0f, 1.0f, 0.0f, 1.0f,
        -1.0f,  1.0f,  1.0f,   0.0f, 1.0f, 0.0f, 1.0f,

        -1.0f, -1.0f, -1.0f,   0.0f, 0.0f, 1.0f, 1.0f,
        -1.0f,  1.0f, -1.0f,   0.0f, 0.0f, 1.0f, 1.0f,
        -1.0f,  1.0f,  1.0f,   0.0f, 0.0f, 1.0f, 1.0f,
        -1.0f, -1.0f,  1.0f,   0.0f, 0.0f, 1.0f, 1.0f,

         1.0f, -1.0f, -1.0f,   1.0f, 0.5f, 0.0f, 1.0f,
         1.0f,  1.0f, -1.0f,   1.0f, 0.5f, 0.0f, 1.0f,
         1.0f,  1.0f,  1.0f,   1.0f, 0.5f, 0.0f, 1.0f,
         1.0f, -1.0f,  1.0f,   1.0f, 0.5f, 0.0f, 1.0f,

        -1.0f, -1.0f, -1.0f,   0.0f, 0.5f, 1.0f, 1.0f,
        -1.0f, -1.0f,  1.0f,   0.0f, 0.5f, 1.0f, 1.0f,
         1.0f, -1.0f,  1.0f,   0.0f, 0.5f, 1.0f, 1.0f,
         1.0f, -1.0f, -1.0f,   0.0f, 0.5f, 1.0f, 1.0f,

        -1.0f,  1.0f, -1.0f,   1.0f, 0.0f, 0.5f, 1.0f,
        -1.0f,  1.0f,  1.0f,   1.0f, 0.0f, 0.5f, 1.0f,
         1.0f,  1.0f,  1.0f,   1.0f, 0.0f, 0.5f, 1.0f,
         1.0f,  1.0f, -1.0f,   1.0f, 0.0f, 0.5f, 1.0f
    };
    sg_buffer vbuf = sg_make_buffer(&(sg_buffer_desc){
        .data = SG_RANGE(vertices)
    });

    // create an index buffer for the cube
    uint16_t indices[] = {
        0, 1, 2,  0, 2, 3,
        6, 5, 4,  7, 6, 4,
        8, 9, 10,  8, 10, 11,
        14, 13, 12,  15, 14, 12,
        16, 17, 18,  16, 18, 19,
        22, 21, 20,  23, 22, 20
    };
    sg_buffer ibuf = sg_make_buffer(&(sg_buffer_desc){
        .usage.index_buffer = true,
        .data = SG_RANGE(indices)
    });

    // resource bindings struct
    state.bind = (sg_bindings){
        .vertex_buffers[0] = vbuf,
        .index_buffer = ibuf
    };

    // create shader
    sg_shader shd = sg_make_shader(&(sg_shader_desc) {
        /* NOTE: since the shader defines explicit attribute locations,
           we don't need to provide an attribute name lookup table in the shader
        */
        .vertex_func.source =
            "#version 410\n"
            "uniform mat4 mvp;\n"
            "layout(location=0) in vec4 position;\n"
            "layout(location=1) in vec4 color0;\n"
            "out vec4 color;\n"
            "void main() {\n"
            "  gl_Position = mvp * position;\n"
            "  color = color0;\n"
            "}\n",
        .fragment_func.source =
            "#version 410\n"
            "in vec4 color;\n"
            "out vec4 frag_color;\n"
            "void main() {\n"
            "  frag_color = color;\n"
            "}\n",
        .uniform_blocks[0] = {
            .stage = SG_SHADERSTAGE_VERTEX,
            .size = sizeof(vs_params_t),
            .glsl_uniforms = {
                [0] = { .type = SG_UNIFORMTYPE_MAT4, .glsl_name = "mvp" },
            }
        },
    });

    // create pipeline object
    state.pip = sg_make_pipeline(&(sg_pipeline_desc){
        .layout = {
            // test to provide buffer stride, but no attr offsets
            .buffers[0].stride = 28,
            .attrs = {
                [0].format = SG_VERTEXFORMAT_FLOAT3,
                [1].format = SG_VERTEXFORMAT_FLOAT4
            }
        },
        .shader = shd,
        .index_type = SG_INDEXTYPE_UINT16,
        .depth = {
            .compare = SG_COMPAREFUNC_LESS_EQUAL,
            .write_enabled = true,
        },
        .cull_mode = SG_CULLMODE_BACK,
    });

    // default pass action
    state.pass_action = (sg_pass_action){ 0 };
    state.rotation_x = 0.0f;
    state.rotation_y = 0.0f;
    state.frame_count = 0;
}

static void frame(void) {
    state.rotation_x += 1.0f;
    state.rotation_y += 2.0f;
    const vs_params_t vs_params = { .mvp = compute_mvp(
        state.rotation_x, state.rotation_y, sapp_width(), sapp_height()) };
    sg_begin_pass(&(sg_pass){ .action = state.pass_action,
                              .swapchain = sglue_swapchain() });
    sg_apply_pipeline(state.pip);
    sg_apply_bindings(&state.bind);
    sg_apply_uniforms(0, &SG_RANGE(vs_params));
    sg_draw(0, 36, 1);
    sg_end_pass();
    sg_commit();

    if (proof_mode()) {
        state.frame_count++;
        if (state.frame_count >= PROOF_FRAMES) {
            capture_frame(sapp_width(), sapp_height());
            sapp_quit();
        }
    }
}

static void cleanup(void) {
    sg_shutdown();
}

sapp_desc sokol_main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;
    return (sapp_desc){
        .init_cb = init,
        .frame_cb = frame,
        .cleanup_cb = cleanup,
        .width = WINDOW_WIDTH,
        .height = WINDOW_HEIGHT,
        .window_title = "cube (C+)",
        .logger.func = slog_func,
    };
}
