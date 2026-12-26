/* cobs — macOS capture/encode bridge (Objective-C, C ABI).
 *
 * ScreenCaptureKit delivers CVPixelBuffers; VideoToolbox compresses them to
 * H.264 in AVCC form; the C+ application receives access units through a C
 * callback. No policy or container logic lives here.
 */
#import <Foundation/Foundation.h>
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <VideoToolbox/VideoToolbox.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Accelerate/Accelerate.h>

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#include "bridge.h"

@class CobsOutput;

/* ------------------------------------------------------------------ */
/* global capture state                                                */
/* ------------------------------------------------------------------ */

static SCStream *g_stream = nil;
static CobsOutput *g_output = nil;
static VTCompressionSessionRef g_vt = NULL;
static dispatch_queue_t g_queue = nil;
static cobs_video_sink g_sink = NULL;
static void *g_sink_user = NULL;

static volatile int g_running = 0;
static volatile int64_t g_frames_captured = 0;
static volatile int64_t g_frames_encoded = 0;
static volatile int64_t g_frames_dropped = 0;
static volatile int64_t g_bytes_encoded = 0;
static volatile int64_t g_error_count = 0;
static volatile int32_t g_out_w = 0;
static volatile int32_t g_out_h = 0;
static volatile int32_t g_fps = 30;
static int64_t g_last_pts_us = -1;
static CMTime g_first_pts = {0, 0, 0, 0};
static int g_have_first_pts = 0;
static char g_selftest_err[256];
static CVPixelBufferRef g_last_pb = NULL;

/* double-buffered preview */
static pthread_mutex_t g_pv_mu = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *g_pv_front = NULL;
static uint8_t *g_pv_back = NULL;
static size_t g_pv_cap = 0;
static int g_pv_w = 0, g_pv_h = 0;
static uint32_t g_pv_seq = 0;
static volatile int g_pv_target = 0;

static void cobs_set_error(char *err, size_t cap, NSString *msg) {
    if (err == NULL || cap == 0) return;
    const char *s = msg ? msg.UTF8String : "unknown error";
    snprintf(err, cap, "%s", s);
}

static int cobs_copy_out(NSString *s, char *buf, size_t cap) {
    const char *u = s.UTF8String;
    size_t n = strlen(u);
    if (buf != NULL && cap > 0) {
        size_t k = n < cap - 1 ? n : cap - 1;
        memcpy(buf, u, k);
        buf[k] = '\0';
    }
    return (int)n;
}

static NSString *cobs_json_escape(NSString *s) {
    NSMutableString *o = [NSMutableString stringWithCapacity:s.length + 8];
    for (NSUInteger i = 0; i < s.length; i++) {
        unichar c = [s characterAtIndex:i];
        switch (c) {
            case '"': [o appendString:@"\\\""]; break;
            case '\\': [o appendString:@"\\\\"]; break;
            case '\n': [o appendString:@"\\n"]; break;
            case '\r': [o appendString:@"\\r"]; break;
            case '\t': [o appendString:@"\\t"]; break;
            default:
                if (c < 0x20) [o appendFormat:@"\\u%04x", (unsigned)c];
                else [o appendFormat:@"%C", c];
        }
    }
    return o;
}

static SCShareableContent *cobs_fetch_content(double timeout_sec, NSError **out_err) {
    __block SCShareableContent *content = nil;
    __block NSError *err = nil;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent *c, NSError *e) {
        content = c;
        err = e;
        dispatch_semaphore_signal(sem);
    }];
    long rc = dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(timeout_sec * NSEC_PER_SEC)));
    if (rc != 0) {
        if (out_err) *out_err = [NSError errorWithDomain:@"cobs" code:1
                                                userInfo:@{NSLocalizedDescriptionKey: @"timed out listing shareable content"}];
        return nil;
    }
    if (out_err) *out_err = err;
    return content;
}

static NSString *cobs_display_name(uint32_t display_id) {
    for (NSScreen *s in NSScreen.screens) {
        NSNumber *num = [s.deviceDescription objectForKey:@"NSScreenNumber"];
        if (num != nil && num.unsignedIntValue == display_id) return s.localizedName ?: @"Display";
    }
    return @"Display";
}

static CGDirectDisplayID cobs_display_for_rect(CGRect r) {
    (void)NSScreen.screens;
    CGDirectDisplayID ids[8];
    uint32_t count = 0;
    if (CGGetDisplaysWithRect(r, 8, ids, &count) == kCGErrorSuccess && count > 0) return ids[0];
    return CGMainDisplayID();
}

static double cobs_display_scale(uint32_t display_id) {
    for (NSScreen *s in NSScreen.screens) {
        NSNumber *num = [s.deviceDescription objectForKey:@"NSScreenNumber"];
        if (num != nil && num.unsignedIntValue == display_id) {
            double f = s.backingScaleFactor;
            return f > 1.0 ? f : 1.0;
        }
    }
    NSScreen *main_screen = NSScreen.mainScreen;
    double f = main_screen ? main_screen.backingScaleFactor : 1.0;
    return f > 1.0 ? f : 1.0;
}

/* ------------------------------------------------------------------ */
/* VideoToolbox                                                        */
/* ------------------------------------------------------------------ */

