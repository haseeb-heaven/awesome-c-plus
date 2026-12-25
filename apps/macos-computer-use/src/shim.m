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

/* ===================================================== accessibility tree */

#define MC_MAX_REFS 4096
static AXUIElementRef g_refs[MC_MAX_REFS];
static int g_ref_count = 0;

void mc_ax_clear(void) {
    for (int i = 0; i < g_ref_count; i++) {
        if (g_refs[i]) CFRelease(g_refs[i]);
        g_refs[i] = NULL;
    }
    g_ref_count = 0;
}

static NSString *ax_copy_str(AXUIElementRef el, CFStringRef attr) {
    CFTypeRef v = NULL;
    if (AXUIElementCopyAttributeValue(el, attr, &v) != kAXErrorSuccess || v == NULL) return nil;
    NSString *out = nil;
    CFTypeID tid = CFGetTypeID(v);
    if (tid == CFStringGetTypeID()) {
        out = [NSString stringWithString:(__bridge NSString *)v];
    } else if (tid == CFNumberGetTypeID()) {
        out = [NSString stringWithFormat:@"%@", (__bridge NSNumber *)v];
    } else if (tid == CFBooleanGetTypeID()) {
        out = [(__bridge NSNumber *)v boolValue] ? @"true" : @"false";
    }
    CFRelease(v);
    return out;
}

static BOOL ax_copy_bool(AXUIElementRef el, CFStringRef attr) {
    CFTypeRef v = NULL;
    if (AXUIElementCopyAttributeValue(el, attr, &v) != kAXErrorSuccess || v == NULL) return NO;
    BOOL out = NO;
    if (CFGetTypeID(v) == CFBooleanGetTypeID()) out = CFBooleanGetValue((CFBooleanRef)v);
    CFRelease(v);
    return out;
}

static int ax_copy_actions(AXUIElementRef el) {
    CFArrayRef names = NULL;
    if (AXUIElementCopyActionNames(el, &names) != kAXErrorSuccess || names == NULL) return 0;
    int mask = 0;
    CFIndex n = CFArrayGetCount(names);
    for (CFIndex i = 0; i < n; i++) {
        CFStringRef a = (CFStringRef)CFArrayGetValueAtIndex(names, i);
        if (CFEqual(a, kAXPressAction)) mask |= 1;
        if (CFEqual(a, kAXConfirmAction)) mask |= 2;
        if (CFEqual(a, kAXShowMenuAction)) mask |= 4;
    }
    CFRelease(names);
    return mask;
}

static void ax_frame_top_left(AXUIElementRef el, double *x, double *y, double *w, double *h) {
    *x = *y = *w = *h = 0;
    CFTypeRef posv = NULL, sizev = NULL;
    CGPoint pt = CGPointZero;
    CGSize sz = CGSizeZero;
    BOOL have_pos = NO, have_size = NO;
    if (AXUIElementCopyAttributeValue(el, kAXPositionAttribute, &posv) == kAXErrorSuccess && posv) {
        have_pos = AXValueGetValue((AXValueRef)posv, kAXValueCGPointType, &pt);
    }
    if (AXUIElementCopyAttributeValue(el, kAXSizeAttribute, &sizev) == kAXErrorSuccess && sizev) {
        have_size = AXValueGetValue((AXValueRef)sizev, kAXValueCGSizeType, &sz);
    }
    if (posv) CFRelease(posv);
    if (sizev) CFRelease(sizev);
    if (!have_pos && !have_size) return;
    /* AXPosition/AXSize are already in top-left screen points, the same
     * coordinate space CGEvent clicks use. */
    *x = pt.x;
    *y = pt.y;
    *w = sz.width;
    *h = sz.height;
}

