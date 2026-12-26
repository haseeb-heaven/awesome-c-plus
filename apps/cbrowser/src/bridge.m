/*
 * bridge.m — native AppKit + WKWebView engine for cbrowser.
 *
 * One window with a native toolbar (back, forward, home, reload/stop, address
 * field, find, zoom out/label/in), a bookmarks bar backed by the C+ JSON
 * store, a row of tab pills + a + button, a find bar and a WKWebView per tab
 * using a non-persistent data store. The C+ side supplies the address-bar
 * normalizer, the start page and the bookmark/zoom persistence stores.
 */
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#include <string.h>
#include "bridge.h"
#include "cbrowser.h"

static cb_normalize_fn g_normalize = NULL;

void cb_engine_set_normalizer(cb_normalize_fn fn) { g_normalize = fn; }

static void set_err(char *err, int cap, NSString *msg) {
    if (err == NULL || cap <= 0) return;
    snprintf(err, (size_t)cap, "%s", msg != nil ? msg.UTF8String : "unknown error");
}

static NSString *html_escape(NSString *s) {
    if (s == nil) return @"";
    NSString *out = s;
    out = [out stringByReplacingOccurrencesOfString:@"&" withString:@"&amp;"];
    out = [out stringByReplacingOccurrencesOfString:@"<" withString:@"&lt;"];
    out = [out stringByReplacingOccurrencesOfString:@">" withString:@"&gt;"];
    out = [out stringByReplacingOccurrencesOfString:@"\"" withString:@"&quot;"];
    return out;
}

/* ------------------------------------------------------------------ tab */

@interface CBTab : NSObject
@property (nonatomic, strong) WKWebView *web;
@property (nonatomic, copy) NSString *pageTitle;
@property (nonatomic, copy) NSString *pageURL;
@property (nonatomic, copy) NSString *errorURL;
@property (nonatomic, copy) NSString *pendingURL;
@property (nonatomic, strong) NSButton *pill;
@property (nonatomic, assign) BOOL loading;
@property (nonatomic, assign) BOOL showingError;
@end

@implementation CBTab
@end

/* ---------------------------------------------------------------- window */

@interface CBWindowController : NSObject <NSWindowDelegate, WKNavigationDelegate, NSTextFieldDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) NSMutableArray<CBTab *> *tabs;
@property (nonatomic, assign) NSInteger active;
@property (nonatomic, strong) NSTextField *address;
@property (nonatomic, strong) NSButton *backButton;
@property (nonatomic, strong) NSButton *forwardButton;
@property (nonatomic, strong) NSButton *homeButton;
@property (nonatomic, strong) NSButton *reloadButton;
@property (nonatomic, strong) NSButton *findButton;
@property (nonatomic, strong) NSButton *zoomOutButton;
@property (nonatomic, strong) NSButton *zoomInButton;
@property (nonatomic, strong) NSTextField *zoomLabel;
@property (nonatomic, strong) NSButton *bookmarkToggleButton;
@property (nonatomic, strong) NSStackView *bookmarkStack;
@property (nonatomic, strong) NSView *contentHost;
@property (nonatomic, strong) NSStackView *tabStrip;
@property (nonatomic, strong) NSButton *addTabButton;
@property (nonatomic, strong) NSArray<NSString *> *bookmarkURLs;
@property (nonatomic, strong) NSProgressIndicator *loadingBar;
@property (nonatomic, strong) NSVisualEffectView *findBar;
@property (nonatomic, strong) NSTextField *findField;
@property (nonatomic, strong) NSTextField *findStatus;
@property (nonatomic, copy) NSString *startHTML;
- (instancetype)initWithFrame:(NSRect)frame title:(NSString *)title;
- (CBTab *)addTabWithURL:(NSString *)urlString activate:(BOOL)activate;
- (void)showTab:(NSInteger)index;
- (void)refreshChrome;
- (void)refreshBookmarksBar;
- (void)newTab:(id)sender;
- (void)closeActiveTab:(id)sender;
- (void)goBack:(id)sender;
- (void)goForward:(id)sender;
- (void)goHome:(id)sender;
- (void)reloadOrStop:(id)sender;
- (void)focusAddress:(id)sender;
- (void)toggleBookmark:(id)sender;
- (void)showFind:(id)sender;
- (void)findNext:(id)sender;
- (void)findPrevious:(id)sender;
- (void)hideFind:(id)sender;
- (void)zoomIn:(id)sender;
- (void)zoomOut:(id)sender;
- (void)zoomReset:(id)sender;
- (void)selectTabFromKey:(NSInteger)number;
- (void)selectTabFromMenu:(id)sender;
- (void)cycleTab:(NSInteger)delta;
- (void)nextTabKey:(id)sender;
- (void)previousTabKey:(id)sender;
- (void)handleEscape;
@end

@implementation CBWindowController

static NSButton *cb_symbol_button(NSString *symbol, NSString *label, NSString *ident, id target, SEL action) {
    NSImage *img = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:label];
    NSButton *b = [NSButton buttonWithImage:img target:target action:action];
    b.bezelStyle = NSBezelStyleTexturedRounded;
    b.toolTip = label;
    [b setAccessibilityLabel:label];
    if (ident != nil) [b setAccessibilityIdentifier:ident];
    return b;
}

