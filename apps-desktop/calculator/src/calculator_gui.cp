/* C+ GUI app: a real Nuklear calculator.
 *
 * Demonstrates the first-party GUI + SFX libraries:
 *   stdlib/gui.hp    - Nuklear immediate-mode GUI (vendored third_party/nuklear)
 *   stdlib/input.hp  - SDL3 mouse/keyboard state
 *   calculator_engine.hp - the same parser as the CLI/TUI front ends
 *
 * Click the Nuklear buttons or type an expression.  Enter evaluates,
 * Backspace deletes, Escape (or the window close button) exits.
 *
 * Build & run (from repo root):
 *   sh examples/apps/build.sh calculator_gui
 *   ./examples/apps/out/calculator_gui
 *
 * Deterministic screenshot mode (no display required):
 *   GUI_PROOF=1 SDL_VIDEODRIVER=dummy ./examples/apps/out/calculator_gui
 */
#include <stdio.h>
#include <string.h>
#include "stdlib/gui.hp"
#include "stdlib/gfx_sdl3.hp"
#include "gui_common.hp"
#include "calculator_engine.hp"

#define WIN_W 320
#define WIN_H 420

static const char *button_labels[20] = {
    "C", "+/-", "%", "/",
    "7", "8", "9", "*",
    "4", "5", "6", "-",
    "1", "2", "3", "+",
    "<", "0", ".", "=",
};