static void ax_walk(AXUIElementRef el, int depth, int max_depth, mc_ax_node *out, int max, int *count) {
    if (el == NULL || *count >= max || depth > max_depth) return;
    NSString *role = ax_copy_str(el, kAXRoleAttribute);
    if (role == nil) return;
    /* Menus are huge and not part of the window view; skip them. */
    if ([role isEqualToString:@"AXMenuBar"] || [role isEqualToString:@"AXMenu"]) return;
    mc_ax_node *n = &out[*count];
    memset(n, 0, sizeof(*n));
    n->ref = *count + 1;
    n->depth = depth;
    snprintf(n->role, sizeof n->role, "%s", role.UTF8String ?: "");
    NSString *sub = ax_copy_str(el, kAXSubroleAttribute);
    NSString *title = ax_copy_str(el, kAXTitleAttribute);
    NSString *desc = ax_copy_str(el, kAXDescriptionAttribute);
    NSString *value = ax_copy_str(el, kAXValueAttribute);
    NSString *ident = ax_copy_str(el, kAXIdentifierAttribute);
    NSString *helper = ax_copy_str(el, kAXHelpAttribute);
    if (sub != nil) snprintf(n->subrole, sizeof n->subrole, "%s", sub.UTF8String ?: "");
    if (title != nil) snprintf(n->name, sizeof n->name, "%s", title.UTF8String ?: "");
    else if (desc != nil) snprintf(n->name, sizeof n->name, "%s", desc.UTF8String ?: "");
    else if (helper != nil) snprintf(n->name, sizeof n->name, "%s", helper.UTF8String ?: "");
    if (value != nil) snprintf(n->value, sizeof n->value, "%s", value.UTF8String ?: "");
    if (ident != nil) snprintf(n->identifier, sizeof n->identifier, "%s", ident.UTF8String ?: "");
    n->focused = ax_copy_bool(el, kAXFocusedAttribute) ? 1 : 0;
    n->actions = ax_copy_actions(el);
    ax_frame_top_left(el, &n->x, &n->y, &n->w, &n->h);
    if (g_ref_count < MC_MAX_REFS) g_refs[g_ref_count++] = (AXUIElementRef)CFRetain(el);
    (*count)++;

    CFTypeRef kids = NULL;
    if (AXUIElementCopyAttributeValue(el, kAXChildrenAttribute, &kids) == kAXErrorSuccess && kids != NULL) {
        if (CFGetTypeID(kids) == CFArrayGetTypeID()) {
            CFArrayRef arr = (CFArrayRef)kids;
            CFIndex kn = CFArrayGetCount(arr);
            for (CFIndex i = 0; i < kn && *count < max; i++) {
                AXUIElementRef child = (AXUIElementRef)CFArrayGetValueAtIndex(arr, i);
                ax_walk(child, depth + 1, max_depth, out, max, count);
            }
        }
        CFRelease(kids);
    }
}

int mc_pid_for_window(int window_id) {
    int pid = -1;
    CGWindowListOption opts = kCGWindowListOptionIncludingWindow;
    CFArrayRef list = CGWindowListCopyWindowInfo(opts, (CGWindowID)window_id);
    if (list != NULL) {
        NSArray *arr = (__bridge NSArray *)list;
        for (NSDictionary *d in arr) {
            NSNumber *num = d[(id)kCGWindowNumber];
            NSNumber *owner = d[(id)kCGWindowOwnerPID];
            if (num != nil && num.intValue == window_id && owner != nil) {
                pid = owner.intValue;
                break;
            }
        }
        CFRelease(list);
    }
    return pid;
}

int mc_ax_dump(int pid, int max_depth, mc_ax_node *out, int max, char *err, int errcap) {
    if (!AXIsProcessTrusted()) {
        set_err(err, errcap, @"accessibility permission missing");
        return -1;
    }
    if (pid <= 0 || out == NULL || max <= 0) {
        set_err(err, errcap, @"invalid pid or output buffer");
        return -1;
    }
    if (g_ref_count > 0) mc_ax_clear();
    AXUIElementRef app = AXUIElementCreateApplication((pid_t)pid);
    if (app == NULL) {
        set_err(err, errcap, @"cannot create AX application element");
        return -1;
    }
    int count = 0;
    ax_walk(app, 0, max_depth, out, max, &count);
    CFRelease(app);
    if (count == 0) {
        set_err(err, errcap, @"no accessibility elements (app not responding or permission missing)");
        return -1;
    }
    return count;
}