- (instancetype)initWithFrame:(NSRect)frame title:(NSString *)title {
    self = [super init];
    if (self == nil) return nil;
    self.tabs = [NSMutableArray array];
    self.active = -1;

    const CGFloat chromeHeight = 106;
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                              NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    self.window = [[NSWindow alloc] initWithContentRect:frame styleMask:style
                                                backing:NSBackingStoreBuffered defer:NO];
    self.window.title = title;
    self.window.minSize = NSMakeSize(760, 440);
    self.window.delegate = self;
    self.window.releasedWhenClosed = NO;
    [self.window setFrameAutosaveName:@"CBrowserWindow"];

    NSView *root = [[NSView alloc] initWithFrame:frame];
    root.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.window.contentView = root;

    NSVisualEffectView *chrome = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, frame.size.height - chromeHeight, frame.size.width, chromeHeight)];
    chrome.material = NSVisualEffectMaterialHeaderView;
    chrome.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    chrome.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [root addSubview:chrome];

    /* --- toolbar row: back / forward / home / reload-stop / address / find / zoom */
    NSStackView *bar = [[NSStackView alloc] initWithFrame:NSMakeRect(10, 70, frame.size.width - 20, 30)];
    bar.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    bar.spacing = 6;
    bar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [chrome addSubview:bar];

    self.backButton = cb_symbol_button(@"chevron.left", @"Back", @"back", self, @selector(goBack:));
    self.forwardButton = cb_symbol_button(@"chevron.right", @"Forward", @"forward", self, @selector(goForward:));
    self.homeButton = cb_symbol_button(@"house", @"Home", @"home", self, @selector(goHome:));
    self.reloadButton = cb_symbol_button(@"arrow.clockwise", @"Reload", @"reload", self, @selector(reloadOrStop:));

    self.address = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 360, 26)];
    self.address.placeholderString = @"Search or enter a URL";
    self.address.font = [NSFont systemFontOfSize:13];
    self.address.bezelStyle = NSTextFieldRoundedBezel;
    self.address.delegate = self;
    self.address.target = self;
    self.address.action = @selector(submitAddress:);
    [self.address setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    [self.address setContentCompressionResistancePriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    [self.address setAccessibilityLabel:@"Address bar"];
    [self.address setAccessibilityIdentifier:@"address"];

    self.findButton = cb_symbol_button(@"magnifyingglass", @"Find in page", @"find", self, @selector(showFind:));
    self.zoomOutButton = cb_symbol_button(@"minus.magnifyingglass", @"Zoom out", @"zoom-out", self, @selector(zoomOut:));
    self.zoomLabel = [NSTextField labelWithString:@"100%"];
    self.zoomLabel.alignment = NSTextAlignmentCenter;
    self.zoomLabel.font = [NSFont monospacedDigitSystemFontOfSize:11 weight:NSFontWeightMedium];
    self.zoomLabel.textColor = [NSColor secondaryLabelColor];
    self.zoomLabel.frame = NSMakeRect(0, 0, 44, 18);
    [self.zoomLabel setAccessibilityLabel:@"Zoom level"];
    [self.zoomLabel setAccessibilityIdentifier:@"zoom-level"];
    self.zoomInButton = cb_symbol_button(@"plus.magnifyingglass", @"Zoom in", @"zoom-in", self, @selector(zoomIn:));

    [bar addArrangedSubview:self.backButton];
    [bar addArrangedSubview:self.forwardButton];
    [bar addArrangedSubview:self.homeButton];
    [bar addArrangedSubview:self.reloadButton];
    [bar addArrangedSubview:self.address];
    [bar addArrangedSubview:self.findButton];
    [bar addArrangedSubview:self.zoomOutButton];
    [bar addArrangedSubview:self.zoomLabel];
    [bar addArrangedSubview:self.zoomInButton];

    /* --- bookmarks bar */
    self.bookmarkStack = [[NSStackView alloc] initWithFrame:NSMakeRect(10, 38, frame.size.width - 20, 26)];
    self.bookmarkStack.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    self.bookmarkStack.spacing = 6;
    self.bookmarkStack.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [chrome addSubview:self.bookmarkStack];

    /* --- tab pills row + a + button */
    self.tabStrip = [[NSStackView alloc] initWithFrame:NSMakeRect(10, 6, frame.size.width - 20, 26)];
    self.tabStrip.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    self.tabStrip.spacing = 6;
    self.tabStrip.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [chrome addSubview:self.tabStrip];
    self.addTabButton = cb_symbol_button(@"plus", @"New tab", @"new-tab", self, @selector(newTab:));
    [self.tabStrip addArrangedSubview:self.addTabButton];

    /* --- content host */
    self.contentHost = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height - chromeHeight)];
    self.contentHost.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [root addSubview:self.contentHost];

    /* --- thin loading progress bar at the top of the content area */
    self.loadingBar = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(0, frame.size.height - chromeHeight - 3, frame.size.width, 3)];
    self.loadingBar.style = NSProgressIndicatorStyleBar;
    self.loadingBar.indeterminate = NO;
    self.loadingBar.minValue = 0;
    self.loadingBar.maxValue = 100;
    self.loadingBar.controlSize = NSControlSizeSmall;
    self.loadingBar.displayedWhenStopped = NO;
    self.loadingBar.hidden = YES;
    self.loadingBar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [self.loadingBar setAccessibilityLabel:@"Loading progress"];
    [root addSubview:self.loadingBar];

    /* --- find bar overlay (hidden until Cmd+F) */
    self.findBar = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(frame.size.width - 390, frame.size.height - chromeHeight - 44, 380, 36)];
    self.findBar.material = NSVisualEffectMaterialPopover;
    self.findBar.blendingMode = NSVisualEffectBlendingModeWithinWindow;
    self.findBar.state = NSVisualEffectStateActive;
    self.findBar.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
    self.findBar.hidden = YES;
    self.findBar.wantsLayer = YES;
    self.findBar.layer.cornerRadius = 9;

    NSStackView *findRow = [[NSStackView alloc] initWithFrame:NSMakeRect(4, 3, 372, 30)];
    findRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    findRow.spacing = 4;
    findRow.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.findField = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 170, 24)];
    self.findField.placeholderString = @"Find in page";
    self.findField.font = [NSFont systemFontOfSize:12];
    self.findField.bezelStyle = NSTextFieldRoundedBezel;
    self.findField.delegate = self;
    self.findField.target = self;
    self.findField.action = @selector(findNext:);
    [self.findField setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    [self.findField setContentCompressionResistancePriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    [self.findField setAccessibilityLabel:@"Find in page field"];
    [self.findField setAccessibilityIdentifier:@"find-field"];
    self.findStatus = [NSTextField labelWithString:@""];
    self.findStatus.font = [NSFont systemFontOfSize:11];
    self.findStatus.textColor = [NSColor secondaryLabelColor];
    self.findStatus.frame = NSMakeRect(0, 0, 72, 16);
    [self.findStatus setAccessibilityIdentifier:@"find-status"];
    NSButton *prev = cb_symbol_button(@"chevron.up", @"Previous match", @"find-prev", self, @selector(findPrevious:));
    NSButton *next = cb_symbol_button(@"chevron.down", @"Next match", @"find-next", self, @selector(findNext:));
    NSButton *close = cb_symbol_button(@"xmark", @"Close find bar", @"find-close", self, @selector(hideFind:));
    [findRow addArrangedSubview:self.findField];
    [findRow addArrangedSubview:self.findStatus];
    [findRow addArrangedSubview:prev];
    [findRow addArrangedSubview:next];
    [findRow addArrangedSubview:close];
    [self.findBar addSubview:findRow];
    [root addSubview:self.findBar];

    [self refreshBookmarksBar];
    [self.window makeKeyAndOrderFront:nil];
    return self;
}

- (CBTab *)activeTab {
    if (self.active < 0 || self.active >= (NSInteger)self.tabs.count) return nil;
    return self.tabs[(NSUInteger)self.active];
}

static int cb_nearest_zoom_step(int pct) {
    static const int steps[] = {50, 67, 75, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300};
    int best = 100;
    int bestdist = 1000;
    for (int i = 0; i < (int)(sizeof(steps) / sizeof(steps[0])); i++) {
        int d = pct > steps[i] ? pct - steps[i] : steps[i] - pct;
        if (d < bestdist) { bestdist = d; best = steps[i]; }
    }
    return best;
}

- (int)zoomPercentForTab:(CBTab *)tab {
    if (tab == nil || tab.web == nil) return 100;
    int pct = (int)(tab.web.pageZoom * 100.0 + 0.5);
    return pct > 0 ? pct : 100;
}

- (NSString *)currentURLString {
    CBTab *tab = [self activeTab];
    if (tab == nil) return @"";
    if (tab.showingError && tab.errorURL.length > 0) return tab.errorURL;
    NSURL *url = tab.web.URL;
    if (url == nil || [url.absoluteString isEqualToString:@"about:blank"]) return @"";
    return url.absoluteString ?: @"";
}

- (void)refreshChrome {
    CBTab *tab = [self activeTab];
    if (tab != nil) {
        self.backButton.enabled = tab.web.canGoBack;
        self.forwardButton.enabled = tab.web.canGoForward;
        BOOL loading = tab.loading || tab.web.loading;
        if (loading) {
            [self.reloadButton setImage:[NSImage imageWithSystemSymbolName:@"xmark" accessibilityDescription:@"Stop"]];
            [self.reloadButton setAccessibilityLabel:@"Stop"];
            self.reloadButton.toolTip = @"Stop loading";
        } else {
            [self.reloadButton setImage:[NSImage imageWithSystemSymbolName:@"arrow.clockwise" accessibilityDescription:@"Reload"]];
            [self.reloadButton setAccessibilityLabel:@"Reload"];
            self.reloadButton.toolTip = @"Reload (⌘R)";
        }
        self.loadingBar.hidden = !loading;
        if (loading) self.loadingBar.doubleValue = tab.web.estimatedProgress * 100.0;

        NSURL *url = tab.web.URL;
        NSString *shown = @"";
        if (tab.showingError && tab.errorURL.length > 0) shown = tab.errorURL;
        else if (url != nil && url.isFileURL) shown = url.path;
        else if (url != nil && ![url.absoluteString isEqualToString:@"about:blank"]) shown = url.absoluteString ?: @"";
        if (self.address.currentEditor == nil) self.address.stringValue = shown;

        NSString *current = [self currentURLString];
        BOOL bookmarked = current.length > 0 && cb_bookmark_contains(current.UTF8String);
        if (bookmarked) {
            [self.bookmarkToggleButton setImage:[NSImage imageWithSystemSymbolName:@"bookmark.fill" accessibilityDescription:@"Remove bookmark"]];
            [self.bookmarkToggleButton setAccessibilityLabel:@"Remove bookmark"];
            self.bookmarkToggleButton.toolTip = @"Remove bookmark for this page (⌘D)";
        } else {
            [self.bookmarkToggleButton setImage:[NSImage imageWithSystemSymbolName:@"bookmark" accessibilityDescription:@"Add bookmark"]];
            [self.bookmarkToggleButton setAccessibilityLabel:@"Add bookmark"];
            self.bookmarkToggleButton.toolTip = @"Bookmark this page (⌘D)";
        }
        self.bookmarkToggleButton.enabled = current.length > 0;

        int pct = [self zoomPercentForTab:tab];
        self.zoomLabel.stringValue = [NSString stringWithFormat:@"%d%%", pct];
    } else {
        self.address.stringValue = @"";
        self.loadingBar.hidden = YES;
    }
    for (NSUInteger i = 0; i < self.tabs.count; i++) {
        CBTab *t = self.tabs[i];
        NSString *label = t.showingError ? @"Could not load page" :
            (t.pageTitle.length > 0 ? t.pageTitle : (t.pageURL.length > 0 ? t.pageURL : @"New Tab"));
        if (label.length > 26) label = [[label substringToIndex:25] stringByAppendingString:@"…"];
        if ((t.loading || t.web.loading) && !t.showingError) label = [label stringByAppendingString:@"…"];
        t.pill.title = label;
        [t.pill setAccessibilityLabel:label];
        t.pill.state = ((NSInteger)i == self.active) ? NSControlStateValueOn : NSControlStateValueOff;
    }
    NSString *activeLabel = @"";
    if (tab != nil) {
        activeLabel = tab.showingError ? @"Could not load page" :
            (tab.pageTitle.length > 0 ? tab.pageTitle : (tab.pageURL.length > 0 ? tab.pageURL : @""));
    }
    if (activeLabel.length == 0 || [activeLabel isEqualToString:@"New Tab"]) {
        self.window.title = @"CBrowser";
    } else if ([activeLabel rangeOfString:@"CBrowser"].location != NSNotFound) {
        self.window.title = activeLabel;
    } else {
        self.window.title = [NSString stringWithFormat:@"%@ — CBrowser", activeLabel];
    }
    self.window.representedURL = (tab != nil && !tab.showingError) ? tab.web.URL : nil;
}

- (void)refreshBookmarksBar {
    for (NSView *v in self.bookmarkStack.arrangedSubviews) {
        [self.bookmarkStack removeArrangedSubview:v];
        [v removeFromSuperview];
    }
    NSButton *star = cb_symbol_button(@"bookmark", @"Add bookmark", @"bookmark-toggle", self, @selector(toggleBookmark:));
    self.bookmarkToggleButton = star;
    int n = cb_bookmarks_count();
    NSMutableArray<NSString *> *urls = [NSMutableArray array];
    for (int i = 0; i < n; i++) {
        char u[2048];
        char t[256];
        if (cb_bookmark_at(i, u, sizeof(u), t, sizeof(t))) [urls addObject:[NSString stringWithUTF8String:u] ?: @""];
    }
    self.bookmarkURLs = urls;
    if (n == 0) {
        NSTextField *empty = [NSTextField labelWithString:@"Bookmarks bar — press ☆ to save the current page"];
        empty.font = [NSFont systemFontOfSize:11];
        empty.textColor = [NSColor secondaryLabelColor];
        [self.bookmarkStack addArrangedSubview:empty];
    } else {
        for (int i = 0; i < n; i++) {
            char u[2048];
            char t[256];
            if (!cb_bookmark_at(i, u, sizeof(u), t, sizeof(t))) continue;
            NSString *title = [NSString stringWithUTF8String:t];
            NSString *url = [NSString stringWithUTF8String:u];
            if (title.length > 28) title = [[title substringToIndex:27] stringByAppendingString:@"…"];
            NSButton *b = [NSButton buttonWithTitle:title target:self action:@selector(bookmarkClicked:)];
            b.bezelStyle = NSBezelStyleTexturedRounded;
            b.controlSize = NSControlSizeSmall;
            b.font = [NSFont systemFontOfSize:11];
            b.toolTip = url;
            b.tag = i;
            [b setAccessibilityLabel:[NSString stringWithFormat:@"Bookmark: %@", title]];
            [b setAccessibilityIdentifier:[NSString stringWithFormat:@"bookmark-%d", i]];
            [self.bookmarkStack addArrangedSubview:b];
        }
    }
    NSView *spacer = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 10, 20)];
    [spacer setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    [self.bookmarkStack addArrangedSubview:spacer];
    [self.bookmarkStack addArrangedSubview:star];
    [self refreshChrome];
}

