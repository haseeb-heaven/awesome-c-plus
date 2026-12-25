/* C+ TUI app: a full-screen terminal calculator.
 *
 * Uses ANSI escape sequences for a fixed layout, colored title, expression
 * prompt and result panel. Input is line-based so it works in any terminal
 * (and in a pipe for automated checks). Type `q` or `quit` to exit.
 *
 * Build & run (from repo root):
 *   ./build/c+ examples/apps/calculator/calculator_tui.cp -o /tmp/cplus-calc-tui
 *   printf "2 + 3 * (4 - 1)\n10 / 4\nq\n" | /tmp/cplus-calc-tui
 */
#include <stdio.h>
#include <stdlib.h>
#include "stdlib/io.hp"
#include "stdlib/string.hp"
#include "calculator_engine.hp"

static void tui_draw(const char *expression, double result, int has_result,
                     int failed) {
    char shown[64];
    if (failed)
        snprintf(shown, sizeof(shown), "Error");
    else if (has_result)
        snprintf(shown, sizeof(shown), "%.10g", result);
    else
        snprintf(shown, sizeof(shown), "%s",
                 expression[0] != '\0' ? expression : "0");

    print("\033[2J\033[H");
    print("\033[1;37m");
    println("+------------------------------+");
    println("| Calculator                   |");
    println("+------------------------------+");
    printf("|%30s|\n", shown);
    println("+------+------+------+------+");
    print("\033[0;37m");
    println("|  C   | +/-  |  %   |  /   |");
    println("+------+------+------+------+");
    println("|  7   |  8   |  9   |  *   |");
    println("+------+------+------+------+");
    println("|  4   |  5   |  6   |  -   |");
    println("+------+------+------+------+");
    println("|  1   |  2   |  3   |  +   |");
    println("+------+------+------+------+");
    println("|  <   |  0   |  .   |  =   |");
    println("+------+------+------+------+");
    print("\033[0;90mTarget: approximately 320 x 420 pixels.\033[0m\n");
    println("");
    print("\033[1;33m  Expression:\033[0m ");
    println("{}", expression);
    println("  Type an expression and press Enter (q quits).");
    print("> ");
}

int main(void) {
    Calculator calc = Calculator();
    char line[256];
    error err = error();
    double result = 0.0;
    int has_result = 0;
    int failed = 0;

    if (getenv("CPLUS_PROOF") != (char *)0) {
        double product = 0.0;
        double quotient = 0.0;
        int ok = 0;
        if (calc.evaluate("2+3*4", &product) && product == 14.0)
            ok++;
        if (calc.evaluate("10/4", &quotient) && quotient == 2.5)
            ok++;
        tui_draw("2+3*4", product, 1, 0);
        print("CALCULATOR_TUI expr=2+3*4 result=", product, " div=", quotient,
              " ok=", ok);
        return ok == 2 ? 0 : 1;
    }

    for (;;) {
        tui_draw("", result, has_result, failed);
        if (read_line(line, sizeof(line), &err) != STDLIB_OK)
            break;
        string text = string(line);
        text.trim();
        if (text.equals("q") || text.equals("quit")) {
            text.drop();
            break;
        }
        if (text.len() == 0u) {
            text.drop();
            continue;
        }
        has_result = calc.evaluate(text.c_str(), &result);
        failed = !has_result;
        text.drop();
    }

    print("\033[2J\033[H");
    println("C+ TUI calculator closed.");
    return 0;
}
