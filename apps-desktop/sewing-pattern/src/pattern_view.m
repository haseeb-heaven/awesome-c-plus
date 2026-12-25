/* sewing-pattern — AppKit mesh preview with draggable control points.
 * Draws the SoA cloth from the C+ solver and steps it at a fixed 60 Hz. */
#import <Cocoa/Cocoa.h>
#include <math.h>
#include <stdio.h>
#include <time.h>

extern int sew_gui_particle_count(void);
extern int sew_gui_constraint_count(void);
extern int sew_gui_cols(void);
extern int sew_gui_rows(void);
extern int sew_gui_handle_count(void);
extern float sew_gui_px(int i);
extern float sew_gui_py(int i);
extern int sew_gui_ca(int k);
extern int sew_gui_cb(int k);
extern void sew_gui_handle(int h, float *x, float *y);
extern void sew_gui_move_handle(int h, float x, float y);
extern int sew_gui_steps(void);
extern int sew_gui_paused(void);
extern float sew_gui_floor(void);
extern float sew_gui_scene_w(void);
extern float sew_gui_scene_h(void);
extern void sew_gui_toggle_pause(void);
extern void sew_gui_gust(void);
extern void sew_gui_reset(void);
extern int sew_gui_step_advance(double dt);
extern int sew_gui_export(const char *dir);

@class SewController;

@interface SewView : NSView
@property (weak) SewController *controller;
@property (assign) int dragHandle;
@property (copy) NSString *toast;
@property (assign) double toastUntil;
@property (assign) CGFloat scale;
@property (assign) CGFloat offX;
@property (assign) CGFloat offY;
@end

@interface SewController : NSObject <NSApplicationDelegate>
@property (strong) NSWindow *window;
@property (strong) SewView *view;
@property (strong) NSTimer *timer;
@property (assign) CFTimeInterval lastTick;
@property (assign) double fps;
@property (assign) int frames;
@end

@implementation SewView

- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)isFlipped { return YES; }

- (void)computeTransform {
    CGFloat sw = sew_gui_scene_w();
    CGFloat sh = sew_gui_scene_h();
    CGFloat w = self.bounds.size.width;
    CGFloat h = self.bounds.size.height - 54;
    CGFloat s = (w - 40) / sw;
    CGFloat sy = (h - 30) / sh;
    if (sy < s) s = sy;
    self.scale = s;
    self.offX = (w - sw * s) / 2.0;
    self.offY = 54 + 10;
}

