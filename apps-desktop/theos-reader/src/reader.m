/* theos-reader - AppKit reader window: custom row-drawing view backed by the
 * C+ mmap index + arena line layout. */
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#include <stdint.h>

extern int theos_total_lines(void);
extern int theos_total_chapters(void);
extern int theos_chapter_line(int i);
extern void theos_chapter_info(int i, const char **title, uint32_t *len);
extern int theos_chapter_of_line(int line);
extern const char *theos_path(void);
extern int theos_fill_rows(int first_line, int max_rows);
extern const char *theos_row_ptr(int i);
extern int theos_row_len(int i);
extern int theos_row_style(int i);
extern int theos_row_line(int i);
extern int theos_search(const char *term, int from_line, int max_results);
extern int theos_match_total(void);
extern int theos_match_line(int i);
extern int theos_highlight_line(void);
extern void theos_clear_highlight(void);

static const CGFloat kHeaderH = 46.0;
static const CGFloat kFooterH = 26.0;
static const CGFloat kLineH = 23.0;
static const CGFloat kPadX = 46.0;
static const CGFloat kPadTop = 16.0;

@class TheosController;

@interface TheosTextView : NSView
@property (assign) double scrollPos;
@property (weak) TheosController *controller;
@end

@interface TheosController : NSObject <NSApplicationDelegate, NSSearchFieldDelegate>
@property (strong) NSWindow *window;
@property (strong) TheosTextView *view;
@property (strong) NSTextField *titleLabel;
@property (strong) NSSearchField *searchField;
@property (strong) NSTextField *statusLabel;
@property (copy) NSString *filePath;
@property (copy) NSString *initialFile;
@property int lastSearchFrom;
- (void)updateStatus;
- (void)nextChapter:(id)sender;
- (void)prevChapter:(id)sender;
- (void)focusSearch;
@end

@implementation TheosTextView

- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)isFlipped { return YES; }

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = self.bounds;
    [[NSColor colorWithCalibratedRed:0.985 green:0.975 blue:0.950 alpha:1.0] setFill];
    NSRectFill(b);

    int total = theos_total_lines();
    if (total <= 0) return;
    double maxScroll = (double)total - (b.size.height - kPadTop) / kLineH;
    if (maxScroll < 0) maxScroll = 0;
    if (self.scrollPos > maxScroll) self.scrollPos = maxScroll;
    if (self.scrollPos < 0) self.scrollPos = 0;

    int first = (int)floor(self.scrollPos);
    double frac = self.scrollPos - first;
    int visible = (int)((b.size.height - kPadTop) / kLineH) + 2;
    if (visible > 240) visible = 240;
    theos_fill_rows(first, visible);

    int textW = (int)(b.size.width - kPadX * 2);
    NSFont *body = [NSFont systemFontOfSize:13.5 weight:NSFontWeightRegular];
    NSFont *bold = [NSFont systemFontOfSize:14.5 weight:NSFontWeightSemibold];
    NSColor *ink = [NSColor colorWithCalibratedRed:0.13 green:0.14 blue:0.17 alpha:1.0];
    NSColor *accent = [NSColor colorWithCalibratedRed:0.66 green:0.17 blue:0.10 alpha:1.0];
    NSColor *muted = [NSColor colorWithCalibratedRed:0.45 green:0.45 blue:0.47 alpha:1.0];

    for (int i = 0; i < visible; i++) {
        const char *ptr = theos_row_ptr(i);
        int len = theos_row_len(i);
        int style = theos_row_style(i);
        CGFloat y = kPadTop + ((CGFloat)i - (CGFloat)frac) * kLineH;
        if (y > b.size.height) break;
        if (style == 3) {
            [[NSColor colorWithCalibratedRed:1.0 green:0.90 blue:0.55 alpha:0.55] setFill];
            NSRectFill(NSMakeRect(kPadX - 10, y - 1, b.size.width - (kPadX - 10) * 2, kLineH));
        }
        if (len <= 0) continue;
        NSString *s = [[NSString alloc] initWithBytes:ptr length:(NSUInteger)len encoding:NSUTF8StringEncoding];
        if (s == nil) s = [[NSString alloc] initWithBytes:ptr length:(NSUInteger)len encoding:NSISOLatin1StringEncoding];
        if (s == nil) continue;
        NSMutableDictionary *attrs = [NSMutableDictionary dictionary];
        if (style == 2) {
            attrs[NSFontAttributeName] = bold;
            attrs[NSForegroundColorAttributeName] = accent;
        } else if (style == 3) {
            attrs[NSFontAttributeName] = bold;
            attrs[NSForegroundColorAttributeName] = ink;
        } else {
            attrs[NSFontAttributeName] = body;
            attrs[NSForegroundColorAttributeName] = ink;
        }
        NSRect r = NSMakeRect(kPadX, y, textW, kLineH);
        [s drawWithRect:r options:(NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingTruncatesLastVisibleLine) attributes:attrs];
        (void)muted;
    }
}

