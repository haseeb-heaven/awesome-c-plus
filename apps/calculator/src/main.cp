/*
 * calculator — Modern C+ port of awesome-goose src/gui/calculator (Goose).
 *
 * Responsive grid calculator with a HiDPI canvas: colour-coded buttons
 * (slate digits, amber operators, emerald =, crimson clear), full keyboard and
 * mouse input, chained arithmetic, % conversion, +/- sign toggle, backspace and
 * division-by-zero error recovery (C / CE).
 *
 *   calculator                        open the SDL3 window
 *   calculator --selftest             headless arithmetic/state checks
 *   calculator --demo                 start with 128 * 4 = 512 shown
 *   calculator --frames N             render N frames then exit
 *   calculator --shot FILE            save a PNG of the final frame
 *   calculator --script FILE          drive real input events from a script
 *   calculator --bench N              time N rendered frames (JSON row)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../../common/cui.hp"

typedef struct {
    double stored;
    double current;
    int pending_op; /* 0 none, 1 +, 2 -, 3 *, 4 / */
    int fresh_input;
    int has_decimal;
    double decimal_scale;
    int neg;
    int has_error;
    char digits[64];
    char expr[128];
} CalcState;

static void fmt_num(double v, char *out, int out_sz) {
    if (v == 0.0) {
        snprintf(out, (size_t)out_sz, "0");
        return;
    }
    if (v == 0.0)
        v = 0.0;
    if (fabs(v) < 1e12 && v == trunc(v)) {
        snprintf(out, (size_t)out_sz, "%.0f", v);
        return;
    }
    snprintf(out, (size_t)out_sz, "%.12g", v);
}

static const char *op_symbol(int op) {
    if (op == 1) return "+";
    if (op == 2) return "-";
    if (op == 3) return "*";
    if (op == 4) return "/";
    return "";
}

static void calc_reset(CalcState *s) {
    s->stored = 0.0;
    s->current = 0.0;
    s->pending_op = 0;
    s->fresh_input = 1;
    s->has_decimal = 0;
    s->decimal_scale = 0.1;
    s->neg = 0;
    s->has_error = 0;
    snprintf(s->digits, sizeof(s->digits), "0");
    s->expr[0] = 0;
}

static void calc_clear(CalcState *s) {
    calc_reset(s);
}

static void calc_ce(CalcState *s) {
    if (s->has_error) {
        s->stored = 0.0;
        s->pending_op = 0;
        s->has_error = 0;
        s->expr[0] = 0;
    }
    s->current = 0.0;
    s->fresh_input = 1;
    s->has_decimal = 0;
    s->decimal_scale = 0.1;
    s->neg = 0;
    snprintf(s->digits, sizeof(s->digits), "0");
}

static void calc_set_result(CalcState *s, double res) {
    if (res == 0.0)
        res = 0.0;
    s->stored = res;
    s->current = res;
    char buf[64];
    if (res < 0.0) {
        s->neg = 1;
        fmt_num(-res, buf, sizeof(buf));
    } else {
        s->neg = 0;
        fmt_num(res, buf, sizeof(buf));
    }
    snprintf(s->digits, sizeof(s->digits), "%s", buf);
}

static void calc_digit(CalcState *s, double digit_val, const char *digit_ch) {
    if (s->has_error) {
        s->stored = 0.0;
        s->pending_op = 0;
        s->has_error = 0;
        s->fresh_input = 1;
        s->expr[0] = 0;
    }
    if (s->fresh_input) {
        if (s->pending_op == 0)
            s->expr[0] = 0;
        s->current = digit_val;
        s->neg = 0;
        s->has_decimal = 0;
        s->decimal_scale = 0.1;
        snprintf(s->digits, sizeof(s->digits), "%s", digit_ch);
        if (digit_val != 0.0)
            s->fresh_input = 0;
    } else {
        if (strlen(s->digits) >= 18)
            return;
        if (s->has_decimal) {
            if (s->neg)
                s->current = s->current - digit_val * s->decimal_scale;
            else
                s->current = s->current + digit_val * s->decimal_scale;
            s->decimal_scale = s->decimal_scale * 0.1;
        } else {
            if (s->neg)
                s->current = s->current * 10.0 - digit_val;
            else
                s->current = s->current * 10.0 + digit_val;
        }
        size_t dl = strlen(s->digits);
        if (dl + 2 < sizeof(s->digits)) {
            s->digits[dl] = digit_ch[0];
            s->digits[dl + 1] = 0;
        }
    }
}

