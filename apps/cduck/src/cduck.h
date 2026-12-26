/* cduck.h — C API for the embeddable cduck analytical SQL library.
 *
 * Link against libcduck.a (built by apps/cduck/build.sh) and call:
 *   char out[65536], err[512];
 *   int rc = cduck_query_json("sales.csv", "SELECT COUNT(*) FROM sales", out, sizeof out, err, sizeof err);
 * The CSV/Parquet file is registered as a table under its base name (sales).
 * Returns 0 on success, -1 on a SQL/runtime error (message in err) and -2 when
 * the output buffer is too small.
 */
#ifndef CDUCK_H
#define CDUCK_H

#ifdef __cplusplus
extern "C" {
#endif

#define CDUCK_LIB_VERSION "1.0.0"

int cduck_query_json(const char *table_path, const char *sql, char *out, int out_cap, char *err, int err_cap);
int cduck_query_csv(const char *table_path, const char *sql, char *out, int out_cap, char *err, int err_cap);
int cduck_query_table(const char *table_path, const char *sql, char *out, int out_cap, char *err, int err_cap);
const char *cduck_version(void);

#ifdef __cplusplus
}
#endif

#endif
