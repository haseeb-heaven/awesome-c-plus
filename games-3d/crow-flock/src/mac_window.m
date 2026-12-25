#import <Cocoa/Cocoa.h>
#include "mac_window.h"

struct MacWindow {
    NSWindow *win;
    NSView *view;
    int w, h;
    int closed;
    unsigned char held[512];
    int queue[256];
    int qhead, qtail;
};

@interface FBView : NSView
@property (assign) MacWindow *mw;
@end

@implementation FBView
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)isOpaque { return YES; }
- (void)keyDown:(NSEvent *)ev { [self handleKey:ev down:YES]; }
- (void)keyUp:(NSEvent *)ev { [self handleKey:ev down:NO]; }
- (void)handleKey:(NSEvent *)ev down:(BOOL)down {
    MacWindow *mw = self.mw;
    if (!mw) return;
    int code = 0;
    switch ([ev keyCode]) {
        case 126: code = KEY_UP; break;
        case 125: code = KEY_DOWN; break;
        case 123: code = KEY_LEFT; break;
        case 124: code = KEY_RIGHT; break;
        case 53: code = KEY_ESC; break;
        case 36: case 76: code = KEY_ENTER; break;
        case 49: code = KEY_SPACE; break;
        case 48: code = KEY_TAB; break;
        case 51: code = KEY_BACKSPACE; break;
        default: break;
    }
    if (code == 0) {
        NSString *s = [ev charactersIgnoringModifiers];
        if (s.length > 0) {
            unichar c = [s characterAtIndex:0];
            if (c < 128) code = (c >= 'a' && c <= 'z') ? c - 32 : c;
        }
    }
    if (code == 0 || code >= 512) return;
    mw->held[code] = down ? 1 : 0;
    if (down) {
        int next = (mw->qtail + 1) % 256;
        if (next != mw->qhead) { mw->queue[mw->qtail] = code; mw->qtail = next; }
    }
}
- (void)flagsChanged:(NSEvent *)ev {
    MacWindow *mw = self.mw;
    if (mw) mw->held[KEY_SHIFT] = ([ev modifierFlags] & NSEventModifierFlagShift) ? 1 : 0;
}
@end

MacWindow *mac_window_open(const char *title, int w, int h) {
    MacWindow *mw = (MacWindow *)calloc(1, sizeof(MacWindow));
    mw->w = w; mw->h = h;
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSRect frame = NSMakeRect(100, 100, w, h);
        mw->win = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable)
                                                backing:NSBackingStoreBuffered defer:NO];
        [mw->win setTitle:[NSString stringWithUTF8String:title]];
        [mw->win setLevel:NSFloatingWindowLevel];
        [mw->win center];
        mw->view = [[FBView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
        ((FBView *)mw->view).mw = mw;
        [mw->view setWantsLayer:YES];
        [mw->win setContentView:mw->view];
        [mw->win makeKeyAndOrderFront:nil];
        [mw->win makeFirstResponder:mw->view];
        [NSApp activateIgnoringOtherApps:YES];
        fprintf(stderr, "MAC_WINDOW_ID=%ld\n", (long)[mw->win windowNumber]);
    }
    return mw;
}

void mac_window_present(MacWindow *mw, const uint32_t *pixels) {
    if (!mw) return;
    @autoreleasepool {
        CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
        CGContextRef ctx = CGBitmapContextCreate((void *)pixels, (size_t)mw->w, (size_t)mw->h, 8,
                                                 (size_t)mw->w * 4, cs,
                                                 kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
        CGImageRef img = CGBitmapContextCreateImage(ctx);
        mw->view.layer.contents = (__bridge id)img;
        mw->view.layer.contentsGravity = @"resize";
        CGImageRelease(img);
        CGContextRelease(ctx);
        CGColorSpaceRelease(cs);
        [mw->win displayIfNeeded];
        NSEvent *ev;
        while ((ev = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast]
                                           inMode:NSDefaultRunLoopMode dequeue:YES]) != nil) {
            if (ev.type == NSEventTypeAppKitDefined || ev.type == NSEventTypeApplicationDefined) continue;
            [NSApp sendEvent:ev];
        }
        if (![mw->win isVisible]) mw->closed = 1;
    }
}

int mac_window_poll(MacWindow *mw) {
    if (!mw || mw->qhead == mw->qtail) return 0;
    int k = mw->queue[mw->qhead];
    mw->qhead = (mw->qhead + 1) % 256;
    return k;
}

int mac_window_held(MacWindow *mw, int key) {
    if (!mw || key < 0 || key >= 512) return 0;
    return mw->held[key];
}

int mac_window_closed(MacWindow *mw) { return mw ? mw->closed : 1; }

double mac_window_time(MacWindow *mw) {
    (void)mw;
    return [NSDate timeIntervalSinceReferenceDate];
}

void mac_window_close(MacWindow *mw) {
    if (!mw) return;
    @autoreleasepool {
        [mw->win orderOut:nil];
    }
    free(mw);
}