static void cobs_vt_callback(void *outputCallbackRefCon, void *sourceFrameRefCon,
                             OSStatus status, VTEncodeInfoFlags infoFlags,
                             CMSampleBufferRef sbuf) {
    (void)outputCallbackRefCon;
    (void)sourceFrameRefCon;
    (void)infoFlags;
    @autoreleasepool {
        if (status != noErr || sbuf == NULL) {
            __atomic_fetch_add(&g_error_count, 1, __ATOMIC_RELAXED);
            return;
        }
        cobs_video_sink sink = g_sink;
        if (sink == NULL) return;
        CMBlockBufferRef bb = CMSampleBufferGetDataBuffer(sbuf);
        if (bb == NULL) return;
        size_t total = 0;
        char *ptr = NULL;
        OSStatus st = CMBlockBufferGetDataPointer(bb, 0, NULL, &total, &ptr);
        if (st != noErr || ptr == NULL || total == 0) return;

        int is_key = 1;
        CFArrayRef att = CMSampleBufferGetSampleAttachmentsArray(sbuf, false);
        if (att != NULL && CFArrayGetCount(att) > 0) {
            CFDictionaryRef d = CFArrayGetValueAtIndex(att, 0);
            CFBooleanRef not_sync = CFDictionaryGetValue(d, kCMSampleAttachmentKey_NotSync);
            if (not_sync != NULL && CFBooleanGetValue(not_sync)) is_key = 0;
        }

        const uint8_t *sps = NULL, *pps = NULL;
        size_t sps_len = 0, pps_len = 0;
        CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sbuf);
        if (fmt != NULL) {
            if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, 0, &sps, &sps_len, NULL, NULL) != noErr) {
                sps = NULL;
                sps_len = 0;
            }
            if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, 1, &pps, &pps_len, NULL, NULL) != noErr) {
                pps = NULL;
                pps_len = 0;
            }
        }

        CMTime pts = CMSampleBufferGetPresentationTimeStamp(sbuf);
        CMTime dur = CMSampleBufferGetDuration(sbuf);
        int64_t pts_us = (int64_t)llround(CMTimeGetSeconds(pts) * 1000000.0);
        int64_t dur_us = (int64_t)llround(CMTimeGetSeconds(dur) * 1000000.0);
        if (dur_us <= 0) dur_us = 1000000 / (g_fps > 0 ? g_fps : 30);

        __atomic_fetch_add(&g_frames_encoded, 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_bytes_encoded, (int64_t)total, __ATOMIC_RELAXED);
        sink(g_sink_user, (const uint8_t *)ptr, total, pts_us, dur_us, is_key,
             sps, (int)sps_len, pps, (int)pps_len);
    }
}

static VTCompressionSessionRef cobs_vt_create(int width, int height, int fps,
                                              int bitrate, int keyint, int profile,
                                              char *err, size_t errcap) {
    VTCompressionSessionRef session = NULL;
    NSDictionary *spec = @{
        (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
        (id)kCVPixelBufferWidthKey : @(width),
        (id)kCVPixelBufferHeightKey : @(height),
    };
    OSStatus st = VTCompressionSessionCreate(kCFAllocatorDefault, (int32_t)width, (int32_t)height,
                                             kCMVideoCodecType_H264, (__bridge CFDictionaryRef)spec,
                                             NULL, NULL, cobs_vt_callback, NULL, &session);
    if (st != noErr || session == NULL) {
        if (err && errcap) snprintf(err, errcap, "VideoToolbox session create failed (%d)", (int)st);
        return NULL;
    }
    VTSessionSetProperty(session, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_ProfileLevel,
                         profile == 1 ? kVTProfileLevel_H264_High_AutoLevel
                                      : kVTProfileLevel_H264_Main_AutoLevel);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
    NSNumber *n_fps = @(fps);
    NSNumber *n_key = @(keyint);
    NSNumber *n_bitrate = @(bitrate);
    NSNumber *n_keydur = @(2);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_ExpectedFrameRate, (__bridge CFNumberRef)n_fps);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_MaxKeyFrameInterval, (__bridge CFNumberRef)n_key);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration, (__bridge CFNumberRef)n_keydur);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_AverageBitRate, (__bridge CFNumberRef)n_bitrate);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_DataRateLimits,
                         (__bridge CFArrayRef)@[ @((double)(bitrate / 8)), @(1.0) ]);
    VTCompressionSessionPrepareToEncodeFrames(session);
    return session;
}

/* ------------------------------------------------------------------ */
/* preview                                                             */
/* ------------------------------------------------------------------ */