static AXUIElementRef ax_ref(int ref) {
    if (ref < 1 || ref > g_ref_count) return NULL;
    return g_refs[ref - 1];
}

int mc_ax_click_ref(int ref, char *err, int errcap) {
    AXUIElementRef el = ax_ref(ref);
    if (el == NULL) {
        set_err(err, errcap, @"unknown ref");
        return -1;
    }
    double x = 0, y = 0, w = 0, h = 0;
    ax_frame_top_left(el, &x, &y, &w, &h);
    if (w <= 0 || h <= 0) {
        set_err(err, errcap, @"element has no on-screen frame");
        return -1;
    }
    return mc_click(x + w / 2.0, y + h / 2.0, 0, 0, err, errcap);
}

int mc_ax_press_ref(int ref, char *err, int errcap) {
    AXUIElementRef el = ax_ref(ref);
    if (el == NULL) {
        set_err(err, errcap, @"unknown ref");
        return -1;
    }
    AXError r = AXUIElementPerformAction(el, kAXPressAction);
    if (r == kAXErrorSuccess) return 0;
    return mc_ax_click_ref(ref, err, errcap);
}

int mc_ax_set_text_ref(int ref, const char *text, char *err, int errcap) {
    AXUIElementRef el = ax_ref(ref);
    if (el == NULL) {
        set_err(err, errcap, @"unknown ref");
        return -1;
    }
    if (ax_gate(err, errcap) != 0) return -1;
    NSString *s = [NSString stringWithUTF8String:text ? text : ""];
    AXUIElementSetAttributeValue(el, kAXFocusedAttribute, kCFBooleanTrue);
    AXError r = AXUIElementSetAttributeValue(el, kAXValueAttribute, (__bridge CFTypeRef)(s ? s : @""));
    if (r == kAXErrorSuccess) return 0;
    /* Not directly settable: select all and type through the keyboard. */
    mc_ax_click_ref(ref, err, errcap);
    mc_key("cmd+a", err, errcap);
    return mc_type_text(text ? text : "", err, errcap);
}

int mc_ax_focus_app(int pid, char *err, int errcap) {
    NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:(pid_t)pid];
    if (app == nil) {
        set_err(err, errcap, @"no running application with that pid");
        return -1;
    }
    [app activateWithOptions:NSApplicationActivateIgnoringOtherApps];
    usleep(120000);
    return 0;
}

