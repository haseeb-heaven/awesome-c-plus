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
#include <cplus/string.h>
#include "../../common/cui.hp"

/* The calculator state machine: chained arithmetic, decimals, percent,
 * sign toggle, backspace and division-by-zero recovery. */
class Calculator {
public:
    double stored;
    double current;
    int pending_op; /* 0 none, 1 +, 2 -, 3 *, 4 / */
    int fresh_input;
    int has_decimal;
    double decimal_scale;
    int neg;
    int has_error;
    string digits;
    string expr;

    Calculator();
    void fmt_num(double v, char *out, int out_sz);
    const char *op_symbol(int op);
    void set_digits(const char *s);
    void reset(void);
    void clear_all(void);
    void ce(void);
    void set_result(double res);
    void digit(double digit_val, const char *digit_ch);
    void dot(void);
    void backspace(void);
    void sign(void);
    void percent(void);
    double apply_op(int op, double a, double b, int *err);
    void op(int which);
    void equals(void);
    void press_char(unsigned int cp);
    void display(char *out, int out_sz);
};

Calculator::Calculator() {
    this->stored = 0.0;
    this->current = 0.0;
    this->pending_op = 0;
    this->fresh_input = 1;
    this->has_decimal = 0;
    this->decimal_scale = 0.1;
    this->neg = 0;
    this->has_error = 0;
}

void Calculator::fmt_num(double v, char *out, int out_sz) {
    if (v == 0.0) {
        snprintf(out, (size_t)out_sz, "0");
        return;
    }
    if (fabs(v) < 1e12 && v == trunc(v)) {
        snprintf(out, (size_t)out_sz, "%.0f", v);
        return;
    }
    snprintf(out, (size_t)out_sz, "%.12g", v);
}

const char *Calculator::op_symbol(int op) {
    if (op == 1) return "+";
    if (op == 2) return "-";
    if (op == 3) return "*";
    if (op == 4) return "/";
    return "";
}

void Calculator::set_digits(const char *s) {
    this->digits.clear();
    this->digits.append(s);
}

void Calculator::reset(void) {
    this->stored = 0.0;
    this->current = 0.0;
    this->pending_op = 0;
    this->fresh_input = 1;
    this->has_decimal = 0;
    this->decimal_scale = 0.1;
    this->neg = 0;
    this->has_error = 0;
    this->set_digits("0");
    this->expr.clear();
}

void Calculator::clear_all(void) {
    this->reset();
}

void Calculator::ce(void) {
    if (this->has_error) {
        this->stored = 0.0;
        this->pending_op = 0;
        this->has_error = 0;
        this->expr.clear();
    }
    this->current = 0.0;
    this->fresh_input = 1;
    this->has_decimal = 0;
    this->decimal_scale = 0.1;
    this->neg = 0;
    this->set_digits("0");
}

void Calculator::set_result(double res) {
    if (res == 0.0)
        res = 0.0;
    this->stored = res;
    this->current = res;
    char buf[64];
    if (res < 0.0) {
        this->neg = 1;
        this->fmt_num(-res, buf, sizeof(buf));
    } else {
        this->neg = 0;
        this->fmt_num(res, buf, sizeof(buf));
    }
    this->set_digits(buf);
}

void Calculator::digit(double digit_val, const char *digit_ch) {
    if (this->has_error) {
        this->stored = 0.0;
        this->pending_op = 0;
        this->has_error = 0;
        this->fresh_input = 1;
        this->expr.clear();
    }
    if (this->fresh_input) {
        if (this->pending_op == 0)
            this->expr.clear();
        this->current = digit_val;
        this->neg = 0;
        this->has_decimal = 0;
        this->decimal_scale = 0.1;
        this->set_digits(digit_ch);
        if (digit_val != 0.0)
            this->fresh_input = 0;
    } else {
        if (this->digits.size() >= 18)
            return;
        if (this->has_decimal) {
            if (this->neg)
                this->current = this->current - digit_val * this->decimal_scale;
            else
                this->current = this->current + digit_val * this->decimal_scale;
            this->decimal_scale = this->decimal_scale * 0.1;
        } else {
            if (this->neg)
                this->current = this->current * 10.0 - digit_val;
            else
                this->current = this->current * 10.0 + digit_val;
        }
        if (this->digits.size() + 2 < 64)
            this->digits.push_back(digit_ch[0]);
    }
}