static void cobs_preview_emit(CVPixelBufferRef pb) {
    int target = __atomic_load_n(&g_pv_target, __ATOMIC_RELAXED);
    if (target <= 0) return;
    if (CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return;
    int sw = (int)CVPixelBufferGetWidth(pb);
    int sh = (int)CVPixelBufferGetHeight(pb);
    size_t sstride = CVPixelBufferGetBytesPerRow(pb);
    uint8_t *sdata = (uint8_t *)CVPixelBufferGetBaseAddress(pb);
    if (sdata == NULL || sw <= 0 || sh <= 0) {
        CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
        return;
    }
    int tw = target < sw ? target : sw;
    int th = (int)(((int64_t)sh * tw) / sw);
    th &= ~1;
    if (th < 2) th = 2;
    size_t need = (size_t)tw * (size_t)th * 4u;

    pthread_mutex_lock(&g_pv_mu);
    if (g_pv_cap < need) {
        free(g_pv_front);
        free(g_pv_back);
        g_pv_front = (uint8_t *)malloc(need);
        g_pv_back = (uint8_t *)malloc(need);
        g_pv_cap = (g_pv_front != NULL && g_pv_back != NULL) ? need : 0;
    }
    if (g_pv_cap >= need && g_pv_back != NULL) {
        vImage_Buffer src = { sdata, (vImagePixelCount)sh, (vImagePixelCount)sw, sstride };
        vImage_Buffer dst = { g_pv_back, (vImagePixelCount)th, (vImagePixelCount)tw, (size_t)tw * 4u };
        if (vImageScale_ARGB8888(&src, &dst, NULL, kvImageNoFlags) == kvImageNoError) {
            uint8_t *tmp = g_pv_front;
            g_pv_front = g_pv_back;
            g_pv_back = tmp;
            g_pv_w = tw;
            g_pv_h = th;
            g_pv_seq++;
        }
    }
    pthread_mutex_unlock(&g_pv_mu);
    CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
}

int cobs_preview_enable(int target_width) {
    if (target_width < 16) target_width = 320;
    if (target_width > 4096) target_width = 4096;
    __atomic_store_n(&g_pv_target, target_width, __ATOMIC_RELAXED);
    return COBS_OK;
}

int cobs_preview_pull(uint8_t *dst, size_t cap, int *w, int *h, uint32_t *seq) {
    int rc = 0;
    pthread_mutex_lock(&g_pv_mu);
    if (g_pv_seq != *seq && g_pv_front != NULL && g_pv_w > 0 && g_pv_h > 0) {
        size_t need = (size_t)g_pv_w * (size_t)g_pv_h * 4u;
        if (need <= cap) {
            memcpy(dst, g_pv_front, need);
            *w = g_pv_w;
            *h = g_pv_h;
            *seq = g_pv_seq;
            rc = 1;
        } else {
            rc = -1;
        }
    }
    pthread_mutex_unlock(&g_pv_mu);
    return rc;
}

void cobs_preview_disable(void) {
    __atomic_store_n(&g_pv_target, 0, __ATOMIC_RELAXED);
    pthread_mutex_lock(&g_pv_mu);
    free(g_pv_front);
    free(g_pv_back);
    g_pv_front = NULL;
    g_pv_back = NULL;
    g_pv_cap = 0;
    g_pv_w = 0;
    g_pv_h = 0;
    g_pv_seq = 0;
    pthread_mutex_unlock(&g_pv_mu);
}

/* ------------------------------------------------------------------ */
/* capture                                                             */
/* ------------------------------------------------------------------ */

@interface CobsOutput : NSObject <SCStreamOutput, SCStreamDelegate>
@end

@implementation CobsOutput
- (void)encodeBuffer:(CVPixelBufferRef)pb at:(CMTime)pts {
    VTCompressionSessionRef session = g_vt;
    if (session == NULL) return;
    if (!g_have_first_pts) {
        g_first_pts = pts;
        g_have_first_pts = 1;
    }
    int64_t us = (int64_t)llround(CMTimeGetSeconds(CMTimeSubtract(pts, g_first_pts)) * 1000000.0);
    if (us < 0) us = 0;
    if (us <= g_last_pts_us) us = g_last_pts_us + 1;
    g_last_pts_us = us;

    int fps = __atomic_load_n(&g_fps, __ATOMIC_RELAXED);
    if (fps <= 0) fps = 30;
    CMTime cpts = CMTimeMake(us, 1000000);
    CMTime cdur = CMTimeMake(1000000 / fps, 1000000);
    OSStatus st = VTCompressionSessionEncodeFrame(session, pb, cpts, cdur, NULL, NULL, NULL);
    if (st != noErr) __atomic_fetch_add(&g_error_count, 1, __ATOMIC_RELAXED);
}

- (void)stream:(SCStream *)stream didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer ofType:(SCStreamOutputType)type {
    (void)stream;
    if (type != SCStreamOutputTypeScreen) return;
    @autoreleasepool {
        if (!g_running) return;
        int status = (int)SCFrameStatusComplete;
        CFArrayRef att = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
        if (att != NULL && CFArrayGetCount(att) > 0) {
            NSDictionary *d = (__bridge NSDictionary *)CFArrayGetValueAtIndex(att, 0);
            NSNumber *st_num = d[(id)SCStreamFrameInfoStatus];
            if (st_num != nil) status = st_num.intValue;
        }
        CMTime pts = CMSampleBufferGetPresentationTimeStamp(sampleBuffer);
        if (!CMTIME_IS_VALID(pts)) pts = CMClockGetTime(CMClockGetHostTimeClock());

        if (status == SCFrameStatusIdle) {
            /* The screen did not change: repeat the last pixel buffer so the
             * stream stays at the requested constant frame rate. */
            CVPixelBufferRef last = g_last_pb;
            if (last != NULL && g_vt != NULL) {
                __atomic_fetch_add(&g_frames_captured, 1, __ATOMIC_RELAXED);
                [self encodeBuffer:last at:pts];
            } else {
                __atomic_fetch_add(&g_frames_dropped, 1, __ATOMIC_RELAXED);
            }
            return;
        }
        if (status != SCFrameStatusComplete) {
            __atomic_fetch_add(&g_frames_dropped, 1, __ATOMIC_RELAXED);
            return;
        }
        CVPixelBufferRef pb = CMSampleBufferGetImageBuffer(sampleBuffer);
        if (pb == NULL) return;
        CVPixelBufferRetain(pb);
        if (g_last_pb != NULL) CVPixelBufferRelease(g_last_pb);
        g_last_pb = pb;
        __atomic_fetch_add(&g_frames_captured, 1, __ATOMIC_RELAXED);

        cobs_preview_emit(pb);
        [self encodeBuffer:pb at:pts];
    }
}
- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    (void)stream;
    if (error != nil) {
        __atomic_fetch_add(&g_error_count, 1, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&g_running, 0, __ATOMIC_RELAXED);
}
@end

int cobs_platform_preflight(void) {
    return CGPreflightScreenCaptureAccess() ? 1 : 0;
}

int cobs_platform_request(void) {
    return CGRequestScreenCaptureAccess() ? 1 : 0;
}

void cobs_capture_get_stats(cobs_capture_stats *out) {
    if (out == NULL) return;
    out->frames_captured = __atomic_load_n(&g_frames_captured, __ATOMIC_RELAXED);
    out->frames_encoded = __atomic_load_n(&g_frames_encoded, __ATOMIC_RELAXED);
    out->frames_dropped = __atomic_load_n(&g_frames_dropped, __ATOMIC_RELAXED);
    out->bytes_encoded = __atomic_load_n(&g_bytes_encoded, __ATOMIC_RELAXED);
    out->running = __atomic_load_n(&g_running, __ATOMIC_RELAXED);
    out->width = __atomic_load_n(&g_out_w, __ATOMIC_RELAXED);
    out->height = __atomic_load_n(&g_out_h, __ATOMIC_RELAXED);
    out->fps = __atomic_load_n(&g_fps, __ATOMIC_RELAXED);
    out->error_count = (int32_t)__atomic_load_n(&g_error_count, __ATOMIC_RELAXED);
}

static int cobs_next_even(int v) {
    return (v + 1) & ~1;
}

int cobs_capture_start(const cobs_capture_opts *opts, cobs_video_sink sink, void *user,
                       char *err, size_t errcap) {
    if (err != NULL && errcap > 0) err[0] = '\0';
    if (opts == NULL || (sink == NULL && !opts->preview_only)) {
        cobs_set_error(err, errcap, @"invalid arguments");
        return COBS_ERR_USAGE;
    }
    if (__atomic_load_n(&g_running, __ATOMIC_RELAXED)) {
        cobs_set_error(err, errcap, @"capture already running");
        return COBS_ERR_USAGE;
    }
    int fps = opts->fps > 0 ? opts->fps : 30;
    if (fps < 1 || fps > 120) {
        cobs_set_error(err, errcap, @"fps out of range (1..120)");
        return COBS_ERR_USAGE;
    }
    if (opts->bitrate_bps < 50000) {
        cobs_set_error(err, errcap, @"bitrate too low");
        return COBS_ERR_USAGE;
    }
    if (!CGPreflightScreenCaptureAccess()) {
        cobs_set_error(err, errcap, @"Screen Recording permission is not granted");
        return COBS_ERR_PERMISSION;
    }

    @autoreleasepool {
        NSError *ferr = nil;
        SCShareableContent *content = cobs_fetch_content(10.0, &ferr);
        if (content == nil) {
            NSString *msg = ferr != nil ? ferr.localizedDescription : @"cannot list shareable content";
            cobs_set_error(err, errcap, [NSString stringWithFormat:@"ScreenCaptureKit: %@", msg]);
            return COBS_ERR_CAPTURE;
        }

        SCContentFilter *filter = nil;
        SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
        int out_w = 0, out_h = 0;
        double scale = 1.0;

        if (opts->window_id != 0) {
            SCWindow *win = nil;
            for (SCWindow *w in content.windows) {
                if (w.windowID == opts->window_id) { win = w; break; }
            }
            if (win == nil) {
                cobs_set_error(err, errcap, [NSString stringWithFormat:@"window %u is not capturable (closed, minimized, or another Space)", opts->window_id]);
                return COBS_ERR_CAPTURE;
            }
            filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:win];
            scale = cobs_display_scale(cobs_display_for_rect(win.frame));
            CGFloat fw = win.frame.size.width, fh = win.frame.size.height;
            if (fw < 16 || fh < 16) {
                cobs_set_error(err, errcap, @"window is too small to capture");
                return COBS_ERR_CAPTURE;
            }
            out_w = cobs_next_even((int)llround(fw * scale));
            out_h = cobs_next_even((int)llround(fh * scale));
        } else {
            SCDisplay *display = nil;
            if (opts->display_id == 0) {
                display = content.displays.firstObject;
            } else {
                for (SCDisplay *d in content.displays) {
                    if (d.displayID == opts->display_id) { display = d; break; }
                }
            }
            if (display == nil) {
                cobs_set_error(err, errcap, [NSString stringWithFormat:@"display %u not found", opts->display_id]);
                return COBS_ERR_CAPTURE;
            }
            scale = cobs_display_scale(display.displayID);
            NSMutableArray *exclude = [NSMutableArray array];
            if (opts->exclude_window != 0) {
                for (SCWindow *w in content.windows) {
                    if ((int32_t)w.windowID == opts->exclude_window) { [exclude addObject:w]; break; }
                }
            }
            filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:exclude];
            CGFloat dw = (CGFloat)display.width, dh = (CGFloat)display.height;
            if (opts->has_region) {
                CGFloat rx = (CGFloat)opts->rx, ry = (CGFloat)opts->ry;
                CGFloat rw = (CGFloat)opts->rw, rh = (CGFloat)opts->rh;
                if (rw < 1 || rh < 1) {
                    cobs_set_error(err, errcap, @"region has zero size");
                    return COBS_ERR_USAGE;
                }
                if (rx < 0 || ry < 0 || rx + rw > dw + 0.5 || ry + rh > dh + 0.5) {
                    cobs_set_error(err, errcap, [NSString stringWithFormat:@"region is outside the %dx%d point display", (int)dw, (int)dh]);
                    return COBS_ERR_USAGE;
                }
                cfg.sourceRect = CGRectMake(rx, ry, rw, rh);
                out_w = cobs_next_even((int)llround(rw * scale));
                out_h = cobs_next_even((int)llround(rh * scale));
            } else {
                out_w = cobs_next_even((int)llround(dw * scale));
                out_h = cobs_next_even((int)llround(dh * scale));
            }
        }

        if (opts->max_width > 0 && out_w > opts->max_width) {
            double factor = (double)opts->max_width / (double)out_w;
            out_w = cobs_next_even((int)llround(out_w * factor));
            out_h = cobs_next_even((int)llround(out_h * factor));
        }
        if (out_w < 16 || out_h < 16) {
            cobs_set_error(err, errcap, @"computed output is too small (minimum 16x16)");
            return COBS_ERR_USAGE;
        }
        if (out_w > 8192 || out_h > 8192) {
            cobs_set_error(err, errcap, @"computed output exceeds 8192x8192");
            return COBS_ERR_USAGE;
        }

        cfg.width = (size_t)out_w;
        cfg.height = (size_t)out_h;
        cfg.minimumFrameInterval = CMTimeMake(1, (int32_t)fps);
        cfg.queueDepth = 5;
        cfg.pixelFormat = kCVPixelFormatType_32BGRA;
        cfg.colorSpaceName = kCGColorSpaceSRGB;
        cfg.showsCursor = opts->cursor ? YES : NO;
        cfg.scalesToFit = YES;
        cfg.capturesAudio = NO;
        cfg.shouldBeOpaque = YES;

        g_sink = sink;
        g_sink_user = user;
        __atomic_store_n(&g_frames_captured, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_frames_encoded, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_frames_dropped, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_bytes_encoded, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_error_count, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_out_w, out_w, __ATOMIC_RELAXED);
        __atomic_store_n(&g_out_h, out_h, __ATOMIC_RELAXED);
        __atomic_store_n(&g_fps, fps, __ATOMIC_RELAXED);
        g_last_pts_us = -1;
        g_have_first_pts = 0;
        if (g_last_pb != NULL) {
            CVPixelBufferRelease(g_last_pb);
            g_last_pb = NULL;
        }

        if (opts->preview_only) {
            g_vt = NULL;
        } else {
            int keyint = opts->keyint > 0 ? opts->keyint : fps * 2;
            g_vt = cobs_vt_create(out_w, out_h, fps, opts->bitrate_bps, keyint, opts->profile, err, errcap);
            if (g_vt == NULL) {
                g_sink = NULL;
                g_sink_user = NULL;
                return COBS_ERR_ENCODE;
            }
        }

        g_queue = dispatch_queue_create("com.cobs.capture", DISPATCH_QUEUE_SERIAL);
        g_stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:nil];
        g_output = [[CobsOutput alloc] init];
        NSError *aerr = nil;
        if (![g_stream addStreamOutput:g_output type:SCStreamOutputTypeScreen sampleHandlerQueue:g_queue error:&aerr]) {
            cobs_set_error(err, errcap, [NSString stringWithFormat:@"ScreenCaptureKit output: %@",
                                         aerr != nil ? aerr.localizedDescription : @"unknown error"]);
            if (g_vt != NULL) CFRelease(g_vt);
            g_vt = NULL;
            g_stream = nil;
            g_output = nil;
            g_sink = NULL;
            g_sink_user = NULL;
            return COBS_ERR_CAPTURE;
        }

        __atomic_store_n(&g_running, 1, __ATOMIC_RELAXED);
        __block NSError *serr = nil;
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        [g_stream startCaptureWithCompletionHandler:^(NSError *e) {
            serr = e;
            dispatch_semaphore_signal(sem);
        }];
        long rc = dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 10LL * NSEC_PER_SEC));
        if (rc != 0 || serr != nil) {
            NSString *msg = rc != 0 ? @"timed out starting capture"
                                    : (serr.localizedDescription ?: @"unknown error");
            cobs_set_error(err, errcap, [NSString stringWithFormat:@"ScreenCaptureKit start: %@", msg]);
            __atomic_store_n(&g_running, 0, __ATOMIC_RELAXED);
            [g_stream stopCaptureWithCompletionHandler:^(NSError *e2) { (void)e2; }];
            if (g_vt != NULL) CFRelease(g_vt);
            g_vt = NULL;
            g_stream = nil;
            g_output = nil;
            g_sink = NULL;
            g_sink_user = NULL;
            return COBS_ERR_CAPTURE;
        }
        return COBS_OK;
    }
}