- (void)observeTab:(CBTab *)tab {
    [tab.web addObserver:self forKeyPath:@"title" options:NSKeyValueObservingOptionNew context:NULL];
    [tab.web addObserver:self forKeyPath:@"URL" options:NSKeyValueObservingOptionNew context:NULL];
    [tab.web addObserver:self forKeyPath:@"canGoBack" options:NSKeyValueObservingOptionNew context:NULL];
    [tab.web addObserver:self forKeyPath:@"canGoForward" options:NSKeyValueObservingOptionNew context:NULL];
    [tab.web addObserver:self forKeyPath:@"estimatedProgress" options:NSKeyValueObservingOptionNew context:NULL];
    [tab.web addObserver:self forKeyPath:@"loading" options:NSKeyValueObservingOptionNew context:NULL];
}

- (void)unobserveTab:(CBTab *)tab {
    @try {
        [tab.web removeObserver:self forKeyPath:@"title"];
        [tab.web removeObserver:self forKeyPath:@"URL"];
        [tab.web removeObserver:self forKeyPath:@"canGoBack"];
        [tab.web removeObserver:self forKeyPath:@"canGoForward"];
        [tab.web removeObserver:self forKeyPath:@"estimatedProgress"];
        [tab.web removeObserver:self forKeyPath:@"loading"];
    } @catch (NSException *ignored) {
        (void)ignored;
    }
}

