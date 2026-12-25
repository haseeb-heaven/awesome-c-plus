/*
 * Minimal Objective-C shim for macos-computer-use.
 * Wraps the ApplicationServices (AXUIElement), CoreGraphics (CGEvent,
 * CGWindowList, CGDisplay) and AppKit (NSPasteboard, NSRunningApplication)
 * APIs behind a plain C ABI so the C+ CLI can call them directly.
 */
#import <Foundation/Foundation.h>
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <string.h>
#include <unistd.h>
#include "shim.h"

static void set_err(char *err, int cap, NSString *msg) {
    if (!err || cap <= 0) return;
    snprintf(err, (size_t)cap, "%s", msg ? msg.UTF8String : "unknown error");
}

static void copy_cstr(char *dst, size_t cap, NSString *src) {
    if (!dst || cap == 0) return;
    const char *s = src ? src.UTF8String : "";
    if (!s) s = "";
    snprintf(dst, cap, "%s", s);
}

int mc_permissions(int prompt, int *ax_trusted, int *screen_trusted) {
    BOOL ax = NO;
    BOOL screen = NO;
    if (prompt) {
        NSDictionary *opts = @{ (__bridge NSString *)kAXTrustedCheckOptionPrompt : @YES };
        ax = AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
        screen = CGRequestScreenCaptureAccess();
    } else {
        ax = AXIsProcessTrusted();
        screen = CGPreflightScreenCaptureAccess();
    }
    if (ax_trusted) *ax_trusted = ax ? 1 : 0;
    if (screen_trusted) *screen_trusted = screen ? 1 : 0;
    return 0;
}

int mc_list_windows(mc_window *out, int max, char *err, int errcap) {
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (!list) {
        set_err(err, errcap, @"CGWindowListCopyWindowInfo failed");
        return -1;
    }
    NSArray *arr = (__bridge NSArray *)list;
    int count = 0;
    for (NSDictionary *d in arr) {
        if (count >= max) break;
        NSString *owner = d[(id)kCGWindowOwnerName];
        NSString *title = d[(id)kCGWindowName];
        NSNumber *num = d[(id)kCGWindowNumber];
        NSNumber *pid = d[(id)kCGWindowOwnerPID];
        NSNumber *layer = d[(id)kCGWindowLayer];
        NSDictionary *bounds = d[(id)kCGWindowBounds];
        if (!owner || owner.length == 0) continue;
        if (!bounds) continue;
        CGRect r = CGRectZero;
        CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)bounds, &r);
        mc_window *w = &out[count];
        memset(w, 0, sizeof(*w));
        w->window_id = num ? num.intValue : 0;
        w->pid = pid ? pid.intValue : 0;
        w->layer = layer ? layer.intValue : 0;
        w->on_screen = 1;
        w->x = r.origin.x;
        w->y = r.origin.y;
        w->w = r.size.width;
        w->h = r.size.height;
        copy_cstr(w->app, sizeof w->app, owner);
        copy_cstr(w->title, sizeof w->title, title ? title : @"");
        count++;
    }
    CFRelease(list);
    return count;
}

int mc_screenshot(const char *path, int window_id, char *err, int errcap) {
    if (!CGPreflightScreenCaptureAccess()) {
        set_err(err, errcap, @"screen recording permission missing");
        return -1;
    }
    CGImageRef img = NULL;
    if (window_id >= 0) {
        if (@available(macOS 15.0, *)) {
            /* CGWindowListCreateImage is deprecated on macOS 15+; screencapture still captures per-window cleanly. */
            NSTask *task = [[NSTask alloc] init];
            task.launchPath = @"/usr/sbin/screencapture";
            task.arguments = @[@"-x", @"-o", @"-l", [NSString stringWithFormat:@"%d", window_id], [NSString stringWithUTF8String:path]];
            @try {
                [task launch];
                [task waitUntilExit];
                if (task.terminationStatus == 0) return 0;
            } @catch (NSException *e) {
                set_err(err, errcap, [NSString stringWithFormat:@"screencapture failed: %@", e.reason]);
                return -1;
            }
            set_err(err, errcap, @"screencapture failed for window id");
            return -1;
        }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        img = CGWindowListCreateImage(CGRectNull, kCGWindowListOptionIncludingWindow, (CGWindowID)window_id, kCGWindowImageBoundsIgnoreFraming);
#pragma clang diagnostic pop
        if (!img) {
            set_err(err, errcap, @"window not found or not capturable");
            return -1;
        }
    } else {
        CGDirectDisplayID display = CGMainDisplayID();
        img = CGDisplayCreateImage(display);
        if (!img) {
            set_err(err, errcap, @"CGDisplayCreateImage failed (no screen recording permission?)");
            return -1;
        }
    }
    NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
    CGImageDestinationRef dest = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, (__bridge CFStringRef)UTTypePNG.identifier, 1, NULL);
    if (!dest) {
        CGImageRelease(img);
        set_err(err, errcap, @"cannot create PNG destination");
        return -1;
    }
    CGImageDestinationAddImage(dest, img, NULL);
    BOOL ok = CGImageDestinationFinalize(dest);
    CFRelease(dest);
    CGImageRelease(img);
    if (!ok) {
        set_err(err, errcap, @"failed to write PNG file");
        return -1;
    }
    return 0;
}

