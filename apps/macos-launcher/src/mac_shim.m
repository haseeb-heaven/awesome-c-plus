/*
 * mac_shim.m — thin Objective-C layer for macos-launcher actions. The C+
 * core owns the index, scoring, commands and GUI; this file only talks to
 * AppKit / ApplicationServices.
 */
#import <Cocoa/Cocoa.h>
#import <ApplicationServices/ApplicationServices.h>
#include <string.h>
#include "mac_shim.h"

static int run_open_args(NSArray<NSString *> *args) {
    NSTask *task = [[NSTask alloc] init];
    task.launchPath = @"/usr/bin/open";
    task.arguments = args;
    @try {
        [task launch];
        [task waitUntilExit];
    } @catch (NSException *e) {
        (void)e;
        return -1;
    }
    return task.terminationStatus == 0 ? 0 : -1;
}

static int run_osascript(NSString *code) {
    NSTask *task = [[NSTask alloc] init];
    task.launchPath = @"/usr/bin/osascript";
    task.arguments = @[@"-e", code];
    NSPipe *devnull = [NSPipe pipe];
    task.standardOutput = devnull;
    task.standardError = devnull;
    @try {
        [task launch];
        [task waitUntilExit];
    } @catch (NSException *e) {
        (void)e;
        return -1;
    }
    return task.terminationStatus == 0 ? 0 : -1;
}

int lch_ax_trusted(void) {
    return AXIsProcessTrusted() ? 1 : 0;
}

int lch_layout_window(int layout) {
    if (!AXIsProcessTrusted()) return -1;
    NSRunningApplication *front = [NSWorkspace sharedWorkspace].frontmostApplication;
    if (front == nil) return -1;
    AXUIElementRef app = AXUIElementCreateApplication(front.processIdentifier);
    if (app == NULL) return -1;
    CFTypeRef winv = NULL;
    if (AXUIElementCopyAttributeValue(app, kAXFocusedWindowAttribute, &winv) != kAXErrorSuccess || winv == NULL) {
        fprintf(stderr, "layout: no focused window for %s (trusted=%d)\n", front.localizedName.UTF8String ?: "?", AXIsProcessTrusted());
        CFRelease(app);
        return -1;
    }
    AXUIElementRef win = (AXUIElementRef)winv;
    NSScreen *screen = [NSScreen mainScreen];
    if (screen == nil) {
        CFRelease(win);
        CFRelease(app);
        return -1;
    }
    NSRect vf = screen.visibleFrame;
    double screen_h = screen.frame.size.height;
    /* AX coordinates use a top-left origin; visibleFrame uses bottom-left. */
    double vx = vf.origin.x;
    double vy = screen_h - (vf.origin.y + vf.size.height);
    double vw = vf.size.width;
    double vh = vf.size.height;
    double x = vx, y = vy, w = vw, h = vh;
    if (layout == 0) {
        w = vw / 2.0;
    } else if (layout == 1) {
        x = vx + vw / 2.0;
        w = vw / 2.0;
    } else if (layout == 2) {
        w = vw * 0.6;
        h = vh * 0.7;
        x = vx + (vw - w) / 2.0;
        y = vy + (vh - h) / 2.0;
    }
    CGSize size = CGSizeMake(w, h);
    CGPoint pos = CGPointMake(x, y);
    AXValueRef sz = AXValueCreate(kAXValueCGSizeType, &size);
    AXValueRef pt = AXValueCreate(kAXValueCGPointType, &pos);
    AXError e1 = AXUIElementSetAttributeValue(win, kAXSizeAttribute, sz);
    AXError e2 = AXUIElementSetAttributeValue(win, kAXPositionAttribute, pt);
    if (sz) CFRelease(sz);
    if (pt) CFRelease(pt);
    CFRelease(win);
    CFRelease(app);
    if (e1 != kAXErrorSuccess || e2 != kAXErrorSuccess) {
        fprintf(stderr, "layout: AX size=%d pos=%d for %s -> %.0f,%.0f %.0fx%.0f\n", (int)e1, (int)e2, front.localizedName.UTF8String ?: "?", x, y, w, h);
        return -1;
    }
    return 0;
}

int lch_toggle_appearance(void) {
    return run_osascript(@"tell application \"System Events\" to tell appearance preferences to set dark mode to not dark mode");
}

int lch_screensaver(void) {
    return run_open_args(@[@"-a", @"ScreenSaverEngine"]);
}

int lch_sleep(void) {
    return run_osascript(@"tell application \"System Events\" to sleep");
}

int lch_open_path(const char *path) {
    if (path == NULL || path[0] == 0) return -1;
    return run_open_args(@[[NSString stringWithUTF8String:path]]);
}

int lch_clipboard_get(char *out, int cap) {
    if (out == NULL || cap <= 0) return -1;
    out[0] = 0;
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    NSString *s = [pb stringForType:NSPasteboardTypeString];
    if (s == nil) return 0;
    snprintf(out, (size_t)cap, "%s", s.UTF8String ?: "");
    return 0;
}

int lch_clipboard_set(const char *text) {
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    NSString *s = [NSString stringWithUTF8String:text ? text : ""];
    return [pb setString:(s ? s : @"") forType:NSPasteboardTypeString] ? 0 : -1;
}