- (NSPoint)scenePoint:(NSPoint)p {
    return NSMakePoint((p.x - self.offX) / self.scale, (p.y - self.offY) / self.scale);
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    [self computeTransform];
    NSRect b = self.bounds;

    NSGradient *bg = [[NSGradient alloc] initWithStartingColor:[NSColor colorWithCalibratedRed:0.075 green:0.09 blue:0.13 alpha:1.0]
                                                   endingColor:[NSColor colorWithCalibratedRed:0.12 green:0.14 blue:0.20 alpha:1.0]];
    [bg drawInRect:b angle:90];

    CGFloat sw = sew_gui_scene_w();
    CGFloat sh = sew_gui_scene_h();
    CGFloat s = self.scale;
    CGFloat ox = self.offX;
    CGFloat oy = self.offY;

    // header strip
    [[NSColor colorWithCalibratedRed:0.06 green:0.07 blue:0.10 alpha:0.9] setFill];
    NSRectFill(NSMakeRect(0, 0, b.size.width, 50));
    [[NSColor colorWithCalibratedRed:0.95 green:0.72 blue:0.35 alpha:1.0] setFill];
    NSRectFill(NSMakeRect(0, 50, b.size.width, 1));

    // floor
    CGFloat fy = oy + sew_gui_floor() * s;
    NSBezierPath *floorLine = [NSBezierPath bezierPath];
    [floorLine moveToPoint:NSMakePoint(ox - 10, fy)];
    [floorLine lineToPoint:NSMakePoint(ox + sw * s + 10, fy)];
    floorLine.lineWidth = 1.5;
    CGFloat dash[2] = {7.0, 7.0};
    [floorLine setLineDash:dash count:2 phase:0];
    [[NSColor colorWithCalibratedRed:0.35 green:0.40 blue:0.52 alpha:1.0] setStroke];
    [floorLine stroke];

    // mesh
    int nc = sew_gui_constraint_count();
    int rows = sew_gui_rows();
    int cols = sew_gui_cols();
    for (int k = 0; k < nc; k++) {
        int a = sew_gui_ca(k);
        int b = sew_gui_cb(k);
        BOOL vertical = (b - a) == cols;
        BOOL diagonal = (b - a) != 1 && !vertical;
        if (diagonal) continue;
        CGFloat ay = sew_gui_py(a);
        CGFloat t = ay / sh;
        if (t > 1) t = 1;
        NSColor *c1 = [NSColor colorWithCalibratedRed:0.96 green:0.66 blue:0.32 alpha:vertical ? 0.55 : 0.95];
        NSColor *c2 = [NSColor colorWithCalibratedRed:0.82 green:0.30 blue:0.22 alpha:vertical ? 0.55 : 0.95];
        NSColor *col = [c1 blendedColorWithFraction:t ofColor:c2];
        NSBezierPath *seg = [NSBezierPath bezierPath];
        [seg moveToPoint:NSMakePoint(ox + sew_gui_px(a) * s, oy + sew_gui_py(a) * s)];
        [seg lineToPoint:NSMakePoint(ox + sew_gui_px(b) * s, oy + sew_gui_py(b) * s)];
        seg.lineWidth = vertical ? 1.1 : (2.4 - 1.3 * t);
        [col setStroke];
        [seg stroke];
    }

    // draggable control points
    int nh = sew_gui_handle_count();
    for (int h = 0; h < nh; h++) {
        float hx = 0, hy = 0;
        sew_gui_handle(h, &hx, &hy);
        NSPoint p = NSMakePoint(ox + hx * s, oy + hy * s);
        NSRect circle = NSMakeRect(p.x - 10, p.y - 10, 20, 20);
        NSBezierPath *bp = [NSBezierPath bezierPathWithOvalInRect:circle];
        [[NSColor colorWithCalibratedRed:1.0 green:0.82 blue:0.40 alpha:1.0] setFill];
        [bp fill];
        [[NSColor colorWithCalibratedRed:0.45 green:0.22 blue:0.10 alpha:1.0] setStroke];
        bp.lineWidth = 2.5;
        [bp stroke];
        [[NSColor colorWithCalibratedRed:0.35 green:0.18 blue:0.08 alpha:1.0] setFill];
        NSRect inner = NSMakeRect(p.x - 2, p.y - 2, 4, 4);
        NSRectFill(inner);
    }

    // header text
    NSString *title = [NSString stringWithFormat:@"sewing-pattern   %d×%d mesh   %d particles   %d constraints   60 Hz fixed timestep",
                       cols, rows, sew_gui_particle_count(), nc];
    NSDictionary *titleAttrs = @{
        NSFontAttributeName: [NSFont systemFontOfSize:15 weight:NSFontWeightSemibold],
        NSForegroundColorAttributeName: [NSColor colorWithCalibratedRed:0.97 green:0.95 blue:0.90 alpha:1.0],
    };
    [title drawAtPoint:NSMakePoint(18, 15) withAttributes:titleAttrs];

    NSString *state = sew_gui_paused() ? @"PAUSED" : @"running";
    NSString *info = [NSString stringWithFormat:@"step %d · %@ · %.0f fps · drag the gold control points · space pause · G gust · R reset · S export",
                      sew_gui_steps(), state, self.controller.fps];
    NSDictionary *infoAttrs = @{
        NSFontAttributeName: [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular],
        NSForegroundColorAttributeName: [NSColor colorWithCalibratedRed:0.72 green:0.75 blue:0.82 alpha:1.0],
    };
    [info drawAtPoint:NSMakePoint(18, 62) withAttributes:infoAttrs];

    if (self.toast.length > 0 && CACurrentMediaTime() < self.toastUntil) {
        NSDictionary *toastAttrs = @{
            NSFontAttributeName: [NSFont systemFontOfSize:13 weight:NSFontWeightMedium],
            NSForegroundColorAttributeName: [NSColor colorWithCalibratedRed:1.0 green:0.86 blue:0.5 alpha:1.0],
        };
        [self.toast drawAtPoint:NSMakePoint(18, b.size.height - 30) withAttributes:toastAttrs];
    }
}

