/* cobs — C ABI for the macOS capture/encode bridge.
 *
 * The C+ side never touches Objective-C. This header is the contract between
 * the Modern C+ application and bridge.m (ScreenCaptureKit + VideoToolbox).
 */
#ifndef COBS_BRIDGE_H
#define COBS_BRIDGE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COBS_OK 0
#define COBS_ERR_USAGE (-1)
#define COBS_ERR_PERMISSION (-2)
#define COBS_ERR_CAPTURE (-3)
#define COBS_ERR_ENCODE (-4)

typedef struct {
    uint32_t display_id;      /* CGDirectDisplayID; 0 = main display */
    uint32_t window_id;       /* CGWindowID; 0 = capture the display instead */
    int32_t has_region;       /* 1 = crop the display to the region below (points) */
    int32_t rx, ry, rw, rh;   /* region in display points, top-left origin */
    int32_t fps;              /* capture frame rate, 1..120 */
    int32_t bitrate_bps;      /* average H.264 bitrate */
    int32_t keyint;           /* keyframe interval in frames */
    int32_t max_width;        /* 0 = native pixels, else downscale to <= max_width */
    int32_t cursor;           /* 1 = show the pointer */
    int32_t profile;          /* 0 = H.264 Main, 1 = H.264 High */
    int32_t exclude_window;   /* CGWindowID excluded from display capture, 0 none */
    int32_t preview_only;     /* 1 = only feed the live preview (no encoder) */
} cobs_capture_opts;

typedef struct {
    int64_t frames_captured;
    int64_t frames_encoded;
    int64_t frames_dropped;
    int64_t bytes_encoded;
    int32_t running;
    int32_t width;
    int32_t height;
    int32_t fps;
    int32_t error_count;
} cobs_capture_stats;

/* One encoded H.264 access unit in AVCC form (4-byte length-prefixed NALUs). */
typedef void (*cobs_video_sink)(void *user, const uint8_t *avcc, size_t len,
                                int64_t pts_us, int64_t dur_us, int is_key,
                                const uint8_t *sps, int sps_len,
                                const uint8_t *pps, int pps_len);

int cobs_platform_preflight(void);
int cobs_platform_request(void);

int cobs_capture_start(const cobs_capture_opts *opts, cobs_video_sink sink,
                       void *user, char *err, size_t errcap);
int cobs_capture_stop(void);
void cobs_capture_get_stats(cobs_capture_stats *out);

/* Live preview for the GUI: scaled BGRA frames pulled by the render loop. */
int cobs_preview_enable(int target_width);
int cobs_preview_pull(uint8_t *dst, size_t cap, int *w, int *h, uint32_t *seq);
void cobs_preview_disable(void);

/* Both return the would-be JSON length (like snprintf) and NUL-terminate. */
int cobs_list_displays_json(char *buf, size_t cap);
int cobs_list_windows_json(char *buf, size_t cap, int interactive_only);

/* Resolution helpers for the CLI (all return COBS_OK on success). */
int cobs_list_displays_resolve(int index, uint32_t *out_id);
int cobs_resolve_window(const char *query, uint32_t *out_id, char *err, size_t errcap);
int cobs_display_info(uint32_t display_id, int *px_w, int *px_h, int *pts_w, int *pts_h, double *scale);
uint32_t cobs_nswindow_number(void *nswindow);
int cobs_window_info(uint32_t window_id, int *pts_w, int *pts_h, double *scale, char *err, size_t errcap);

/* Encode synthetic frames without touching the screen (selftest/benchmark). */
int cobs_encode_selftest(int width, int height, int fps, int frames,
                         int bitrate, int profile, cobs_video_sink sink,
                         void *user, char *err, size_t errcap);

#ifdef __cplusplus
}
#endif

#endif /* COBS_BRIDGE_H */