- (void)observeValueForKeyPath:(NSString *)keyPath ofObject:(id)object change:(NSDictionary *)change context:(void *)context {
    (void)change; (void)context;
    for (CBTab *tab in self.tabs) {
        if (tab.web == object) {
            if ([keyPath isEqualToString:@"title"]) {
                if (!tab.showingError) tab.pageTitle = tab.web.title ?: @"";
            } else if ([keyPath isEqualToString:@"URL"]) {
                if (!tab.showingError) {
                    NSString *u = tab.web.URL.absoluteString ?: @"";
                    if (![u isEqualToString:@"about:blank"]) tab.pageURL = u;
                }
            } else if ([keyPath isEqualToString:@"loading"]) {
                tab.loading = tab.web.loading;
            }
            [self refreshChrome];
            return;
        }
    }
}

- (void)loadStartPageInTab:(CBTab *)tab {
    if (!self.findBar.hidden) [self hideFind:nil];
    tab.showingError = NO;
    tab.errorURL = nil;
    tab.pageURL = @"";
    tab.pageTitle = @"New Tab";
    tab.web.pageZoom = cb_zoom_get("") / 100.0;
    [tab.web loadHTMLString:self.startHTML ?: @"<html><body></body></html>" baseURL:nil];
}

- (void)loadURLString:(NSString *)urlString inTab:(CBTab *)tab {
    if (tab == nil) return;
    if (urlString.length == 0) {
        [self loadStartPageInTab:tab];
        return;
    }
    if (!self.findBar.hidden) [self hideFind:nil];
    tab.showingError = NO;
    tab.errorURL = nil;
    tab.pendingURL = urlString;
    NSURL *url = [NSURL URLWithString:urlString];
    if (url != nil && url.scheme.length > 0) {
        if ([url.scheme isEqualToString:@"file"]) {
            NSURL *readable = [NSURL fileURLWithPath:url.path];
            [tab.web loadFileURL:readable allowingReadAccessToURL:readable.URLByDeletingLastPathComponent];
        } else {
            [tab.web loadRequest:[NSURLRequest requestWithURL:url]];
        }
    }
}

- (CBTab *)addTabWithURL:(NSString *)urlString activate:(BOOL)activate {
    CBTab *tab = [[CBTab alloc] init];
    tab.pageTitle = urlString.length > 0 ? urlString : @"New Tab";
    tab.pageURL = urlString ?: @"";

    WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
    cfg.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
    tab.web = [[WKWebView alloc] initWithFrame:self.contentHost.bounds configuration:cfg];
    tab.web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    tab.web.navigationDelegate = self;
    tab.web.allowsBackForwardNavigationGestures = YES;
    [self observeTab:tab];

    NSButton *pill = [[NSButton alloc] initWithFrame:NSMakeRect(0, 0, 140, 24)];
    pill.bezelStyle = NSBezelStyleRecessed;
    pill.title = @"New Tab";
    pill.tag = (NSInteger)self.tabs.count;
    pill.target = self;
    pill.action = @selector(pillClicked:);
    [pill setAccessibilityIdentifier:[NSString stringWithFormat:@"tab-%lu", (unsigned long)self.tabs.count]];
    tab.pill = pill;
    NSInteger insertIndex = (NSInteger)self.tabStrip.arrangedSubviews.count - 1;
    if (insertIndex < 0) insertIndex = 0;
    [self.tabStrip insertArrangedSubview:pill atIndex:insertIndex];

    [self.tabs addObject:tab];
    NSInteger index = (NSInteger)self.tabs.count - 1;
    if (activate || self.active < 0) {
        [self showTab:index];
    }

    if (urlString.length > 0) {
        [self loadURLString:urlString inTab:tab];
    } else {
        [self loadStartPageInTab:tab];
    }
    [self refreshChrome];
    return tab;
}

- (void)showTab:(NSInteger)index {
    if (index < 0 || index >= (NSInteger)self.tabs.count) return;
    for (CBTab *t in self.tabs) [t.web removeFromSuperview];
    self.active = index;
    CBTab *tab = self.tabs[(NSUInteger)index];
    tab.web.frame = self.contentHost.bounds;
    [self.contentHost addSubview:tab.web];
    [self.window makeFirstResponder:tab.web];
    [self refreshChrome];
}

/* ------------------------------------------------------------ actions */

- (void)pillClicked:(id)sender {
    NSButton *pill = (NSButton *)sender;
    [self showTab:pill.tag];
}

- (void)newTab:(id)sender {
    (void)sender;
    [self addTabWithURL:@"" activate:YES];
    [self.window makeFirstResponder:self.address];
}

