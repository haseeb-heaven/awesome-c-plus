/* fc_window_sdl.c — minimal SDL3 window/event/present shim for fc_window
 * (src/window/fc_window.cp).  Keeps every SDL3 type out of the C+ side: the
 * C+ module sees an opaque handle, a flat event struct and key/mod enums.
 *
 * Link on macOS: brew install sdl3 (pkg-config --cflags --libs sdl3).
 */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    FC_WEV_NONE = 0,
    FC_WEV_QUIT = 1,
    FC_WEV_KEY = 2,
    FC_WEV_MOUSE_DOWN = 3,
    FC_WEV_WHEEL = 4,
    FC_WEV_RESIZE = 5,
    FC_WEV_MOUSE_MOVE = 6,
    FC_WEV_TEXT = 7
};

enum {
    FC_WK_UNKNOWN = 0,
    FC_WK_UP = 1,
    FC_WK_DOWN,
    FC_WK_LEFT,
    FC_WK_RIGHT,
    FC_WK_PAGEUP,
    FC_WK_PAGEDOWN,
    FC_WK_HOME,
    FC_WK_END,
    FC_WK_SPACE,
    FC_WK_ESCAPE,
    FC_WK_R,
    FC_WK_L,
    FC_WK_W,
    FC_WK_Q,
    FC_WK_BACKSPACE,
    FC_WK_TAB,
    FC_WK_ENTER,
    FC_WK_F5,
    FC_WK_F6
};

enum {
    FC_WMOD_SHIFT = 1,
    FC_WMOD_CTRL = 2,
    FC_WMOD_ALT = 4,
    FC_WMOD_GUI = 8
};

/* Must match the declaration in src/window/fc_window.cp byte for byte. */
typedef struct fc_win_sdl_event {
    int type;
    int key;
    int mods;
    int repeat;
    int button;
    float x;
    float y;
    int width;
    int height;
    char text[32];
} fc_win_sdl_event;

typedef struct fc_sdl_window {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    int tex_w;
    int tex_h;
    int has_pending;
    SDL_Event pending;
    SDL_Cursor *cursor_arrow;
    SDL_Cursor *cursor_hand;
    SDL_Cursor *cursor_ibeam;
    int cursor_kind;
} fc_sdl_window;

/* 0 when a display is available; nonzero otherwise.  An explicit
 * SDL_VIDEODRIVER (e.g. "dummy" for headless smoke runs) always counts. */
int fc_sdl_display_available(void) {
    const char *drv = getenv("SDL_VIDEODRIVER");
    if (drv != NULL && drv[0] != '\0')
        return 0;
#if defined(__APPLE__) || defined(_WIN32)
    return 0;
#else
    {
        const char *disp = getenv("DISPLAY");
        const char *way = getenv("WAYLAND_DISPLAY");
        if (disp != NULL && disp[0] != '\0')
            return 0;
        if (way != NULL && way[0] != '\0')
            return 0;
    }
    return -1;
#endif
}

static const char *fc_best_renderer_name(void) {
#if defined(__APPLE__)
    return "opengl";
#else
    return NULL;
#endif
}

void *fc_sdl_window_create(const char *title, int width, int height) {
    fc_sdl_window *w;
    if (width < 64)
        width = 64;
    if (height < 64)
        height = 64;
    if (!SDL_WasInit(SDL_INIT_VIDEO)) {
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            fprintf(stderr, "cplus-browser: SDL_Init failed: %s\n", SDL_GetError());
            return NULL;
        }
    }
    w = (fc_sdl_window *)calloc(1, sizeof(*w));
    if (w == NULL)
        return NULL;
    w->window = SDL_CreateWindow(title != NULL ? title : "cplus-browser",
                                 width, height, SDL_WINDOW_RESIZABLE);
    if (w->window == NULL) {
        fprintf(stderr, "cplus-browser: SDL_CreateWindow failed: %s\n", SDL_GetError());
        free(w);
        return NULL;
    }
    w->renderer = SDL_CreateRenderer(w->window, NULL);
    if (w->renderer == NULL) {
        const char *alt = fc_best_renderer_name();
        if (alt != NULL)
            w->renderer = SDL_CreateRenderer(w->window, alt);
    }
    if (w->renderer == NULL) {
        fprintf(stderr, "cplus-browser: SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(w->window);
        free(w);
        return NULL;
    }
    (void)SDL_SetRenderVSync(w->renderer, 1);
    return w;
}

