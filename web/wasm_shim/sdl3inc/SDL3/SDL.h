/*
 * SDL3/SDL.h — minimal SDL3-compatible surface for the C+ WebAssembly build.
 *
 * The SDL3 desktop layer (windows, renderer, audio device, system fonts) does
 * not exist in the browser. This header declares the subset of SDL3 that
 * apps/common/cui.hp and the Goose GUI apps call; web/wasm_shim/sdl3_wasm.c
 * implements it on top of one RGBA software framebuffer (blitted to the HTML
 * canvas), an event queue fed by cp_pointer/cp_key/cp_text, and a stub audio
 * stream that flags a pending sound event for the page. The app sources are
 * unchanged: they render the same UI through the same calls.
 */
#ifndef CP_WASM_SDL3_H
#define CP_WASM_SDL3_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef true
#define true 1
#define false 0
#endif

typedef uint8_t Uint8;
typedef uint32_t Uint32;
typedef uint64_t Uint64;

typedef struct SDL_Window SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;
typedef struct SDL_Texture SDL_Texture;
typedef struct SDL_AudioStream SDL_AudioStream;

typedef struct SDL_Surface {
    int w;
    int h;
    int format;
    void *pixels;
    int pitch;
} SDL_Surface;

typedef struct SDL_FPoint { float x, y; } SDL_FPoint;
typedef struct SDL_FRect { float x, y, w, h; } SDL_FRect;
typedef struct SDL_Rect { int x, y, w, h; } SDL_Rect;
typedef struct SDL_FColor { float r, g, b, a; } SDL_FColor;
typedef struct SDL_Vertex {
    SDL_FPoint position;
    SDL_FColor color;
    SDL_FPoint tex_coord;
} SDL_Vertex;

typedef struct SDL_AudioSpec {
    int format;
    int channels;
    int freq;
} SDL_AudioSpec;

typedef struct SDL_Event {
    int type;
    struct { int x, y; } motion;
    struct { int button, down, x, y; } button;
    struct { int scancode, key, mod, repeat, down; } key;
    struct { const char *text; } text;
    char text_storage[256];
} SDL_Event;

typedef enum {
    SDL_SCANCODE_UNKNOWN = 0,
    SDL_SCANCODE_A = 4,
    SDL_SCANCODE_B, SDL_SCANCODE_C, SDL_SCANCODE_D, SDL_SCANCODE_E,
    SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_I,
    SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L, SDL_SCANCODE_M,
    SDL_SCANCODE_N, SDL_SCANCODE_O, SDL_SCANCODE_P, SDL_SCANCODE_Q,
    SDL_SCANCODE_R, SDL_SCANCODE_S, SDL_SCANCODE_T, SDL_SCANCODE_U,
    SDL_SCANCODE_V, SDL_SCANCODE_W, SDL_SCANCODE_X, SDL_SCANCODE_Y,
    SDL_SCANCODE_Z,
    SDL_SCANCODE_0, SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3,
    SDL_SCANCODE_4, SDL_SCANCODE_5, SDL_SCANCODE_6, SDL_SCANCODE_7,
    SDL_SCANCODE_8, SDL_SCANCODE_9,
    SDL_SCANCODE_RETURN, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_BACKSPACE,
    SDL_SCANCODE_TAB, SDL_SCANCODE_SPACE, SDL_SCANCODE_MINUS,
    SDL_SCANCODE_EQUALS, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
    SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_HOME,
    SDL_SCANCODE_END, SDL_SCANCODE_DELETE, SDL_SCANCODE_PERIOD,
    SDL_SCANCODE_SLASH, SDL_SCANCODE_KP_MULTIPLY
} SDL_Scancode;

typedef int SDL_Keymod;
typedef int SDL_Keycode;

#define SDL_KMOD_NONE 0
#define SDL_KMOD_CTRL 1
#define SDL_KMOD_SHIFT 2
#define SDL_KMOD_ALT 4
#define SDL_KMOD_GUI 8

/* Logical key codes (also the values in SDL_Event.key.key). */
#define SDLK_BACKSPACE 8
#define SDLK_TAB 9
#define SDLK_RETURN 13
#define SDLK_KP_ENTER 13
#define SDLK_ESCAPE 27
#define SDLK_SPACE 32
#define SDLK_DELETE 127
#define SDLK_LEFT 128
#define SDLK_RIGHT 129
#define SDLK_UP 130
#define SDLK_DOWN 131
#define SDLK_HOME 132
#define SDLK_END 133
#define SDLK_R 114
#define SDLK_Z 122