int cobs_capture_stop(void) {
    if (g_stream == nil && g_vt == NULL) return COBS_OK;
    @autoreleasepool {
        if (g_stream != nil) {
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [g_stream stopCaptureWithCompletionHandler:^(NSError *e) {
                (void)e;
                dispatch_semaphore_signal(sem);
            }];
            dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5LL * NSEC_PER_SEC));
            if (g_output != nil) {
                NSError *rerr = nil;
                [g_stream removeStreamOutput:g_output type:SCStreamOutputTypeScreen error:&rerr];
            }
        }
        if (g_vt != NULL) {
            VTCompressionSessionCompleteFrames(g_vt, kCMTimeInvalid);
            VTCompressionSessionInvalidate(g_vt);
            CFRelease(g_vt);
            g_vt = NULL;
        }
        g_stream = nil;
        g_output = nil;
        g_queue = nil;
        if (g_last_pb != NULL) {
            CVPixelBufferRelease(g_last_pb);
            g_last_pb = NULL;
        }
        __atomic_store_n(&g_running, 0, __ATOMIC_RELAXED);
        g_sink = NULL;
        g_sink_user = NULL;
    }
    return COBS_OK;
}

/* ------------------------------------------------------------------ */
/* enumeration                                                         */
/* ------------------------------------------------------------------ */

