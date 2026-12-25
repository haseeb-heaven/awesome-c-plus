/*
 * bridge.m — native AppKit + WKWebView engine for red-browser.
 *
 * A thin Objective-C layer: one window with a native toolbar (back/forward,
 * address field, new-tab button), a row of tab pills and a WKWebView per tab
 * using a non-persistent data store. The C+ side supplies the address-bar
 * normalizer and the start page; everything the user sees is rendered by
 * WebKit.
 */
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#include <string.h>
#include "bridge.h"

static rb_normalize_fn g_normalize = NULL;

void rb_engine_set_normalizer(rb_normalize_fn fn) { g_normalize = fn; }

static void set_err(char *err, int cap, NSString *msg) {
    if (err == NULL || cap <= 0) return;
    snprintf(err, (size_t)cap, "%s", msg != nil ? msg.UTF8String : "unknown error");
}

/* ------------------------------------------------------------------ tab */

@interface RBTab : NSObject
@property (nonatomic, strong) WKWebView *web;
@property (nonatomic, copy) NSString *pageTitle;
@property (nonatomic, copy) NSString *pageURL;
@property (nonatomic, strong) NSButton *pill;
@end

@implementation RBTab
@end

/* ---------------------------------------------------------------- window */

@interface RBWindowController : NSObject <NSWindowDelegate, WKNavigationDelegate, NSTextFieldDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) NSMutableArray<RBTab *> *tabs;
@property (nonatomic, assign) NSInteger active;
@property (nonatomic, strong) NSTextField *address;
@property (nonatomic, strong) NSButton *backButton;
@property (nonatomic, strong) NSButton *forwardButton;
@property (nonatomic, strong) NSView *contentHost;
@property (nonatomic, strong) NSStackView *tabStrip;
@property (nonatomic, copy) NSString *startHTML;
- (instancetype)initWithFrame:(NSRect)frame title:(NSString *)title;
- (RBTab *)addTabWithURL:(NSString *)urlString activate:(BOOL)activate;
- (void)showTab:(NSInteger)index;
- (void)refreshChrome;
@end

@implementation RBWindowController

- (instancetype)initWithFrame:(NSRect)frame title:(NSString *)title {
    self = [super init];
    if (self == nil) return nil;
    self.tabs = [NSMutableArray array];
    self.active = -1;

    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                              NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    self.window = [[NSWindow alloc] initWithContentRect:frame styleMask:style
                                                backing:NSBackingStoreBuffered defer:NO];
    self.window.title = title;
    self.window.minSize = NSMakeSize(520, 360);
    self.window.delegate = self;
    self.window.releasedWhenClosed = NO;
    [self.window setFrameAutosaveName:@"RedBrowserWindow"];

    NSView *root = [[NSView alloc] initWithFrame:frame];
    root.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.window.contentView = root;

    NSVisualEffectView *chrome = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, frame.size.height - 78, frame.size.width, 78)];
    chrome.material = NSVisualEffectMaterialHeaderView;
    chrome.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    chrome.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [root addSubview:chrome];

    /* toolbar row: back / forward / address / new tab */
    NSStackView *bar = [[NSStackView alloc] initWithFrame:NSMakeRect(10, 42, frame.size.width - 20, 30)];
    bar.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    bar.spacing = 6;
    bar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [chrome addSubview:bar];

    self.backButton = [NSButton buttonWithImage:[NSImage imageWithSystemSymbolName:@"chevron.left" accessibilityDescription:@"Back"]
                                         target:self action:@selector(goBack:)];
    self.backButton.bezelStyle = NSBezelStyleTexturedRounded;
    self.backButton.toolTip = @"Back";
    self.forwardButton = [NSButton buttonWithImage:[NSImage imageWithSystemSymbolName:@"chevron.right" accessibilityDescription:@"Forward"]
                                            target:self action:@selector(goForward:)];
    self.forwardButton.bezelStyle = NSBezelStyleTexturedRounded;
    self.forwardButton.toolTip = @"Forward";

    self.address = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 200, 26)];
    self.address.placeholderString = @"Search or enter a URL";
    self.address.font = [NSFont systemFontOfSize:13];
    self.address.bezelStyle = NSTextFieldRoundedBezel;
    self.address.delegate = self;
    self.address.target = self;
    self.address.action = @selector(submitAddress:);
    [self.address setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];

    NSButton *newTab = [NSButton buttonWithImage:[NSImage imageWithSystemSymbolName:@"plus" accessibilityDescription:@"New tab"]
                                          target:self action:@selector(newTab:)];
    newTab.bezelStyle = NSBezelStyleTexturedRounded;
    newTab.toolTip = @"New tab (⌘T)";

    [bar addArrangedSubview:self.backButton];
    [bar addArrangedSubview:self.forwardButton];
    [bar addArrangedSubview:self.address];
    [bar addArrangedSubview:newTab];

    /* tab pills row: one button per tab */
    self.tabStrip = [[NSStackView alloc] initWithFrame:NSMakeRect(10, 8, frame.size.width - 20, 26)];
    self.tabStrip.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    self.tabStrip.spacing = 6;
    self.tabStrip.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [chrome addSubview:self.tabStrip];

    self.contentHost = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height - 78)];
    self.contentHost.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [root addSubview:self.contentHost];

    [self.window makeKeyAndOrderFront:nil];
    return self;
}