- (void)closeActiveTab:(id)sender {
    (void)sender;
    CBTab *tab = [self activeTab];
    if (tab == nil) return;
    NSInteger index = self.active;
    [self unobserveTab:tab];
    [tab.web removeFromSuperview];
    [self.tabStrip removeArrangedSubview:tab.pill];
    [tab.pill removeFromSuperview];
    [self.tabs removeObjectAtIndex:(NSUInteger)index];
    for (NSUInteger i = 0; i < self.tabs.count; i++) {
        self.tabs[i].pill.tag = (NSInteger)i;
        [self.tabs[i].pill setAccessibilityIdentifier:[NSString stringWithFormat:@"tab-%lu", (unsigned long)i]];
    }
    if (self.tabs.count == 0) {
        [self.window performClose:nil];
        return;
    }
    NSInteger next = index < (NSInteger)self.tabs.count ? index : (NSInteger)self.tabs.count - 1;
    self.active = -1;
    [self showTab:next];
}

- (void)goBack:(id)sender {
    (void)sender;
    CBTab *tab = [self activeTab];
    if (tab != nil && tab.web.canGoBack) [tab.web goBack];
}

- (void)goForward:(id)sender {
    (void)sender;
    CBTab *tab = [self activeTab];
    if (tab != nil && tab.web.canGoForward) [tab.web goForward];
}

- (void)goHome:(id)sender {
    (void)sender;
    CBTab *tab = [self activeTab];
    if (tab == nil) {
        [self addTabWithURL:@"" activate:YES];
        return;
    }
    [self loadStartPageInTab:tab];
    [self.window makeFirstResponder:tab.web];
}

- (void)reloadOrStop:(id)sender {
    (void)sender;
    CBTab *tab = [self activeTab];
    if (tab == nil) return;
    if (tab.web.loading) {
        [tab.web stopLoading];
        tab.loading = NO;
        [self refreshChrome];
        return;
    }
    if (tab.showingError && tab.errorURL.length > 0) {
        [self loadURLString:tab.errorURL inTab:tab];
    } else if (tab.web.URL != nil && ![tab.web.URL.absoluteString isEqualToString:@"about:blank"]) {
        [tab.web reload];
    } else {
        [self loadStartPageInTab:tab];
    }
}

- (void)focusAddress:(id)sender {
    (void)sender;
    [self.window makeFirstResponder:self.address];
    [self.address selectText:nil];
}

- (void)selectTabFromKey:(NSInteger)number {
    if (number >= 1 && number <= (NSInteger)self.tabs.count) [self showTab:number - 1];
}

- (void)selectTabFromMenu:(id)sender {
    NSMenuItem *item = (NSMenuItem *)sender;
    [self selectTabFromKey:item.tag];
}

- (void)cycleTab:(NSInteger)delta {
    NSInteger n = (NSInteger)self.tabs.count;
    if (n < 2) return;
    NSInteger next = (self.active + delta + n) % n;
    [self showTab:next];
}

- (void)nextTabKey:(id)sender {
    (void)sender;
    [self cycleTab:1];
}

- (void)previousTabKey:(id)sender {
    (void)sender;
    [self cycleTab:-1];
}

- (void)submitAddress:(id)sender {
    (void)sender;
    NSString *input = self.address.stringValue ?: @"";
    char out[4096];
    out[0] = '\0';
    const char *raw = input.UTF8String ?: "";
    if (g_normalize != NULL && g_normalize(raw, out, sizeof(out))) {
        input = [NSString stringWithUTF8String:out] ?: input;
    }
    CBTab *tab = [self activeTab];
    if (tab == nil) {
        tab = [self addTabWithURL:input activate:YES];
    } else {
        [self loadURLString:input inTab:tab];
    }
    if (tab != nil) [self.window makeFirstResponder:tab.web];
    [self refreshChrome];
}

/* ---------------------------------------------------------- bookmarks */

- (void)bookmarkClicked:(id)sender {
    NSButton *b = (NSButton *)sender;
    NSInteger idx = b.tag;
    NSString *url = (idx >= 0 && idx < (NSInteger)self.bookmarkURLs.count) ? self.bookmarkURLs[(NSUInteger)idx] : @"";
    if (url.length == 0) return;
    CBTab *tab = [self activeTab];
    if (tab == nil) tab = [self addTabWithURL:url activate:YES];
    else [self loadURLString:url inTab:tab];
    if (tab != nil) [self.window makeFirstResponder:tab.web];
    [self refreshChrome];
}

- (void)toggleBookmark:(id)sender {
    (void)sender;
    CBTab *tab = [self activeTab];
    if (tab == nil) return;
    NSString *url = [self currentURLString];
    if (url.length == 0) return;
    NSString *title = tab.pageTitle.length > 0 && !tab.showingError ? tab.pageTitle : url;
    cb_bookmarks_toggle(url.UTF8String, title.UTF8String);
    [self refreshBookmarksBar];
}

/* --------------------------------------------------------- find in page */

- (void)findString:(NSString *)query forward:(BOOL)forward {
    CBTab *tab = [self activeTab];
    if (tab == nil || query.length == 0) {
        self.findStatus.stringValue = @"";
        return;
    }
    WKFindConfiguration *cfg = [[WKFindConfiguration alloc] init];
    cfg.backwards = !forward;
    cfg.caseSensitive = NO;
    cfg.wraps = YES;
    __weak CBWindowController *weakSelf = self;
    [tab.web findString:query withConfiguration:cfg completionHandler:^(WKFindResult *result) {
        NSString *status = result.matchFound ? @"Match found" : @"No matches";
        dispatch_async(dispatch_get_main_queue(), ^{
            weakSelf.findStatus.stringValue = status;
        });
    }];
}

- (void)showFind:(id)sender {
    (void)sender;
    self.findBar.hidden = NO;
    [self.window makeFirstResponder:self.findField];
    [self.findField selectText:nil];
    if (self.findField.stringValue.length > 0) [self findString:self.findField.stringValue forward:YES];
}

- (void)findNext:(id)sender {
    (void)sender;
    [self findString:self.findField.stringValue forward:YES];
}

- (void)findPrevious:(id)sender {
    (void)sender;
    [self findString:self.findField.stringValue forward:NO];
}

- (void)hideFind:(id)sender {
    (void)sender;
    self.findBar.hidden = YES;
    CBTab *tab = [self activeTab];
    if (tab != nil) [self.window makeFirstResponder:tab.web];
}

- (void)controlTextDidChange:(NSNotification *)obj {
    if (obj.object == self.findField) {
        [self findString:self.findField.stringValue forward:YES];
    }
}

/* --------------------------------------------------------------- zoom */