int cobs_list_displays_json(char *buf, size_t cap) {
    @autoreleasepool {
        NSError *ferr = nil;
        SCShareableContent *content = cobs_fetch_content(10.0, &ferr);
        if (content == nil) {
            NSString *msg = ferr != nil ? ferr.localizedDescription : @"cannot list displays";
            NSString *s = [NSString stringWithFormat:@"{\"ok\":false,\"error\":\"%@\"}", cobs_json_escape(msg)];
            return cobs_copy_out(s, buf, cap);
        }
        NSMutableString *j = [NSMutableString stringWithString:@"{\"ok\":true,\"displays\":["];
        uint32_t main_id = CGMainDisplayID();
        NSUInteger idx = 0;
        for (SCDisplay *d in content.displays) {
            double scale = cobs_display_scale(d.displayID);
            CGFloat dw = (CGFloat)d.width, dh = (CGFloat)d.height;
            if (idx > 0) [j appendString:@","];
            [j appendFormat:@"{\"index\":%lu,\"id\":%u,\"name\":\"%@\",\"width\":%d,\"height\":%d,\"points_w\":%d,\"points_h\":%d,\"scale\":%.2f,\"main\":%@}",
             (unsigned long)idx, d.displayID, cobs_json_escape(cobs_display_name(d.displayID)),
             cobs_next_even((int)llround(dw * scale)), cobs_next_even((int)llround(dh * scale)),
             (int)llround(dw), (int)llround(dh), scale,
             (d.displayID == main_id ? @"true" : @"false")];
            idx++;
        }
        [j appendString:@"]}"];
        return cobs_copy_out(j, buf, cap);
    }
}

