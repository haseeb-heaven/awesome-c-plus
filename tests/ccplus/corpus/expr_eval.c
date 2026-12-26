/* expr_eval.c — a recursive-descent arithmetic expression evaluator. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Eval {
    const char *input;
    size_t pos;
    int error;
    int depth;
} Eval;

static double parse_expression(Eval *e);

static void skip_blanks(Eval *e) {
    while (e->input[e->pos] == ' ' || e->input[e->pos] == '\t')
        e->pos++;
}

static double parse_number(Eval *e) {
    char *end = NULL;
    double value;
    skip_blanks(e);
    value = strtod(e->input + e->pos, &end);
    if (end == e->input + e->pos) {
        e->error = 1;
        return 0.0;
    }
    e->pos = (size_t)(end - e->input);
    return value;
}

static double parse_primary(Eval *e) {
    skip_blanks(e);
    if (e->input[e->pos] == '(') {
        double value;
        e->pos++;
        value = parse_expression(e);
        skip_blanks(e);
        if (e->input[e->pos] != ')') {
            e->error = 1;
            return 0.0;
        }
        e->pos++;
        return value;
    }
    if (e->input[e->pos] == '-') {
        e->pos++;
        return -parse_primary(e);
    }
    if (e->input[e->pos] == '+') {
        e->pos++;
        return parse_primary(e);
    }
    return parse_number(e);
}

static double parse_power(Eval *e) {
    double base = parse_primary(e);
    skip_blanks(e);
    if (e->input[e->pos] == '^') {
        double exponent;
        e->pos++;
        exponent = parse_power(e);
        {
            double result = 1.0;
            int n = (int)exponent;
            int i;
            if (exponent < 0) {
                e->error = 1;
                return 0.0;
            }
            for (i = 0; i < n; i++)
                result *= base;
            return result;
        }
    }
    return base;
}

static double parse_term(Eval *e) {
    double value = parse_power(e);
    for (;;) {
        skip_blanks(e);
        if (e->input[e->pos] == '*') {
            e->pos++;
            value *= parse_power(e);
        } else if (e->input[e->pos] == '/') {
            double rhs;
            e->pos++;
            rhs = parse_power(e);
            if (rhs == 0.0) {
                e->error = 1;
                return 0.0;
            }
            value /= rhs;
        } else if (e->input[e->pos] == '%') {
            int rhs;
            e->pos++;
            rhs = (int)parse_power(e);
            if (rhs == 0) {
                e->error = 1;
                return 0.0;
            }
            value = (double)((int)value % rhs);
        } else {
            return value;
        }
    }
}

static double parse_expression(Eval *e) {
    double value;
    if (++e->depth > 128) {
        e->error = 1;
        return 0.0;
    }
    value = parse_term(e);
    for (;;) {
        skip_blanks(e);
        if (e->input[e->pos] == '+') {
            e->pos++;
            value += parse_term(e);
        } else if (e->input[e->pos] == '-') {
            e->pos++;
            value -= parse_term(e);
        } else {
            break;
        }
    }
    e->depth--;
    return value;
}

static int evaluate(const char *text, double *out) {
    Eval e;
    double value;
    e.input = text;
    e.pos = 0;
    e.error = 0;
    e.depth = 0;
    value = parse_expression(&e);
    skip_blanks(&e);
    if (e.input[e.pos] != '\0')
        e.error = 1;
    if (e.error)
        return 0;
    *out = value;
    return 1;
}

int main(void) {
    static const char *cases[] = {
        "1 + 2 * 3",
        "(1 + 2) * 3",
        "2 ^ 10",
        "100 / 4 - 5",
        "-3 + 10 % 4",
        "2 * (3 + 4) * (5 - 2)",
        "0.5 * 4 + 1",
        "(2 +",
        "1 / 0",
        "2 +* 3"
    };
    size_t i;
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        double value = 0.0;
        if (evaluate(cases[i], &value))
            printf("%-22s = %.6g\n", cases[i], value);
        else
            printf("%-22s = error\n", cases[i]);
    }
    return 0;
}