void Calculator::dot(void) {
    if (this->has_error) {
        this->stored = 0.0;
        this->pending_op = 0;
        this->has_error = 0;
        this->fresh_input = 1;
        this->expr.clear();
    }
    if (this->fresh_input) {
        if (this->pending_op == 0)
            this->expr.clear();
        this->current = 0.0;
        this->neg = 0;
        this->set_digits("0.");
        this->has_decimal = 1;
        this->decimal_scale = 0.1;
        this->fresh_input = 0;
    } else if (!this->has_decimal) {
        if (this->digits.size() + 2 < 64)
            this->digits.push_back('.');
        this->has_decimal = 1;
        this->decimal_scale = 0.1;
    }
}

void Calculator::backspace(void) {
    if (this->has_error) {
        this->clear_all();
        return;
    }
    if (this->fresh_input)
        return;
    size_t dl = this->digits.size();
    if (dl <= 1) {
        this->current = 0.0;
        this->neg = 0;
        this->has_decimal = 0;
        this->decimal_scale = 0.1;
        this->fresh_input = 1;
        this->set_digits("0");
        return;
    }
    this->digits.pop_back();
    if (strcmp(this->digits.c_str(), "-") == 0)
        this->set_digits("0");
    char tmp[80];
    if (this->neg)
        snprintf(tmp, sizeof(tmp), "-%s", this->digits.c_str());
    else
        snprintf(tmp, sizeof(tmp), "%s", this->digits.c_str());
    this->current = atof(tmp);
    const char *dotp = strchr(this->digits.c_str(), '.');
    if (dotp != NULL) {
        this->has_decimal = 1;
        int dec_digits = (int)strlen(dotp + 1);
        this->decimal_scale = 0.1;
        for (int i = 0; i < dec_digits; i++)
            this->decimal_scale *= 0.1;
    } else {
        this->has_decimal = 0;
        this->decimal_scale = 0.1;
    }
    if (strcmp(this->digits.c_str(), "0") == 0 && !this->has_decimal) {
        this->neg = 0;
        this->fresh_input = 1;
    }
}

void Calculator::sign(void) {
    if (!this->has_error && this->current != 0.0) {
        this->current = -this->current;
        this->neg = !this->neg;
    }
}

void Calculator::percent(void) {
    if (this->has_error)
        return;
    this->current = this->current / 100.0;
    char buf[64];
    if (this->current == 0.0) {
        this->current = 0.0;
        this->neg = 0;
        this->set_digits("0");
    } else if (this->current < 0.0) {
        this->neg = 1;
        this->fmt_num(-this->current, buf, sizeof(buf));
        this->set_digits(buf);
    } else {
        this->neg = 0;
        this->fmt_num(this->current, buf, sizeof(buf));
        this->set_digits(buf);
    }
    this->fresh_input = 1;
    this->has_decimal = 0;
    this->decimal_scale = 0.1;
}