/* Match menu item titles ignoring a trailing ellipsis. */
static BOOL ax_title_matches(NSString *title, NSString *wanted) {
    if (title == nil) return NO;
    NSString *a = [title stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    while ([a hasSuffix:@"…"] || [a hasSuffix:@"..."]) {
        if ([a hasSuffix:@"…"]) a = [a substringToIndex:a.length - 1];
        else a = [a substringToIndex:a.length - 3];
    }
    NSString *b = [wanted stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if ([a caseInsensitiveCompare:b] == NSOrderedSame) return YES;
    return [a.lowercaseString hasPrefix:b.lowercaseString] || [b.lowercaseString hasPrefix:a.lowercaseString];
}

static AXUIElementRef ax_find_menu_item(AXUIElementRef parent, NSString *wanted, int depth) {
    if (parent == NULL || depth > 4) return NULL;
    CFTypeRef kids = NULL;
    if (AXUIElementCopyAttributeValue(parent, kAXChildrenAttribute, &kids) != kAXErrorSuccess || kids == NULL) return NULL;
    AXUIElementRef found = NULL;
    if (CFGetTypeID(kids) == CFArrayGetTypeID()) {
        CFArrayRef arr = (CFArrayRef)kids;
        CFIndex n = CFArrayGetCount(arr);
        for (CFIndex i = 0; i < n && found == NULL; i++) {
            AXUIElementRef child = (AXUIElementRef)CFArrayGetValueAtIndex(arr, i);
            NSString *role = ax_copy_str(child, kAXRoleAttribute);
            if ([role isEqualToString:@"AXMenu"]) {
                found = ax_find_menu_item(child, wanted, depth + 1);
                continue;
            }
            NSString *title = ax_copy_str(child, kAXTitleAttribute);
            if (ax_title_matches(title, wanted)) {
                found = (AXUIElementRef)CFRetain(child);
                break;
            }
        }
    }
    CFRelease(kids);
    return found;
}

int mc_ax_menu(int pid, const char *path, char *err, int errcap) {
    if (!AXIsProcessTrusted()) {
        set_err(err, errcap, @"accessibility permission missing");
        return -1;
    }
    NSString *full = [NSString stringWithUTF8String:path ? path : ""];
    NSArray<NSString *> *parts = [full componentsSeparatedByString:@">"];
    if (parts.count == 0) {
        set_err(err, errcap, @"empty menu path");
        return -1;
    }
    mc_ax_focus_app(pid, err, errcap);
    AXUIElementRef app = AXUIElementCreateApplication((pid_t)pid);
    CFTypeRef barv = NULL;
    AXUIElementRef current = NULL;
    if (AXUIElementCopyAttributeValue(app, kAXMenuBarAttribute, &barv) == kAXErrorSuccess && barv != NULL) {
        current = (AXUIElementRef)barv;
    }
    if (current == NULL) {
        CFRelease(app);
        set_err(err, errcap, @"application has no menu bar");
        return -1;
    }
    CFTypeRef kids = NULL;
    if (AXUIElementCopyAttributeValue(current, kAXChildrenAttribute, &kids) != kAXErrorSuccess || kids == NULL) {
        CFRelease(barv);
        CFRelease(app);
        set_err(err, errcap, @"menu bar has no children");
        return -1;
    }
    AXUIElementRef menubar = (AXUIElementRef)CFRetain(current);
    CFRelease(barv);
    CFRelease(kids);

    AXUIElementRef item = NULL;
    for (NSUInteger p = 0; p < parts.count; p++) {
        NSString *wanted = [parts[p] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        item = ax_find_menu_item(menubar, wanted, 0);
        CFRelease(menubar);
        menubar = NULL;
        if (item == NULL) {
            CFRelease(app);
            set_err(err, errcap, [NSString stringWithFormat:@"menu item '%@' not found", wanted]);
            return -1;
        }
        if (p + 1 < parts.count) {
            /* open the submenu of this item if it has one */
            CFTypeRef sub = NULL;
            AXUIElementRef next = NULL;
            if (AXUIElementCopyAttributeValue(item, kAXChildrenAttribute, &sub) == kAXErrorSuccess && sub != NULL) {
                if (CFGetTypeID(sub) == CFArrayGetTypeID() && CFArrayGetCount((CFArrayRef)sub) > 0) {
                    next = (AXUIElementRef)CFRetain((AXUIElementRef)CFArrayGetValueAtIndex((CFArrayRef)sub, 0));
                }
                CFRelease(sub);
            }
            if (next != NULL) {
                menubar = next;
            } else {
                menubar = item; /* maybe the next level is directly attached */
            }
        }
    }
    AXError r = AXUIElementPerformAction(item, kAXPressAction);
    CFRelease(item);
    CFRelease(app);
    if (r != kAXErrorSuccess) {
        set_err(err, errcap, @"could not press menu item");
        return -1;
    }
    usleep(120000);
    return 0;
}

/* --------------------------------------------------------------- open / script */

int mc_open_app(const char *app, const char *const *files, int nfiles, char *err, int errcap) {
    NSTask *task = [[NSTask alloc] init];
    task.launchPath = @"/usr/bin/open";
    NSMutableArray<NSString *> *args = [NSMutableArray array];
    if (app != NULL && app[0] != '\0') {
        if (files == NULL || nfiles <= 0) {
            [args addObjectsFromArray:@[@"-a", [NSString stringWithUTF8String:app]]];
        } else {
            [args addObjectsFromArray:@[@"-a", [NSString stringWithUTF8String:app]]];
        }
    }
    for (int i = 0; files != NULL && i < nfiles; i++) {
        if (files[i] != NULL) [args addObject:[NSString stringWithUTF8String:files[i]]];
    }
    task.arguments = args;
    @try {
        [task launch];
        [task waitUntilExit];
    } @catch (NSException *e) {
        set_err(err, errcap, [NSString stringWithFormat:@"open failed: %@", e.reason]);
        return -1;
    }
    if (task.terminationStatus != 0) {
        set_err(err, errcap, [NSString stringWithFormat:@"open exited with status %d", task.terminationStatus]);
        return -1;
    }
    return 0;
}

int mc_run_script(const char *language, const char *code, char *out, int outcap, int timeout_s, char *err, int errcap) {
    if (out != NULL && outcap > 0) out[0] = 0;
    NSString *lang = language != NULL ? [[NSString stringWithUTF8String:language] lowercaseString] : @"applescript";
    NSTask *task = [[NSTask alloc] init];
    task.launchPath = @"/usr/bin/osascript";
    NSMutableArray<NSString *> *args = [NSMutableArray array];
    if ([lang isEqualToString:@"javascript"] || [lang isEqualToString:@"jxa"] || [lang isEqualToString:@"js"]) {
        [args addObject:@"-l"];
        [args addObject:@"JavaScript"];
    }
    [args addObject:@"-e"];
    [args addObject:[NSString stringWithUTF8String:code ? code : ""]];
    task.arguments = args;
    NSPipe *pipe = [NSPipe pipe];
    NSPipe *errpipe = [NSPipe pipe];
    task.standardOutput = pipe;
    task.standardError = errpipe;
    @try {
        [task launch];
    } @catch (NSException *e) {
        set_err(err, errcap, [NSString stringWithFormat:@"osascript failed to start: %@", e.reason]);
        return -1;
    }
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:(timeout_s > 0 ? timeout_s : 60)];
    while (task.running && [deadline timeIntervalSinceNow] > 0) usleep(20000);
    if (task.running) {
        [task terminate];
        set_err(err, errcap, @"script timed out");
        return -1;
    }
    NSData *outData = [pipe.fileHandleForReading readDataToEndOfFile];
    NSData *errData = [errpipe.fileHandleForReading readDataToEndOfFile];
    NSString *outStr = outData.length > 0 ? [[NSString alloc] initWithData:outData encoding:NSUTF8StringEncoding] : @"";
    if (outStr != nil && out != NULL && outcap > 0) {
        snprintf(out, (size_t)outcap, "%s", outStr.UTF8String ?: "");
    }
    if (task.terminationStatus != 0) {
        NSString *errStr = errData.length > 0 ? [[NSString alloc] initWithData:errData encoding:NSUTF8StringEncoding] : @"";
        set_err(err, errcap, [NSString stringWithFormat:@"osascript: %@", errStr ?: @"script failed"]);
        return -1;
    }
    return 0;
}

/* ==================================================== tiny JSON DOM (tools) */

typedef struct mc_json {
    void *v;
    struct mc_json *root;
    struct mc_json *children;
    struct mc_json *sibling;
} mc_json;

static id mj_obj(mc_json *j) { return (__bridge id)j->v; }

static mc_json *mj_attach(mc_json *root, id obj) {
    mc_json *n = (mc_json *)calloc(1, sizeof(mc_json));
    if (n == NULL) return NULL;
    n->v = (__bridge_retained void *)obj;
    n->root = root;
    n->sibling = root->children;
    root->children = n;
    return n;
}

mc_json *mc_json_parse(const char *text) {
    if (text == NULL) return NULL;
    NSData *d = [NSData dataWithBytes:text length:strlen(text)];
    NSError *e = nil;
    id obj = [NSJSONSerialization JSONObjectWithData:d options:0 error:&e];
    if (obj == nil) return NULL;
    mc_json *root = (mc_json *)calloc(1, sizeof(mc_json));
    if (root == NULL) return NULL;
    root->v = (__bridge_retained void *)obj;
    root->root = NULL;
    root->children = NULL;
    return root;
}

void mc_json_free(mc_json *j) {
    if (j == NULL) return;
    mc_json *root = j->root != NULL ? j->root : j;
    mc_json *c = root->children;
    while (c != NULL) {
        mc_json *next = c->sibling;
        CFRelease(c->v);
        free(c);
        c = next;
    }
    CFRelease(root->v);
    free(root);
}

mc_json *mc_json_member(mc_json *node, const char *key) {
    if (node == NULL || key == NULL) return NULL;
    id obj = mj_obj(node);
    if (![obj isKindOfClass:[NSDictionary class]]) return NULL;
    id child = ((NSDictionary *)obj)[[NSString stringWithUTF8String:key]];
    if (child == nil || child == [NSNull null]) return NULL;
    mc_json *root = node->root != NULL ? node->root : node;
    return mj_attach(root, child);
}

mc_json *mc_json_index(mc_json *node, int index) {
    if (node == NULL || index < 0) return NULL;
    id obj = mj_obj(node);
    if (![obj isKindOfClass:[NSArray class]]) return NULL;
    NSArray *arr = (NSArray *)obj;
    if ((NSUInteger)index >= arr.count) return NULL;
    mc_json *root = node->root != NULL ? node->root : node;
    return mj_attach(root, arr[(NSUInteger)index]);
}

int mc_json_count(mc_json *node) {
    if (node == NULL) return 0;
    id obj = mj_obj(node);
    if ([obj isKindOfClass:[NSArray class]]) return (int)((NSArray *)obj).count;
    if ([obj isKindOfClass:[NSDictionary class]]) return (int)((NSDictionary *)obj).count;
    return 0;
}

int mc_json_is_array(mc_json *node) {
    if (node == NULL) return 0;
    return [mj_obj(node) isKindOfClass:[NSArray class]] ? 1 : 0;
}

const char *mc_json_str(mc_json *node, const char *key, const char *fallback) {
    mc_json *m = mc_json_member(node, key);
    return mc_json_as_str(m, fallback);
}

const char *mc_json_as_str(mc_json *node, const char *fallback) {
    if (node == NULL) return fallback;
    id obj = mj_obj(node);
    if ([obj isKindOfClass:[NSString class]]) return ((NSString *)obj).UTF8String;
    return fallback;
}

int mc_json_int(mc_json *node, const char *key, int fallback) {
    mc_json *m = mc_json_member(node, key);
    if (m == NULL) return fallback;
    id obj = mj_obj(m);
    if ([obj isKindOfClass:[NSNumber class]]) return (int)[(NSNumber *)obj doubleValue];
    return fallback;
}

double mc_json_double(mc_json *node, const char *key, double fallback) {
    mc_json *m = mc_json_member(node, key);
    if (m == NULL) return fallback;
    id obj = mj_obj(m);
    if ([obj isKindOfClass:[NSNumber class]]) return [(NSNumber *)obj doubleValue];
    return fallback;
}

double mc_json_num(mc_json *node, double fallback) {
    if (node == NULL) return fallback;
    id obj = mj_obj(node);
    if ([obj isKindOfClass:[NSNumber class]]) return [(NSNumber *)obj doubleValue];
    return fallback;
}

int mc_json_bool(mc_json *node, const char *key, int fallback) {
    mc_json *m = mc_json_member(node, key);
    if (m == NULL) return fallback;
    id obj = mj_obj(m);
    if ([obj isKindOfClass:[NSNumber class]]) return [(NSNumber *)obj boolValue] ? 1 : 0;
    return fallback;
}

const char *mc_json_raw(mc_json *node) {
    if (node == NULL) return "null";
    id obj = mj_obj(node);
    if ([obj isKindOfClass:[NSString class]]) return ((NSString *)obj).UTF8String;
    if ([obj isKindOfClass:[NSNumber class]]) return [[(NSNumber *)obj stringValue] UTF8String];
    return "null";
}