static void calc_dot(CalcState *s) {
    if (s->has_error) {
        s->stored = 0.0;
        s->pending_op = 0;
        s->has_error = 0;
        s->fresh_input = 1;
        s->expr[0] = 0;
    }
    if (s->fresh_input) {
        if (s->pending_op == 0)
            s->expr[0] = 0;
        s->current = 0.0;
        s->neg = 0;
        snprintf(s->digits, sizeof(s->digits), "0.");
        s->has_decimal = 1;
        s->decimal_scale = 0.1;
        s->fresh_input = 0;
    } else if (!s->has_decimal) {
        size_t dl = strlen(s->digits);
        if (dl + 2 < sizeof(s->digits)) {
            s->digits[dl] = '.';
            s->digits[dl + 1] = 0;
        }
        s->has_decimal = 1;
        s->decimal_scale = 0.1;
    }
}

static void calc_backspace(CalcState *s) {
    if (s->has_error) {
        calc_clear(s);
        return;
    }
    if (s->fresh_input)
        return;
    size_t dl = strlen(s->digits);
    if (dl <= 1) {
        s->current = 0.0;
        s->neg = 0;
        s->has_decimal = 0;
        s->decimal_scale = 0.1;
        s->fresh_input = 1;
        snprintf(s->digits, sizeof(s->digits), "0");
        return;
    }
    s->digits[dl - 1] = 0;
    if (strcmp(s->digits, "-") == 0)
        snprintf(s->digits, sizeof(s->digits), "0");
    char tmp[80];
    if (s->neg)
        snprintf(tmp, sizeof(tmp), "-%s", s->digits);
    else
        snprintf(tmp, sizeof(tmp), "%s", s->digits);
    s->current = atof(tmp);
    const char *dot = strchr(s->digits, '.');
    if (dot != NULL) {
        s->has_decimal = 1;
        int dec_digits = (int)strlen(dot + 1);
        s->decimal_scale = 0.1;
        for (int i = 0; i < dec_digits; i++)
            s->decimal_scale *= 0.1;
    } else {
        s->has_decimal = 0;
        s->decimal_scale = 0.1;
    }
    if (strcmp(s->digits, "0") == 0 && !s->has_decimal) {
        s->neg = 0;
        s->fresh_input = 1;
    }
}

static void calc_sign(CalcState *s) {
    if (!s->has_error && s->current != 0.0) {
        s->current = -s->current;
        s->neg = !s->neg;
    }
}

static void calc_percent(CalcState *s) {
    if (s->has_error)
        return;
    s->current = s->current / 100.0;
    char buf[64];
    if (s->current == 0.0) {
        s->current = 0.0;
        s->neg = 0;
        snprintf(s->digits, sizeof(s->digits), "0");
    } else if (s->current < 0.0) {
        s->neg = 1;
        fmt_num(-s->current, buf, sizeof(buf));
        snprintf(s->digits, sizeof(s->digits), "%s", buf);
    } else {
        s->neg = 0;
        fmt_num(s->current, buf, sizeof(buf));
        snprintf(s->digits, sizeof(s->digits), "%s", buf);
    }
    s->fresh_input = 1;
    s->has_decimal = 0;
    s->decimal_scale = 0.1;
}

static double apply_op(int op, double a, double b, int *err) {
    *err = 0;
    if (op == 1) return a + b;
    if (op == 2) return a - b;
    if (op == 3) return a * b;
    if (op == 4) {
        if (b == 0.0) {
            *err = 1;
            return 0.0;
        }
        return a / b;
    }
    return a;
}

static void calc_op(CalcState *s, int op) {
    if (s->has_error || op == 0)
        return;
    if (s->pending_op != 0 && !s->fresh_input) {
        int err = 0;
        double result = apply_op(s->pending_op, s->stored, s->current, &err);
        if (err) {
            s->has_error = 1;
            s->pending_op = 0;
            char sb[64];
            fmt_num(s->stored, sb, sizeof(sb));
            snprintf(s->expr, sizeof(s->expr), "%s / 0", sb);
            return;
        }
        calc_set_result(s, result);
    } else if (s->pending_op == 0) {
        s->stored = s->current;
    }
    s->pending_op = op;
    s->fresh_input = 1;
    s->has_decimal = 0;
    s->decimal_scale = 0.1;
    char sb[64];
    fmt_num(s->stored, sb, sizeof(sb));
    snprintf(s->expr, sizeof(s->expr), "%s %s", sb, op_symbol(op));
}

