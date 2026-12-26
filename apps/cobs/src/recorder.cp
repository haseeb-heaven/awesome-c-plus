/* cobs — recording session: bridge video sink -> MP4 muxer or RTMP publisher. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "cplus/cplus.h"

#include "recorder.hp"

void rec_set_error(CobsRecorder *r, const char *msg) {
    if (r == NULL || msg == NULL) return;
    snprintf(r->last_err, sizeof(r->last_err), "%s", msg);
    r->failed = 1;
}

int rec_open_file(CobsRecorder *r, const char *path, int faststart, int overwrite,
                  int width, int height, int fps, char *err, size_t errcap) {
    if (r == NULL) return MP4_ERR_ARG;
    memset(r, 0, sizeof(*r));
    r->mode = COBS_REC_FILE;
    r->width = width;
    r->height = height;
    r->fps = fps;
    r->first_pts_us = -1;
    int rc = mp4_open(&r->mp4, path, faststart, overwrite, width, height, fps, err, errcap);
    if (rc != MP4_OK) return rc;
    return MP4_OK;
}

int rec_open_stream(CobsRecorder *r, const char *url, const char *key,
                    int width, int height, int fps, char *err, size_t errcap) {
    if (r == NULL) return RTMP_ERR_ARG;
    memset(r, 0, sizeof(*r));
    r->mode = COBS_REC_STREAM;
    r->width = width;
    r->height = height;
    r->fps = fps;
    r->first_pts_us = -1;
    r->rtmp = rtmp_connect(url, key, err, errcap);
    if (r->rtmp == NULL) return RTMP_ERR_NET;
    return RTMP_OK;
}

void rec_on_sample(void *user, const uint8_t *avcc, size_t len, int64_t pts_us,
                   int64_t dur_us, int is_key, const uint8_t *sps, int sps_len,
                   const uint8_t *pps, int pps_len) {
    CobsRecorder *r = (CobsRecorder *)user;
    if (r == NULL || r->failed) return;
    if (r->first_pts_us < 0) r->first_pts_us = pts_us;
    char err[256];
    err[0] = '\0';
    if (r->mode == COBS_REC_FILE) {
        if (mp4_write_sample(&r->mp4, avcc, len, pts_us, dur_us, is_key, sps, sps_len, pps, pps_len,
                             err, sizeof(err)) != MP4_OK) {
            rec_set_error(r, err[0] ? err : "muxer rejected a sample");
            __atomic_fetch_add(&r->errors, 1, __ATOMIC_RELAXED);
            return;
        }
    } else {
        if (r->rtmp == NULL) {
            rec_set_error(r, "stream is closed");
            return;
        }
        if (!r->avc_header_sent) {
            if (!is_key) {
                __atomic_fetch_add(&r->skipped, 1, __ATOMIC_RELAXED);
                return;
            }
            if (sps == NULL || pps == NULL || sps_len <= 0 || pps_len <= 0) {
                rec_set_error(r, "encoder produced no SPS/PPS for the stream header");
                __atomic_fetch_add(&r->errors, 1, __ATOMIC_RELAXED);
                return;
            }
            if (rtmp_send_avc_header(r->rtmp, sps, sps_len, pps, pps_len, err, sizeof(err)) != RTMP_OK) {
                rec_set_error(r, err[0] ? err : "failed to send the AVC header");
                __atomic_fetch_add(&r->errors, 1, __ATOMIC_RELAXED);
                return;
            }
            r->avc_header_sent = 1;
        }
        if (rtmp_send_video(r->rtmp, avcc, len, pts_us, is_key, err, sizeof(err)) != RTMP_OK) {
            rec_set_error(r, err[0] ? err : "failed to publish a video frame");
            __atomic_fetch_add(&r->errors, 1, __ATOMIC_RELAXED);
            return;
        }
        if ((r->frames & 31) == 0) rtmp_drain(r->rtmp);
    }
    __atomic_fetch_add(&r->frames, 1, __ATOMIC_RELAXED);
    if (is_key) __atomic_fetch_add(&r->keyframes, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&r->bytes, (int64_t)len, __ATOMIC_RELAXED);
    r->last_pts_us = pts_us;
}

int rec_close(CobsRecorder *r, char *err, size_t errcap) {
    if (r == NULL) return 0;
    int rc = 0;
    if (r->mode == COBS_REC_FILE) {
        if (r->mp4.fp != NULL) {
            rc = mp4_finalize(&r->mp4, err, errcap);
        }
    } else {
        if (r->rtmp != NULL) {
            rtmp_close(r->rtmp);
            r->rtmp = NULL;
        }
    }
    return rc;
}

double rec_elapsed_s(const CobsRecorder *r) {
    if (r == NULL || r->first_pts_us < 0) return 0.0;
    return (double)(r->last_pts_us - r->first_pts_us) / 1000000.0;
}