static int ax_gate(char *err, int errcap) {
    if (!AXIsProcessTrusted()) {
        set_err(err, errcap, @"accessibility permission missing");
        return -1;
    }
    return 0;
}

static CGEventSourceRef event_source(void) {
    return CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
}

int mc_mouse_move(double x, double y, char *err, int errcap) {
    if (ax_gate(err, errcap) != 0) return -1;
    CGEventSourceRef src = event_source();
    CGEventRef ev = CGEventCreateMouseEvent(src, kCGEventMouseMoved, CGPointMake(x, y), kCGMouseButtonLeft);
    if (!ev) {
        if (src) CFRelease(src);
        set_err(err, errcap, @"cannot create mouse move event");
        return -1;
    }
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    if (src) CFRelease(src);
    return 0;
}

int mc_click(double x, double y, int right_button, int double_click, char *err, int errcap) {
    if (ax_gate(err, errcap) != 0) return -1;
    CGEventSourceRef src = event_source();
    CGPoint pt = CGPointMake(x, y);
    int clicks = double_click ? 2 : 1;
    for (int i = 1; i <= clicks; i++) {
        CGEventType down = right_button ? kCGEventRightMouseDown : kCGEventLeftMouseDown;
        CGEventType up = right_button ? kCGEventRightMouseUp : kCGEventLeftMouseUp;
        CGMouseButton button = right_button ? kCGMouseButtonRight : kCGMouseButtonLeft;
        CGEventRef move = CGEventCreateMouseEvent(src, kCGEventMouseMoved, pt, kCGMouseButtonLeft);
        if (move) {
            CGEventPost(kCGHIDEventTap, move);
            CFRelease(move);
        }
        CGEventRef evd = CGEventCreateMouseEvent(src, down, pt, button);
        CGEventRef evu = CGEventCreateMouseEvent(src, up, pt, button);
        if (!evd || !evu) {
            if (evd) CFRelease(evd);
            if (evu) CFRelease(evu);
            if (src) CFRelease(src);
            set_err(err, errcap, @"cannot create click events");
            return -1;
        }
        CGEventSetIntegerValueField(evd, kCGMouseEventClickState, i);
        CGEventSetIntegerValueField(evu, kCGMouseEventClickState, i);
        CGEventPost(kCGHIDEventTap, evd);
        usleep(15000);
        CGEventPost(kCGHIDEventTap, evu);
        CFRelease(evd);
        CFRelease(evu);
        if (i < clicks) usleep(60000);
    }
    if (src) CFRelease(src);
    return 0;
}

int mc_type_text(const char *utf8, char *err, int errcap) {
    if (ax_gate(err, errcap) != 0) return -1;
    NSString *text = [NSString stringWithUTF8String:utf8];
    if (!text) {
        set_err(err, errcap, @"text is not valid UTF-8");
        return -1;
    }
    CGEventSourceRef src = event_source();
    NSUInteger len = text.length;
    NSUInteger i = 0;
    while (i < len) {
        unichar buf[4];
        NSUInteger n = 1;
        unichar c = [text characterAtIndex:i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < len) {
            buf[0] = c;
            buf[1] = [text characterAtIndex:i + 1];
            n = 2;
            i += 2;
        } else {
            buf[0] = c;
            i += 1;
        }
        CGEventRef down = CGEventCreateKeyboardEvent(src, 0, true);
        CGEventRef up = CGEventCreateKeyboardEvent(src, 0, false);
        if (!down || !up) {
            if (down) CFRelease(down);
            if (up) CFRelease(up);
            if (src) CFRelease(src);
            set_err(err, errcap, @"cannot create keyboard events");
            return -1;
        }
        CGEventKeyboardSetUnicodeString(down, n, buf);
        CGEventKeyboardSetUnicodeString(up, n, buf);
        CGEventPost(kCGHIDEventTap, down);
        CGEventPost(kCGHIDEventTap, up);
        CFRelease(down);
        CFRelease(up);
        usleep(1500);
    }
    if (src) CFRelease(src);
    return 0;
}