static void calc_eq(CalcState *s) {
    if (s->has_error || s->pending_op == 0)
        return;
    char sb[64], cb[64];
    fmt_num(s->stored, sb, sizeof(sb));
    fmt_num(s->current, cb, sizeof(cb));
    snprintf(s->expr, sizeof(s->expr), "%s %s %s =", sb, op_symbol(s->pending_op), cb);
    int err = 0;
    double result = apply_op(s->pending_op, s->stored, s->current, &err);
    if (err) {
        s->has_error = 1;
    } else {
        calc_set_result(s, result);
    }
    s->pending_op = 0;
    s->fresh_input = 1;
    s->has_decimal = 0;
    s->decimal_scale = 0.1;
}

static void calc_display(const CalcState *s, char *out, int out_sz) {
    if (s->has_error) {
        snprintf(out, (size_t)out_sz, "Error");
        return;
    }
    if (s->neg)
        snprintf(out, (size_t)out_sz, "-%s", s->digits);
    else
        snprintf(out, (size_t)out_sz, "%s", s->digits);
}

/* ---------------- selftest ---------------- */

static int g_pass = 0, g_fail = 0;

static void check(int ok, const char *name) {
    if (ok) {
        g_pass++;
        printf("PASS %s\n", name);
    } else {
        g_fail++;
        printf("FAIL %s\n", name);
    }
}