- (void)scrollWheel:(NSEvent *)event {
    CGFloat dy = event.scrollingDeltaY;
    if (event.hasPreciseScrollingDeltas) dy = dy / kLineH;
    self.scrollPos -= dy * 3.0;
    [self clampAndRedraw];
}

- (void)clampAndRedraw {
    int total = theos_total_lines();
    double maxScroll = (double)total - (self.bounds.size.height - kPadTop) / kLineH;
    if (maxScroll < 0) maxScroll = 0;
    if (self.scrollPos > maxScroll) self.scrollPos = maxScroll;
    if (self.scrollPos < 0) self.scrollPos = 0;
    [self setNeedsDisplay:YES];
    [self.controller updateStatus];
}

- (void)pageDown:(id)sender {
    (void)sender;
    int rows = (int)((self.bounds.size.height - kPadTop) / kLineH) - 2;
    self.scrollPos = floor(self.scrollPos) + (rows > 1 ? rows : 1);
    [self clampAndRedraw];
}
- (void)pageUp:(id)sender {
    (void)sender;
    int rows = (int)((self.bounds.size.height - kPadTop) / kLineH) - 2;
    self.scrollPos = floor(self.scrollPos) - (rows > 1 ? rows : 1);
    [self clampAndRedraw];
}

- (void)keyDown:(NSEvent *)event {
    NSString *chars = event.charactersIgnoringModifiers ?: @"";
    unichar c = chars.length > 0 ? [chars characterAtIndex:0] : 0;
    if (c == ' ' || c == NSDownArrowFunctionKey || c == 'j') {
        self.scrollPos = floor(self.scrollPos) + 3;
        [self clampAndRedraw];
    } else if (c == NSUpArrowFunctionKey || c == 'k') {
        self.scrollPos = floor(self.scrollPos) - 3;
        [self clampAndRedraw];
    } else if (c == 'n') {
        [self.controller nextChapter:nil];
    } else if (c == 'p') {
        [self.controller prevChapter:nil];
    } else if (c == 'g' || c == NSHomeFunctionKey) {
        self.scrollPos = 0;
        [self clampAndRedraw];
    } else if (c == 'G' || c == NSEndFunctionKey) {
        self.scrollPos = 1e9;
        [self clampAndRedraw];
    } else if (c == '/') {
        [self.controller focusSearch];
    } else {
        [super keyDown:event];
    }
}

@end

@implementation TheosController

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    NSRect frame = NSMakeRect(0, 0, 1040, 760);
    self.window = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                         NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    self.window.title = @"Theos Reader";
    self.window.minSize = NSMakeSize(640, 420);
    self.window.backgroundColor = [NSColor colorWithCalibratedRed:0.12 green:0.14 blue:0.18 alpha:1.0];
    [self.window center];
    NSView *content = self.window.contentView;

    NSView *header = [[NSView alloc] initWithFrame:NSMakeRect(0, frame.size.height - kHeaderH, frame.size.width, kHeaderH)];
    header.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    header.wantsLayer = YES;
    header.layer.backgroundColor = [NSColor colorWithCalibratedRed:0.12 green:0.14 blue:0.18 alpha:1.0].CGColor;

    NSTextField *title = [[NSTextField alloc] initWithFrame:NSMakeRect(18, 12, 420, 22)];
    title.bezeled = NO;
    title.drawsBackground = NO;
    title.editable = NO;
    title.selectable = NO;
    title.font = [NSFont systemFontOfSize:15 weight:NSFontWeightSemibold];
    title.textColor = [NSColor colorWithCalibratedRed:0.97 green:0.95 blue:0.91 alpha:1.0];
    title.autoresizingMask = NSViewMaxXMargin;
    [header addSubview:title];
    self.titleLabel = title;

    NSSearchField *search = [[NSSearchField alloc] initWithFrame:NSMakeRect(frame.size.width - 320, 8, 300, 30)];
    search.autoresizingMask = NSViewMinXMargin;
    search.placeholderString = @"Search…  (Return = next match)";
    search.font = [NSFont systemFontOfSize:13];
    search.delegate = self;
    search.target = self;
    search.action = @selector(searchAction:);
    [header addSubview:search];
    self.searchField = search;
    [content addSubview:header];

    TheosTextView *view = [[TheosTextView alloc] initWithFrame:NSMakeRect(0, kFooterH, frame.size.width, frame.size.height - kHeaderH - kFooterH)];
    view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    view.controller = self;
    view.scrollPos = 0;
    [content addSubview:view];
    self.view = view;

    NSView *footer = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, kFooterH)];
    footer.autoresizingMask = NSViewWidthSizable | NSViewMaxYMargin;
    footer.wantsLayer = YES;
    footer.layer.backgroundColor = [NSColor colorWithCalibratedRed:0.12 green:0.14 blue:0.18 alpha:1.0].CGColor;
    NSTextField *status = [[NSTextField alloc] initWithFrame:NSMakeRect(18, 5, frame.size.width - 36, 16)];
    status.autoresizingMask = NSViewWidthSizable;
    status.bezeled = NO;
    status.drawsBackground = NO;
    status.editable = NO;
    status.selectable = NO;
    status.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    status.textColor = [NSColor colorWithCalibratedRed:0.78 green:0.80 blue:0.84 alpha:1.0];
    [footer addSubview:status];
    self.statusLabel = status;
    [content addSubview:footer];

    NSString *name = self.initialFile.lastPathComponent ?: @"sample.txt";
    self.titleLabel.stringValue = [NSString stringWithFormat:@"Theos Reader  ·  %@", name];
    self.window.title = [NSString stringWithFormat:@"Theos Reader — %@", name];
    self.lastSearchFrom = -1;

    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [self.window makeFirstResponder:view];
    // start slightly into Chapter 1's body for a nice first page
    self.view.scrollPos = 0;
    [self.view clampAndRedraw];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return YES;
}