double Calculator::apply_op(int op, double a, double b, int *err) {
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

void Calculator::op(int which) {
    if (this->has_error || which == 0)
        return;
    if (this->pending_op != 0 && !this->fresh_input) {
        int err = 0;
        double result = this->apply_op(this->pending_op, this->stored, this->current, &err);
        if (err) {
            this->has_error = 1;
            this->pending_op = 0;
            char sb[64];
            this->fmt_num(this->stored, sb, sizeof(sb));
            this->expr.clear();
            this->expr.append(sb);
            this->expr.append(" / 0");
            return;
        }
        this->set_result(result);
    } else if (this->pending_op == 0) {
        this->stored = this->current;
    }
    this->pending_op = which;
    this->fresh_input = 1;
    this->has_decimal = 0;
    this->decimal_scale = 0.1;
    char sb[64];
    this->fmt_num(this->stored, sb, sizeof(sb));
    this->expr.clear();
    this->expr.append(sb);
    this->expr.append(" ");
    this->expr.append(this->op_symbol(which));
}

void Calculator::equals(void) {
    if (this->has_error || this->pending_op == 0)
        return;
    char sb[64], cb[64];
    this->fmt_num(this->stored, sb, sizeof(sb));
    this->fmt_num(this->current, cb, sizeof(cb));
    this->expr.clear();
    this->expr.append(sb);
    this->expr.append(" ");
    this->expr.append(this->op_symbol(this->pending_op));
    this->expr.append(" ");
    this->expr.append(cb);
    this->expr.append(" =");
    int err = 0;
    double result = this->apply_op(this->pending_op, this->stored, this->current, &err);
    if (err) {
        this->has_error = 1;
    } else {
        this->set_result(result);
    }
    this->pending_op = 0;
    this->fresh_input = 1;
    this->has_decimal = 0;
    this->decimal_scale = 0.1;
}

void Calculator::press_char(unsigned int cp) {
    if (cp >= '0' && cp <= '9') {
        char ds[2];
        ds[0] = (char)cp;
        ds[1] = 0;
        this->digit((double)(cp - '0'), ds);
    } else if (cp == '.') {
        this->dot();
    } else if (cp == '+') {
        this->op(1);
    } else if (cp == '-') {
        this->op(2);
    } else if (cp == '*') {
        this->op(3);
    } else if (cp == '/') {
        this->op(4);
    } else if (cp == '=') {
        this->equals();
    } else if (cp == '%') {
        this->percent();
    } else if (cp == 'c' || cp == 'C') {
        this->clear_all();
    } else if (cp == 'x' || cp == 'X') {
        this->op(3);
    } else if (cp == '?') {
        this->percent();
    }
}

void Calculator::display(char *out, int out_sz) {
    if (this->has_error) {
        snprintf(out, (size_t)out_sz, "Error");
        return;
    }
    if (this->neg)
        snprintf(out, (size_t)out_sz, "-%s", this->digits.c_str());
    else
        snprintf(out, (size_t)out_sz, "%s", this->digits.c_str());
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
    Calculator c;
    c.reset();
    char disp[64];

    c.digit(1.0, "1");
    c.digit(2.0, "2");
    c.digit(8.0, "8");
    c.op(3);
    c.digit(4.0, "4");
    c.equals();
    c.display(disp, sizeof(disp));
    check(c.current == 512.0 && !c.has_error, "128 * 4 = 512");
    check(strcmp(disp, "512") == 0, "display shows 512");
    check(strcmp(c.expr.c_str(), "128 * 4 =") == 0, "expression label 128 * 4 =");

    c.sign();
    check(c.current == -512.0 && strcmp(disp, "512") == 0, "sign toggle state");
    c.display(disp, sizeof(disp));
    check(strcmp(disp, "-512") == 0, "negative display");
    c.op(1);
    c.digit(1.0, "1");
    c.digit(2.0, "2");
    c.equals();
    c.display(disp, sizeof(disp));
    check(c.current == -500.0 && strcmp(disp, "-500") == 0, "-512 + 12 = -500");

    c.clear_all();
    c.digit(2.0, "2");
    c.digit(5.0, "5");
    c.dot();
    c.digit(5.0, "5");
    c.backspace();
    c.digit(5.0, "5");
    c.percent();
    check(fabs(c.current - 0.255) < 1e-9, "25.5 % = 0.255");

    c.clear_all();
    c.digit(9.0, "9");
    c.op(4);
    c.digit(0.0, "0");
    c.equals();
    c.display(disp, sizeof(disp));
    check(c.has_error && strcmp(disp, "Error") == 0, "divide by zero shows Error");
    check(strcmp(c.expr.c_str(), "9 / 0 =") == 0, "divide by zero expression");
    c.ce();
    c.display(disp, sizeof(disp));
    check(!c.has_error && c.current == 0.0 && strcmp(disp, "0") == 0, "CE clears error");

    /* chained arithmetic: 2 + 3 * 4 evaluated left-to-right = 20 */
    c.clear_all();
    c.digit(2.0, "2");
    c.op(1);
    c.digit(3.0, "3");
    c.digit(0.0, "0"); /* 30 */
    c.op(2);
    c.digit(5.0, "5");
    c.equals();
    check(c.current == 27.0, "chained 2 + 30 - 5 = 27");
    /* decimals: 1.5 + 2.25 = 3.75 */
    c.clear_all();
    c.digit(1.0, "1");
    c.dot();
    c.digit(5.0, "5");
    c.op(1);
    c.digit(2.0, "2");
    c.dot();
    c.digit(2.0, "2");
    c.digit(5.0, "5");
    c.equals();
    check(fabs(c.current - 3.75) < 1e-9, "1.5 + 2.25 = 3.75");

    printf("SELFTEST %s (%d checks, %d passed, %d failed)\n",
           g_fail == 0 ? "PASSED" : "FAILED", g_pass + g_fail, g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

/* ---------------- app ---------------- */

class CalculatorApp {
public:
    Calculator calc;
    int demo;

    CalculatorApp();
    void command(char **tok, int nt);
    int ui(Cui *c);
    void preload_demo(void);
};

CalculatorApp::CalculatorApp() {
    this->demo = 0;
    this->calc = Calculator();
    this->calc.reset();
}

void CalculatorApp::command(char **tok, int nt) {
    if (nt >= 1 && strcmp(tok[0], "state") == 0) {
        char disp[64];
        this->calc.display(disp, sizeof(disp));
        printf("STATE {\"display\":\"%s\",\"expr\":\"%s\",\"current\":%.12g,\"error\":%s}\n",
               disp, this->calc.expr.c_str(), this->calc.current, this->calc.has_error ? "true" : "false");
        fflush(stdout);
    }
}

void CalculatorApp::preload_demo(void) {
    this->calc.digit(1.0, "1");
    this->calc.digit(2.0, "2");
    this->calc.digit(8.0, "8");
    this->calc.op(3);
    this->calc.digit(4.0, "4");
    this->calc.equals();
}

int CalculatorApp::ui(Cui *c) {
    CuiColor white = cui_rgb(248, 250, 252);
    CuiColor muted = cui_rgb(220, 226, 236);
    CuiColor bwhite = cui_rgb(255, 255, 255);
    CuiButtonStyle num_btn;
    num_btn.set(cui_rgb(42, 48, 62), cui_rgb(58, 66, 86), cui_rgb(32, 37, 48), white, bwhite);
    CuiButtonStyle util_btn;
    util_btn.set(cui_rgb(64, 74, 94), cui_rgb(82, 94, 118), cui_rgb(50, 58, 74), muted, bwhite);
    CuiButtonStyle clr_btn;
    clr_btn.set(cui_rgb(150, 46, 56), cui_rgb(185, 58, 70), cui_rgb(120, 36, 44), white, bwhite);
    CuiButtonStyle op_btn;
    op_btn.set(cui_rgb(217, 119, 6), cui_rgb(245, 158, 11), cui_rgb(180, 83, 9), white, bwhite);
    CuiButtonStyle eq_btn;
    eq_btn.set(cui_rgb(16, 150, 104), cui_rgb(22, 185, 128), cui_rgb(12, 120, 84), white, bwhite);

    c->clear(cui_rgb(20, 23, 30));

    double pad = 14.0;
    double gap = 8.0;
    double win_w = (double)c->lw;
    double win_h = (double)c->lh;
    double inner_w = win_w - pad * 2.0;
    double inner_h = win_h - pad * 2.0;

    /* Display card */
    double card_h = inner_h * 0.24;
    if (card_h < 92.0) card_h = 92.0;
    c->rrect(pad, pad, inner_w, card_h, 10.0, cui_rgb(13, 16, 22), 255);
    c->rframe(pad, pad, inner_w, card_h, 10.0, 1.0, cui_rgb(46, 54, 72), 255);

    char disp[64];
    this->calc.display(disp, sizeof(disp));
    int expr_px = (int)(card_h * 0.20);
    if (expr_px < 12) expr_px = 12;
    if (expr_px > 20) expr_px = 20;
    int disp_px = (int)(card_h * 0.44);
    if (disp_px < 24) disp_px = 24;
    if (disp_px > 52) disp_px = 52;
    c->text_r((int)(pad + inner_w - 12.0), (int)(pad + card_h * 0.14), expr_px, this->calc.expr.c_str(),
              cui_rgb(148, 163, 184));
    c->text_r((int)(pad + inner_w - 12.0), (int)(pad + card_h * 0.42), disp_px, disp,
              this->calc.has_error ? cui_rgb(248, 113, 113) : white);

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

    double bx[4];
    for (int col = 0; col < 4; col++)
        bx[col] = pad + (double)col * (bw + gap);
    double by[5];
    for (int row = 0; row < 5; row++)
        by[row] = grid_y + (double)row * (bh + gap);

    if (c->button(bx[0], by[0], bw, bh, "C", btn_px, &clr_btn)) clear_pressed = 1;
    if (c->button(bx[1], by[0], bw, bh, "+/-", btn_px, &util_btn)) sign_pressed = 1;
    if (c->button(bx[2], by[0], bw, bh, "%", btn_px, &util_btn)) percent_pressed = 1;
    if (c->button(bx[3], by[0], bw, bh, "/", btn_px, &op_btn)) op_pressed = 4;

    const char *digits_row1 = "789";
    for (int i = 0; i < 3; i++) {
        char lbl[2];
        lbl[0] = digits_row1[i];
        lbl[1] = 0;
        if (c->button(bx[i], by[1], bw, bh, lbl, btn_px, &num_btn)) {
            digit_val = 7 + i;
            digit_str[0] = lbl[0];
        }
    }
    if (c->button(bx[3], by[1], bw, bh, "*", btn_px, &op_btn)) op_pressed = 3;

    const char *digits_row2 = "456";
    for (int i = 0; i < 3; i++) {
        char lbl[2];
        lbl[0] = digits_row2[i];
        lbl[1] = 0;
        if (c->button(bx[i], by[2], bw, bh, lbl, btn_px, &num_btn)) {
            digit_val = 4 + i;
            digit_str[0] = lbl[0];
        }
    }
    if (c->button(bx[3], by[2], bw, bh, "-", btn_px, &op_btn)) op_pressed = 2;

    const char *digits_row3 = "123";
    for (int i = 0; i < 3; i++) {
        char lbl[2];
        lbl[0] = digits_row3[i];
        lbl[1] = 0;
        if (c->button(bx[i], by[3], bw, bh, lbl, btn_px, &num_btn)) {
            digit_val = 1 + i;
            digit_str[0] = lbl[0];
        }
    }
    if (c->button(bx[3], by[3], bw, bh, "+", btn_px, &op_btn)) op_pressed = 1;

    if (c->button(bx[0], by[4], bw, bh, "0", btn_px, &num_btn)) {
        digit_val = 0;
        digit_str[0] = '0';
    }
    if (c->button(bx[1], by[4], bw, bh, ".", btn_px, &num_btn)) dot_pressed = 1;
    if (c->button(bx[2], by[4], bw, bh, "CE", btn_px, &clr_btn)) ce_pressed = 1;
    if (c->button(bx[3], by[4], bw, bh, "=", btn_px, &eq_btn)) eq_pressed = 1;

    if (clear_pressed) this->calc.clear_all();
    if (ce_pressed) this->calc.ce();
    if (digit_val >= 0) this->calc.digit((double)digit_val, digit_str);
    if (dot_pressed) this->calc.dot();
    if (sign_pressed) this->calc.sign();
    if (percent_pressed) this->calc.percent();
    if (op_pressed != 0) this->calc.op(op_pressed);
    if (eq_pressed) this->calc.equals();

    /* keyboard */
    if (c->key_pressed(SDLK_ESCAPE))
        c->quit = 1;
    if (c->key_pressed(SDLK_RETURN) || c->key_pressed(SDLK_KP_ENTER))
        this->calc.equals();
    if (c->key_pressed(SDLK_BACKSPACE))
        this->calc.backspace();
    for (int i = 0; i < c->text_len; i++)
        this->calc.press_char((unsigned char)c->text_buf[i]);

    return 0;
}

static void calc_cmd(void *ctx, char **tok, int nt) {
    CalculatorApp *app = (CalculatorApp *)ctx;
    app->command(tok, nt);
}

int main(int argc, char **argv) {
    CalculatorApp app;
    app.calc.reset();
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

    if (app.demo)
        app.preload_demo();

    Cui c = Cui();
    if (!c.open_mode("C+ Calculator", 360, 480, 1, bench > 0 ? 0 : 1)) {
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
        c.script_load(script);

    Uint64 bench_start = SDL_GetPerformanceCounter();
    while (!c.quit) {
        c.begin_frame();
        if (c.script_active)
            c.script_step();
        c.pump();
        c.sync_size();
        app.ui(&c);
        if (shot != nullptr && !c.script_active && c.frame_count == c.frames_limit - 1)
            c.shot_pending = 1;
        c.end_frame();
        if (c.frames_limit > 0 && c.frame_count >= c.frames_limit)
            break;
    }
    double bench_sec = (double)(SDL_GetPerformanceCounter() - bench_start) / (double)c.freq;
    if (bench > 0) {
        int rendered = c.frame_count > 0 ? c.frame_count : 1;
        double ms = bench_sec * 1000.0 / (double)rendered;
        printf("{\"frames\":%d,\"ms_per_frame\":%.4f,\"fps\":%.2f}\n", rendered, ms, 1000.0 / ms);
    }
    c.close();
    return 0;
}
