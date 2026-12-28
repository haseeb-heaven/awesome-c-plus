/* main.cp — cplus-browser CLI entry point.
 *
 * All option grammar, command dispatch and render pipeline wiring live in
 * src/cli/fc_cli.cp; main only parses argv and hands off to fc_cli_run().
 */
#include <stdio.h>
#include "include/fc_cli.hp"

int main(int argc, char **argv) {
    fc_cli_opts opts;
    if (fc_cli_parse(argc, argv, &opts) != 0) {
        fprintf(stderr, "error: invalid arguments\n\n");
        fc_cli_usage(stderr);
        return FC_EXIT_USAGE;
    }
    return fc_cli_run(&opts);
}