- (int)topLine {
    int first = (int)floor(self.view.scrollPos);
    if (first < 0) first = 0;
    return first;
}

- (void)updateStatus {
    int line = [self topLine];
    int total = theos_total_lines();
    int nch = theos_total_chapters();
    int ci = theos_chapter_of_line(line);
    const char *ctitle = "";
    uint32_t clen = 0;
    if (nch > 0) theos_chapter_info(ci, &ctitle, &clen);
    NSString *chap = (nch > 0) ? [[NSString alloc] initWithBytes:ctitle length:clen encoding:NSUTF8StringEncoding] : @"";
    int matches = theos_match_total();
    int hl = theos_highlight_line();
    NSMutableString *s = [NSMutableString stringWithFormat:@"Line %d / %d   ·   Chapter %d / %d: %@", line + 1, total, ci + 1, nch, chap ?: @""];
    if (matches > 0) {
        [s appendFormat:@"   ·   %d matches", matches];
        if (hl >= 0) [s appendFormat:@"   ·   match at line %d", hl + 1];
    }
    self.statusLabel.stringValue = s;
}

- (void)focusSearch {
    [self.window makeFirstResponder:self.searchField];
}

- (void)searchAction:(id)sender {
    (void)sender;
    NSString *term = self.searchField.stringValue;
    if (term.length == 0) {
        theos_clear_highlight();
        self.lastSearchFrom = -1;
        [self.view setNeedsDisplay:YES];
        [self updateStatus];
        return;
    }
    int from = theos_highlight_line();
    if (from < 0) from = [self topLine] - 1;
    int total = theos_search(term.UTF8String, from, 1);
    int hl = theos_highlight_line();
    if (hl >= 0) {
        self.view.scrollPos = hl > 4 ? hl - 4 : 0;
        [self.window makeFirstResponder:self.view];
    }
    (void)total;
    [self.view clampAndRedraw];
}

- (void)jumpToLine:(int)line {
    self.view.scrollPos = line > 4 ? line - 4 : 0;
    [self.view clampAndRedraw];
}

- (void)nextChapter:(id)sender {
    (void)sender;
    int line = [self topLine];
    int nch = theos_total_chapters();
    for (int i = 0; i < nch; i++) {
        if (theos_chapter_line(i) > line + 1) {
            [self jumpToLine:theos_chapter_line(i)];
            return;
        }
    }
}

- (void)prevChapter:(id)sender {
    (void)sender;
    int line = [self topLine];
    int nch = theos_total_chapters();
    int best = 0;
    for (int i = 0; i < nch; i++) {
        int cl = theos_chapter_line(i);
        if (cl < line - 1) best = cl;
        else break;
    }
    [self jumpToLine:best];
}

@end

int theos_run_gui(const char *path) {
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSMenu *main = [[NSMenu alloc] init];
        NSMenuItem *appItem = [[NSMenuItem alloc] init];
        [main addItem:appItem];
        NSMenu *appMenu = [[NSMenu alloc] init];
        [appMenu addItemWithTitle:@"Quit Theos Reader" action:@selector(terminate:) keyEquivalent:@"q"];
        appItem.submenu = appMenu;
        app.mainMenu = main;
        TheosController *c = [[TheosController alloc] init];
        if (path != NULL) c.initialFile = [NSString stringWithUTF8String:path];
        app.delegate = c;
        [app run];
    }
    return 0;
}