- (RBTab *)activeTab {
    if (self.active < 0 || self.active >= (NSInteger)self.tabs.count) return nil;
    return self.tabs[(NSUInteger)self.active];
}

- (void)refreshChrome {
    RBTab *tab = [self activeTab];
    if (tab != nil) {
        self.backButton.enabled = tab.web.canGoBack;
        self.forwardButton.enabled = tab.web.canGoForward;
        NSURL *url = tab.web.URL;
        NSString *shown = (url != nil && url.isFileURL) ? url.path : (url.absoluteString ?: @"");
        if (self.address.currentEditor == nil) self.address.stringValue = shown;
    }
    for (NSUInteger i = 0; i < self.tabs.count; i++) {
        RBTab *t = self.tabs[i];
        NSString *label = t.pageTitle.length > 0 ? t.pageTitle : (t.pageURL.length > 0 ? t.pageURL : @"New Tab");
        if (label.length > 26) label = [[label substringToIndex:25] stringByAppendingString:@"…"];
        t.pill.title = label;
        t.pill.state = ((NSInteger)i == self.active) ? NSControlStateValueOn : NSControlStateValueOff;
    }
}

- (void)observeTab:(RBTab *)tab {
    [tab.web addObserver:self forKeyPath:@"title" options:NSKeyValueObservingOptionNew context:NULL];
    [tab.web addObserver:self forKeyPath:@"URL" options:NSKeyValueObservingOptionNew context:NULL];
    [tab.web addObserver:self forKeyPath:@"canGoBack" options:NSKeyValueObservingOptionNew context:NULL];
    [tab.web addObserver:self forKeyPath:@"canGoForward" options:NSKeyValueObservingOptionNew context:NULL];
}

- (void)unobserveTab:(RBTab *)tab {
    @try {
        [tab.web removeObserver:self forKeyPath:@"title"];
        [tab.web removeObserver:self forKeyPath:@"URL"];
        [tab.web removeObserver:self forKeyPath:@"canGoBack"];
        [tab.web removeObserver:self forKeyPath:@"canGoForward"];
    } @catch (NSException *ignored) {
        (void)ignored;
    }
}

- (void)observeValueForKeyPath:(NSString *)keyPath ofObject:(id)object change:(NSDictionary *)change context:(void *)context {
    (void)change; (void)context;
    for (RBTab *tab in self.tabs) {
        if (tab.web == object) {
            if ([keyPath isEqualToString:@"title"]) {
                tab.pageTitle = tab.web.title ?: @"";
            } else if ([keyPath isEqualToString:@"URL"]) {
                tab.pageURL = tab.web.URL.absoluteString ?: @"";
            }
            [self refreshChrome];
            return;
        }
    }
}

