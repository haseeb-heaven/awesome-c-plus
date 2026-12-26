/* cwget — a download manager written in Modern C+.
 *
 * Sequential and segmented (multi-connection) downloads over HTTP/HTTPS,
 * Range resume (in-run and across runs through a .cwget state file), retries
 * with exponential backoff, mirror failover, a live progress display, queue
 * files and optional SHA-256 verification.
 */
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "options.hp"
#include "download.hp"
#include "selftest.hp"
#include "util.hp"

static void print_json_result(const Job *job, const DownloadResult *res, int ok) {
    StrBuf sb;
    double speed = res->seconds > 0.0005 ? (double)res->bytes / res->seconds : (double)res->bytes;
    sb_init(&sb);
    sb_append(&sb, "{");
    sb_append(&sb, "\"url\":");
    sb_append_json_string(&sb, job->url);
    sb_append(&sb, ",\"file\":");
    sb_append_json_string(&sb, res->path);
    sb_append(&sb, ",\"status\":");
    sb_append_json_string(&sb, ok ? (res->skipped ? "skipped" : "ok") : "error");
    sb_appendf(&sb, ",\"bytes\":%llu", res->bytes);
    sb_appendf(&sb, ",\"seconds\":%.3f", res->seconds);
    sb_appendf(&sb, ",\"speed\":%.1f", speed);
    sb_appendf(&sb, ",\"segments\":%d", res->segments);
    sb_appendf(&sb, ",\"resumed\":%s", res->resumed ? "true" : "false");
    if (!ok) {
        sb_append(&sb, ",\"error\":");
        sb_append_json_string(&sb, res->error);
    }
    sb_append(&sb, "}\n");
    if (!sb.oom && sb.data != NULL)
        fputs(sb.data, stdout);
    sb_free(&sb);
}

int main(int argc, char **argv) {
    Options o;
    int pr;
    int ok_count = 0;
    int fail_count = 0;
    int worst_exit = 0;

    options_defaults(&o);
    pr = parse_options(argc, (const char *const *)argv, &o);
    if (pr == 1) {
        int rc = 0;
        if (o.show_help) {
            print_help();
        } else if (o.show_version) {
            print_version();
        } else if (o.selftest) {
            rc = run_selftest();
        }
        options_free(&o);
        return rc;
    }
    if (pr < 0) {
        fprintf(stderr, "cwget: %s\n", o.error[0] != '\0' ? o.error : "invalid command line");
        fprintf(stderr, "Try 'cwget --help' for usage.\n");
        options_free(&o);
        return 2;
    }
    if (o.job_count == 0) {
        fprintf(stderr, "cwget: no URL specified\n");
        fprintf(stderr, "Try 'cwget --help' for usage.\n");
        options_free(&o);
        return 2;
    }
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        fprintf(stderr, "cwget: libcurl initialisation failed\n");
        options_free(&o);
        return 1;
    }

    for (int i = 0; i < o.job_count; i++) {
        DownloadResult res;
        int ok = download_job(&o, &o.jobs[i], &res);
        if (ok) {
            ok_count++;
            if (o.json) {
                print_json_result(&o.jobs[i], &res, 1);
            } else if (!o.quiet) {
                if (res.skipped) {
                    printf("skipped '%s': file already exists\n", res.path);
                } else if (res.already_complete) {
                    printf("already complete '%s' (%llu bytes)\n", res.path, res.bytes);
                } else {
                    char speed[40];
                    double sp = res.seconds > 0.0005 ? (double)res.bytes / res.seconds : (double)res.bytes;
                    fmt_speed(sp, speed, sizeof(speed));
                    printf("saved '%s' (%llu bytes) in %.2fs (%s)\n", res.path, res.bytes, res.seconds, speed);
                }
            }
        } else {
            fail_count++;
            if (res.exit_code > worst_exit)
                worst_exit = res.exit_code;
            if (o.json)
                print_json_result(&o.jobs[i], &res, 0);
            fprintf(stderr, "cwget: %s: %s\n", o.jobs[i].url,
                    res.error[0] != '\0' ? res.error : "download failed");
        }
        fflush(stdout);
        fflush(stderr);
    }
    if (o.job_count > 1 && !o.quiet && !o.json)
        printf("finished: %d saved, %d failed\n", ok_count, fail_count);

    curl_global_cleanup();
    options_free(&o);
    if (fail_count > 0)
        return worst_exit != 0 ? worst_exit : 1;
    return 0;
}