int cobs_list_windows_json(char *buf, size_t cap, int interactive_only) {
    @autoreleasepool {
        NSError *ferr = nil;
        SCShareableContent *content = cobs_fetch_content(10.0, &ferr);
        if (content == nil) {
            NSString *msg = ferr != nil ? ferr.localizedDescription : @"cannot list windows";
            NSString *s = [NSString stringWithFormat:@"{\"ok\":false,\"error\":\"%@\"}", cobs_json_escape(msg)];
            return cobs_copy_out(s, buf, cap);
        }
        NSMutableString *j = [NSMutableString stringWithString:@"{\"ok\":true,\"windows\":["];
        NSUInteger idx = 0;
        for (SCWindow *w in content.windows) {
            if (w.frame.size.width < 48 || w.frame.size.height < 48) continue;
            if (interactive_only && w.windowLayer != 0) continue;
            if (w.owningApplication == nil) continue;
            NSString *app = w.owningApplication.applicationName ?: @"";
            NSString *title = w.title ?: @"";
            if (interactive_only && title.length == 0) continue;
            if (idx > 0) [j appendString:@","];
            [j appendFormat:@"{\"index\":%lu,\"id\":%u,\"app\":\"%@\",\"title\":\"%@\",\"pid\":%d,\"layer\":%ld,\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d,\"onscreen\":%@,\"display\":%u}",
             (unsigned long)idx, w.windowID,
             cobs_json_escape(app), cobs_json_escape(title),
             w.owningApplication.processID, (long)w.windowLayer,
             (int)llround(w.frame.origin.x), (int)llround(w.frame.origin.y),
             (int)llround(w.frame.size.width), (int)llround(w.frame.size.height),
             (w.isOnScreen ? @"true" : @"false"), cobs_display_for_rect(w.frame)];
            idx++;
        }
        [j appendString:@"]}"];
        return cobs_copy_out(j, buf, cap);
    }
}

