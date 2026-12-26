/* embed.cp — minimal example of using the cwasm library headers.
 *
 * Build:  c+ build examples/embed.cp --release --default --no-werror --sanitize=none -I src -o bin/cwasm-embed
 * Run:    ./bin/cwasm-embed ../../web/wasm/snake.wasm
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../src/cwasm_lib.hp"

static int slurp(const char *path, uint8_t **out, size_t *len) {
    struct stat st;
    int fd = open(path, O_RDONLY);
    uint8_t *buf;
    size_t got = 0;
    if (fd < 0)
        return -1;
    if (fstat(fd, &st) != 0) {
        close(fd);
        return -1;
    }
    buf = (uint8_t *)malloc((size_t)st.st_size + 1);
    if (buf == (uint8_t *)0) {
        close(fd);
        return -1;
    }
    while (got < (size_t)st.st_size) {
        ssize_t n = read(fd, buf + got, (size_t)st.st_size - got);
        if (n <= 0)
            break;
        got += (size_t)n;
    }
    close(fd);
    *out = buf;
    *len = got;
    return 0;
}

int main(int argc, char **argv) {
    uint8_t *bytes = (uint8_t *)0;
    size_t len = 0;
    WasmModule m;
    WasmError err;
    uint32_t i;
    if (argc < 2) {
        fprintf(stderr, "usage: cwasm-embed FILE.wasm\n");
        return 2;
    }
    if (slurp(argv[1], &bytes, &len) != 0) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 1;
    }
    wasm_error_clear(&err);
    if (wasm_decode_module(&m, bytes, len, &err) != 0) {
        char msg[512];
        wasm_error_format(&err, argv[1], msg, sizeof(msg));
        fprintf(stderr, "%s\n", msg);
        free(bytes);
        return 1;
    }
    if (wasm_validate_module(&m, &err) != 0) {
        char msg[512];
        wasm_error_format(&err, argv[1], msg, sizeof(msg));
        fprintf(stderr, "%s\n", msg);
        wasm_module_free(&m);
        free(bytes);
        return 1;
    }
    printf("library check: %s is valid (%u functions, %u exports)\n", argv[1], m.nfuncs, m.nexports);
    printf("imports: %u, tables: %u, memories: %u, globals: %u, data: %u\n", m.nimports, m.ntables, m.nmems, m.nglobals, m.ndatas);
    printf("exports:");
    for (i = 0; i < m.nexports && i < 8; i++)
        printf(" %s", m.exports[i].name);
    if (m.nexports > 8)
        printf(" ...");
    printf("\n");
    if (m.nfuncs > 0) {
        const char *nm = wasm_func_name(&m, 0);
        printf("function 0: %s\n", nm != (const char *)0 ? nm : "<unnamed>");
    }
    wasm_module_free(&m);
    free(bytes);
    return 0;
}
