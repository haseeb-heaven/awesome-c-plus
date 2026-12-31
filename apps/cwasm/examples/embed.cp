/* embed.cp — minimal example of using the cwasm library headers.
 *
 * Build:  c+ examples/embed.cp --release --default --no-werror --sanitize=none -I src -o bin/cwasm-embed
 * Run:    ./bin/cwasm-embed ../../web/wasm/snake.wasm
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../src/cwasm_lib.hp"

static int slurp(const char *path, ArenaString *out) {
    char chunk[65536];
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    for (;;) {
        ssize_t n = read(fd, chunk, sizeof(chunk));
        if (n < 0) {
            close(fd);
            return -1;
        }
        if (n == 0)
            break;
        for (ssize_t i = 0; i < n; i++)
            out->push_back(chunk[i]);
    }
    close(fd);
    return 0;
}

int main(int argc, char **argv) {
    ArenaString bytes = ArenaString();
    WasmModule m = WasmModule();
    WasmError err = WasmError();
    WasmDecoder dec = WasmDecoder();
    WasmValidator val = WasmValidator();
    uint32_t i;
    if (argc < 2) {
        fprintf(stderr, "usage: cwasm-embed FILE.wasm\n");
        return 2;
    }
    if (slurp(argv[1], &bytes) != 0) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 1;
    }
    if (dec.decode_module(&m, (const uint8_t *)bytes.c_str(), bytes.length(), &err) != 0) {
        char msg[512];
        err.format(argv[1], msg, sizeof(msg));
        fprintf(stderr, "%s\n", msg);
        return 1;
    }
    if (val.validate_module(&m, &err) != 0) {
        char msg[512];
        err.format(argv[1], msg, sizeof(msg));
        fprintf(stderr, "%s\n", msg);
        return 1;
    }
    printf("library check: %s is valid (%u functions, %u exports)\n", argv[1],
           (uint32_t)m.func_count(), (uint32_t)m.export_count());
    printf("imports: %u, tables: %u, memories: %u, globals: %u, data: %u\n",
           (uint32_t)m.import_count(), (uint32_t)m.table_count(), (uint32_t)m.mem_count(),
           (uint32_t)m.global_count(), (uint32_t)m.data_count());
    printf("exports:");
    for (i = 0; i < m.export_count() && i < 8; i++) {
        WasmExport e = m.export_at(i);
        printf(" %s", m.str(e.name_off));
    }
    if (m.export_count() > 8)
        printf(" ...");
    printf("\n");
    if (m.func_count() > 0) {
        const char *nm = m.func_name(0);
        printf("function 0: %s\n", nm != (const char *)0 ? nm : "<unnamed>");
    }
    return 0;
}
