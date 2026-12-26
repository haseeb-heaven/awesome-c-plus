/* embed_demo.c — minimal C program linking libcduck.a through cduck.h.
 *
 * Usage: embed_demo <table.csv|table.parquet> <SQL>
 * Prints the JSON result on stdout; exits non-zero and prints the diagnostic
 * to stderr on error (exit 2 when the output buffer is too small).
 */
#include <stdio.h>
#include <string.h>
#include "cduck.h"

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s TABLE_PATH SQL\n", argv[0]);
        return 2;
    }
    static char out[262144];
    char err[512];
    int rc = cduck_query_json(argv[1], argv[2], out, (int)sizeof out, err, (int)sizeof err);
    if (rc != 0) {
        fprintf(stderr, "cduck library error (%d): %s\n", rc, err);
        return rc == -2 ? 2 : 1;
    }
    fputs(out, stdout);
    return 0;
}
