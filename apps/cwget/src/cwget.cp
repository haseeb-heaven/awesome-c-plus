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
#include "stdlib/arena.hp"
#include "stdlib/ctl/vector.hp"
#include "selftest.hp"

class App {
    App(void) { }

    void print_json_string(const char *s) {
        const unsigned char *p = (const unsigned char *)(s != NULL ? s : "");
        putchar('"');
        for (; *p != '\0'; p++) {
            switch (*p) {
            case '"': fputs("\\\"", stdout); break;
            case '\\': fputs("\\\\", stdout); break;
            case '\n': fputs("\\n", stdout); break;
            case '\r': fputs("\\r", stdout); break;
            case '\t': fputs("\\t", stdout); break;
            default:
                if (*p < 0x20u)
                    printf("\\u%04x", (unsigned int)*p);
                else
                    putchar((int)*p);
                break;
            }
        }
        putchar('"');
    }

    void print_json_result(const Job *job, const JobResult *res, int ok) {
        double speed = res->seconds > 0.0005 ? (double)res->bytes / res->seconds : (double)res->bytes;
        putchar('{');
        fputs("\"url\":", stdout);
        this->print_json_string(job->url);
        fputs(",\"file\":", stdout);
        this->print_json_string(res->path);
        fputs(",\"status\":", stdout);
        this->print_json_string(ok ? (res->skipped ? "skipped" : "ok") : "error");
        printf(",\"bytes\":%llu", res->bytes);
        printf(",\"seconds\":%.3f", res->seconds);
        printf(",\"speed\":%.1f", speed);
        printf(",\"segments\":%d", res->segments);
        printf(",\"resumed\":%s", res->resumed ? "true" : "false");
        if (!ok) {
            fputs(",\"error\":", stdout);
            this->print_json_string(res->error);
        }
        fputs("}\n", stdout);
    }

    int run(int argc, char **argv) {
        Options o = Options();
        Selftest st = Selftest();
        Fmt fmt = Fmt();
        JobResult res = JobResult();
        Downloader dl = Downloader();
        int pr;
        int rc;
        int ok_count = 0;
        int fail_count = 0;
        int worst_exit = 0;

        pr = o.parse(argc, (const char *const *)argv);
        if (pr == 1) {
            rc = 0;
            if (o.show_help) {
                o.print_help();
            } else if (o.show_version) {
                o.print_version();
            } else if (o.selftest) {
                rc = st.run();
            }
            o.drop();
            return rc;
        }
        if (pr < 0) {
            fprintf(stderr, "cwget: %s\n", o.has_error() ? o.error_cstr() : "invalid command line");
            fprintf(stderr, "Try 'cwget --help' for usage.\n");
            o.drop();
            return 2;
        }
        if (o.job_count() == 0) {
            fprintf(stderr, "cwget: no URL specified\n");
            fprintf(stderr, "Try 'cwget --help' for usage.\n");
            o.drop();
            return 2;
        }
        if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
            fprintf(stderr, "cwget: libcurl initialisation failed\n");
            o.drop();
            return 1;
        }

        for (int i = 0; i < (int)o.job_count(); i++) {
            Job job = o.job_at(i);
            int ok = dl.download_job(&o, &job, &res);
            if (ok) {
                ok_count++;
                if (o.json) {
                    this->print_json_result(&job, &res, 1);
                } else if (!o.quiet) {
                    if (res.skipped) {
                        printf("skipped '%s': file already exists\n", res.path);
                    } else if (res.already_complete) {
                        printf("already complete '%s' (%llu bytes)\n", res.path, res.bytes);
                    } else {
                        char speed[40];
                        double sp = res.seconds > 0.0005 ? (double)res.bytes / res.seconds : (double)res.bytes;
                        fmt.speed(sp, speed, sizeof(speed));
                        printf("saved '%s' (%llu bytes) in %.2fs (%s)\n", res.path, res.bytes, res.seconds, speed);
                    }
                }
            } else {
                fail_count++;
                if (res.exit_code > worst_exit)
                    worst_exit = res.exit_code;
                if (o.json)
                    this->print_json_result(&job, &res, 0);
                fprintf(stderr, "cwget: %s: %s\n", job.url,
                        res.error[0] != '\0' ? res.error : "download failed");
            }
            fflush(stdout);
            fflush(stderr);
        }
        if (o.job_count() > 1 && !o.quiet && !o.json)
            printf("finished: %d saved, %d failed\n", ok_count, fail_count);

        curl_global_cleanup();
        o.drop();
        if (fail_count > 0)
            return worst_exit != 0 ? worst_exit : 1;
        return 0;
    }
};

int main(int argc, char **argv) {
    App app = App();
    return app.run(argc, argv);
}
