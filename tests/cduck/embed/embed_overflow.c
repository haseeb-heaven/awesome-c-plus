/* embed_overflow.c — checks the documented -2 (buffer too small) return. */
#include <stdio.h>
#include "cduck.h"

int main(int argc, char **argv) {
    char out[16];
    char err[256];
    int rc = cduck_query_json(argc > 1 ? argv[1] : "", "SELECT 1, 2, 3 AS long_column_alias", out, (int)sizeof out, err, (int)sizeof err);
    printf("rc=%d err=%s\n", rc, err);
    printf("version=%s\n", cduck_version());
    return rc == -2 ? 0 : 1;
}
