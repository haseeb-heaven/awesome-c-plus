/* cduck_embed.cp — embeddable library entry point for cduck.
 *
 * Built as an object and archived into libcduck.a; every engine symbol is
 * static inside the translation unit, and only the cduck_* API functions in
 * cduck.h have external linkage.
 */
#include "cduck_engine.hp"
#include "cduck.h"
#include <unistd.h>

static int cduck_query_fmt(const char *table_path, const char *sql, int fmt, char *out, int out_cap, char *err, int err_cap) {
    if (err != nullptr && err_cap > 0) err[0] = 0;
    if (out != nullptr && out_cap > 0) out[0] = 0;
    EngineConfig cfg;
    config_init(&cfg);
    if (table_path != nullptr && table_path[0] != 0) {
        char *alias = path_base_alias(table_path);
        config_add(&cfg, alias, table_path, 0);
    }
    QueryResult *res = run_sql(sql, &cfg);
    if (res == nullptr) {
        if (err != nullptr && err_cap > 0) snprintf(err, (size_t)err_cap, "%s", g_err[0] ? g_err : "query failed");
        pool_reset(&g_pt);
        pool_reset(&g_pq);
        qm_intern_reset();
        return -1;
    }
    Sb sb;
    sb_init(&sb);
    if (res->explain) {
        print_plan_text(res->plan, res->explain == 2, &sb);
    } else if (fmt == FMT_JSON) {
        print_json_result(res->table, &sb);
    } else if (fmt == FMT_CSV) {
        print_csv_result(res->table, 1, &sb);
    } else if (fmt == FMT_NDJSON) {
        print_ndjson_result(res->table, &sb);
    } else {
        print_table_result(res->table, 1, &sb);
    }
    int rc = 0;
    if (out == nullptr || sb.n + 1 > out_cap) {
        rc = -2;
        if (err != nullptr && err_cap > 0) snprintf(err, (size_t)err_cap, "output buffer too small (%d bytes needed)", sb.n + 1);
    } else {
        memcpy(out, sb.p ? sb.p : "", (size_t)sb.n);
        out[sb.n] = 0;
    }
    pool_reset(&g_pt);
    pool_reset(&g_pq);
    qm_intern_reset();
    return rc;
}

int cduck_query_json(const char *table_path, const char *sql, char *out, int out_cap, char *err, int err_cap) {
    return cduck_query_fmt(table_path, sql, FMT_JSON, out, out_cap, err, err_cap);
}

int cduck_query_csv(const char *table_path, const char *sql, char *out, int out_cap, char *err, int err_cap) {
    return cduck_query_fmt(table_path, sql, FMT_CSV, out, out_cap, err, err_cap);
}

int cduck_query_table(const char *table_path, const char *sql, char *out, int out_cap, char *err, int err_cap) {
    return cduck_query_fmt(table_path, sql, FMT_TABLE, out, out_cap, err, err_cap);
}

const char *cduck_version(void) { return CDUCK_LIB_VERSION; }