- (void)applyZoomPercent:(int)pct persist:(BOOL)persist {
    CBTab *tab = [self activeTab];
    if (tab == nil) return;
    if (pct < 50) pct = 50;
    if (pct > 300) pct = 300;
    tab.web.pageZoom = pct / 100.0;
    if (persist) {
        NSString *url = tab.web.URL.absoluteString;
        if (url == nil || url.length == 0 || [url isEqualToString:@"about:blank"]) url = tab.pageURL;
        if (url.length == 0) url = @"";
        cb_zoom_set(url.UTF8String, pct);
    }
    [self refreshChrome];
}

- (void)zoomIn:(id)sender {
    (void)sender;
    CBTab *tab = [self activeTab];
    if (tab == nil) return;
    int cur = cb_nearest_zoom_step([self zoomPercentForTab:tab]);
    static const int steps[] = {50, 67, 75, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300};
    int next = cur;
    for (int i = 0; i < (int)(sizeof(steps) / sizeof(steps[0])); i++) {
        if (steps[i] > cur) { next = steps[i]; break; }
    }
    [self applyZoomPercent:next persist:YES];
}

- (void)zoomOut:(id)sender {
    (void)sender;
    CBTab *tab = [self activeTab];
    if (tab == nil) return;
    int cur = cb_nearest_zoom_step([self zoomPercentForTab:tab]);
    static const int steps[] = {50, 67, 75, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300};
    int next = cur;
    for (int i = (int)(sizeof(steps) / sizeof(steps[0])) - 1; i >= 0; i--) {
        if (steps[i] < cur) { next = steps[i]; break; }
    }
    [self applyZoomPercent:next persist:YES];
}

- (void)zoomReset:(id)sender {
    (void)sender;
    [self applyZoomPercent:100 persist:YES];
}

- (void)handleEscape {
    if (!self.findBar.hidden) {
        [self hideFind:nil];
        return;
    }
    CBTab *tab = [self activeTab];
    if (tab != nil && tab.web.loading) {
        [tab.web stopLoading];
        tab.loading = NO;
        [self refreshChrome];
    }
}

/* ------------------------------------------------------- navigation delegate */

- (CBTab *)tabForWebView:(WKWebView *)webView {
    for (CBTab *tab in self.tabs) {
        if (tab.web == webView) return tab;
    }
    return nil;
}

- (void)webView:(WKWebView *)webView decidePolicyForNavigationAction:(WKNavigationAction *)navigationAction decisionHandler:(void (^)(WKNavigationActionPolicy))decisionHandler {
    CBTab *tab = [self tabForWebView:webView];
    NSURL *reqURL = navigationAction.request.URL;
    if (tab != nil && reqURL != nil && ![reqURL.scheme isEqualToString:@"about"]) {
        tab.showingError = NO;
        tab.errorURL = nil;
        tab.pendingURL = reqURL.absoluteString;
    }
    if (navigationAction.targetFrame == nil && reqURL != nil) {
        NSString *target = reqURL.absoluteString;
        if (target.length > 0) {
            dispatch_async(dispatch_get_main_queue(), ^{
                [self addTabWithURL:target activate:YES];
            });
        }
        decisionHandler(WKNavigationActionPolicyCancel);
        return;
    }
    decisionHandler(WKNavigationActionPolicyAllow);
}

- (void)webView:(WKWebView *)webView didStartProvisionalNavigation:(WKNavigation *)navigation {
    (void)navigation;
    CBTab *tab = [self tabForWebView:webView];
    if (tab != nil) {
        tab.loading = YES;
        [self refreshChrome];
    }
}

- (void)webView:(WKWebView *)webView didFinishNavigation:(WKNavigation *)navigation {
    (void)navigation;
    CBTab *tab = [self tabForWebView:webView];
    if (tab != nil) {
        tab.loading = webView.loading;
        if (!tab.showingError) {
            tab.pendingURL = nil;
            tab.pageTitle = webView.title ?: tab.pageTitle;
            NSString *u = webView.URL.absoluteString ?: @"";
            if (u.length > 0 && ![u isEqualToString:@"about:blank"]) {
                tab.pageURL = u;
                int pct = cb_zoom_get(u.UTF8String);
                webView.pageZoom = pct / 100.0;
            } else if (tab.pageURL.length > 0) {
                int pct = cb_zoom_get(tab.pageURL.UTF8String);
                webView.pageZoom = pct / 100.0;
            }
        }
        [self refreshChrome];
    }
}

- (void)showErrorForWebView:(WKWebView *)webView failedURL:(NSString *)failedURL message:(NSString *)message {
    CBTab *tab = [self tabForWebView:webView];
    if (tab == nil) return;
    tab.showingError = YES;
    tab.loading = NO;
    tab.errorURL = failedURL.length > 0 ? failedURL : (tab.pageURL ?: @"");
    tab.pageTitle = @"Could not load page";
    NSString *escapedURL = html_escape(failedURL ?: @"");
    NSString *escapedMsg = html_escape(message ?: @"Unknown error");
    NSString *html = [NSString stringWithFormat:
        @"<!doctype html><html><head><meta charset='utf-8'><title>Could not load page</title>"
        @"<style>"
        @"html,body{margin:0;height:100%%;font-family:-apple-system,BlinkMacSystemFont,'Helvetica Neue',Arial,sans-serif;}"
        @"body{background:#fff7f5;color:#2a1414;display:flex;align-items:center;justify-content:center;}"
        @".card{max-width:560px;padding:40px 48px;background:#fff;border-radius:18px;border:1px solid #ffdcd8;box-shadow:0 18px 50px rgba(190,30,35,.14);}"
        @".badge{display:inline-block;padding:4px 10px;border-radius:999px;background:#ffe4e1;color:#b81f2b;font-size:12px;font-weight:700;margin-bottom:14px;}"
        @"h2{margin:0 0 10px;font-size:26px;color:#2a1414;}"
        @"p{margin:0 0 12px;color:#6b4441;font-size:14px;line-height:1.5;}"
        @"code{background:#fff0ee;color:#b81f2b;padding:2px 6px;border-radius:6px;font-size:12px;word-break:break-all;}"
        @"a.btn{display:inline-block;margin-top:14px;padding:10px 18px;border-radius:10px;background:#c81e2b;color:#fff;text-decoration:none;font-weight:600;font-size:14px;}"
        "@</style></head><body><div class='card'>"
        @"<div class='badge'>LOAD FAILED</div>"
        @"<h2>This page couldn't be loaded</h2>"
        @"<p><code>%@</code></p>"
        @"<p>%@</p>"
        @"<p>Check the address or your connection, then try again.</p>"
        @"<a class='btn' href='%@'>Try Again</a>"
        @"</div></body></html>",
        escapedURL, escapedMsg, escapedURL];
    [tab.web loadHTMLString:html baseURL:nil];
    [self refreshChrome];
}