/* ------------------------------------------------------------------ */
/* resolution helpers                                                  */
/* ------------------------------------------------------------------ */

int cobs_list_displays_resolve(int index, uint32_t *out_id) {
    @autoreleasepool {
        NSError *ferr = nil;
        SCShareableContent *content = cobs_fetch_content(8.0, &ferr);
        if (content == nil) return COBS_ERR_CAPTURE;
        NSUInteger count = content.displays.count;
        if (count == 0) return COBS_ERR_CAPTURE;
        if (index < 0) {
            *out_id = content.displays.firstObject.displayID;
            return COBS_OK;
        }
        if ((NSUInteger)index >= count) return COBS_ERR_USAGE;
        *out_id = content.displays[(NSUInteger)index].displayID;
        return COBS_OK;
    }
}

uint32_t cobs_nswindow_number(void *nswindow) {
    if (nswindow == NULL) return 0;
    NSWindow *w = (__bridge NSWindow *)nswindow;
    return (uint32_t)[w windowNumber];
}

int cobs_display_info(uint32_t display_id, int *px_w, int *px_h, int *pts_w, int *pts_h, double *scale) {
    @autoreleasepool {
        NSError *ferr = nil;
        SCShareableContent *content = cobs_fetch_content(8.0, &ferr);
        if (content == nil) return COBS_ERR_CAPTURE;
        SCDisplay *found = nil;
        if (display_id == 0) {
            found = content.displays.firstObject;
        } else {
            for (SCDisplay *d in content.displays) {
                if (d.displayID == display_id) { found = d; break; }
            }
        }
        if (found == nil) return COBS_ERR_USAGE;
        double s = cobs_display_scale(found.displayID);
        int pw = (int)found.width, ph = (int)found.height;
        if (pts_w) *pts_w = pw;
        if (pts_h) *pts_h = ph;
        if (scale) *scale = s;
        if (px_w) *px_w = cobs_next_even((int)llround((CGFloat)pw * s));
        if (px_h) *px_h = cobs_next_even((int)llround((CGFloat)ph * s));
        return COBS_OK;
    }
}

int cobs_window_info(uint32_t window_id, int *pts_w, int *pts_h, double *scale, char *err, size_t errcap) {
    @autoreleasepool {
        NSError *ferr = nil;
        SCShareableContent *content = cobs_fetch_content(8.0, &ferr);
        if (content == nil) {
            cobs_set_error(err, errcap, @"ScreenCaptureKit is unavailable");
            return COBS_ERR_CAPTURE;
        }
        SCWindow *found = nil;
        for (SCWindow *w in content.windows) {
            if (w.windowID == window_id) { found = w; break; }
        }
        if (found == nil) {
            cobs_set_error(err, errcap, [NSString stringWithFormat:@"window %u is not capturable", window_id]);
            return COBS_ERR_USAGE;
        }
        if (pts_w) *pts_w = (int)llround(found.frame.size.width);
        if (pts_h) *pts_h = (int)llround(found.frame.size.height);
        if (scale) *scale = cobs_display_scale(cobs_display_for_rect(found.frame));
        return COBS_OK;
    }
}

int cobs_resolve_window(const char *query, uint32_t *out_id, char *err, size_t errcap) {
    @autoreleasepool {
        if (query == NULL || query[0] == '\0') {
            cobs_set_error(err, errcap, @"empty window query");
            return COBS_ERR_USAGE;
        }
        NSString *q = [NSString stringWithUTF8String:query];
        BOOL numeric = q.length > 0;
        for (NSUInteger i = 0; i < q.length; i++) {
            unichar c = [q characterAtIndex:i];
            if (c < '0' || c > '9') { numeric = NO; break; }
        }
        if (numeric) {
            *out_id = (uint32_t)q.intValue;
            return COBS_OK;
        }
        NSError *ferr = nil;
        SCShareableContent *content = cobs_fetch_content(8.0, &ferr);
        if (content == nil) {
            cobs_set_error(err, errcap, @"ScreenCaptureKit is unavailable");
            return COBS_ERR_CAPTURE;
        }
        NSMutableArray<SCWindow *> *hits = [NSMutableArray array];
        for (SCWindow *w in content.windows) {
            if (w.frame.size.width < 48 || w.frame.size.height < 48) continue;
            NSString *app = w.owningApplication.applicationName ?: @"";
            NSString *title = w.title ?: @"";
            if ([app localizedCaseInsensitiveContainsString:q] ||
                [title localizedCaseInsensitiveContainsString:q]) {
                if (w.isOnScreen) [hits addObject:w];
            }
        }
        if (hits.count == 0) {
            cobs_set_error(err, errcap, [NSString stringWithFormat:@"no on-screen window matches \"%@\"", q]);
            return COBS_ERR_USAGE;
        }
        SCWindow *best = hits.firstObject;
        for (SCWindow *w in hits) {
            CGFloat a = w.frame.size.width * w.frame.size.height;
            CGFloat b = best.frame.size.width * best.frame.size.height;
            if (a > b) best = w;
        }
        *out_id = best.windowID;
        return COBS_OK;
    }
}

/* ------------------------------------------------------------------ */
/* encoder selftest: synthetic frames through VideoToolbox            */
/* ------------------------------------------------------------------ */

