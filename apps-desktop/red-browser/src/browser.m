/* red-browser - AppKit window + WKWebView shim. */
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

extern int rb_normalize_url(const char *input, char *out, size_t cap);

@interface RedBrowserController : NSObject <NSApplicationDelegate, WKNavigationDelegate, NSTextFieldDelegate, WKUIDelegate>
@property (strong) NSWindow *window;
@property (strong) WKWebView *webView;
@property (strong) NSTextField *addressField;
@property (strong) NSButton *backButton;
@property (strong) NSButton *forwardButton;
@property (strong) NSTextField *statusLabel;
@property (copy) NSString *startURL;
@property (copy) NSString *startPageHTML;
@property (strong) WKWebView *pendingWebView;
@end

@implementation RedBrowserController

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    NSRect frame = NSMakeRect(0, 0, 1120, 760);
    self.window = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                         NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    self.window.title = @"Red Browser";
    self.window.minSize = NSMakeSize(640, 420);
    self.window.backgroundColor = [NSColor colorWithCalibratedRed:0.99 green:0.95 blue:0.94 alpha:1.0];
    [self.window center];

    NSView *content = self.window.contentView;
    CGFloat barH = 44;
    CGFloat barY = frame.size.height - barH;

    NSView *bar = [[NSView alloc] initWithFrame:NSMakeRect(0, barY, frame.size.width, barH)];
    bar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    bar.wantsLayer = YES;
    bar.layer.backgroundColor = [NSColor colorWithCalibratedRed:0.985 green:0.90 blue:0.89 alpha:1.0].CGColor;

    NSButton *back = [NSButton buttonWithTitle:@"\u2039" target:self action:@selector(goBack:)];
    back.frame = NSMakeRect(10, 7, 34, 30);
    back.bezelStyle = NSBezelStyleRounded;
    back.font = [NSFont systemFontOfSize:20 weight:NSFontWeightMedium];
    back.autoresizingMask = NSViewMaxXMargin;
    [bar addSubview:back];
    self.backButton = back;

    NSButton *fwd = [NSButton buttonWithTitle:@"\u203A" target:self action:@selector(goForward:)];
    fwd.frame = NSMakeRect(48, 7, 34, 30);
    fwd.bezelStyle = NSBezelStyleRounded;
    fwd.font = [NSFont systemFontOfSize:20 weight:NSFontWeightMedium];
    fwd.autoresizingMask = NSViewMaxXMargin;
    [bar addSubview:fwd];
    self.forwardButton = fwd;

    NSTextField *addr = [[NSTextField alloc] initWithFrame:NSMakeRect(90, 8, frame.size.width - 190, 28)];
    addr.autoresizingMask = NSViewWidthSizable;
    addr.placeholderString = @"Enter a URL or search term";
    addr.font = [NSFont systemFontOfSize:13];
    addr.bezelStyle = NSTextFieldRoundedBezel;
    addr.delegate = self;
    addr.focusRingType = NSFocusRingTypeNone;
    [bar addSubview:addr];
    self.addressField = addr;

    NSButton *go = [NSButton buttonWithTitle:@"Go" target:self action:@selector(goPressed:)];
    go.frame = NSMakeRect(frame.size.width - 92, 7, 80, 30);
    go.autoresizingMask = NSViewMinXMargin;
    go.bezelStyle = NSBezelStyleRounded;
    go.keyEquivalent = @"\r";
    [bar addSubview:go];
    [content addSubview:bar];

    WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
    cfg.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
    WKWebView *web = [[WKWebView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height - barH) configuration:cfg];
    web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    web.navigationDelegate = self;
    web.UIDelegate = self;
    [content addSubview:web];
    self.webView = web;

    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [self.window makeFirstResponder:addr];

    if (self.startURL.length > 0) {
        [self loadAddress:self.startURL];
    } else {
        [self loadStartPage];
    }
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return YES;
}