- (void)webView:(WKWebView *)webView didFailProvisionalNavigation:(WKNavigation *)navigation withError:(NSError *)error {
    (void)navigation;
    if (error.code == NSURLErrorCancelled) return;
    CBTab *tab = [self tabForWebView:webView];
    NSString *failed = error.userInfo[NSURLErrorFailingURLStringErrorKey];
    if (failed.length == 0 && tab != nil) failed = tab.pendingURL ?: @"";
    if (failed.length == 0) failed = webView.URL.absoluteString ?: @"";
    if ([failed isEqualToString:@"about:blank"] && tab != nil && tab.pendingURL.length > 0) failed = tab.pendingURL;
    [self showErrorForWebView:webView failedURL:failed message:error.localizedDescription];
}

- (void)webView:(WKWebView *)webView didFailNavigation:(WKNavigation *)navigation withError:(NSError *)error {
    (void)navigation;
    if (error.code == NSURLErrorCancelled) return;
    CBTab *tab = [self tabForWebView:webView];
    if (tab != nil && tab.showingError) return;
    NSString *failed = error.userInfo[NSURLErrorFailingURLStringErrorKey];
    if (failed.length == 0 && tab != nil) failed = tab.pendingURL ?: @"";
    if (failed.length == 0) failed = webView.URL.absoluteString ?: (tab.pageURL ?: @"");
    [self showErrorForWebView:webView failedURL:failed message:error.localizedDescription];
}

/* -------------------------------------------------------------- window delegate */

- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    for (CBTab *tab in self.tabs) [self unobserveTab:tab];
    [NSApp terminate:nil];
}

@end

/* ------------------------------------------------------------------ menus */

static void cb_add_menu_item(NSMenu *menu, NSString *title, SEL action, NSString *key, id target) {
    NSMenuItem *item = [menu addItemWithTitle:title action:action keyEquivalent:key ?: @""];
    item.target = target;
}