void fc_sdl_window_destroy(void *handle) {
    fc_sdl_window *w = (fc_sdl_window *)handle;
    if (w == NULL)
        return;
    if (w->cursor_arrow != NULL)
        SDL_DestroyCursor(w->cursor_arrow);
    if (w->cursor_hand != NULL)
        SDL_DestroyCursor(w->cursor_hand);
    if (w->cursor_ibeam != NULL)
        SDL_DestroyCursor(w->cursor_ibeam);
    if (w->texture != NULL)
        SDL_DestroyTexture(w->texture);
    if (w->renderer != NULL)
        SDL_DestroyRenderer(w->renderer);
    if (w->window != NULL)
        SDL_DestroyWindow(w->window);
    free(w);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

int fc_sdl_window_size(void *handle, int *out_w, int *out_h) {
    fc_sdl_window *w = (fc_sdl_window *)handle;
    int ww = 0;
    int wh = 0;
    if (w == NULL || w->window == NULL)
        return -1;
    if (!SDL_GetWindowSize(w->window, &ww, &wh))
        return -1;
    if (out_w != NULL)
        *out_w = ww;
    if (out_h != NULL)
        *out_h = wh;
    return 0;
}

void fc_sdl_window_set_title(void *handle, const char *title) {
    fc_sdl_window *w = (fc_sdl_window *)handle;
    if (w == NULL || w->window == NULL || title == NULL)
        return;
    SDL_SetWindowTitle(w->window, title);
}

void fc_sdl_window_text_input(void *handle, int on) {
    fc_sdl_window *w = (fc_sdl_window *)handle;
    if (w == NULL || w->window == NULL)
        return;
    if (on)
        SDL_StartTextInput(w->window);
    else
        SDL_StopTextInput(w->window);
}

/* kind: 0 arrow, 1 hand (links/buttons), 2 ibeam (URL bar) */
void fc_sdl_window_set_cursor(void *handle, int kind) {
    fc_sdl_window *w = (fc_sdl_window *)handle;
    SDL_Cursor *cur;
    if (w == NULL || w->window == NULL)
        return;
    if (w->cursor_kind == kind)
        return;
    w->cursor_kind = kind;
    if (kind == 1) {
        if (w->cursor_hand == NULL)
            w->cursor_hand = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
        cur = w->cursor_hand;
    } else if (kind == 2) {
        if (w->cursor_ibeam == NULL)
            w->cursor_ibeam = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
        cur = w->cursor_ibeam;
    } else {
        if (w->cursor_arrow == NULL)
            w->cursor_arrow = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
        cur = w->cursor_arrow;
    }
    if (cur != NULL)
        SDL_SetCursor(cur);
}

int fc_sdl_window_present(void *handle, const unsigned char *rgba, int width, int height) {
    fc_sdl_window *w = (fc_sdl_window *)handle;
    if (w == NULL || w->renderer == NULL || rgba == NULL || width <= 0 || height <= 0)
        return -1;
    if (w->texture == NULL || w->tex_w != width || w->tex_h != height) {
        if (w->texture != NULL)
            SDL_DestroyTexture(w->texture);
        w->texture = SDL_CreateTexture(w->renderer, SDL_PIXELFORMAT_RGBA32,
                                       SDL_TEXTUREACCESS_STREAMING, width, height);
        if (w->texture == NULL)
            return -1;
        w->tex_w = width;
        w->tex_h = height;
    }
    if (!SDL_UpdateTexture(w->texture, NULL, rgba, width * 4))
        return -1;
    SDL_SetRenderDrawColor(w->renderer, 0, 0, 0, 255);
    SDL_RenderClear(w->renderer);
    SDL_RenderTexture(w->renderer, w->texture, NULL, NULL);
    SDL_RenderPresent(w->renderer);
    return 0;
}

int fc_sdl_window_pending(void *handle) {
    fc_sdl_window *w = (fc_sdl_window *)handle;
    return (w != NULL && w->has_pending) ? 1 : 0;
}

void fc_sdl_window_wait(void *handle, int timeout_ms) {
    fc_sdl_window *w = (fc_sdl_window *)handle;
    if (w == NULL || w->has_pending)
        return;
    if (SDL_WaitEventTimeout(&w->pending, timeout_ms))
        w->has_pending = 1;
}

static int fc_map_key(SDL_Keycode sym) {
    switch (sym) {
    case SDLK_UP: return FC_WK_UP;
    case SDLK_DOWN: return FC_WK_DOWN;
    case SDLK_LEFT: return FC_WK_LEFT;
    case SDLK_RIGHT: return FC_WK_RIGHT;
    case SDLK_PAGEUP: return FC_WK_PAGEUP;
    case SDLK_PAGEDOWN: return FC_WK_PAGEDOWN;
    case SDLK_HOME: return FC_WK_HOME;
    case SDLK_END: return FC_WK_END;
    case SDLK_SPACE: return FC_WK_SPACE;
    case SDLK_ESCAPE: return FC_WK_ESCAPE;
    case SDLK_R: return FC_WK_R;
    case SDLK_L: return FC_WK_L;
    case SDLK_W: return FC_WK_W;
    case SDLK_Q: return FC_WK_Q;
    case SDLK_BACKSPACE: return FC_WK_BACKSPACE;
    case SDLK_TAB: return FC_WK_TAB;
    case SDLK_RETURN: return FC_WK_ENTER;
    case SDLK_F5: return FC_WK_F5;
    case SDLK_F6: return FC_WK_F6;
    default: return FC_WK_UNKNOWN;
    }
}

static int fc_map_mods(SDL_Keymod mod) {
    int m = 0;
    if (mod & SDL_KMOD_SHIFT) m |= FC_WMOD_SHIFT;
    if (mod & SDL_KMOD_CTRL) m |= FC_WMOD_CTRL;
    if (mod & SDL_KMOD_ALT) m |= FC_WMOD_ALT;
    if (mod & SDL_KMOD_GUI) m |= FC_WMOD_GUI;
    return m;
}

int fc_sdl_window_poll(void *handle, fc_win_sdl_event *out) {
    fc_sdl_window *w = (fc_sdl_window *)handle;
    SDL_Event ev;
    if (w == NULL || out == NULL)
        return 0;
    for (;;) {
        if (w->has_pending) {
            ev = w->pending;
            w->has_pending = 0;
        } else if (!SDL_PollEvent(&ev)) {
            memset(out, 0, sizeof(*out));
            out->type = FC_WEV_NONE;
            return 0;
        }
        memset(out, 0, sizeof(*out));
        switch (ev.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            out->type = FC_WEV_QUIT;
            return 1;
        case SDL_EVENT_KEY_DOWN:
            out->type = FC_WEV_KEY;
            out->key = fc_map_key(ev.key.key);
            out->mods = fc_map_mods(ev.key.mod);
            out->repeat = ev.key.repeat ? 1 : 0;
            return 1;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (ev.button.button != SDL_BUTTON_LEFT)
                break;
            out->type = FC_WEV_MOUSE_DOWN;
            out->button = (int)ev.button.button;
            {
                float bx = ev.button.x;
                float by = ev.button.y;
                out->x = bx;
                out->y = by;
            }
            return 1;
        case SDL_EVENT_MOUSE_WHEEL:
            out->type = FC_WEV_WHEEL;
            {
                float wx = ev.wheel.x;
                float wy = ev.wheel.y;
                out->x = wx;
                out->y = wy;
            }
            return 1;
        case SDL_EVENT_MOUSE_MOTION:
            out->type = FC_WEV_MOUSE_MOVE;
            {
                float mx = ev.motion.x;
                float my = ev.motion.y;
                out->x = mx;
                out->y = my;
            }
            return 1;
        case SDL_EVENT_TEXT_INPUT: {
            size_t n;
            out->type = FC_WEV_TEXT;
            n = ev.text.text != NULL ? strlen(ev.text.text) : 0;
            if (n > sizeof(out->text) - 1)
                n = sizeof(out->text) - 1;
            if (n > 0)
                memcpy(out->text, ev.text.text, n);
            out->text[n] = '\0';
            return 1;
        }
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            out->type = FC_WEV_RESIZE;
            out->width = (int)ev.window.data1;
            out->height = (int)ev.window.data2;
            return 1;
        default:
            break;
        }
    }
}