/* ANSI US virtual key codes. Returns -1 if the name is not a named key. */
static int keycode_for(NSString *name) {
    static NSDictionary<NSString *, NSNumber *> *map = nil;
    if (!map) {
        map = @{
            @"a": @0, @"s": @1, @"d": @2, @"f": @3, @"h": @4, @"g": @5, @"z": @6, @"x": @7,
            @"c": @8, @"v": @9, @"b": @11, @"q": @12, @"w": @13, @"e": @14, @"r": @15, @"y": @16,
            @"t": @17, @"1": @18, @"2": @19, @"3": @20, @"4": @21, @"6": @22, @"5": @23, @"=": @24,
            @"9": @25, @"7": @26, @"-": @27, @"8": @28, @"0": @29, @"]": @30, @"o": @31, @"u": @32,
            @"[": @33, @"i": @34, @"p": @35, @"return": @36, @"enter": @36, @"l": @37, @"j": @38,
            @"'": @39, @"k": @40, @";": @41, @"\\": @42, @",": @43, @"/": @44, @"n": @45, @"m": @46,
            @".": @47, @"tab": @48, @"space": @49, @"`": @50, @"delete": @51, @"backspace": @51,
            @"escape": @53, @"esc": @53, @"home": @115, @"pageup": @116, @"forwarddelete": @117,
            @"end": @119, @"pagedown": @121, @"left": @123, @"right": @124, @"down": @125, @"up": @126,
            @"f1": @122, @"f2": @120, @"f3": @99, @"f4": @118, @"f5": @96, @"f6": @97,
        };
    }
    NSNumber *v = map[name.lowercaseString];
    return v ? v.intValue : -1;
}

int mc_key(const char *combo, char *err, int errcap) {
    if (ax_gate(err, errcap) != 0) return -1;
    NSString *spec = [NSString stringWithUTF8String:combo];
    if (!spec || spec.length == 0) {
        set_err(err, errcap, @"empty key spec");
        return -1;
    }
    NSArray<NSString *> *parts = [spec componentsSeparatedByString:@"+"];
    CGEventFlags flags = 0;
    NSString *key = nil;
    for (NSString *raw in parts) {
        NSString *p = [[raw stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]] lowercaseString];
        if (p.length == 0) continue;
        if ([p isEqualToString:@"cmd"] || [p isEqualToString:@"command"] || [p isEqualToString:@"meta"]) flags |= kCGEventFlagMaskCommand;
        else if ([p isEqualToString:@"shift"]) flags |= kCGEventFlagMaskShift;
        else if ([p isEqualToString:@"alt"] || [p isEqualToString:@"option"] || [p isEqualToString:@"opt"]) flags |= kCGEventFlagMaskAlternate;
        else if ([p isEqualToString:@"ctrl"] || [p isEqualToString:@"control"]) flags |= kCGEventFlagMaskControl;
        else key = p;
    }
    if (!key) {
        set_err(err, errcap, @"no key name in spec (e.g. cmd+shift+t)");
        return -1;
    }
    int code = keycode_for(key);
    if (code < 0) {
        set_err(err, errcap, [NSString stringWithFormat:@"unknown key name '%@'", key]);
        return -1;
    }
    CGEventSourceRef src = event_source();
    CGEventRef down = CGEventCreateKeyboardEvent(src, (CGKeyCode)code, true);
    CGEventRef up = CGEventCreateKeyboardEvent(src, (CGKeyCode)code, false);
    if (!down || !up) {
        if (down) CFRelease(down);
        if (up) CFRelease(up);
        if (src) CFRelease(src);
        set_err(err, errcap, @"cannot create key events");
        return -1;
    }
    CGEventSetFlags(down, flags);
    CGEventSetFlags(up, flags);
    CGEventPost(kCGHIDEventTap, down);
    usleep(12000);
    CGEventPost(kCGHIDEventTap, up);
    CFRelease(down);
    CFRelease(up);
    if (src) CFRelease(src);
    return 0;
}