static void installMenus(CBWindowController *controller, NSString *appName) {
    NSMenu *menubar = [[NSMenu alloc] init];
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    [menubar addItem:appItem];
    NSMenu *appMenu = [[NSMenu alloc] initWithTitle:appName];
    [appMenu addItemWithTitle:[NSString stringWithFormat:@"About %@", appName] action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:[NSString stringWithFormat:@"Hide %@", appName] action:@selector(hide:) keyEquivalent:@"h"];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:[NSString stringWithFormat:@"Quit %@", appName] action:@selector(terminate:) keyEquivalent:@"q"];
    appItem.submenu = appMenu;

    NSMenuItem *fileItem = [[NSMenuItem alloc] init];
    [menubar addItem:fileItem];
    NSMenu *fileMenu = [[NSMenu alloc] initWithTitle:@"File"];
    cb_add_menu_item(fileMenu, @"New Tab", @selector(newTab:), @"t", controller);
    cb_add_menu_item(fileMenu, @"Close Tab", @selector(closeActiveTab:), @"w", controller);
    [fileMenu addItem:[NSMenuItem separatorItem]];
    cb_add_menu_item(fileMenu, @"Home", @selector(goHome:), @"", controller);
    fileItem.submenu = fileMenu;

    NSMenuItem *editItem = [[NSMenuItem alloc] init];
    [menubar addItem:editItem];
    NSMenu *editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [editMenu addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
    [editMenu addItemWithTitle:@"Redo" action:@selector(redo:) keyEquivalent:@"Z"];
    [editMenu addItem:[NSMenuItem separatorItem]];
    [editMenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [editMenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [editMenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [editMenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    [editMenu addItem:[NSMenuItem separatorItem]];
    cb_add_menu_item(editMenu, @"Find in Page", @selector(showFind:), @"f", controller);
    editItem.submenu = editMenu;

    NSMenuItem *navItem = [[NSMenuItem alloc] init];
    [menubar addItem:navItem];
    NSMenu *navMenu = [[NSMenu alloc] initWithTitle:@"Navigate"];
    cb_add_menu_item(navMenu, @"Back", @selector(goBack:), @"[", controller);
    cb_add_menu_item(navMenu, @"Forward", @selector(goForward:), @"]", controller);
    cb_add_menu_item(navMenu, @"Reload", @selector(reloadOrStop:), @"r", controller);
    cb_add_menu_item(navMenu, @"Focus Address Field", @selector(focusAddress:), @"l", controller);
    [navMenu addItem:[NSMenuItem separatorItem]];
    cb_add_menu_item(navMenu, @"Zoom In", @selector(zoomIn:), @"+", controller);
    cb_add_menu_item(navMenu, @"Zoom Out", @selector(zoomOut:), @"-", controller);
    cb_add_menu_item(navMenu, @"Actual Size", @selector(zoomReset:), @"0", controller);
    [navMenu addItem:[NSMenuItem separatorItem]];
    NSMenuItem *nextTab = [navMenu addItemWithTitle:@"Next Tab" action:@selector(nextTabKey:) keyEquivalent:@"]"];
    nextTab.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    NSMenuItem *prevTab = [navMenu addItemWithTitle:@"Previous Tab" action:@selector(previousTabKey:) keyEquivalent:@"["];
    prevTab.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    navItem.submenu = navMenu;

    NSMenuItem *bookItem = [[NSMenuItem alloc] init];
    [menubar addItem:bookItem];
    NSMenu *bookMenu = [[NSMenu alloc] initWithTitle:@"Bookmarks"];
    cb_add_menu_item(bookMenu, @"Add / Remove Bookmark", @selector(toggleBookmark:), @"d", controller);
    bookItem.submenu = bookMenu;

    NSMenuItem *windowItem = [[NSMenuItem alloc] init];
    [menubar addItem:windowItem];
    NSMenu *windowMenu = [[NSMenu alloc] initWithTitle:@"Window"];
    [windowMenu addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [windowMenu addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@""];
    [windowMenu addItem:[NSMenuItem separatorItem]];
    for (int n = 1; n <= 9; n++) {
        NSString *key = [NSString stringWithFormat:@"%d", n];
        NSString *label = [NSString stringWithFormat:@"Tab %d", n];
        NSMenuItem *tabItem = [windowMenu addItemWithTitle:label action:@selector(selectTabFromMenu:) keyEquivalent:key];
        tabItem.tag = n;
        tabItem.target = controller;
    }
    windowItem.submenu = windowMenu;

    NSApp.mainMenu = menubar;
}

/* ------------------------------------------------------------- key monitor */

static id g_key_monitor = nil;

static void installKeyMonitor(CBWindowController *controller) {
    if (g_key_monitor != nil) return;
    g_key_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^NSEvent *(NSEvent *event) {
        NSEventModifierFlags mods = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
        if (event.keyCode == 53 && (mods & ~NSEventModifierFlagCapsLock) == 0) {
            [controller handleEscape];
            return nil;
        }
        if ((mods & NSEventModifierFlagCommand) == 0) return event;
        if ((mods & NSEventModifierFlagOption) != 0) return event;
        NSString *chars = event.charactersIgnoringModifiers.lowercaseString;
        BOOL shift = (mods & NSEventModifierFlagShift) != 0;
        if (event.keyCode >= 18 && event.keyCode <= 26 && !shift) {
            NSInteger number = (NSInteger)(event.keyCode - 17);
            [controller selectTabFromKey:number];
            return nil;
        }
        if ([chars isEqualToString:@"w"] && shift) return event;
        if ([chars isEqualToString:@"f"]) { [controller showFind:nil]; return nil; }
        if ([chars isEqualToString:@"d"]) { [controller toggleBookmark:nil]; return nil; }
        if ([chars isEqualToString:@"+"] || [chars isEqualToString:@"="]) { [controller zoomIn:nil]; return nil; }
        if ([chars isEqualToString:@"-"]) { [controller zoomOut:nil]; return nil; }
        if ([chars isEqualToString:@"0"]) { [controller zoomReset:nil]; return nil; }
        return event;
    }];
}

/* ----------------------------------------------------------------- engine */

int cb_engine_available(void) {
    Class wk = NSClassFromString(@"WKWebView");
    return wk != Nil ? 1 : 0;
}

int cb_engine_run(const char *title, const char *const *urls, int count,
                  const char *start_html, char *err, int errcap) {
    (void)err; (void)errcap;
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSString *appName = [NSString stringWithUTF8String:title ?: "CBrowser"];
        NSRect screen = NSScreen.mainScreen.visibleFrame;
        NSRect frame = NSMakeRect(NSMidX(screen) - 600, NSMidY(screen) - 400, 1200, 800);
        CBWindowController *controller = [[CBWindowController alloc] initWithFrame:frame title:appName];
        controller.startHTML = [NSString stringWithUTF8String:start_html ?: ""];
        installMenus(controller, appName);
        installKeyMonitor(controller);

        if (count > 0 && urls != NULL) {
            for (int i = 0; i < count; i++) {
                NSString *u = urls[i] != NULL ? [NSString stringWithUTF8String:urls[i]] : @"";
                [controller addTabWithURL:u activate:(i == 0)];
            }
        } else {
            [controller addTabWithURL:@"" activate:YES];
        }
        [NSApp activateIgnoringOtherApps:YES];
        [NSApp run];
        return 0;
    }
}

/* ---------------------------------------------------------- headless fetch */

@interface CBFetch : NSObject <WKNavigationDelegate>
@property (nonatomic, strong) WKWebView *web;
@property (nonatomic, assign) BOOL done;
@property (nonatomic, assign) BOOL failed;
@end

@implementation CBFetch
- (void)webView:(WKWebView *)webView didFinishNavigation:(WKNavigation *)navigation {
    (void)webView; (void)navigation;
    self.done = YES;
}
- (void)webView:(WKWebView *)webView didFailNavigation:(WKNavigation *)navigation withError:(NSError *)error {
    (void)webView; (void)navigation; (void)error;
    self.done = YES;
    self.failed = YES;
}
- (void)webView:(WKWebView *)webView didFailProvisionalNavigation:(WKNavigation *)navigation withError:(NSError *)error {
    (void)webView; (void)navigation; (void)error;
    self.done = YES;
    self.failed = YES;
}
@end

int cb_engine_fetch(const char *url, char *out, int cap, int timeout_ms,
                    char *err, int errcap) {
    @autoreleasepool {
        if (url == NULL || out == NULL || cap <= 0) {
            set_err(err, errcap, @"invalid argument");
            return -1;
        }
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        CBFetch *fetcher = [[CBFetch alloc] init];
        WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
        cfg.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
        fetcher.web = [[WKWebView alloc] initWithFrame:NSMakeRect(0, 0, 1200, 900) configuration:cfg];
        fetcher.web.navigationDelegate = fetcher;

        NSString *target = [NSString stringWithUTF8String:url];
        NSURL *nsurl = [NSURL URLWithString:target];
        if (nsurl == nil) {
            set_err(err, errcap, @"bad URL");
            return -1;
        }
        if (nsurl.isFileURL) {
            NSURL *readable = [NSURL fileURLWithPath:nsurl.path];
            [fetcher.web loadFileURL:readable allowingReadAccessToURL:readable.URLByDeletingLastPathComponent];
        } else if ([nsurl.scheme isEqualToString:@"about"] && [nsurl.absoluteString isEqualToString:@"about:blank"]) {
            set_err(err, errcap, @"about:blank has no content");
            return -1;
        } else {
            [fetcher.web loadRequest:[NSURLRequest requestWithURL:nsurl]];
        }

        NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:(timeout_ms > 0 ? timeout_ms : 10000) / 1000.0];
        while (!fetcher.done && [deadline timeIntervalSinceNow] > 0) {
            [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
        }
        if (!fetcher.done) {
            set_err(err, errcap, @"timeout waiting for WebKit");
            return -1;
        }
        if (fetcher.failed) {
            set_err(err, errcap, @"WebKit failed to load the page");
            return -1;
        }

        __block NSString *json = nil;
        __block BOOL finished = NO;
        NSString *script = @"JSON.stringify({title: document.title, text: document.body ? document.body.innerText : ''})";
        [fetcher.web evaluateJavaScript:script completionHandler:^(id result, NSError *error) {
            (void)error;
            json = [result isKindOfClass:[NSString class]] ? result : nil;
            finished = YES;
        }];
        NSDate *jsDeadline = [NSDate dateWithTimeIntervalSinceNow:5.0];
        while (!finished && [jsDeadline timeIntervalSinceNow] > 0) {
            [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
        }
        if (json == nil) {
            set_err(err, errcap, @"WebKit returned no document");
            return -1;
        }
        NSData *data = [json dataUsingEncoding:NSUTF8StringEncoding];
        NSDictionary *obj = data != nil ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
        NSString *title = [obj[@"title"] isKindOfClass:[NSString class]] ? obj[@"title"] : @"";
        NSString *text = [obj[@"text"] isKindOfClass:[NSString class]] ? obj[@"text"] : @"";
        NSString *joined = [NSString stringWithFormat:@"%@\n%@", title, text];
        const char *utf8 = joined.UTF8String ?: "";
        snprintf(out, (size_t)cap, "%s", utf8);
        return 0;
    }
}
