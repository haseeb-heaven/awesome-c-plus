/*
 * mu — thin LLM chat CLI over HTTP/SSE, written in Modern C+.
 *
 * The implementation lives in mu.hp (Modern C+ classes over the C+ stdlib
 * CTL containers and arenas); this translation unit is the program entry.
 *
 * Build:  c+ build src/main.cp --release -o bin/mu
 */
#include "mu.hp"

int main(int argc, char **argv) {
    App app = App();
    return app.run(argc, argv);
}