- (void)loadURLString:(NSString *)urlString inTab:(RBTab *)tab {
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

- (RBTab *)addTabWithURL:(NSString *)urlString activate:(BOOL)activate {
    RBTab *tab = [[RBTab alloc] init];
    tab.pageTitle = @"New Tab";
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
    tab.pill = pill;
    [self.tabStrip addArrangedSubview:pill];

    [self.tabs addObject:tab];
    NSInteger index = (NSInteger)self.tabs.count - 1;
    if (activate || self.active < 0) {
        [self showTab:index];
    }

    if (urlString.length > 0) {
        [self loadURLString:urlString inTab:tab];
    } else {
        [tab.web loadHTMLString:self.startHTML ?: @"<html><body></body></html>" baseURL:nil];
    }
    [self refreshChrome];
    return tab;
}

- (void)showTab:(NSInteger)index {
    if (index < 0 || index >= (NSInteger)self.tabs.count) return;
    for (RBTab *t in self.tabs) [t.web removeFromSuperview];
    self.active = index;
    RBTab *tab = self.tabs[(NSUInteger)index];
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
    RBTab *tab = [self activeTab];
    if (tab == nil) return;
    NSInteger index = self.active;
    [self unobserveTab:tab];
    [tab.web removeFromSuperview];
    [self.tabStrip removeArrangedSubview:tab.pill];
    [tab.pill removeFromSuperview];
    [self.tabs removeObjectAtIndex:(NSUInteger)index];
    for (NSUInteger i = 0; i < self.tabs.count; i++) self.tabs[i].pill.tag = (NSInteger)i;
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
    RBTab *tab = [self activeTab];
    if (tab != nil && tab.web.canGoBack) [tab.web goBack];
}

- (void)goForward:(id)sender {
    (void)sender;
    RBTab *tab = [self activeTab];
    if (tab != nil && tab.web.canGoForward) [tab.web goForward];
}

- (void)reload:(id)sender {
    (void)sender;
    RBTab *tab = [self activeTab];
    if (tab != nil) [tab.web reload];
}

- (void)focusAddress:(id)sender {
    (void)sender;
    [self.window makeFirstResponder:self.address];
    [self.address selectText:nil];
}

- (void)selectTabFromKey:(NSInteger)number {
    if (number >= 1 && number <= (NSInteger)self.tabs.count) [self showTab:number - 1];
}

- (void)cycleTab:(NSInteger)delta {
    NSInteger n = (NSInteger)self.tabs.count;
    if (n < 2) return;
    NSInteger next = (self.active + delta + n) % n;
    [self showTab:next];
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
    RBTab *tab = [self activeTab];
    if (tab == nil) {
        [self addTabWithURL:input activate:YES];
    } else {
        [self loadURLString:input inTab:tab];
    }
    [self.window makeFirstResponder:tab.web];
}

/* ------------------------------------------------------- navigation delegate */

- (void)webView:(WKWebView *)webView decidePolicyForNavigationAction:(WKNavigationAction *)navigationAction decisionHandler:(void (^)(WKNavigationActionPolicy))decisionHandler {
    (void)webView;
    if (navigationAction.targetFrame == nil && navigationAction.request.URL != nil) {
        NSString *target = navigationAction.request.URL.absoluteString;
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

- (void)webView:(WKWebView *)webView didFinishNavigation:(WKNavigation *)navigation {
    (void)navigation;
    for (RBTab *tab in self.tabs) {
        if (tab.web == webView) {
            tab.pageTitle = webView.title ?: tab.pageTitle;
            tab.pageURL = webView.URL.absoluteString ?: tab.pageURL;
            break;
        }
    }
    [self refreshChrome];
}

- (void)webView:(WKWebView *)webView didFailProvisionalNavigation:(WKNavigation *)navigation withError:(NSError *)error {
    (void)navigation;
    for (RBTab *tab in self.tabs) {
        if (tab.web == webView) {
            NSString *html = [NSString stringWithFormat:
                @"<html><body style='font-family:-apple-system;background:#fff7f5;color:#2a1414;padding:40px'>"
                @"<h2 style='color:#c81e2b'>Could not load page</h2><p>%@</p><p style='color:#8a5552'>%@</p></body></html>",
                webView.URL.absoluteString ?: @"", error.localizedDescription ?: @""];
            [tab.web loadHTMLString:html baseURL:nil];
            break;
        }
    }
}

/* -------------------------------------------------------------- window delegate */

- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    for (RBTab *tab in self.tabs) [self unobserveTab:tab];
    [NSApp terminate:nil];
}

@end

/* ------------------------------------------------------------------ menus */

static void installMenus(NSString *appName) {
    NSMenu *menubar = [[NSMenu alloc] init];
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    [menubar addItem:appItem];
    NSMenu *appMenu = [[NSMenu alloc] initWithTitle:appName];
    [appMenu addItemWithTitle:[NSString stringWithFormat:@"About %@", appName] action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:[NSString stringWithFormat:@"Quit %@", appName] action:@selector(terminate:) keyEquivalent:@"q"];
    appItem.submenu = appMenu;

    NSMenuItem *fileItem = [[NSMenuItem alloc] init];
    [menubar addItem:fileItem];
    NSMenu *fileMenu = [[NSMenu alloc] initWithTitle:@"File"];
    [fileMenu addItemWithTitle:@"New Tab" action:@selector(newTab:) keyEquivalent:@"t"];
    [fileMenu addItemWithTitle:@"Close Tab" action:@selector(closeActiveTab:) keyEquivalent:@"w"];
    fileItem.submenu = fileMenu;

    NSMenuItem *editItem = [[NSMenuItem alloc] init];
    [menubar addItem:editItem];
    NSMenu *editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [editMenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [editMenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [editMenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [editMenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    [editMenu addItemWithTitle:@"Find" action:@selector(performTextFinderAction:) keyEquivalent:@"f"];
    editItem.submenu = editMenu;

    NSMenuItem *navItem = [[NSMenuItem alloc] init];
    [menubar addItem:navItem];
    NSMenu *navMenu = [[NSMenu alloc] initWithTitle:@"Navigate"];
    [navMenu addItemWithTitle:@"Back" action:@selector(goBack:) keyEquivalent:@"["];
    [navMenu addItemWithTitle:@"Forward" action:@selector(goForward:) keyEquivalent:@"]"];
    [navMenu addItemWithTitle:@"Reload" action:@selector(reload:) keyEquivalent:@"r"];
    [navMenu addItemWithTitle:@"Focus Address Field" action:@selector(focusAddress:) keyEquivalent:@"l"];
    [navMenu addItem:[NSMenuItem separatorItem]];
    [navMenu addItemWithTitle:@"Next Tab" action:@selector(nextTabKey:) keyEquivalent:@"]"];
    navMenu.itemArray.lastObject.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    [navMenu addItemWithTitle:@"Previous Tab" action:@selector(previousTabKey:) keyEquivalent:@"["];
    navMenu.itemArray.lastObject.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    navItem.submenu = navMenu;

    NSApp.mainMenu = menubar;
}

/* ------------------------------------------------------------- key monitor */

static id g_key_monitor = nil;

static void installKeyMonitor(RBWindowController *controller) {
    if (g_key_monitor != nil) return;
    g_key_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^NSEvent *(NSEvent *event) {
        NSEventModifierFlags mods = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
        if ((mods & NSEventModifierFlagCommand) == 0) return event;
        NSString *chars = event.charactersIgnoringModifiers.lowercaseString;
        if ([chars isEqualToString:@"w"] && (mods & NSEventModifierFlagShift)) {
            return event; /* Cmd+Shift+W closes the window through the standard menu path */
        }
        if (event.keyCode >= 18 && event.keyCode <= 26 && (mods & NSEventModifierFlagShift) == 0) {
            /* numbers 1..9 select a tab */
            NSInteger number = (NSInteger)(event.keyCode - 17);
            [controller selectTabFromKey:number];
            return nil;
        }
        if ([chars isEqualToString:@"t"] && (mods & NSEventModifierFlagShift)) return nil; /* already handled by menu */
        return event;
    }];
}

/* ----------------------------------------------------------------- engine */

int rb_engine_available(void) {
    Class wk = NSClassFromString(@"WKWebView");
    return wk != Nil ? 1 : 0;
}

int rb_engine_run(const char *title, const char *const *urls, int count,
                  const char *start_html, char *err, int errcap) {
    (void)err; (void)errcap;
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSString *appName = [NSString stringWithUTF8String:title ?: "red-browser"];
        installMenus(appName);

        NSRect screen = NSScreen.mainScreen.visibleFrame;
        NSRect frame = NSMakeRect(NSMidX(screen) - 550, NSMidY(screen) - 380, 1100, 760);
        RBWindowController *controller = [[RBWindowController alloc] initWithFrame:frame title:appName];
        controller.startHTML = [NSString stringWithUTF8String:start_html ?: ""];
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

@interface RBFetch : NSObject <WKNavigationDelegate>
@property (nonatomic, strong) WKWebView *web;
@property (nonatomic, assign) BOOL done;
@property (nonatomic, assign) BOOL failed;
@end

@implementation RBFetch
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

int rb_engine_fetch(const char *url, char *out, int cap, int timeout_ms,
                    char *err, int errcap) {
    @autoreleasepool {
        if (url == NULL || out == NULL || cap <= 0) {
            set_err(err, errcap, @"invalid argument");
            return -1;
        }
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        RBFetch *fetcher = [[RBFetch alloc] init];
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
