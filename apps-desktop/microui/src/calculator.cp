/* calculator.cp - microui calculator in modern C+.
 *
 * The visual layout mirrors the reference calculator mock:
 *   - dark window, "Calculator" title, right-aligned display
 *   - 4x5 keypad: C +/- % / | 7 8 9 * | 4 5 6 - | 1 2 3 + | < 0 . =
 *   - operator column in blue-grey, '=' in accent blue
 *   - footer: "Target: approximately 320 x 420 pixels."
 *
 * Demonstrates the C+ class surface:
 *   - public:/private: sections (accepted, lowered away)
 *   - default and parameterized constructors, defined out-of-line
 *   - out-of-line member definitions: void Calc::digit(char d) { ... }
 */
#include "cplus/cplus.h"
#include "stdlib/gfx_microui.hp"
#include "microui.h"
#include <stdlib.h>
#include <string.h>

#define CALC_MAX_DIGITS 12
#define CALC_WIN_W 320
#define CALC_WIN_H 420

class Calc {
public:
    Calc();
    Calc(double start);

    void press(const char *label);
    void draw(mu_Context *ctx);
    const char *value();

private:
    char display[64];
    char acc[64];
    char op[8];
    int  fresh;
    int  has_acc;

    void init(double value);
    void store(const char *text);
    void digit(char d);
    void dot();
    void apply();
    void setop(const char *o);
    void eq();
    void clr();
    void neg();
    void pct();
    void back();

    void theme(mu_Context *ctx);
    void key_color(mu_Context *ctx, int row, int col);
};

Calc::Calc() {
    this->init(0.0);
}

Calc::Calc(double start) {
    this->init(start);
}

void Calc::init(double value) {
    snprintf(this->display, sizeof this->display, "%.10g", value);
    this->acc[0] = 0;
    this->op[0] = 0;
    this->fresh = 1;
    this->has_acc = 0;
}

void Calc::store(const char *text) {
    strncpy(this->display, text, sizeof this->display - 1);
    this->display[sizeof this->display - 1] = 0;
}

void Calc::digit(char d) {
    if (this->fresh) {
        this->store("0");
        this->fresh = 0;
    }
    if (strlen(this->display) >= CALC_MAX_DIGITS)
        return;
    char buf[16];
    snprintf(buf, sizeof buf, "%s%c", this->display, d);
    this->store(buf);
}

void Calc::dot() {
    if (this->fresh) {
        this->store("0");
        this->fresh = 0;
    }
    if (strchr(this->display, '.'))
        return;
    char buf[16];
    snprintf(buf, sizeof buf, "%s.", this->display);
    this->store(buf);
}

void Calc::apply() {
    double a = this->has_acc ? atof(this->acc) : 0.0;
    double b = atof(this->display);
    double r = b;
    if      (!strcmp(this->op, "+")) r = a + b;
    else if (!strcmp(this->op, "-")) r = a - b;
    else if (!strcmp(this->op, "*")) r = a * b;
    else if (!strcmp(this->op, "/")) {
        if (b == 0.0) {
            this->store("Error");
            this->op[0] = 0;
            this->has_acc = 0;
            this->fresh = 1;
            return;
        }
        r = a / b;
    }
    char buf[32];
    snprintf(buf, sizeof buf, "%.10g", r);
    this->store(buf);
    this->has_acc = 0;
}

void Calc::setop(const char *o) {
    if (this->op[0] && !this->fresh)
        this->apply();
    strcpy(this->acc, this->display);
    strcpy(this->op, o);
    this->has_acc = 1;
    this->fresh = 1;
}

void Calc::eq() {
    if (this->op[0]) {
        this->apply();
        this->op[0] = 0;
        this->fresh = 1;
    }
}

void Calc::clr() {
    this->init(0.0);
}

void Calc::neg() {
    char buf[16];
    if (this->display[0] == '-') {
        memmove(this->display, this->display + 1, strlen(this->display));
    } else {
        snprintf(buf, sizeof buf, "-%s", this->display);
        this->store(buf);
    }
}

void Calc::pct() {
    char buf[32];
    snprintf(buf, sizeof buf, "%.10g", atof(this->display) / 100.0);
    this->store(buf);
    this->fresh = 1;
}

void Calc::back() {
    size_t n = strlen(this->display);
    if (n <= 1 || (n == 2 && this->display[0] == '-'))
        this->store("0");
    else
        this->display[n - 1] = 0;
}

void Calc::press(const char *label) {
    if      (!strcmp(label, "7")) this->digit('7');
    else if (!strcmp(label, "8")) this->digit('8');
    else if (!strcmp(label, "9")) this->digit('9');
    else if (!strcmp(label, "4")) this->digit('4');
    else if (!strcmp(label, "5")) this->digit('5');
    else if (!strcmp(label, "6")) this->digit('6');
    else if (!strcmp(label, "1")) this->digit('1');
    else if (!strcmp(label, "2")) this->digit('2');
    else if (!strcmp(label, "3")) this->digit('3');
    else if (!strcmp(label, "0")) this->digit('0');
    else if (!strcmp(label, ".")) this->dot();
    else if (!strcmp(label, "+")) this->setop("+");
    else if (!strcmp(label, "-")) this->setop("-");
    else if (!strcmp(label, "*")) this->setop("*");
    else if (!strcmp(label, "/")) this->setop("/");
    else if (!strcmp(label, "=")) this->eq();
    else if (!strcmp(label, "C")) this->clr();
    else if (!strcmp(label, "+/-")) this->neg();
    else if (!strcmp(label, "%")) this->pct();
    else if (!strcmp(label, "<")) this->back();
}

static mu_Color calc_rgb(int r, int g, int b) {
    mu_Color c;
    c.r = (unsigned char)r;
    c.g = (unsigned char)g;
    c.b = (unsigned char)b;
    c.a = 255;
    return c;
}