int mc_scroll(int lines, double x, double y, int has_xy, char *err, int errcap) {
    if (ax_gate(err, errcap) != 0) return -1;
    if (has_xy) {
        CGEventSourceRef src0 = event_source();
        CGEventRef move = CGEventCreateMouseEvent(src0, kCGEventMouseMoved, CGPointMake(x, y), kCGMouseButtonLeft);
        if (move) {
            CGEventPost(kCGHIDEventTap, move);
            CFRelease(move);
        }
        if (src0) CFRelease(src0);
        usleep(30000);
    }
    CGEventSourceRef src = event_source();
    CGEventRef ev = CGEventCreateScrollWheelEvent(src, kCGScrollEventUnitLine, 1, (int32_t)lines);
    if (!ev) {
        if (src) CFRelease(src);
        set_err(err, errcap, @"cannot create scroll event");
        return -1;
    }
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    if (src) CFRelease(src);
    return 0;
}

int mc_clipboard_get(char *out, int cap, char *err, int errcap) {
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    NSString *s = [pb stringForType:NSPasteboardTypeString];
    if (!s) {
        if (out && cap > 0) out[0] = 0;
        return 0;
    }
    copy_cstr(out, (size_t)cap, s);
    (void)err;
    (void)errcap;
    return 0;
}

int mc_clipboard_set(const char *text, char *err, int errcap) {
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    NSString *s = [NSString stringWithUTF8String:text ? text : ""];
    BOOL ok = [pb setString:(s ? s : @"") forType:NSPasteboardTypeString];
    if (!ok) {
        set_err(err, errcap, @"NSPasteboard setString failed");
        return -1;
    }
    return 0;
}

static NSRunningApplication *find_running(NSString *target) {
    NSArray<NSRunningApplication *> *apps = [NSWorkspace sharedWorkspace].runningApplications;
    // Exact numeric pid
    int pid = target.intValue;
    if (pid > 0 && [target isEqualToString:[NSString stringWithFormat:@"%d", pid]]) {
        for (NSRunningApplication *a in apps) {
            if (a.processIdentifier == pid) return a;
        }
    }
    NSString *needle = target.lowercaseString;
    for (NSRunningApplication *a in apps) {
        NSString *name = a.localizedName.lowercaseString;
        NSString *bundle = a.bundleIdentifier.lowercaseString;
        if ((name && [name isEqualToString:needle]) || (bundle && [bundle isEqualToString:needle])) return a;
    }
    for (NSRunningApplication *a in apps) {
        NSString *name = a.localizedName.lowercaseString;
        NSString *bundle = a.bundleIdentifier.lowercaseString;
        if ((name && [name containsString:needle]) || (bundle && [bundle containsString:needle])) return a;
    }
    return nil;
}

int mc_activate(const char *target, char *err, int errcap) {
    NSString *t = [NSString stringWithUTF8String:target];
    if (!t || t.length == 0) {
        set_err(err, errcap, @"empty app target");
        return -1;
    }
    NSRunningApplication *app = find_running(t);
    if (!app) {
        NSTask *task = [[NSTask alloc] init];
        task.launchPath = @"/usr/bin/open";
        task.arguments = @[@"-a", t];
        @try {
            [task launch];
            [task waitUntilExit];
        } @catch (NSException *e) {
            set_err(err, errcap, [NSString stringWithFormat:@"open -a failed: %@", e.reason]);
            return -1;
        }
        for (int tries = 0; tries < 40 && !app; tries++) {
            usleep(50000);
            app = find_running(t);
        }
    }
    if (!app) {
        set_err(err, errcap, [NSString stringWithFormat:@"no running application matches '%@'", t]);
        return -1;
    }
    BOOL ok = [app activateWithOptions:NSApplicationActivateIgnoringOtherApps];
    if (!ok) {
        set_err(err, errcap, @"activateWithOptions failed");
        return -1;
    }
    usleep(150000);
    return 0;
}