static int run_selftest(void) {
    CalcState c;
    calc_reset(&c);
    char disp[64];

    calc_digit(&c, 1.0, "1");
    calc_digit(&c, 2.0, "2");
    calc_digit(&c, 8.0, "8");
    calc_op(&c, 3);
    calc_digit(&c, 4.0, "4");
    calc_eq(&c);
    calc_display(&c, disp, sizeof(disp));
    check(c.current == 512.0 && !c.has_error, "128 * 4 = 512");
    check(strcmp(disp, "512") == 0, "display shows 512");
    check(strcmp(c.expr, "128 * 4 =") == 0, "expression label 128 * 4 =");

    calc_sign(&c);
    check(c.current == -512.0 && strcmp(disp, "512") == 0, "sign toggle state");
    calc_display(&c, disp, sizeof(disp));
    check(strcmp(disp, "-512") == 0, "negative display");
    calc_op(&c, 1);
    calc_digit(&c, 1.0, "1");
    calc_digit(&c, 2.0, "2");
    calc_eq(&c);
    calc_display(&c, disp, sizeof(disp));
    check(c.current == -500.0 && strcmp(disp, "-500") == 0, "-512 + 12 = -500");

    calc_clear(&c);
    calc_digit(&c, 2.0, "2");
    calc_digit(&c, 5.0, "5");
    calc_dot(&c);
    calc_digit(&c, 5.0, "5");
    calc_backspace(&c);
    calc_digit(&c, 5.0, "5");
    calc_percent(&c);
    check(fabs(c.current - 0.255) < 1e-9, "25.5 % = 0.255");

    calc_clear(&c);
    calc_digit(&c, 9.0, "9");
    calc_op(&c, 4);
    calc_digit(&c, 0.0, "0");
    calc_eq(&c);
    calc_display(&c, disp, sizeof(disp));
    check(c.has_error && strcmp(disp, "Error") == 0, "divide by zero shows Error");
    check(strcmp(c.expr, "9 / 0 =") == 0, "divide by zero expression");
    calc_ce(&c);
    calc_display(&c, disp, sizeof(disp));
    check(!c.has_error && c.current == 0.0 && strcmp(disp, "0") == 0, "CE clears error");

    /* chained arithmetic: 2 + 3 * 4 evaluated left-to-right = 20 */
    calc_clear(&c);
    calc_digit(&c, 2.0, "2");
    calc_op(&c, 1);
    calc_digit(&c, 3.0, "3");
    calc_digit(&c, 0.0, "0"); /* 30 */
    calc_op(&c, 2);
    calc_digit(&c, 5.0, "5");
    calc_eq(&c);
    check(c.current == 27.0, "chained 2 + 30 - 5 = 27");
    /* decimals: 1.5 + 2.25 = 3.75 */
    calc_clear(&c);
    calc_digit(&c, 1.0, "1");
    calc_dot(&c);
    calc_digit(&c, 5.0, "5");
    calc_op(&c, 1);
    calc_digit(&c, 2.0, "2");
    calc_dot(&c);
    calc_digit(&c, 2.0, "2");
    calc_digit(&c, 5.0, "5");
    calc_eq(&c);
    check(fabs(c.current - 3.75) < 1e-9, "1.5 + 2.25 = 3.75");

    printf("SELFTEST %s (%d checks, %d passed, %d failed)\n",
           g_fail == 0 ? "PASSED" : "FAILED", g_pass + g_fail, g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

/* ---------------- UI ---------------- */

typedef struct {
    CalcState calc;
    int demo;
} CalcApp;

static void calc_cmd(void *ctx, char **tok, int nt) {
    CalcApp *app = (CalcApp *)ctx;
    if (nt >= 1 && strcmp(tok[0], "state") == 0) {
        char disp[64];
        calc_display(&app->calc, disp, sizeof(disp));
        printf("STATE {\"display\":\"%s\",\"expr\":\"%s\",\"current\":%.12g,\"error\":%s}\n",
               disp, app->calc.expr, app->calc.current, app->calc.has_error ? "true" : "false");
        fflush(stdout);
    }
}

static void handle_key_cp(CalcApp *app, unsigned int cp) {
    if (cp >= '0' && cp <= '9') {
        char ds[2];
        ds[0] = (char)cp;
        ds[1] = 0;
        calc_digit(&app->calc, (double)(cp - '0'), ds);
    } else if (cp == '.') {
        calc_dot(&app->calc);
    } else if (cp == '+') {
        calc_op(&app->calc, 1);
    } else if (cp == '-') {
        calc_op(&app->calc, 2);
    } else if (cp == '*') {
        calc_op(&app->calc, 3);
    } else if (cp == '/') {
        calc_op(&app->calc, 4);
    } else if (cp == '=') {
        calc_eq(&app->calc);
    } else if (cp == '%') {
        calc_percent(&app->calc);
    } else if (cp == 'c' || cp == 'C') {
        calc_clear(&app->calc);
    } else if (cp == 'x' || cp == 'X') {
        calc_op(&app->calc, 3);
    } else if (cp == '?') {
        calc_percent(&app->calc);
    }
}

static int ui_run(CalcApp *app, Cui *c) {
    CuColor white = cui_rgb(248, 250, 252);
    CuColor muted = cui_rgb(220, 226, 236);
    CuiBtn num_btn = cui_btn_make(cui_rgb(42, 48, 62), cui_rgb(58, 66, 86), cui_rgb(32, 37, 48), white, cui_rgb(255, 255, 255));
    CuiBtn util_btn = cui_btn_make(cui_rgb(64, 74, 94), cui_rgb(82, 94, 118), cui_rgb(50, 58, 74), muted, cui_rgb(255, 255, 255));
    CuiBtn clr_btn = cui_btn_make(cui_rgb(150, 46, 56), cui_rgb(185, 58, 70), cui_rgb(120, 36, 44), white, cui_rgb(255, 255, 255));
    CuiBtn op_btn = cui_btn_make(cui_rgb(217, 119, 6), cui_rgb(245, 158, 11), cui_rgb(180, 83, 9), white, cui_rgb(255, 255, 255));
    CuiBtn eq_btn = cui_btn_make(cui_rgb(16, 150, 104), cui_rgb(22, 185, 128), cui_rgb(12, 120, 84), white, cui_rgb(255, 255, 255));

    cui_clear(c, cui_rgb(20, 23, 30));

    double pad = 14.0;
    double gap = 8.0;
    double win_w = (double)c->lw;
    double win_h = (double)c->lh;
    double inner_w = win_w - pad * 2.0;
    double inner_h = win_h - pad * 2.0;

    /* Display card */
    double card_h = inner_h * 0.24;
    if (card_h < 92.0) card_h = 92.0;
    cui_rrect(c, pad, pad, inner_w, card_h, 10.0, cui_rgb(13, 16, 22), 255);
    cui_rframe(c, pad, pad, inner_w, card_h, 10.0, 1.0, cui_rgb(46, 54, 72), 255);

    char disp[64];
    calc_display(&app->calc, disp, sizeof(disp));
    int expr_px = (int)(card_h * 0.20);
    if (expr_px < 12) expr_px = 12;
    if (expr_px > 20) expr_px = 20;
    int disp_px = (int)(card_h * 0.44);
    if (disp_px < 24) disp_px = 24;
    if (disp_px > 52) disp_px = 52;
    cui_text_r(c, (int)(pad + inner_w - 12.0), (int)(pad + card_h * 0.14), expr_px, app->calc.expr,
               cui_rgb(148, 163, 184));
    cui_text_r(c, (int)(pad + inner_w - 12.0), (int)(pad + card_h * 0.42), disp_px, disp,
               app->calc.has_error ? cui_rgb(248, 113, 113) : white);

    /* Button grid */
    double grid_y = pad + card_h + gap;
    double grid_h = inner_h - card_h - gap;
    double bw = (inner_w - gap * 3.0) / 4.0;
    double bh = (grid_h - gap * 4.0) / 5.0;
    int btn_px = (int)(bh * 0.36);
    if (btn_px < 16) btn_px = 16;
    if (btn_px > 30) btn_px = 30;

    int digit_val = -1;
    char digit_str[2] = "0";
    int op_pressed = 0;
    int eq_pressed = 0, clear_pressed = 0, ce_pressed = 0, dot_pressed = 0, sign_pressed = 0, percent_pressed = 0;

#define BTN_X(col) (pad + (double)(col) * (bw + gap))
#define BTN_Y(row) (grid_y + (double)(row) * (bh + gap))

    if (cui_button(c, BTN_X(0), BTN_Y(0), bw, bh, "C", btn_px, &clr_btn)) clear_pressed = 1;
    if (cui_button(c, BTN_X(1), BTN_Y(0), bw, bh, "+/-", btn_px, &util_btn)) sign_pressed = 1;
    if (cui_button(c, BTN_X(2), BTN_Y(0), bw, bh, "%", btn_px, &util_btn)) percent_pressed = 1;
    if (cui_button(c, BTN_X(3), BTN_Y(0), bw, bh, "/", btn_px, &op_btn)) op_pressed = 4;

    const char *digits_row1[3] = {"7", "8", "9"};
    for (int i = 0; i < 3; i++) {
        if (cui_button(c, BTN_X(i), BTN_Y(1), bw, bh, digits_row1[i], btn_px, &num_btn)) {
            digit_val = 7 + i;
            digit_str[0] = digits_row1[i][0];
        }
    }
    if (cui_button(c, BTN_X(3), BTN_Y(1), bw, bh, "*", btn_px, &op_btn)) op_pressed = 3;

    const char *digits_row2[3] = {"4", "5", "6"};
    for (int i = 0; i < 3; i++) {
        if (cui_button(c, BTN_X(i), BTN_Y(2), bw, bh, digits_row2[i], btn_px, &num_btn)) {
            digit_val = 4 + i;
            digit_str[0] = digits_row2[i][0];
        }
    }
    if (cui_button(c, BTN_X(3), BTN_Y(2), bw, bh, "-", btn_px, &op_btn)) op_pressed = 2;

    const char *digits_row3[3] = {"1", "2", "3"};
    for (int i = 0; i < 3; i++) {
        if (cui_button(c, BTN_X(i), BTN_Y(3), bw, bh, digits_row3[i], btn_px, &num_btn)) {
            digit_val = 1 + i;
            digit_str[0] = digits_row3[i][0];
        }
    }
    if (cui_button(c, BTN_X(3), BTN_Y(3), bw, bh, "+", btn_px, &op_btn)) op_pressed = 1;

    if (cui_button(c, BTN_X(0), BTN_Y(4), bw, bh, "0", btn_px, &num_btn)) {
        digit_val = 0;
        digit_str[0] = '0';
    }
    if (cui_button(c, BTN_X(1), BTN_Y(4), bw, bh, ".", btn_px, &num_btn)) dot_pressed = 1;
    if (cui_button(c, BTN_X(2), BTN_Y(4), bw, bh, "CE", btn_px, &clr_btn)) ce_pressed = 1;
    if (cui_button(c, BTN_X(3), BTN_Y(4), bw, bh, "=", btn_px, &eq_btn)) eq_pressed = 1;

#undef BTN_X
#undef BTN_Y

    if (clear_pressed) calc_clear(&app->calc);
    if (ce_pressed) calc_ce(&app->calc);
    if (digit_val >= 0) calc_digit(&app->calc, (double)digit_val, digit_str);
    if (dot_pressed) calc_dot(&app->calc);
    if (sign_pressed) calc_sign(&app->calc);
    if (percent_pressed) calc_percent(&app->calc);
    if (op_pressed != 0) calc_op(&app->calc, op_pressed);
    if (eq_pressed) calc_eq(&app->calc);

    /* keyboard */
    if (cui_key_pressed(c, SDLK_ESCAPE))
        c->quit = 1;
    if (cui_key_pressed(c, SDLK_RETURN) || cui_key_pressed(c, SDLK_KP_ENTER))
        calc_eq(&app->calc);
    if (cui_key_pressed(c, SDLK_BACKSPACE))
        calc_backspace(&app->calc);
    for (int i = 0; i < c->text_len; i++)
        handle_key_cp(app, (unsigned char)c->text[i]);

    return 0;
}

int main(int argc, char **argv) {
    CalcApp app;
    calc_reset(&app.calc);
    app.demo = 0;

    int selftest = 0;
    CPLUS_NULLABLE const char *shot = nullptr;
    CPLUS_NULLABLE const char *script = nullptr;
    int frames = -1;
    int bench = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0 || strcmp(argv[i], "--test") == 0) {
            selftest = 1;
        } else if (strcmp(argv[i], "--demo") == 0) {
            app.demo = 1;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if ((strcmp(argv[i], "--shot") == 0 || strcmp(argv[i], "--screenshot") == 0) && i + 1 < argc) {
            shot = argv[++i];
        } else if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) {
            script = argv[++i];
        } else if (strcmp(argv[i], "--bench") == 0 && i + 1 < argc) {
            bench = atoi(argv[++i]);
            frames = bench;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("usage: calculator [--selftest] [--demo] [--frames N] [--shot FILE] [--script FILE] [--bench N]\n");
            return 0;
        }
    }
    if (selftest)
        return run_selftest();

    if (app.demo) {
        calc_digit(&app.calc, 1.0, "1");
        calc_digit(&app.calc, 2.0, "2");
        calc_digit(&app.calc, 8.0, "8");
        calc_op(&app.calc, 3);
        calc_digit(&app.calc, 4.0, "4");
        calc_eq(&app.calc);
    }

    Cui c;
    if (!cui_open_mode(&c, "C+ Calculator", 360, 480, 1, bench > 0 ? 0 : 1)) {
        fprintf(stderr, "calculator: failed to open the SDL3 window\n");
        return 1;
    }
    c.frames_limit = frames > 0 ? frames : -1;
    c.bench = bench > 0 ? 1 : 0;
    c.on_command = calc_cmd;
    c.cmd_ctx = &app;
    if (shot != nullptr)
        snprintf(c.shot_path, sizeof(c.shot_path), "%s", shot);
    if (script != nullptr)
        cui_script_load(&c, script);

    Uint64 bench_start = SDL_GetPerformanceCounter();
    while (!c.quit) {
        cui_begin_frame(&c);
        if (c.script_active)
            cui_script_step(&c);
        cui_pump(&c);
        cui_sync_size(&c);
        ui_run(&app, &c);
        if (shot != nullptr && !c.script_active && c.frame_count == c.frames_limit - 1)
            c.shot_pending = 1;
        cui_end_frame(&c);
        if (c.frames_limit > 0 && c.frame_count >= c.frames_limit)
            break;
    }
    double bench_sec = (double)(SDL_GetPerformanceCounter() - bench_start) / (double)c.freq;
    if (bench > 0) {
        int rendered = c.frame_count > 0 ? c.frame_count : 1;
        double ms = bench_sec * 1000.0 / (double)rendered;
        printf("{\"frames\":%d,\"ms_per_frame\":%.4f,\"fps\":%.2f}\n", rendered, ms, 1000.0 / ms);
    }
    cui_close(&c);
    return 0;
}