#define SDL_INIT_VIDEO 0x20
#define SDL_INIT_AUDIO 0x10
#define SDL_HINT_RENDER_VSYNC "SDL_RENDER_VSYNC"
#define SDL_WINDOW_RESIZABLE 0x20
#define SDL_WINDOW_HIGH_PIXEL_DENSITY 0x2000
#define SDL_BLENDMODE_BLEND 1
#define SDL_PIXELFORMAT_RGBA32 0
#define SDL_PIXELFORMAT_RGB24 1
#define SDL_TEXTUREACCESS_STATIC 0
#define SDL_SCALEMODE_LINEAR 1
#define SDL_AUDIO_F32 0
#define SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK 0
#define SDL_BUTTON_LEFT 1
#define SDL_BUTTON_RIGHT 3

#define SDL_EVENT_QUIT 1
#define SDL_EVENT_KEY_DOWN 2
#define SDL_EVENT_KEY_UP 3
#define SDL_EVENT_TEXT_INPUT 4
#define SDL_EVENT_MOUSE_MOTION 5
#define SDL_EVENT_MOUSE_BUTTON_DOWN 6
#define SDL_EVENT_MOUSE_BUTTON_UP 7

#define SDL_zero(x) memset(&(x), 0, sizeof(x))

int SDL_Init(unsigned int flags);
int SDL_InitSubSystem(unsigned int flags);
void SDL_Quit(void);
const char *SDL_GetError(void);
int SDL_SetHint(const char *name, const char *value);

SDL_Window *SDL_CreateWindow(const char *title, int w, int h, unsigned int flags);
void SDL_DestroyWindow(SDL_Window *win);
int SDL_GetWindowSizeInPixels(SDL_Window *win, int *pw, int *ph);
int SDL_StartTextInput(SDL_Window *win);

SDL_Renderer *SDL_CreateRenderer(SDL_Window *win, const char *name);
void SDL_DestroyRenderer(SDL_Renderer *ren);
int SDL_SetRenderDrawBlendMode(SDL_Renderer *ren, int mode);
int SDL_SetRenderScale(SDL_Renderer *ren, float sx, float sy);
int SDL_SetRenderDrawColor(SDL_Renderer *ren, Uint8 r, Uint8 g, Uint8 b, Uint8 a);
int SDL_RenderClear(SDL_Renderer *ren);
int SDL_RenderFillRect(SDL_Renderer *ren, const SDL_FRect *rect);
int SDL_SetRenderClipRect(SDL_Renderer *ren, const SDL_Rect *rect);
int SDL_RenderGeometry(SDL_Renderer *ren, SDL_Texture *tex, const SDL_Vertex *verts,
                       int nverts, const int *indices, int nindices);
int SDL_RenderTexture(SDL_Renderer *ren, SDL_Texture *tex, const SDL_FRect *src, const SDL_FRect *dst);
int SDL_RenderPresent(SDL_Renderer *ren);
SDL_Surface *SDL_RenderReadPixels(SDL_Renderer *ren, const SDL_Rect *rect);
int SDL_ConvertPixels(int w, int h, int src_fmt, const void *src, int src_pitch,
                      int dst_fmt, void *dst, int dst_pitch);
void SDL_DestroySurface(SDL_Surface *s);

SDL_Texture *SDL_CreateTexture(SDL_Renderer *ren, int format, int access, int w, int h);
int SDL_UpdateTexture(SDL_Texture *tex, const SDL_Rect *rect, const void *pixels, int pitch);
int SDL_SetTextureColorMod(SDL_Texture *tex, Uint8 r, Uint8 g, Uint8 b);
int SDL_SetTextureAlphaMod(SDL_Texture *tex, Uint8 a);
int SDL_SetTextureBlendMode(SDL_Texture *tex, int mode);
int SDL_SetTextureScaleMode(SDL_Texture *tex, int mode);
void SDL_DestroyTexture(SDL_Texture *tex);

int SDL_PollEvent(SDL_Event *ev);
int SDL_PushEvent(SDL_Event *ev);
SDL_Keycode SDL_GetKeyFromScancode(SDL_Scancode sc, SDL_Keymod mod, int b);

Uint64 SDL_GetPerformanceCounter(void);
Uint64 SDL_GetPerformanceFrequency(void);

SDL_AudioStream *SDL_OpenAudioDeviceStream(unsigned int dev, const SDL_AudioSpec *spec, void *cb, void *ud);
int SDL_ResumeAudioStreamDevice(SDL_AudioStream *stream);
int SDL_PutAudioStreamData(SDL_AudioStream *stream, const void *buf, int len);
void SDL_DestroyAudioStream(SDL_AudioStream *stream);

/* Harness hooks: framebuffer access and input injection from the cp_* exports. */
const unsigned char *cp_sdl_fb(void);
int cp_sdl_w(void);
int cp_sdl_h(void);
void cp_sdl_pointer(int x, int y, int state);
void cp_sdl_key(int code, int mods, int down);
void cp_sdl_text(const char *s, int len);
int cp_sdl_take_sound(void);

#endif
