/* C+ sokol demo: a colored triangle.
 *
 * Ported from floooh/sokol-samples glfw/triangle-glfw.c (MIT, Andre
 * Weissflog).  The GLFW window/context glue is replaced by sokol_app, which
 * is how sokol applications normally get their window.
 *
 *   sh examples/sokol_demos/run.sh triangle
 *   SOKOL_PROOF=1 ...  renders a few frames, saves the framebuffer to
 *   screenshots/sokol_triangle.png and exits.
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
#define PROOF_PNG "screenshots/sokol_triangle.png"

/* Declared directly: pulling in the OpenGL SDK headers would drag the whole
 * framework through the C+ diagnostics.  These signatures match the macOS
 * OpenGL ABI (GLint/GLsizei are int, GLenum is unsigned int, GLvoid* is
 * void*). */
extern void glReadPixels(int x, int y, int width, int height,
                        unsigned int format, unsigned int type, void *pixels);
extern void glBindFramebuffer(unsigned int target, unsigned int framebuffer);

#define GL_RGBA 0x1908u
#define GL_UNSIGNED_BYTE 0x1401u
#define GL_FRAMEBUFFER 0x8D40u

static struct {
    sg_pipeline pip;
    sg_bindings bind;
    sg_pass_action pass_action;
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
    fprintf(stderr, "SOKOL_TRIANGLE png=%s width=%d height=%d\n", PROOF_PNG,
            width, height);
    free(pixels);
}

static void init(void) {
    sg_setup(&(sg_desc){
        .environment = sglue_environment(),
        .logger.func = slog_func,
    });

    // a vertex buffer
    const float vertices[] = {
        // positions            // colors
         0.0f,  0.5f, 0.5f,     1.0f, 0.0f, 0.0f, 1.0f,
         0.5f, -0.5f, 0.5f,     0.0f, 1.0f, 0.0f, 1.0f,
        -0.5f, -0.5f, 0.5f,     0.0f, 0.0f, 1.0f, 1.0f
    };
    sg_buffer vbuf = sg_make_buffer(&(sg_buffer_desc){
        .data = SG_RANGE(vertices)
    });

    // a shader
    sg_shader shd = sg_make_shader(&(sg_shader_desc){
        .vertex_func.source =
            "#version 410\n"
            "layout(location=0) in vec4 position;\n"
            "layout(location=1) in vec4 color0;\n"
            "out vec4 color;\n"
            "void main() {\n"
            "  gl_Position = position;\n"
            "  color = color0;\n"
            "}\n",
        .fragment_func.source =
            "#version 410\n"
            "in vec4 color;\n"
            "out vec4 frag_color;\n"
            "void main() {\n"
            "  frag_color = color;\n"
            "}\n"
    });

    // a pipeline state object (default render states are fine for triangle)
    state.pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader = shd,
        .layout = {
            .attrs = {
                [0].format = SG_VERTEXFORMAT_FLOAT3,
                [1].format = SG_VERTEXFORMAT_FLOAT4
            }
        }
    });

    // resource bindings
    state.bind = (sg_bindings){
        .vertex_buffers[0] = vbuf
    };

    state.pass_action = (sg_pass_action){ 0 };
    state.frame_count = 0;
}

static void frame(void) {
    sg_begin_pass(&(sg_pass){ .action = state.pass_action,
                              .swapchain = sglue_swapchain() });
    sg_apply_pipeline(state.pip);
    sg_apply_bindings(&state.bind);
    sg_draw(0, 3, 1);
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
        .window_title = "triangle (C+)",
        .logger.func = slog_func,
    };
}