void Calc::theme(mu_Context *ctx) {
    mu_Style *s = ctx->style;
    s->padding = 12;
    s->spacing = 6;
    s->title_height = 30;
    s->scrollbar_size = 10;
    s->thumb_size = 8;

    s->colors[MU_COLOR_TEXT] = calc_rgb(245, 245, 247);
    s->colors[MU_COLOR_BORDER] = calc_rgb(28, 28, 30);
    s->colors[MU_COLOR_WINDOWBG] = calc_rgb(28, 28, 30);
    s->colors[MU_COLOR_TITLEBG] = calc_rgb(28, 28, 30);
    s->colors[MU_COLOR_TITLETEXT] = calc_rgb(255, 255, 255);
    s->colors[MU_COLOR_PANELBG] = calc_rgb(44, 44, 46);
    s->colors[MU_COLOR_BUTTON] = calc_rgb(58, 58, 60);
    s->colors[MU_COLOR_BUTTONHOVER] = calc_rgb(78, 78, 80);
    s->colors[MU_COLOR_BUTTONFOCUS] = calc_rgb(92, 92, 94);
    s->colors[MU_COLOR_BASE] = calc_rgb(58, 58, 60);
    s->colors[MU_COLOR_BASEHOVER] = calc_rgb(78, 78, 80);
    s->colors[MU_COLOR_BASEFOCUS] = calc_rgb(92, 92, 94);
    s->colors[MU_COLOR_SCROLLBASE] = calc_rgb(28, 28, 30);
    s->colors[MU_COLOR_SCROLLTHUMB] = calc_rgb(70, 70, 74);
}

void Calc::key_color(mu_Context *ctx, int row, int col) {
    mu_Color normal;
    mu_Color hover;
    if (row == 4 && col == 3) {          /* '=' */
        normal = calc_rgb(10, 132, 255);
        hover = calc_rgb(40, 152, 255);
    } else if (col == 3) {               /* operators */
        normal = calc_rgb(74, 90, 120);
        hover = calc_rgb(94, 110, 140);
    } else {
        normal = calc_rgb(58, 58, 60);
        hover = calc_rgb(78, 78, 80);
    }
    ctx->style->colors[MU_COLOR_BUTTON] = normal;
    ctx->style->colors[MU_COLOR_BUTTONHOVER] = hover;
    ctx->style->colors[MU_COLOR_BUTTONFOCUS] = hover;
}

void Calc::draw(mu_Context *ctx) {
    this->theme(ctx);

    /* Display panel. */
    mu_layout_row(ctx, 1, (int[]){ -1 }, 56);
    mu_Rect disp = mu_layout_next(ctx);
    mu_draw_rect(ctx, disp, calc_rgb(44, 44, 46));
    int tw = ctx->text_width(ctx->style->font, this->display, -1);
    mu_draw_text(ctx, ctx->style->font, this->display, -1,
                 mu_vec2(disp.x + disp.w - tw - 12, disp.y + 20),
                 calc_rgb(255, 255, 255));

    /* Keypad. */
    static const char *grid[5][4] = {
        {"C",   "+/-", "%",  "/"},
        {"7",   "8",   "9",  "*"},
        {"4",   "5",   "6",  "-"},
        {"1",   "2",   "3",  "+"},
        {"<",   "0",   ".",  "="},
    };
    int row, col;
    int key_w = (CALC_WIN_W - 2 * 12 - 3 * 6) / 4;
    for (row = 0; row < 5; row++) {
        mu_layout_row(ctx, 4, (int[]){ key_w, key_w, key_w, key_w }, 44);
        for (col = 0; col < 4; col++) {
            this->key_color(ctx, row, col);
            if (mu_button(ctx, grid[row][col]))
                this->press(grid[row][col]);
        }
    }

    /* Footer. */
    mu_layout_row(ctx, 1, (int[]){ -1 }, 18);
    mu_Rect foot = mu_layout_next(ctx);
    const char *hint = "Target: approximately 320 x 420 pixels.";
    int hw = ctx->text_width(ctx->style->font, hint, -1);
    mu_draw_text(ctx, ctx->style->font, hint, -1,
                 mu_vec2(foot.x + (foot.w - hw) / 2, foot.y + 4),
                 calc_rgb(142, 142, 147));
}

const char *Calc::value() {
    return this->display;
}

int main(void) {
    const int proof = getenv("UI_PROOF") != (char *)0;
    Calc calc = Calc();
    void *backend = mi_init();
    if (!backend)
        return 1;
    mi_window_size(backend, CALC_WIN_W, CALC_WIN_H);
    mu_Context *ctx = (mu_Context *)mi_context(backend);

    int frames = 0;
    int running = 1;
    while (running) {
        int quit = 0;
        mi_poll(backend, &quit);
        if (quit)
            running = 0;

        if (proof && frames == 1) {
            static const char *script[] = {"1", "2", "+", "3", "="};
            int s;
            for (s = 0; s < 5; s++)
                calc.press(script[s]);
        }

        mu_begin(ctx);
        if (mu_begin_window(ctx, "Calculator",
                            mu_rect(0, 0, CALC_WIN_W, CALC_WIN_H))) {
            calc.draw(ctx);
            mu_end_window(ctx);
        }
        mu_end(ctx);
        if (proof && frames == 3)
            mi_shot(backend, "screenshots/calculator.bmp");
        mi_present(backend);
        frames++;
        if (proof && frames >= 4)
            break;
    }

    mi_drop(backend);
    if (proof) {
        print("CALC_PROOF display=", calc.value());
        return strcmp(calc.value(), "15") == 0 ? 0 : 1;
    }
    return 0;
}