static void cobs_fill_test_frame(uint8_t *px, int w, int h, size_t stride, int i, int frames) {
    for (int y = 0; y < h; y++) {
        uint8_t *row = px + (size_t)y * stride;
        for (int x = 0; x < w; x++) {
            int phase = (x + y + i * 7) & 255;
            row[x * 4 + 0] = (uint8_t)((x * 255 / (w > 0 ? w : 1) + i * 3) & 255);
            row[x * 4 + 1] = (uint8_t)((y * 255 / (h > 0 ? h : 1) + i * 5) & 255);
            row[x * 4 + 2] = (uint8_t)phase;
            row[x * 4 + 3] = 255;
        }
    }
    int box = w / 8;
    int bx = (int)(((int64_t)(w - box) * i) / (frames > 1 ? frames - 1 : 1));
    int by = (int)(((int64_t)(h - box) * i) / (frames > 1 ? frames - 1 : 1));
    for (int y = by; y < by + box && y < h; y++) {
        uint8_t *row = px + (size_t)y * stride;
        for (int x = bx; x < bx + box && x < w; x++) {
            row[x * 4 + 0] = 250;
            row[x * 4 + 1] = 250;
            row[x * 4 + 2] = 250;
            row[x * 4 + 3] = 255;
        }
    }
}

int cobs_encode_selftest(int width, int height, int fps, int frames, int bitrate,
                         int profile, cobs_video_sink sink, void *user,
                         char *err, size_t errcap) {
    if (err != NULL && errcap > 0) err[0] = '\0';
    if (width < 16 || height < 16 || (width & 1) || (height & 1) || frames < 1 || fps < 1) {
        cobs_set_error(err, errcap, @"invalid selftest parameters");
        return COBS_ERR_USAGE;
    }
    if (__atomic_load_n(&g_running, __ATOMIC_RELAXED)) {
        cobs_set_error(err, errcap, @"capture is running");
        return COBS_ERR_USAGE;
    }
    @autoreleasepool {
        g_selftest_err[0] = '\0';
        cobs_video_sink prev_sink = g_sink;
        void *prev_user = g_sink_user;
        g_sink = sink;
        g_sink_user = user;
        g_last_pts_us = 0;
        __atomic_store_n(&g_fps, fps, __ATOMIC_RELAXED);
        __atomic_store_n(&g_error_count, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_out_w, width, __ATOMIC_RELAXED);
        __atomic_store_n(&g_out_h, height, __ATOMIC_RELAXED);

        int keyint = fps * 2;
        VTCompressionSessionRef session = cobs_vt_create(width, height, fps, bitrate, keyint, profile, err, errcap);
        if (session == NULL) {
            g_sink = prev_sink;
            g_sink_user = prev_user;
            return COBS_ERR_ENCODE;
        }
        g_vt = session;

        size_t stride = (size_t)width * 4u;
        size_t bytes = stride * (size_t)height;
        uint8_t *px = (uint8_t *)malloc(bytes);
        if (px == NULL) {
            VTCompressionSessionInvalidate(session);
            CFRelease(session);
            g_vt = NULL;
            g_sink = prev_sink;
            g_sink_user = prev_user;
            cobs_set_error(err, errcap, @"out of memory");
            return COBS_ERR_ENCODE;
        }
        int64_t frame_us = 1000000 / fps;
        int rc = COBS_OK;
        for (int i = 0; i < frames; i++) {
            cobs_fill_test_frame(px, width, height, stride, i, frames);
            CVPixelBufferRef pb = NULL;
            CVReturn cr = CVPixelBufferCreateWithBytes(kCFAllocatorDefault, (size_t)width, (size_t)height,
                                                       kCVPixelFormatType_32BGRA, px, stride, NULL, NULL, NULL, &pb);
            if (cr != kCVReturnSuccess || pb == NULL) {
                snprintf(err, errcap, "CVPixelBufferCreateWithBytes failed (%d)", (int)cr);
                rc = COBS_ERR_ENCODE;
                break;
            }
            CMTime pts = CMTimeMake((int64_t)i * frame_us, 1000000);
            CMTime dur = CMTimeMake(frame_us, 1000000);
            OSStatus st = VTCompressionSessionEncodeFrame(session, pb, pts, dur, NULL, NULL, NULL);
            CVPixelBufferRelease(pb);
            if (st != noErr) {
                snprintf(err, errcap, "VideoToolbox encode failed (%d)", (int)st);
                rc = COBS_ERR_ENCODE;
                break;
            }
        }
        VTCompressionSessionCompleteFrames(session, kCMTimeInvalid);
        VTCompressionSessionInvalidate(session);
        CFRelease(session);
        g_vt = NULL;
        free(px);
        if (rc == COBS_OK && __atomic_load_n(&g_frames_encoded, __ATOMIC_RELAXED) == 0) {
            cobs_set_error(err, errcap, @"encoder produced no output");
            rc = COBS_ERR_ENCODE;
        }
        if (rc == COBS_OK && __atomic_load_n(&g_error_count, __ATOMIC_RELAXED) > 0) {
            cobs_set_error(err, errcap, @"encoder callback reported an error");
            rc = COBS_ERR_ENCODE;
        }
        g_sink = prev_sink;
        g_sink_user = prev_user;
        return rc;
    }
}
