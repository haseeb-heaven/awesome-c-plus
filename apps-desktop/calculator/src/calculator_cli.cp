/* C+ CLI app: a real expression calculator.
 *
 * Reads one expression per line, evaluates it with calculator_engine.hp, and
 * prints the result. Type `q` or `quit` to exit.
 *
 * Build & run (from repo root):
 *   ./build/c+ examples/apps/calculator/calculator_cli.cp -o /tmp/cplus-calc
 *   printf "2 + 3 * (4 - 1)\n10 / 4\nq\n" | /tmp/cplus-calc
 */
#include <stdlib.h>
#include "stdlib/io.hp"
#include "stdlib/string.hp"
#include "calculator_engine.hp"

int main(void) {
    Calculator calc = Calculator();
    char line[256];
    error err = error();

    if (getenv("CPLUS_PROOF") != (char *)0) {
        double product = 0.0;
        double quotient = 0.0;
        int ok = 0;
        if (calc.evaluate("2+3*4", &product) && product == 14.0)
            ok++;
        if (calc.evaluate("10/4", &quotient) && quotient == 2.5)
            ok++;
        print("CALCULATOR_CLI expr=2+3*4 result=", product, " div=", quotient,
              " ok=", ok);
        return ok == 2 ? 0 : 1;
    }

    println("+------------------------------+");
    println("| Calculator                   |");
    println("+------------------------------+");
    println("Type an expression (+ - * / ( ) and decimals), q quits.");
    for (;;) {
        double result = 0.0;
        print("> ");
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
        if (calc.evaluate(text.c_str(), &result)) {
            println("= {}", result);
        } else {
            println("error: invalid expression");
        }
        text.drop();
    }
    println("bye");
    return 0;
}