- (void)loadStartPage {
    NSString *html = self.startPageHTML ?: @"<html><body><h1>Red Browser</h1></body></html>";
    [self.webView loadHTMLString:html baseURL:[NSURL URLWithString:@"about:blank"]];
    self.addressField.stringValue = @"";
}

- (void)loadAddress:(NSString *)input {
    char out[2048];
    if (!rb_normalize_url(input.UTF8String ?: "", out, sizeof(out))) return;
    NSString *norm = [NSString stringWithUTF8String:out];
    NSURL *url = [NSURL URLWithString:norm];
    if (url == nil) return;
    [self.webView loadRequest:[NSURLRequest requestWithURL:url]];
    self.addressField.stringValue = [norm isEqualToString:@"about:blank"] ? @"" : norm;
}

- (void)goPressed:(id)sender {
    (void)sender;
    NSString *text = self.addressField.stringValue;
    if (text.length == 0) { [self loadStartPage]; return; }
    [self loadAddress:text];
    [self.window makeFirstResponder:self.webView];
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)textView doCommandBySelector:(SEL)commandSelector {
    (void)control; (void)textView;
    if (commandSelector == @selector(insertNewline:)) {
        [self goPressed:nil];
        return YES;
    }
    return NO;
}

- (void)goBack:(id)sender {
    (void)sender;
    if (self.webView.canGoBack) [self.webView goBack];
}
- (void)goForward:(id)sender {
    (void)sender;
    if (self.webView.canGoForward) [self.webView goForward];
}

- (void)updateNavState {
    self.backButton.enabled = self.webView.canGoBack;
    self.forwardButton.enabled = self.webView.canGoForward;
}

- (void)webView:(WKWebView *)webView didStartProvisionalNavigation:(WKNavigation *)navigation {
    (void)webView; (void)navigation;
    self.window.title = @"Red Browser — loading…";
}

- (void)webView:(WKWebView *)webView didCommitNavigation:(WKNavigation *)navigation {
    (void)webView; (void)navigation;
    [self updateNavState];
}

- (void)webView:(WKWebView *)webView didFinishNavigation:(WKNavigation *)navigation {
    (void)navigation;
    [self updateNavState];
    NSString *title = webView.title;
    self.window.title = title.length > 0 ? [NSString stringWithFormat:@"Red Browser — %@", title] : @"Red Browser";
    NSURL *u = webView.URL;
    if (u != nil && ![[u absoluteString] isEqualToString:@"about:blank"]) {
        self.addressField.stringValue = u.absoluteString;
    }
}

- (void)webView:(WKWebView *)webView didFailProvisionalNavigation:(WKNavigation *)navigation withError:(NSError *)error {
    (void)webView; (void)navigation;
    self.window.title = @"Red Browser — load failed";
}

- (void)webView:(WKWebView *)webView didFailNavigation:(WKNavigation *)navigation withError:(NSError *)error {
    (void)webView; (void)navigation; (void)error;
    [self updateNavState];
}

- (WKWebView *)webView:(WKWebView *)webView createWebViewWithConfiguration:(WKWebViewConfiguration *)configuration
   forNavigationAction:(WKNavigationAction *)navigationAction windowFeatures:(WKWindowFeatures *)windowFeatures {
    (void)configuration; (void)windowFeatures;
    if (navigationAction.targetFrame == nil) {
        [webView loadRequest:navigationAction.request];
    }
    return nil;
}

- (IBAction)copy:(id)sender { (void)sender; }
@end

void rb_run(const char *start_url, const char *start_page_html) {
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        RedBrowserController *c = [[RedBrowserController alloc] init];
        if (start_url != NULL) c.startURL = [NSString stringWithUTF8String:start_url];
        if (start_page_html != NULL) c.startPageHTML = [NSString stringWithUTF8String:start_page_html];
        app.delegate = c;
        [app run];
    }
}
