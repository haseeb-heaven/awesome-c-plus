/* main.cp — cplus-browser-agent entry point.
 *
 * cplus-browser-agent is the Modern C+ port of context-dot-dev/blood-browser
 * (headless browser + static scraper), pinned at v0.1.1. See
 * docs/plans/blood-browser-port.md for the wave plan and module boundaries.
 *
 * All CLI dispatch lives in src/cli/ (Wave 1): option grammar, HTTP/1.1
 * fetch over OpenSSL, cookies, content decoding and command pipeline.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <unistd.h>
#include <sys/utsname.h>
#include <cplus/cplus.h>

#include "include/cb_base.hp"
#include "include/cb_dom.hp"
#include "include/cb_html.hp"
#include "include/cb_css.hp"
#include "include/cb_layout.hp"
#include "include/cb_paint.hp"
#include "include/cb_raster.hp"
#include "include/cb_fonts.hp"
#include "include/cb_extract.hp"
#include "include/cb_net.hp"
#include "include/cb_cli.hp"
#include "include/cb_js.hp"
#include "include/cb_print.hp"

int main(int argc, char **argv) {
    return cb_cli_main(argc, argv);
}