static int is_expression_char(char c) {
    return (c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-' ||
           c == '*' || c == '/' || c == '(' || c == ')';
}

static void expression_append(char *expr, int *len, char c) {
    if (*len >= 120)
        return;
    expr[*len] = c;
    *len = *len + 1;
    expr[*len] = '\0';
}

static void expression_backspace(char *expr, int *len) {
    if (*len <= 0)
        return;
    *len = *len - 1;
    expr[*len] = '\0';
}

static int evaluate_expression(const char *expr, double *out) {
    Calculator calc = Calculator();
    return calc.evaluate(expr, out);
}

static void expression_toggle_sign(char *expr, int *len) {
    if (*len <= 0 || *len >= 120)
        return;
    if (expr[0] == '-') {
        memmove(expr, expr + 1, (size_t)(*len));
        *len = *len - 1;
    } else {
        memmove(expr + 1, expr, (size_t)(*len + 1));
        expr[0] = '-';
        *len = *len + 1;
    }
}

int main(void) {
    const int proof = gui_proof_mode();
    error err = error();
    char expr[128] = "";
    char result_text[64] = "0";
    int expr_len = 0;
    int frames = 0;
    int running = 1;
    int have_result = 0;
    int failed = 0;
    double result = 0.0;


    if (!SDL_Init(SDL_INIT_VIDEO)) {
        print("CALCULATOR_GUI no-sdl");
        return 1;
    }
    SDL_Window *window =
        SDL_CreateWindow("C+ Nuklear Calculator", WIN_W, WIN_H, 0);
    if (window == (SDL_Window *)0) {
        print("CALCULATOR_GUI no-window");
        SDL_Quit();
        return 1;
    }
    SDL_Renderer *renderer = SDL_CreateRenderer(window, (const char *)0);
    if (renderer == (SDL_Renderer *)0) {
        print("CALCULATOR_GUI no-renderer");
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    {
        int ww = 0, wh = 0, pw = 0, ph = 0;
        SDL_GetWindowSize(window, &ww, &wh);
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        if (ww > 0 && wh > 0 && pw > 0 && ph > 0)
            SDL_SetRenderScale(renderer, (float)pw / (float)ww,
                               (float)ph / (float)wh);
    }
    gui ui = gui(window, renderer, &err);
    if (!ui.valid()) {
        print("CALCULATOR_GUI no-gui");
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_StartTextInput(window);
    ui.style_window_color(28, 28, 30);
    ui.style_window_padding(12, 10);
    ui.style_window_spacing(6, 6);
    ui.style_button_rounding(6);
    ui.style_button_text_color(245, 245, 247);
    ui.style_text_color(245, 245, 247);
    ui.style_button_padding(6, 6);

    if (proof) {
        const char *seed = "2+3*4";
        int i;
        for (i = 0; seed[i] != '\0'; i++)
            expression_append(expr, &expr_len, seed[i]);
        have_result = evaluate_expression(expr, &result);
        failed = !have_result;
        if (have_result)
            snprintf(result_text, sizeof(result_text), "%.6g", result);
        else
            snprintf(result_text, sizeof(result_text), "error");
    }

    while (running) {
        SDL_Event ev;
        float mx = 0.0f;
        float my = 0.0f;
        unsigned int mask;
        int i;

        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = 0;
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                SDL_Scancode key = ev.key.scancode;
                if (key == SDL_SCANCODE_ESCAPE) {
                    running = 0;
                } else if (key == SDL_SCANCODE_RETURN ||
                           key == SDL_SCANCODE_KP_ENTER) {
                    have_result = evaluate_expression(expr, &result);
                    failed = !have_result;
                    if (have_result) {
                        snprintf(result_text, sizeof(result_text), "%.6g",
                                 result);
                    } else {
                        snprintf(result_text, sizeof(result_text), "error");
                    }
                } else if (key == SDL_SCANCODE_BACKSPACE) {
                    expression_backspace(expr, &expr_len);
                }
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                char c = ev.text.text != (char *)0 ? ev.text.text[0] : '\0';
                if (is_expression_char(c))
                    expression_append(expr, &expr_len, c);
            }
        }

        mask = mouse_state(&mx, &my);
        ui.input_begin();
        ui.input_motion((int)mx, (int)my);
        ui.input_button(mouse_button_left(mask) ? 1 : 0);
        ui.input_end();

        if (ui.window_begin("Calculator", 0, 0, WIN_W, WIN_H,
                            NK_WINDOW_NO_SCROLLBAR)) {
            ui.layout_row_dynamic(28, 1);
            ui.style_text_color(142, 142, 147);
            ui.label_right(expr_len > 0 ? expr : "0");
            ui.layout_row_dynamic(38, 1);
            ui.style_text_color(failed ? 250 : 255, failed ? 110 : 255,
                                failed ? 100 : 255);
            ui.label_right(result_text);
            ui.layout_row_dynamic(8, 1);
            ui.label("");

            for (i = 0; i < 20; i++) {
                if (i % 4 == 0)
                    ui.layout_row_dynamic(44, 4);
                if (i % 4 == 3) {
                    if (i == 19)
                        ui.style_button_color(10, 132, 255, 40, 152, 255, 0,
                                              110, 220);
                    else
                        ui.style_button_color(74, 90, 120, 94, 110, 140, 60,
                                              76, 100);
                } else {
                    ui.style_button_color(58, 58, 60, 78, 78, 80, 48, 48, 50);
                }
                if (ui.button(button_labels[i])) {
                    if (!strcmp(button_labels[i], "C")) {
                        expr[0] = '\0';
                        expr_len = 0;
                        have_result = 0;
                        failed = 0;
                        snprintf(result_text, sizeof(result_text), "0");
                    } else if (!strcmp(button_labels[i], "<")) {
                        expression_backspace(expr, &expr_len);
                    } else if (!strcmp(button_labels[i], "=")) {
                        have_result = evaluate_expression(expr, &result);
                        failed = !have_result;
                        if (have_result) {
                            snprintf(result_text, sizeof(result_text), "%.6g",
                                     result);
                            } else {
                            snprintf(result_text, sizeof(result_text), "error");
                            }
                    } else if (!strcmp(button_labels[i], "+/-")) {
                        expression_toggle_sign(expr, &expr_len);
                    } else if (!strcmp(button_labels[i], "%")) {
                        expression_append(expr, &expr_len, '/');
                        expression_append(expr, &expr_len, '1');
                        expression_append(expr, &expr_len, '0');
                        expression_append(expr, &expr_len, '0');
                    } else {
                        expression_append(expr, &expr_len, button_labels[i][0]);
                    }
                }
            }
            ui.window_end();
        }
        ui.render(1);
        frames++;
        if (proof && frames >= 6) {
            cplus_gfx_window capture = {window, renderer};
            cplus_gfx_screenshot(&capture, "examples/apps/out/calculator_gui.bmp");
            break;
        }
        SDL_Delay(16);
    }

    print("CALCULATOR_GUI frames=", frames, " expr=", expr,
          " result=", result_text);
    SDL_StopTextInput(window);
    ui.drop();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return frames > 0 ? 0 : 1;
}