- (void)mouseDown:(NSEvent *)event {
    NSPoint sp = [self scenePoint:[self convertPoint:event.locationInWindow fromView:nil]];
    int best = -1;
    CGFloat bestD = 1e9;
    for (int h = 0; h < sew_gui_handle_count(); h++) {
        float hx = 0, hy = 0;
        sew_gui_handle(h, &hx, &hy);
        CGFloat d = hypot((CGFloat)hx - sp.x, (CGFloat)hy - sp.y);
        if (d < bestD) {
            bestD = d;
            best = h;
        }
    }
    if (bestD * self.scale < 40.0) {
        self.dragHandle = best;
    } else {
        self.dragHandle = -1;
    }
}

- (void)mouseDragged:(NSEvent *)event {
    if (self.dragHandle < 0) return;
    NSPoint sp = [self scenePoint:[self convertPoint:event.locationInWindow fromView:nil]];
    CGFloat sw = sew_gui_scene_w();
    CGFloat sh = sew_gui_scene_h();
    if (sp.x < 5) sp.x = 5;
    if (sp.x > sw - 5) sp.x = sw - 5;
    if (sp.y < 5) sp.y = 5;
    if (sp.y > sh - 10) sp.y = sh - 10;
    sew_gui_move_handle(self.dragHandle, (float)sp.x, (float)sp.y);
    [self setNeedsDisplay:YES];
}

- (void)keyDown:(NSEvent *)event {
    NSString *chars = event.charactersIgnoringModifiers ?: @"";
    unichar c = chars.length > 0 ? [chars characterAtIndex:0] : 0;
    if (c == ' ') {
        sew_gui_toggle_pause();
        [self setNeedsDisplay:YES];
    } else if (c == 'g' || c == 'G') {
        sew_gui_gust();
    } else if (c == 'r' || c == 'R') {
        sew_gui_reset();
        [self setNeedsDisplay:YES];
    } else if (c == 's' || c == 'S') {
        NSString *dir = [NSHomeDirectory() stringByAppendingPathComponent:@"sewing-pattern-out"];
        [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
        int ok = sew_gui_export(dir.UTF8String);
        self.toast = ok ? [NSString stringWithFormat:@"Exported SVG + JSON to %@", dir] : @"Export failed";
        self.toastUntil = CACurrentMediaTime() + 3.0;
        [self setNeedsDisplay:YES];
    } else {
        [super keyDown:event];
    }
}

@end

@implementation SewController

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    NSRect frame = NSMakeRect(0, 0, 1120, 780);
    self.window = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                         NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    self.window.title = @"Sewing Pattern — Cloth Studio";
    self.window.minSize = NSMakeSize(680, 460);
    self.window.backgroundColor = [NSColor colorWithCalibratedRed:0.075 green:0.09 blue:0.13 alpha:1.0];
    [self.window center];

    SewView *view = [[SewView alloc] initWithFrame:frame];
    view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    view.controller = self;
    view.dragHandle = -1;
    view.toast = @"";
    view.toastUntil = 0;
    self.window.contentView = view;
    self.view = view;

    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [self.window makeFirstResponder:view];

    self.lastTick = CACurrentMediaTime();
    self.frames = 0;
    self.fps = 60.0;
    self.timer = [NSTimer scheduledTimerWithTimeInterval:1.0 / 60.0 target:self selector:@selector(tick:) userInfo:nil repeats:YES];
    [[NSRunLoop mainRunLoop] addTimer:self.timer forMode:NSRunLoopCommonModes];
}

- (void)tick:(NSTimer *)timer {
    (void)timer;
    CFTimeInterval now = CACurrentMediaTime();
    double dt = now - self.lastTick;
    self.lastTick = now;
    if (dt > 0.1) dt = 0.1;
    sew_gui_step_advance(dt);
    self.frames++;
    if (self.frames % 30 == 0) {
        self.fps = fabs(dt) > 1e-6 ? 1.0 / dt : 60.0;
    }
    [self.view setNeedsDisplay:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return YES;
}

@end

int sew_run_gui(int cols, int rows, int steps_before_show) {
    (void)cols; (void)rows; (void)steps_before_show;
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSMenu *main = [[NSMenu alloc] init];
        NSMenuItem *appItem = [[NSMenuItem alloc] init];
        [main addItem:appItem];
        NSMenu *appMenu = [[NSMenu alloc] init];
        [appMenu addItemWithTitle:@"Quit Sewing Pattern" action:@selector(terminate:) keyEquivalent:@"q"];
        appItem.submenu = appMenu;
        app.mainMenu = main;
        SewController *c = [[SewController alloc] init];
        app.delegate = c;
        [app run];
    }
    return 0;
}
