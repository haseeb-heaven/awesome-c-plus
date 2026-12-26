/*
 * bridge.m — native AppKit + WKWebView engine for cbrowser.
 *
 * Owns the Apple framework side only: windows and multiple private windows,
 * toolbar, bookmarks bar, tab pills, find bar, JS dialogs (WKUIDelegate),
 * window.open, downloads (WKDownload with progress / cancel / reveal), HTTP
 * and TLS error pages, history + settings panels, session save/restore and
 * WebKit rendering. All persistence and URL rules live in the C+ core.
 */
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#import <Security/Security.h>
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

static NSString *setting_string(NSString *key) {
    char out[1024];
    out[0] = '\0';
    if (cb_setting_get(key.UTF8String, out, sizeof(out))) {
        return [NSString stringWithUTF8String:out] ?: @"";
    }
    return @"";
}

static NSString *setting_default(NSString *key, NSString *fallback) {
    char out[1024];
    out[0] = '\0';
    if (cb_setting_get(key.UTF8String, out, sizeof(out)) && out[0] != '\0') {
        return [NSString stringWithUTF8String:out] ?: fallback;
    }
    return fallback;
}

/* --------------------------------------------------------------- autotest */

static BOOL g_autotest = NO;
static int g_at_total = 0;
static int g_at_pass = 0;
static NSMutableArray<NSString *> *g_at_log = nil;
static int g_at_alert_count = 0;
static int g_at_confirm_count = 0;
static int g_at_prompt_count = 0;
static NSString *g_at_result = nil;
static BOOL g_at_finished = NO;

static void cb_at_check(BOOL cond, NSString *name) {
    if (g_at_log == nil) g_at_log = [NSMutableArray array];
    g_at_total++;
    if (cond) {
        g_at_pass++;
        [g_at_log addObject:[NSString stringWithFormat:@"PASS %@", name]];
    } else {
        [g_at_log addObject:[NSString stringWithFormat:@"FAIL %@", name]];
    }
}

static void cb_at_finish(void) {
    if (g_at_finished) return;
    g_at_finished = YES;
    NSMutableString *report = [NSMutableString string];
    for (NSString *line in g_at_log ?: @[]) [report appendFormat:@"%@\n", line];
    [report appendFormat:@"AUTOTEST %s %d/%d\n", g_at_pass == g_at_total ? "PASS" : "FAIL", g_at_pass, g_at_total];
    g_at_result = report;
}

static void cb_at_stop_app(void) {
    [NSApp stop:nil];
    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                        location:NSZeroPoint
                                   modifierFlags:0
                                       timestamp:0
                                    windowNumber:0
                                         context:nil
                                         subtype:0
                                           data1:0
                                           data2:0]
             atStart:YES];
}

/* ------------------------------------------------------------------ models */

@interface CBTab : NSObject
@property (nonatomic, strong) WKWebView *web;
@property (nonatomic, copy) NSString *pageTitle;
@property (nonatomic, copy) NSString *pageURL;
@property (nonatomic, copy) NSString *errorURL;
@property (nonatomic, copy) NSString *errorMessage;
@property (nonatomic, assign) NSInteger httpErrorStatus;
@property (nonatomic, assign) BOOL errorIsTLS;
@property (nonatomic, strong) NSButton *pill;
@property (nonatomic, assign) BOOL loading;
@property (nonatomic, assign) BOOL showingError;
@end

@implementation CBTab
@end

@interface CBDownloadItem : NSObject
@property (nonatomic, copy) NSString *urlString;
@property (nonatomic, copy) NSString *filename;
@property (nonatomic, copy) NSString *path;
@property (nonatomic, copy) NSString *state;
@property (nonatomic, assign) long long received;
@property (nonatomic, assign) long long total;
@property (nonatomic, strong) WKDownload *download;
@property (nonatomic, strong) NSProgress *progress;
@property (nonatomic, assign) int lastSavedPercent;
@property (nonatomic, copy) NSString *errorMessage;
@end

@implementation CBDownloadItem
- (instancetype)init {
    self = [super init];
    if (self != nil) self.lastSavedPercent = -1;
    return self;
}
@end

@class CBWindowController;
@class CBHistoryController;
@class CBSettingsController;

@protocol CBHistoryOwner <NSObject>
- (void)openExternalURL:(NSString *)url;
@end

/* ------------------------------------------------------------- app delegate */

@interface CBAppDelegate : NSObject <NSApplicationDelegate>
@property (nonatomic, strong) NSMutableArray<CBWindowController *> *controllers;
@property (nonatomic, strong) CBHistoryController *historyController;
@property (nonatomic, strong) CBSettingsController *settingsController;
- (void)newWindow:(id)sender;
- (void)newPrivateWindow:(id)sender;
- (void)openSettings:(id)sender;
- (void)showHistory:(id)sender;
- (void)clearHistoryAction:(id)sender;
@end

static CBAppDelegate *g_app = nil;
static NSMutableSet<NSString *> *g_allowed_cert_hosts = nil;

/* ----------------------------------------------------------------- history */

@interface CBHistoryController : NSWindowController <NSTableViewDataSource, NSTableViewDelegate, NSSearchFieldDelegate>
@property (nonatomic, strong) NSTableView *table;
@property (nonatomic, strong) NSSearchField *search;
@property (nonatomic, strong) NSMutableArray<NSDictionary *> *entries;
@property (nonatomic, weak) id<CBHistoryOwner> owner;
- (void)showForController:(id<CBHistoryOwner>)controller;
- (void)reloadEntries;
@end

/* ---------------------------------------------------------------- settings */

@interface CBSettingsController : NSWindowController <NSWindowDelegate, NSTextFieldDelegate>
@property (nonatomic, strong) NSTextField *homepageField;
@property (nonatomic, strong) NSTextField *downloadField;
@property (nonatomic, strong) NSPopUpButton *searchPopup;
@property (nonatomic, strong) NSButton *restoreCheck;
@property (nonatomic, strong) NSButton *clearHistoryButton;
- (void)show;
- (void)loadValues;
- (void)saveValues;
@end

/* ------------------------------------------------- history window (library) */

@implementation CBHistoryController
@synthesize owner = _owner;

- (instancetype)init {
    NSRect frame = NSMakeRect(0, 0, 720, 460);
    NSWindow *w = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                        NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable
                                                backing:NSBackingStoreBuffered defer:NO];
    w.title = @"History";
    w.minSize = NSMakeSize(520, 320);
    w.releasedWhenClosed = NO;
    self = [super initWithWindow:w];
    if (self == nil) return nil;
    self.entries = [NSMutableArray array];
    NSView *root = w.contentView;
    root.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    self.search = [[NSSearchField alloc] initWithFrame:NSMakeRect(12, frame.size.height - 40, frame.size.width - 24, 28)];
    self.search.placeholderString = @"Search history";
    self.search.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    self.search.delegate = self;
    [self.search setAccessibilityIdentifier:@"history-search"];
    [root addSubview:self.search];

    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(12, 48, frame.size.width - 24, frame.size.height - 94)];
    scroll.hasVerticalScroller = YES;
    scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    scroll.borderType = NSBezelBorder;
    self.table = [[NSTableView alloc] initWithFrame:scroll.bounds];
    NSTableColumn *titleCol = [[NSTableColumn alloc] initWithIdentifier:@"title"];
    titleCol.title = @"Title";
    titleCol.width = 260;
    NSTableColumn *urlCol = [[NSTableColumn alloc] initWithIdentifier:@"url"];
    urlCol.title = @"URL";
    urlCol.width = 380;
    [self.table addTableColumn:titleCol];
    [self.table addTableColumn:urlCol];
    self.table.rowHeight = 22;
    self.table.dataSource = self;
    self.table.delegate = self;
    self.table.allowsMultipleSelection = NO;
    self.table.target = self;
    self.table.doubleAction = @selector(openSelected:);
    [self.table setAccessibilityIdentifier:@"history-table"];
    scroll.documentView = self.table;
    [root addSubview:scroll];

    NSButton *open = [NSButton buttonWithTitle:@"Open" target:self action:@selector(openSelected:)];
    open.frame = NSMakeRect(12, 10, 80, 28);
    open.bezelStyle = NSBezelStyleRounded;
    open.autoresizingMask = NSViewMaxYMargin;
    [open setAccessibilityIdentifier:@"history-open"];
    [root addSubview:open];

    NSButton *del = [NSButton buttonWithTitle:@"Delete" target:self action:@selector(deleteSelected:)];
    del.frame = NSMakeRect(100, 10, 80, 28);
    del.bezelStyle = NSBezelStyleRounded;
    del.autoresizingMask = NSViewMaxYMargin;
    [root addSubview:del];

    NSButton *clear = [NSButton buttonWithTitle:@"Clear All" target:self action:@selector(clearAll:)];
    clear.frame = NSMakeRect(188, 10, 90, 28);
    clear.bezelStyle = NSBezelStyleRounded;
    clear.autoresizingMask = NSViewMaxYMargin;
    [root addSubview:clear];

    NSButton *close = [NSButton buttonWithTitle:@"Close" target:self action:@selector(closeHistory:)];
    close.frame = NSMakeRect(frame.size.width - 92, 10, 80, 28);
    close.bezelStyle = NSBezelStyleRounded;
    close.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [root addSubview:close];

    return self;
}

- (void)showForController:(id<CBHistoryOwner>)controller {
    self.owner = controller;
    self.search.stringValue = @"";
    [self reloadEntries];
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
}

- (void)reloadEntries {
    NSString *query = self.search.stringValue ?: @"";
    [self.entries removeAllObjects];
    int n = cb_history_count();
    for (int i = 0; i < n; i++) {
        char u[2048];
        char t[256];
        long long visited = 0;
        if (!cb_history_at(i, u, sizeof(u), t, sizeof(t), &visited)) continue;
        NSString *url = [NSString stringWithUTF8String:u] ?: @"";
        NSString *title = [NSString stringWithUTF8String:t] ?: url;
        if (query.length > 0) {
            if ([url rangeOfString:query options:NSCaseInsensitiveSearch].location == NSNotFound &&
                [title rangeOfString:query options:NSCaseInsensitiveSearch].location == NSNotFound) continue;
        }
        [self.entries addObject:@{@"url": url, @"title": title, @"visited": @(visited)}];
    }
    [self.table reloadData];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tableView {
    (void)tableView;
    return (NSInteger)self.entries.count;
}

- (NSView *)tableView:(NSTableView *)tableView viewForTableColumn:(NSTableColumn *)tableColumn row:(NSInteger)row {
    (void)tableView;
    if (row < 0 || row >= (NSInteger)self.entries.count) return nil;
    NSDictionary *entry = self.entries[(NSUInteger)row];
    NSString *value = [tableColumn.identifier isEqualToString:@"url"] ? entry[@"url"] : entry[@"title"];
    NSTextField *cell = [NSTextField labelWithString:value ?: @""];
    cell.font = [NSFont systemFontOfSize:12];
    cell.lineBreakMode = NSLineBreakByTruncatingTail;
    return cell;
}

- (void)controlTextDidChange:(NSNotification *)obj {
    if (obj.object == self.search) [self reloadEntries];
}

- (void)openSelected:(id)sender {
    (void)sender;
    NSInteger row = self.table.selectedRow;
    if (row < 0 || row >= (NSInteger)self.entries.count) {
        if (self.entries.count > 0) row = 0;
        else return;
    }
    NSString *url = self.entries[(NSUInteger)row][@"url"];
    if (url.length == 0) return;
    if (self.owner != nil) {
        [self.owner openExternalURL:url];
    } else {
        id<CBHistoryOwner> key = (id<CBHistoryOwner>)g_app.controllers.firstObject;
        [key openExternalURL:url];
    }
}

- (void)deleteSelected:(id)sender {
    (void)sender;
    NSInteger row = self.table.selectedRow;
    if (row < 0 || row >= (NSInteger)self.entries.count) return;
    NSString *url = self.entries[(NSUInteger)row][@"url"];
    cb_history_remove(url.UTF8String);
    [self reloadEntries];
}

- (void)clearAll:(id)sender {
    (void)sender;
    cb_history_clear();
    [self reloadEntries];
}

- (void)closeHistory:(id)sender {
    (void)sender;
    [self.window orderOut:nil];
}

@end

/* ----------------------------------------------------------- settings window */

@implementation CBSettingsController

- (instancetype)init {
    NSRect frame = NSMakeRect(0, 0, 540, 330);
    NSWindow *w = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                                backing:NSBackingStoreBuffered defer:NO];
    w.title = @"CBrowser Settings";
    w.releasedWhenClosed = NO;
    w.delegate = self;
    self = [super initWithWindow:w];
    if (self == nil) return nil;
    NSView *root = w.contentView;

    NSTextField *homeLabel = [NSTextField labelWithString:@"Homepage:"];
    homeLabel.frame = NSMakeRect(20, 270, 110, 20);
    homeLabel.alignment = NSTextAlignmentRight;
    [root addSubview:homeLabel];
    self.homepageField = [[NSTextField alloc] initWithFrame:NSMakeRect(140, 266, 370, 26)];
    self.homepageField.placeholderString = @"Leave empty for the built-in start page";
    self.homepageField.delegate = self;
    self.homepageField.target = self;
    self.homepageField.action = @selector(controlAction:);
    [self.homepageField setAccessibilityIdentifier:@"settings-homepage"];
    [root addSubview:self.homepageField];

    NSTextField *searchLabel = [NSTextField labelWithString:@"Search engine:"];
    searchLabel.frame = NSMakeRect(20, 228, 110, 20);
    searchLabel.alignment = NSTextAlignmentRight;
    [root addSubview:searchLabel];
    self.searchPopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(140, 222, 200, 28) pullsDown:NO];
    [self.searchPopup addItemsWithTitles:@[@"DuckDuckGo", @"Google", @"Bing", @"Brave Search", @"Startpage"]];
    self.searchPopup.target = self;
    self.searchPopup.action = @selector(controlAction:);
    [self.searchPopup setAccessibilityIdentifier:@"settings-search"];
    [root addSubview:self.searchPopup];

    NSTextField *dlLabel = [NSTextField labelWithString:@"Downloads folder:"];
    dlLabel.frame = NSMakeRect(20, 186, 110, 20);
    dlLabel.alignment = NSTextAlignmentRight;
    [root addSubview:dlLabel];
    self.downloadField = [[NSTextField alloc] initWithFrame:NSMakeRect(140, 182, 310, 26)];
    self.downloadField.placeholderString = @"~/Downloads";
    self.downloadField.delegate = self;
    self.downloadField.target = self;
    self.downloadField.action = @selector(controlAction:);
    [self.downloadField setAccessibilityIdentifier:@"settings-downloads"];
    [root addSubview:self.downloadField];
    NSButton *choose = [NSButton buttonWithTitle:@"Choose…" target:self action:@selector(chooseDownloadDir:)];
    choose.frame = NSMakeRect(456, 180, 68, 28);
    choose.bezelStyle = NSBezelStyleRounded;
    [root addSubview:choose];

    self.restoreCheck = [NSButton checkboxWithTitle:@"Restore open tabs when CBrowser launches"
                                             target:self
                                             action:@selector(controlAction:)];
    self.restoreCheck.frame = NSMakeRect(140, 140, 360, 22);
    [root addSubview:self.restoreCheck];

    NSTextField *privacyLabel = [NSTextField labelWithString:@"Privacy:"];
    privacyLabel.frame = NSMakeRect(20, 92, 110, 20);
    privacyLabel.alignment = NSTextAlignmentRight;
    [root addSubview:privacyLabel];
    self.clearHistoryButton = [NSButton buttonWithTitle:@"Clear Browsing History" target:self action:@selector(clearHistoryClicked:)];
    self.clearHistoryButton.frame = NSMakeRect(140, 86, 190, 28);
    self.clearHistoryButton.bezelStyle = NSBezelStyleRounded;
    [self.clearHistoryButton setAccessibilityIdentifier:@"settings-clear-history"];
    [root addSubview:self.clearHistoryButton];
    NSButton *clearData = [NSButton buttonWithTitle:@"Clear Cookies & Site Data" target:self action:@selector(clearWebsiteData:)];
    clearData.frame = NSMakeRect(338, 86, 190, 28);
    clearData.bezelStyle = NSBezelStyleRounded;
    [root addSubview:clearData];

    NSButton *done = [NSButton buttonWithTitle:@"Done" target:self action:@selector(closeSettings:)];
    done.frame = NSMakeRect(frame.size.width - 96, 16, 80, 28);
    done.bezelStyle = NSBezelStyleRounded;
    [root addSubview:done];

    return self;
}

- (void)loadValues {
    self.homepageField.stringValue = setting_string(@"homepage");
    NSString *engine = setting_default(@"search_engine", @"duckduckgo");
    NSArray<NSString *> *keys = @[@"duckduckgo", @"google", @"bing", @"brave", @"startpage"];
    NSUInteger idx = [keys indexOfObject:engine];
    if (idx == NSNotFound) idx = 0;
    [self.searchPopup selectItemAtIndex:(NSInteger)idx];
    self.downloadField.stringValue = setting_string(@"download_dir");
    self.restoreCheck.state = cb_setting_int("restore_session", 1) != 0 ? NSControlStateValueOn : NSControlStateValueOff;
    int n = cb_history_count();
    self.clearHistoryButton.enabled = n > 0;
    self.clearHistoryButton.title = n > 0 ? [NSString stringWithFormat:@"Clear Browsing History (%d)", n] : @"Clear Browsing History";
}

- (void)saveValues {
    cb_setting_set("homepage", self.homepageField.stringValue.UTF8String ?: "");
    NSArray<NSString *> *keys = @[@"duckduckgo", @"google", @"bing", @"brave", @"startpage"];
    NSInteger idx = self.searchPopup.indexOfSelectedItem;
    NSString *engine = (idx >= 0 && idx < (NSInteger)keys.count) ? keys[(NSUInteger)idx] : @"duckduckgo";
    cb_setting_set("search_engine", engine.UTF8String);
    cb_setting_set("download_dir", self.downloadField.stringValue.UTF8String ?: "");
    cb_setting_set("restore_session", self.restoreCheck.state == NSControlStateValueOn ? "1" : "0");
}

- (void)controlAction:(id)sender {
    (void)sender;
    [self saveValues];
}

- (void)controlTextDidEndEditing:(NSNotification *)obj {
    (void)obj;
    [self saveValues];
}

- (void)chooseDownloadDir:(id)sender {
    (void)sender;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = NO;
    panel.canChooseDirectories = YES;
    panel.canCreateDirectories = YES;
    panel.allowsMultipleSelection = NO;
    panel.prompt = @"Choose";
    NSString *current = self.downloadField.stringValue;
    if (current.length > 0) panel.directoryURL = [NSURL fileURLWithPath:current.stringByExpandingTildeInPath];
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse result) {
        if (result == NSModalResponseOK && panel.URL != nil) {
            self.downloadField.stringValue = panel.URL.path ?: @"";
            [self saveValues];
        }
    }];
}

- (void)clearHistoryClicked:(id)sender {
    (void)sender;
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"Clear all browsing history?";
    alert.informativeText = @"This removes every saved history entry. Open tabs are not affected.";
    [alert addButtonWithTitle:@"Clear History"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        if (response == NSAlertFirstButtonReturn) {
            cb_history_clear();
            [self loadValues];
        }
    }];
}

- (void)clearWebsiteData:(id)sender {
    (void)sender;
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"Clear cookies and site data?";
    alert.informativeText = @"Signs you out of sites and removes cached storage for this browser.";
    [alert addButtonWithTitle:@"Clear Data"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        if (response == NSAlertFirstButtonReturn) {
            NSSet<NSString *> *types = [WKWebsiteDataStore allWebsiteDataTypes];
            [[WKWebsiteDataStore defaultDataStore] removeDataOfTypes:types modifiedSince:[NSDate dateWithTimeIntervalSince1970:0] completionHandler:^{}];
        }
    }];
}

- (void)closeSettings:(id)sender {
    (void)sender;
    [self saveValues];
    [self.window orderOut:nil];
}

- (void)show {
    [self loadValues];
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
}

@end

/* ---------------------------------------------------------- window controller */

@interface CBWindowController : NSWindowController <NSWindowDelegate, WKNavigationDelegate, WKUIDelegate, WKDownloadDelegate, NSTextFieldDelegate, CBHistoryOwner>
@property (nonatomic, strong) NSMutableArray<CBTab *> *tabs;
@property (nonatomic, assign) NSInteger active;
@property (nonatomic, assign) BOOL privateWindow;
@property (nonatomic, strong) NSMutableArray<NSString *> *closedTabs;
@property (nonatomic, strong) NSTextField *address;
@property (nonatomic, strong) NSButton *backButton;
@property (nonatomic, strong) NSButton *forwardButton;
@property (nonatomic, strong) NSButton *homeButton;
@property (nonatomic, strong) NSButton *reloadButton;
@property (nonatomic, strong) NSButton *findButton;
@property (nonatomic, strong) NSButton *historyButton;
@property (nonatomic, strong) NSButton *downloadsButton;
@property (nonatomic, strong) NSButton *zoomOutButton;
@property (nonatomic, strong) NSButton *zoomInButton;
@property (nonatomic, strong) NSTextField *zoomLabel;
@property (nonatomic, strong) NSTextField *privateBadge;
@property (nonatomic, strong) NSButton *bookmarkToggleButton;
@property (nonatomic, strong) NSStackView *bookmarkStack;
@property (nonatomic, strong) NSView *contentHost;
@property (nonatomic, strong) NSStackView *tabStrip;
@property (nonatomic, strong) NSButton *addTabButton;
@property (nonatomic, strong) NSArray<NSString *> *bookmarkURLs;
@property (nonatomic, strong) NSProgressIndicator *loadingBar;
@property (nonatomic, strong) NSView *findBar;
@property (nonatomic, strong) NSTextField *findField;
@property (nonatomic, strong) NSTextField *findStatus;
@property (nonatomic, copy) NSString *startHTML;
@property (nonatomic, strong) NSMutableArray<CBDownloadItem *> *downloadItems;
@property (nonatomic, strong) NSPopover *downloadsPopover;
@property (nonatomic, strong) NSStackView *downloadsStack;
@property (nonatomic, strong) NSTimer *downloadTimer;
@property (nonatomic, copy) NSString *autotestBase;
@property (nonatomic, copy) NSString *autotestTLS;
@property (nonatomic, assign) BOOL autotestHold;
@property (nonatomic, assign) NSInteger holdMillis;

- (instancetype)initWithFrame:(NSRect)frame title:(NSString *)title private:(BOOL)priv;
- (CBTab *)addTabWithURL:(NSString *)urlString activate:(BOOL)activate;
- (CBTab *)addTabWithURL:(NSString *)urlString configuration:(WKWebViewConfiguration *)config activate:(BOOL)activate;
- (void)showTab:(NSInteger)index;
- (void)loadURLString:(NSString *)urlString inTab:(CBTab *)tab;
- (void)loadStartPageInTab:(CBTab *)tab;
- (void)refreshChrome;
- (void)refreshBookmarksBar;
- (void)persistSession;
- (void)openExternalURL:(NSString *)url;
- (void)newTab:(id)sender;
- (void)closeActiveTab:(id)sender;
- (void)reopenClosedTab:(id)sender;
- (void)goBack:(id)sender;
- (void)goForward:(id)sender;
- (void)goHome:(id)sender;
- (void)reloadOrStop:(id)sender;
- (void)hardReload:(id)sender;
- (void)focusAddress:(id)sender;
- (void)submitAddress:(id)sender;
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
- (void)toggleDownloads:(id)sender;
- (void)handleEscape;
- (void)startAutotest;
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

- (instancetype)initWithFrame:(NSRect)frame title:(NSString *)title private:(BOOL)priv {
    const CGFloat chromeHeight = 106;
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                              NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    NSWindow *w = [[NSWindow alloc] initWithContentRect:frame styleMask:style
                                               backing:NSBackingStoreBuffered defer:NO];
    w.title = title;
    w.minSize = NSMakeSize(760, 440);
    w.releasedWhenClosed = NO;
    self = [super initWithWindow:w];
    if (self == nil) return nil;
    w.delegate = self;
    [w setFrameAutosaveName:priv ? @"CBrowserPrivateWindow" : @"CBrowserWindow"];
    self.privateWindow = priv;
    self.tabs = [NSMutableArray array];
    self.downloadItems = [NSMutableArray array];
    self.closedTabs = [NSMutableArray array];
    self.active = -1;

    NSView *root = [[NSView alloc] initWithFrame:frame];
    root.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    w.contentView = root;

    NSVisualEffectView *chrome = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, frame.size.height - chromeHeight, frame.size.width, chromeHeight)];
    chrome.material = NSVisualEffectMaterialHeaderView;
    chrome.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    chrome.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [root addSubview:chrome];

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

    self.historyButton = cb_symbol_button(@"clock.arrow.circlepath", @"History (⌘Y)", @"history", self, @selector(showHistoryAction:));
    self.downloadsButton = cb_symbol_button(@"arrow.down.circle", @"Downloads (⌥⌘L)", @"downloads", self, @selector(toggleDownloads:));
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

    self.privateBadge = [NSTextField labelWithString:@"Private"];
    self.privateBadge.font = [NSFont systemFontOfSize:11 weight:NSFontWeightSemibold];
    self.privateBadge.textColor = [NSColor whiteColor];
    self.privateBadge.drawsBackground = YES;
    self.privateBadge.backgroundColor = [NSColor systemPurpleColor];
    self.privateBadge.alignment = NSTextAlignmentCenter;
    self.privateBadge.wantsLayer = YES;
    self.privateBadge.layer.cornerRadius = 5;
    self.privateBadge.hidden = !priv;
    [self.privateBadge setAccessibilityIdentifier:@"private-badge"];

    [bar addArrangedSubview:self.backButton];
    [bar addArrangedSubview:self.forwardButton];
    [bar addArrangedSubview:self.homeButton];
    [bar addArrangedSubview:self.reloadButton];
    [bar addArrangedSubview:self.address];
    [bar addArrangedSubview:self.privateBadge];
    [bar addArrangedSubview:self.historyButton];
    [bar addArrangedSubview:self.downloadsButton];
    [bar addArrangedSubview:self.findButton];
    [bar addArrangedSubview:self.zoomOutButton];
    [bar addArrangedSubview:self.zoomLabel];
    [bar addArrangedSubview:self.zoomInButton];

    self.bookmarkStack = [[NSStackView alloc] initWithFrame:NSMakeRect(10, 38, frame.size.width - 20, 26)];
    self.bookmarkStack.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    self.bookmarkStack.spacing = 6;
    self.bookmarkStack.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [chrome addSubview:self.bookmarkStack];

    self.tabStrip = [[NSStackView alloc] initWithFrame:NSMakeRect(10, 6, frame.size.width - 20, 26)];
    self.tabStrip.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    self.tabStrip.spacing = 6;
    self.tabStrip.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [chrome addSubview:self.tabStrip];
    self.addTabButton = cb_symbol_button(@"plus", @"New tab", @"new-tab", self, @selector(newTab:));
    [self.tabStrip addArrangedSubview:self.addTabButton];

    self.contentHost = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height - chromeHeight)];
    self.contentHost.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [root addSubview:self.contentHost];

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

    self.findBar = [[NSView alloc] initWithFrame:NSMakeRect(frame.size.width - 390, frame.size.height - chromeHeight - 44, 380, 36)];
    self.findBar.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
    self.findBar.hidden = YES;
    self.findBar.wantsLayer = YES;
    self.findBar.layer.backgroundColor = [NSColor.windowBackgroundColor colorWithAlphaComponent:0.97].CGColor;
    self.findBar.layer.cornerRadius = 9;
    self.findBar.layer.borderWidth = 1;
    self.findBar.layer.borderColor = [NSColor.separatorColor colorWithAlphaComponent:0.7].CGColor;

    NSStackView *findRow = [[NSStackView alloc] initWithFrame:NSMakeRect(4, 3, 372, 30)];
    findRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    findRow.spacing = 4;
    findRow.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.findField = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 160, 24)];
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
    self.findStatus.frame = NSMakeRect(0, 0, 110, 16);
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

    [self loadPersistedDownloads];
    [self refreshBookmarksBar];
    [w makeKeyAndOrderFront:nil];
    return self;
}

- (void)loadPersistedDownloads {
    int n = cb_download_count();
    for (int i = 0; i < n; i++) {
        char u[2048], fn[256], p[1024], st[24];
        long long rec = 0, tot = 0;
        if (!cb_download_at(i, u, sizeof(u), fn, sizeof(fn), p, sizeof(p), st, sizeof(st), &rec, &tot)) continue;
        if (strcmp(st, "downloading") == 0) continue;
        CBDownloadItem *item = [[CBDownloadItem alloc] init];
        item.urlString = [NSString stringWithUTF8String:u] ?: @"";
        item.filename = [NSString stringWithUTF8String:fn] ?: @"download";
        item.path = [NSString stringWithUTF8String:p] ?: @"";
        item.state = [NSString stringWithUTF8String:st] ?: @"completed";
        item.received = rec;
        item.total = tot;
        [self.downloadItems addObject:item];
    }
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
            self.reloadButton.toolTip = @"Stop loading (Esc)";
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
    int activeDownloads = 0;
    for (CBDownloadItem *item in self.downloadItems) {
        if ([item.state isEqualToString:@"downloading"]) activeDownloads++;
    }
    self.downloadsButton.toolTip = activeDownloads > 0 ? [NSString stringWithFormat:@"Downloads — %d active (⌥⌘L)", activeDownloads]
                                                       : @"Downloads (⌥⌘L)";

    for (NSUInteger i = 0; i < self.tabs.count; i++) {
        CBTab *t = self.tabs[i];
        NSString *label = t.showingError ? (t.errorIsTLS ? @"Privacy error" : (t.httpErrorStatus > 0 ? [NSString stringWithFormat:@"HTTP %ld", (long)t.httpErrorStatus] : @"Could not load page")) :
            (t.pageTitle.length > 0 ? t.pageTitle : (t.pageURL.length > 0 ? t.pageURL : @"New Tab"));
        if (label.length > 26) label = [[label substringToIndex:25] stringByAppendingString:@"…"];
        if ((t.loading || t.web.loading) && !t.showingError) label = [label stringByAppendingString:@"…"];
        t.pill.title = label;
        [t.pill setAccessibilityLabel:label];
        t.pill.state = ((NSInteger)i == self.active) ? NSControlStateValueOn : NSControlStateValueOff;
    }
    NSString *activeLabel = @"";
    if (tab != nil) {
        activeLabel = tab.showingError ? (tab.errorIsTLS ? @"Privacy error" : @"Could not load page") :
            (tab.pageTitle.length > 0 ? tab.pageTitle : (tab.pageURL.length > 0 ? tab.pageURL : @""));
    }
    NSString *suffix = self.privateWindow ? @" — CBrowser Private" : @" — CBrowser";
    if (activeLabel.length == 0 || [activeLabel isEqualToString:@"New Tab"]) {
        self.window.title = self.privateWindow ? @"CBrowser Private" : @"CBrowser";
    } else if ([activeLabel rangeOfString:@"CBrowser"].location != NSNotFound) {
        self.window.title = activeLabel;
    } else {
        self.window.title = [NSString stringWithFormat:@"%@%@", activeLabel, suffix];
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

- (void)persistSession {
    if (self.privateWindow) return;
    const char *urls[32];
    char storage[32][2048];
    int n = 0;
    int activeOut = 0;
    for (NSUInteger i = 0; i < self.tabs.count && n < 32; i++) {
        CBTab *t = self.tabs[i];
        NSString *u = t.showingError ? t.errorURL : t.pageURL;
        if (u.length == 0 || [u isEqualToString:@"about:blank"]) continue;
        if ((NSInteger)i == self.active) activeOut = n;
        snprintf(storage[n], sizeof(storage[n]), "%s", u.UTF8String);
        urls[n] = storage[n];
        n++;
    }
    cb_session_save(urls, n, activeOut);
}

/* ----------------------------------------------------------- tabs and chrome */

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
                /* pageURL is committed in didFinishNavigation so an aborted
                 * download navigation cannot overwrite the visible page. */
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
    tab.errorMessage = nil;
    tab.httpErrorStatus = 0;
    tab.errorIsTLS = NO;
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
    tab.errorMessage = nil;
    tab.httpErrorStatus = 0;
    tab.errorIsTLS = NO;
    NSURL *url = [NSURL URLWithString:urlString];
    if (url == nil || url.scheme.length == 0) {
        url = [NSURL fileURLWithPath:urlString];
        urlString = url.absoluteString ?: urlString;
    }
    if (url != nil && url.scheme.length > 0) {
        if ([url.scheme isEqualToString:@"file"]) {
            NSURL *readable = [NSURL fileURLWithPath:url.path];
            [tab.web loadFileURL:readable allowingReadAccessToURL:readable.URLByDeletingLastPathComponent];
        } else {
            [tab.web loadRequest:[NSURLRequest requestWithURL:url]];
        }
    }
}

- (CBTab *)createTabWithConfiguration:(WKWebViewConfiguration *)config loadURL:(NSString *)urlString activate:(BOOL)activate {
    CBTab *tab = [[CBTab alloc] init];
    tab.pageTitle = urlString.length > 0 ? urlString : @"New Tab";
    tab.pageURL = @"";

    WKWebViewConfiguration *cfg = config;
    if (cfg == nil) {
        cfg = [[WKWebViewConfiguration alloc] init];
        cfg.websiteDataStore = self.privateWindow ? [WKWebsiteDataStore nonPersistentDataStore] : [WKWebsiteDataStore defaultDataStore];
    }
    cfg.preferences.javaScriptCanOpenWindowsAutomatically = YES;
    tab.web = [[WKWebView alloc] initWithFrame:self.contentHost.bounds configuration:cfg];
    tab.web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    tab.web.navigationDelegate = self;
    tab.web.UIDelegate = self;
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
    if (urlString != nil) {
        if (urlString.length > 0) [self loadURLString:urlString inTab:tab];
        else [self loadStartPageInTab:tab];
    }
    [self refreshChrome];
    [self persistSession];
    return tab;
}

- (CBTab *)addTabWithURL:(NSString *)urlString configuration:(WKWebViewConfiguration *)config activate:(BOOL)activate {
    return [self createTabWithConfiguration:config loadURL:urlString ?: @"" activate:activate];
}

- (CBTab *)addTabWithURL:(NSString *)urlString activate:(BOOL)activate {
    return [self createTabWithConfiguration:nil loadURL:urlString ?: @"" activate:activate];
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
    [self persistSession];
}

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
    NSString *closedURL = tab.showingError ? tab.errorURL : tab.pageURL;
    if (closedURL.length > 0 && ![closedURL isEqualToString:@"about:blank"]) {
        [self.closedTabs addObject:closedURL];
        while (self.closedTabs.count > 25) [self.closedTabs removeObjectAtIndex:0];
    }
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
        [self.window close];
        return;
    }
    NSInteger next = index < (NSInteger)self.tabs.count ? index : (NSInteger)self.tabs.count - 1;
    self.active = -1;
    [self showTab:next];
}

- (void)reopenClosedTab:(id)sender {
    (void)sender;
    if (self.closedTabs.count == 0) return;
    NSString *url = self.closedTabs.lastObject;
    [self.closedTabs removeLastObject];
    [self addTabWithURL:url activate:YES];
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
    NSString *home = setting_string(@"homepage");
    if (home.length > 0) {
        [self loadURLString:home inTab:tab];
    } else {
        [self loadStartPageInTab:tab];
    }
    if (tab.web != nil) [self.window makeFirstResponder:tab.web];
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

- (void)hardReload:(id)sender {
    (void)sender;
    CBTab *tab = [self activeTab];
    if (tab == nil) return;
    if (tab.showingError && tab.errorURL.length > 0) {
        [self loadURLString:tab.errorURL inTab:tab];
    } else if (tab.web.URL != nil && ![tab.web.URL.absoluteString isEqualToString:@"about:blank"]) {
        [tab.web reloadFromOrigin];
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

- (void)showHistoryAction:(id)sender {
    (void)sender;
    [g_app showHistory:nil];
}

- (void)openExternalURL:(NSString *)url {
    if (url.length == 0) return;
    [self addTabWithURL:url activate:YES];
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
            CBWindowController *strong = weakSelf;
            if (strong == nil) return;
            strong.findStatus.stringValue = status;
            [strong updateFindCountForQuery:query];
        });
    }];
    [self updateFindCountForQuery:query];
}

- (void)updateFindCountForQuery:(NSString *)query {
    CBTab *tab = [self activeTab];
    if (tab == nil || query.length == 0) return;
    NSData *data = [NSJSONSerialization dataWithJSONObject:@[query] options:0 error:nil];
    NSString *json = data != nil ? [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] : @"[\"\"]";
    NSString *js = [NSString stringWithFormat:
        @"(function(){var q=%@[0].toLowerCase();if(!q)return 0;var t=(document.body?document.body.innerText:'').toLowerCase();var n=0,i=0;while((i=t.indexOf(q,i))!==-1){n++;i+=q.length;}return n;})()", json];
    __weak CBWindowController *weakSelf = self;
    [tab.web evaluateJavaScript:js completionHandler:^(id result, NSError *error) {
        (void)error;
        CBWindowController *strong = weakSelf;
        if (strong == nil || strong.findBar.hidden) return;
        if (![result isKindOfClass:[NSNumber class]]) return;
        int n = [result intValue];
        NSString *base = strong.findStatus.stringValue;
        if ([base isEqualToString:@"No matches"]) return;
        NSString *suffix = n == 1 ? @"1 match on page" : [NSString stringWithFormat:@"%d matches on page", n];
        strong.findStatus.stringValue = n > 0 ? suffix : base;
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
    self.findStatus.stringValue = @"";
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

/* ------------------------------------------------------------- downloads UI */

- (void)rebuildDownloadsUI {
    if (self.downloadsStack == nil) return;
    for (NSView *v in [self.downloadsStack.arrangedSubviews copy]) {
        [self.downloadsStack removeArrangedSubview:v];
        [v removeFromSuperview];
    }
    NSTextField *title = [NSTextField labelWithString:@"Downloads"];
    title.font = [NSFont boldSystemFontOfSize:13];
    [self.downloadsStack addArrangedSubview:title];
    if (self.downloadItems.count == 0) {
        NSTextField *empty = [NSTextField labelWithString:@"No downloads yet"];
        empty.font = [NSFont systemFontOfSize:12];
        empty.textColor = [NSColor secondaryLabelColor];
        [self.downloadsStack addArrangedSubview:empty];
        return;
    }
    for (NSInteger i = (NSInteger)self.downloadItems.count - 1; i >= 0; i--) {
        CBDownloadItem *item = self.downloadItems[(NSUInteger)i];
        NSStackView *row = [[NSStackView alloc] initWithFrame:NSMakeRect(0, 0, 420, 26)];
        row.orientation = NSUserInterfaceLayoutOrientationHorizontal;
        row.spacing = 6;
        NSTextField *name = [NSTextField labelWithString:item.filename ?: @"download"];
        name.font = [NSFont systemFontOfSize:12];
        name.lineBreakMode = NSLineBreakByTruncatingMiddle;
        name.frame = NSMakeRect(0, 0, 180, 18);
        NSTextField *status = [NSTextField labelWithString:@""];
        status.font = [NSFont systemFontOfSize:11];
        status.textColor = [NSColor secondaryLabelColor];
        status.frame = NSMakeRect(0, 0, 100, 16);
        [status setAccessibilityIdentifier:[NSString stringWithFormat:@"download-status-%ld", (long)i]];
        NSProgressIndicator *bar = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(0, 0, 70, 8)];
        bar.style = NSProgressIndicatorStyleBar;
        bar.indeterminate = NO;
        bar.minValue = 0;
        bar.maxValue = 100;
        [row addArrangedSubview:name];
        [row addArrangedSubview:status];
        [row addArrangedSubview:bar];
        if ([item.state isEqualToString:@"downloading"]) {
            NSButton *cancel = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(cancelDownloadClicked:)];
            cancel.bezelStyle = NSBezelStyleRounded;
            cancel.controlSize = NSControlSizeSmall;
            cancel.tag = i;
            [row addArrangedSubview:cancel];
        } else if ([item.state isEqualToString:@"completed"]) {
            NSButton *reveal = [NSButton buttonWithTitle:@"Reveal" target:self action:@selector(revealDownloadClicked:)];
            reveal.bezelStyle = NSBezelStyleRounded;
            reveal.controlSize = NSControlSizeSmall;
            reveal.tag = i;
            [row addArrangedSubview:reveal];
        }
        [self.downloadsStack addArrangedSubview:row];
        [self updateDownloadRow:i status:status bar:bar];
    }
    NSButton *clear = [NSButton buttonWithTitle:@"Clear finished" target:self action:@selector(clearFinishedDownloads:)];
    clear.bezelStyle = NSBezelStyleRounded;
    clear.controlSize = NSControlSizeSmall;
    [self.downloadsStack addArrangedSubview:clear];
}

static NSString *cb_size_label(long long bytes) {
    if (bytes < 1024) return [NSString stringWithFormat:@"%lld B", bytes];
    if (bytes < 1024 * 1024) return [NSString stringWithFormat:@"%lld KB", bytes / 1024];
    return [NSString stringWithFormat:@"%.1f MB", (double)bytes / (1024.0 * 1024.0)];
}

- (void)updateDownloadRow:(NSInteger)i status:(NSTextField *)status bar:(NSProgressIndicator *)bar {
    if (i < 0 || i >= (NSInteger)self.downloadItems.count) return;
    CBDownloadItem *item = self.downloadItems[(NSUInteger)i];
    if ([item.state isEqualToString:@"downloading"]) {
        if (item.total > 0) {
            double pct = 100.0 * (double)item.received / (double)item.total;
            status.stringValue = [NSString stringWithFormat:@"%d%% of %@", (int)pct, cb_size_label(item.total)];
            bar.doubleValue = pct;
        } else {
            status.stringValue = @"Downloading…";
            bar.doubleValue = self.downloadsPopover.shown ? 100.0 : 0.0;
        }
    } else if ([item.state isEqualToString:@"completed"]) {
        status.stringValue = item.total > 0 ? [NSString stringWithFormat:@"Completed (%@)", cb_size_label(item.total)] : @"Completed";
        bar.doubleValue = 100.0;
    } else if ([item.state isEqualToString:@"cancelled"]) {
        status.stringValue = @"Cancelled";
        bar.doubleValue = 0.0;
    } else {
        status.stringValue = @"Failed";
        bar.doubleValue = 0.0;
    }
}

- (void)refreshDownloadRows {
    if (self.downloadsStack == nil) return;
    NSArray<NSView *> *subs = self.downloadsStack.arrangedSubviews;
    NSUInteger rowIdx = 0;
    for (NSView *v in subs) {
        if (![v isKindOfClass:[NSStackView class]]) continue;
        NSStackView *row = (NSStackView *)v;
        if (row.arrangedSubviews.count < 3) continue;
        NSTextField *status = row.arrangedSubviews[1];
        NSProgressIndicator *bar = (NSProgressIndicator *)row.arrangedSubviews[2];
        if (![status isKindOfClass:[NSTextField class]] || ![bar isKindOfClass:[NSProgressIndicator class]]) continue;
        NSInteger itemIdx = (NSInteger)self.downloadItems.count - 1 - (NSInteger)rowIdx;
        [self updateDownloadRow:itemIdx status:status bar:bar];
        rowIdx++;
    }
}

- (void)startDownloadTimerIfNeeded {
    BOOL anyActive = NO;
    for (CBDownloadItem *item in self.downloadItems) {
        if ([item.state isEqualToString:@"downloading"]) { anyActive = YES; break; }
    }
    if (anyActive && self.downloadTimer == nil) {
        __weak CBWindowController *weakSelf = self;
        self.downloadTimer = [NSTimer scheduledTimerWithTimeInterval:0.15 repeats:YES block:^(NSTimer *timer) {
            (void)timer;
            CBWindowController *strong = weakSelf;
            if (strong == nil) return;
            [strong pollDownloads];
        }];
    } else if (!anyActive && self.downloadTimer != nil) {
        [self.downloadTimer invalidate];
        self.downloadTimer = nil;
    }
}

- (void)pollDownloads {
    BOOL anyActive = NO;
    for (CBDownloadItem *item in self.downloadItems) {
        if (![item.state isEqualToString:@"downloading"]) continue;
        anyActive = YES;
        if (item.progress != nil) {
            long long rec = item.progress.completedUnitCount;
            long long tot = item.progress.totalUnitCount;
            if (tot > 0) item.total = tot;
            if (rec >= 0) item.received = rec;
            if (item.total > 0) {
                int pct = (int)(100 * item.received / item.total);
                if (pct != item.lastSavedPercent) {
                    item.lastSavedPercent = pct;
                    if (item.path.length > 0) cb_download_update(item.path.UTF8String, item.received, item.total, "downloading");
                }
            }
        }
    }
    [self refreshDownloadRows];
    if (!anyActive) [self startDownloadTimerIfNeeded];
}

- (void)toggleDownloads:(id)sender {
    (void)sender;
    if (self.downloadsPopover == nil) {
        self.downloadsPopover = [[NSPopover alloc] init];
        self.downloadsPopover.behavior = NSPopoverBehaviorTransient;
        NSViewController *vc = [[NSViewController alloc] init];
        NSView *view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 460, 300)];
        self.downloadsStack = [[NSStackView alloc] initWithFrame:NSMakeRect(12, 12, 436, 276)];
        self.downloadsStack.orientation = NSUserInterfaceLayoutOrientationVertical;
        self.downloadsStack.alignment = NSLayoutAttributeLeading;
        self.downloadsStack.spacing = 6;
        self.downloadsStack.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [view addSubview:self.downloadsStack];
        vc.view = view;
        self.downloadsPopover.contentViewController = vc;
    }
    [self rebuildDownloadsUI];
    if (self.downloadsPopover.shown) {
        [self.downloadsPopover close];
    } else {
        [self.downloadsPopover showRelativeToRect:self.downloadsButton.bounds ofView:self.downloadsButton preferredEdge:NSRectEdgeMaxY];
    }
}

- (void)cancelDownloadClicked:(id)sender {
    NSButton *b = (NSButton *)sender;
    NSInteger idx = b.tag;
    if (idx < 0 || idx >= (NSInteger)self.downloadItems.count) return;
    CBDownloadItem *item = self.downloadItems[(NSUInteger)idx];
    if (item.download != nil) {
        [item.download cancel:^(NSData *resumeData) { (void)resumeData; }];
    }
    item.state = @"cancelled";
    if (item.path.length > 0) cb_download_update(item.path.UTF8String, item.received, item.total, "cancelled");
    [self rebuildDownloadsUI];
    [self startDownloadTimerIfNeeded];
    [self refreshChrome];
}

- (void)revealDownloadClicked:(id)sender {
    NSButton *b = (NSButton *)sender;
    NSInteger idx = b.tag;
    if (idx < 0 || idx >= (NSInteger)self.downloadItems.count) return;
    CBDownloadItem *item = self.downloadItems[(NSUInteger)idx];
    if (item.path.length == 0 || ![[NSFileManager defaultManager] fileExistsAtPath:item.path]) return;
    if (!g_autotest) {
        [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:item.path]]];
    }
}

- (void)clearFinishedDownloads:(id)sender {
    (void)sender;
    cb_downloads_clear_finished();
    NSMutableArray<CBDownloadItem *> *keep = [NSMutableArray array];
    for (CBDownloadItem *item in self.downloadItems) {
        if ([item.state isEqualToString:@"downloading"]) [keep addObject:item];
    }
    self.downloadItems = keep;
    [self rebuildDownloadsUI];
}

/* ------------------------------------------------------- navigation delegates */

- (CBTab *)tabForWebView:(WKWebView *)webView {
    for (CBTab *tab in self.tabs) {
        if (tab.web == webView) return tab;
    }
    return nil;
}

- (void)closeTab:(CBTab *)tab {
    if (tab == nil) return;
    NSInteger index = (NSInteger)[self.tabs indexOfObject:tab];
    if (index == NSNotFound || index < 0) return;
    NSString *closedURL = tab.showingError ? tab.errorURL : tab.pageURL;
    if (closedURL.length > 0 && ![closedURL isEqualToString:@"about:blank"]) {
        [self.closedTabs addObject:closedURL];
    }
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
        [self.window close];
        return;
    }
    self.active = -1;
    NSInteger next = index < (NSInteger)self.tabs.count ? index : (NSInteger)self.tabs.count - 1;
    [self showTab:next];
}

- (void)webView:(WKWebView *)webView decidePolicyForNavigationAction:(WKNavigationAction *)navigationAction decisionHandler:(void (^)(WKNavigationActionPolicy))decisionHandler {
    CBTab *tab = [self tabForWebView:webView];
    NSURL *reqURL = navigationAction.request.URL;
    if (reqURL != nil && [reqURL.scheme isEqualToString:@"cbrowser-cert"]) {
        decisionHandler(WKNavigationActionPolicyCancel);
        NSString *action = reqURL.host ?: @"";
        if (tab != nil) {
            if ([action isEqualToString:@"proceed"]) {
                NSString *host = nil;
                NSURLComponents *comp = [NSURLComponents componentsWithURL:reqURL resolvingAgainstBaseURL:NO];
                for (NSURLQueryItem *qi in comp.queryItems) {
                    if ([qi.name isEqualToString:@"host"]) host = qi.value;
                }
                if (host.length > 0) [g_allowed_cert_hosts addObject:host];
                NSString *orig = tab.errorURL;
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self loadURLString:orig inTab:tab];
                });
            } else {
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (tab.web.canGoBack) [tab.web goBack];
                    else [self loadStartPageInTab:tab];
                    [self refreshChrome];
                });
            }
        }
        return;
    }
    if (tab != nil && reqURL != nil && ![reqURL.scheme isEqualToString:@"about"] && navigationAction.targetFrame.isMainFrame) {
        BOOL sameAsError = tab.showingError && tab.errorURL.length > 0 && [reqURL.absoluteString isEqualToString:tab.errorURL];
        BOOL explicitRetry = navigationAction.navigationType == WKNavigationTypeLinkActivated ||
                             navigationAction.navigationType == WKNavigationTypeBackForward ||
                             navigationAction.navigationType == WKNavigationTypeReload;
        if (!sameAsError || explicitRetry) {
            tab.showingError = NO;
            tab.errorURL = nil;
            tab.errorMessage = nil;
            tab.httpErrorStatus = 0;
            tab.errorIsTLS = NO;
        }
    }
    if (@available(macOS 11.3, *)) {
        if (navigationAction.shouldPerformDownload) {
            decisionHandler(WKNavigationActionPolicyDownload);
            return;
        }
    }
    decisionHandler(WKNavigationActionPolicyAllow);
}

- (void)webView:(WKWebView *)webView decidePolicyForNavigationResponse:(WKNavigationResponse *)navigationResponse decisionHandler:(void (^)(WKNavigationResponsePolicy))decisionHandler {
    NSURLResponse *resp = navigationResponse.response;
    if (@available(macOS 11.3, *)) {
        if (!navigationResponse.canShowMIMEType) {
            decisionHandler(WKNavigationResponsePolicyDownload);
            return;
        }
    }
    if (navigationResponse.isForMainFrame && [resp isKindOfClass:[NSHTTPURLResponse class]]) {
        NSHTTPURLResponse *http = (NSHTTPURLResponse *)resp;
        NSString *disp = [http.allHeaderFields[@"Content-Disposition"] description] ?: @"";
        if ([disp.lowercaseString containsString:@"attachment"]) {
            decisionHandler(WKNavigationResponsePolicyDownload);
            return;
        }
        if (http.statusCode >= 400) {
            decisionHandler(WKNavigationResponsePolicyCancel);
            CBTab *tab = [self tabForWebView:webView];
            if (tab != nil) {
                NSString *failed = resp.URL.absoluteString ?: tab.pageURL;
                NSInteger status = http.statusCode;
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self showHTTPErrorForWebView:webView failedURL:failed status:status];
                });
            }
            return;
        }
    }
    decisionHandler(WKNavigationResponsePolicyAllow);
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
    if (tab == nil) return;
    tab.loading = webView.loading;
    if (!tab.showingError) {
        tab.pageTitle = webView.title ?: tab.pageTitle;
        NSString *u = webView.URL.absoluteString ?: @"";
        if (u.length > 0 && ![u isEqualToString:@"about:blank"]) {
            tab.pageURL = u;
            int pct = cb_zoom_get(u.UTF8String);
            webView.pageZoom = pct / 100.0;
            if (!self.privateWindow && [u hasPrefix:@"http"] ) {
                cb_history_add(u.UTF8String, (tab.pageTitle ?: u).UTF8String);
            } else if (!self.privateWindow && [u hasPrefix:@"file:"]) {
                cb_history_add(u.UTF8String, (tab.pageTitle ?: u).UTF8String);
            }
        } else if (tab.pageURL.length > 0) {
            int pct = cb_zoom_get(tab.pageURL.UTF8String);
            webView.pageZoom = pct / 100.0;
        }
        [self persistSession];
    }
    [self refreshChrome];
}

- (void)webViewWebContentProcessDidTerminate:(WKWebView *)webView {
    CBTab *tab = [self tabForWebView:webView];
    if (tab == nil) return;
    tab.loading = NO;
    if (tab.pageURL.length > 0) {
        [self loadURLString:tab.pageURL inTab:tab];
    }
    [self refreshChrome];
}

- (void)webViewDidClose:(WKWebView *)webView {
    CBTab *tab = [self tabForWebView:webView];
    if (tab != nil) [self closeTab:tab];
}

- (void)webView:(WKWebView *)webView didReceiveAuthenticationChallenge:(NSURLAuthenticationChallenge *)challenge completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential *))completionHandler {
    NSString *method = challenge.protectionSpace.authenticationMethod;
    CBTab *tab = [self tabForWebView:webView];
    if ([method isEqualToString:NSURLAuthenticationMethodServerTrust]) {
        SecTrustRef trust = challenge.protectionSpace.serverTrust;
        if (trust != NULL) CFRetain(trust);
        NSString *host = challenge.protectionSpace.host ?: @"";
        BOOL allowedHost = host.length > 0 && [g_allowed_cert_hosts containsObject:host];
        void (^finish)(NSURLSessionAuthChallengeDisposition, NSURLCredential *) = [completionHandler copy];
        /* Evaluate off the main thread with network fetch disabled: a normal
         * CA-signed chain checks locally and instantly, while an untrusted
         * certificate is rejected without waiting on OCSP/CRL timeouts. */
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            BOOL ok = NO;
            NSString *errMsg = @"The server certificate is not trusted.";
            if (trust != NULL) {
                SecTrustSetNetworkFetchAllowed(trust, false);
                CFErrorRef cfErr = NULL;
                ok = SecTrustEvaluateWithError(trust, &cfErr);
                if (!ok && cfErr != NULL) {
                    NSError *err = (__bridge_transfer NSError *)cfErr;
                    errMsg = err.localizedDescription ?: errMsg;
                }
            }
            dispatch_async(dispatch_get_main_queue(), ^{
                if (ok || allowedHost) {
                    NSURLCredential *cred = trust != NULL ? [NSURLCredential credentialForTrust:trust] : nil;
                    finish(NSURLSessionAuthChallengeUseCredential, cred);
                } else {
                    finish(NSURLSessionAuthChallengeCancelAuthenticationChallenge, nil);
                    CBTab *t = [self tabForWebView:webView] ?: tab;
                    if (t != nil && !(t.showingError && t.errorIsTLS)) {
                        NSString *failed = webView.URL.absoluteString;
                        if (failed.length == 0 || [failed isEqualToString:@"about:blank"]) failed = t.pageURL;
                        if (failed.length == 0) failed = [@"https://" stringByAppendingString:host];
                        [self showErrorForWebView:webView failedURL:failed message:errMsg kind:2 status:0 host:host];
                    }
                }
                if (trust != NULL) CFRelease(trust);
            });
        });
        return;
    }
    if ([method isEqualToString:NSURLAuthenticationMethodHTTPBasic] || [method isEqualToString:NSURLAuthenticationMethodHTTPDigest]) {
        if (g_autotest) {
            NSURLCredential *cred = [NSURLCredential credentialWithUser:@"test" password:@"secret" persistence:NSURLCredentialPersistenceForSession];
            completionHandler(NSURLSessionAuthChallengeUseCredential, cred);
            return;
        }
        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = [NSString stringWithFormat:@"Sign in to %@", challenge.protectionSpace.host ?: @"site"];
        alert.informativeText = challenge.proposedCredential != nil ? @"Your previous credentials were rejected." : @"This page requires a username and password.";
        [alert addButtonWithTitle:@"Sign In"];
        [alert addButtonWithTitle:@"Cancel"];
        NSView *accessory = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 280, 56)];
        NSTextField *user = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 30, 280, 24)];
        user.placeholderString = @"Username";
        user.stringValue = challenge.proposedCredential.user ?: @"";
        NSSecureTextField *pass = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 0, 280, 24)];
        pass.placeholderString = @"Password";
        [accessory addSubview:user];
        [accessory addSubview:pass];
        alert.accessoryView = accessory;
        alert.window.initialFirstResponder = user;
        [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
            if (response == NSAlertFirstButtonReturn && user.stringValue.length > 0) {
                NSURLCredential *cred = [NSURLCredential credentialWithUser:user.stringValue password:pass.stringValue persistence:NSURLCredentialPersistenceForSession];
                completionHandler(NSURLSessionAuthChallengeUseCredential, cred);
            } else {
                completionHandler(NSURLSessionAuthChallengeCancelAuthenticationChallenge, nil);
            }
        }];
        return;
    }
    completionHandler(NSURLSessionAuthChallengePerformDefaultHandling, nil);
}

- (void)webView:(WKWebView *)webView didFailProvisionalNavigation:(WKNavigation *)navigation withError:(NSError *)error {
    (void)navigation;
    if (error.code == NSURLErrorCancelled) return;
    CBTab *tab = [self tabForWebView:webView];
    if (tab != nil && tab.showingError) return;
    NSString *failed = error.userInfo[NSURLErrorFailingURLStringErrorKey];
    if (failed.length == 0 && tab != nil) failed = tab.pageURL;
    if (failed.length == 0) failed = webView.URL.absoluteString ?: @"";
    BOOL tls = [error.domain isEqualToString:NSURLErrorDomain] &&
               (error.code == NSURLErrorServerCertificateUntrusted || error.code == NSURLErrorSecureConnectionFailed ||
                error.code == NSURLErrorServerCertificateHasBadDate || error.code == NSURLErrorServerCertificateNotYetValid ||
                error.code == NSURLErrorServerCertificateHasUnknownRoot);
    if (tls) {
        NSString *host = [NSURLComponents componentsWithString:failed].host ?: @"";
        [self showErrorForWebView:webView failedURL:failed message:error.localizedDescription kind:2 status:0 host:host];
    } else {
        [self showErrorForWebView:webView failedURL:failed message:error.localizedDescription kind:0 status:0 host:@""];
    }
}

- (void)webView:(WKWebView *)webView didFailNavigation:(WKNavigation *)navigation withError:(NSError *)error {
    (void)navigation;
    if (error.code == NSURLErrorCancelled) return;
    CBTab *tab = [self tabForWebView:webView];
    if (tab != nil && tab.showingError) return;
    NSString *failed = error.userInfo[NSURLErrorFailingURLStringErrorKey];
    if (failed.length == 0 && tab != nil) failed = tab.pageURL;
    if (failed.length == 0) failed = webView.URL.absoluteString ?: @"";
    [self showErrorForWebView:webView failedURL:failed message:error.localizedDescription kind:0 status:0 host:@""];
}

/* ------------------------------------------------------------ error pages */

- (void)showErrorForWebView:(WKWebView *)webView failedURL:(NSString *)failedURL message:(NSString *)message kind:(NSInteger)kind status:(NSInteger)status host:(NSString *)host {
    CBTab *tab = [self tabForWebView:webView];
    if (tab == nil) return;
    tab.showingError = YES;
    tab.loading = NO;
    tab.errorURL = failedURL.length > 0 ? failedURL : (tab.pageURL ?: @"");
    tab.errorMessage = message ?: @"Unknown error";
    tab.httpErrorStatus = status;
    tab.errorIsTLS = (kind == 2);

    NSString *badge = @"LOAD FAILED";
    NSString *title = @"This page couldn't be loaded";
    NSString *detail = message ?: @"Unknown error";
    NSString *extraLinks = @"";
    if (kind == 1) {
        badge = [NSString stringWithFormat:@"HTTP %ld", (long)status];
        title = [NSString stringWithFormat:@"The server returned HTTP %ld", (long)status];
        tab.pageTitle = [NSString stringWithFormat:@"HTTP %ld", (long)status];
    } else if (kind == 2) {
        badge = @"PRIVACY &amp; SECURITY";
        title = @"Your connection is not private";
        NSString *safeHost = host.length > 0 ? host : (failedURL ?: @"");
        NSString *encodedHost = [safeHost stringByAddingPercentEncodingWithAllowedCharacters:[NSCharacterSet URLQueryAllowedCharacterSet]] ?: @"";
        extraLinks = [NSString stringWithFormat:
            @"<p class='warn'>CBrowser did not trust the certificate presented by <code>%@</code>. Attackers could be trying to intercept your connection.</p>"
            @"<a class='btn' href='cbrowser-cert://back'>Back to Safety</a> "
            @"<a class='btn secondary' href='cbrowser-cert://proceed?host=%@'>Proceed to %@ (unsafe)</a>",
            html_escape(safeHost), encodedHost, html_escape(safeHost)];
        tab.pageTitle = @"Privacy error";
    } else {
        tab.pageTitle = @"Could not load page";
    }

    NSString *escapedURL = html_escape(failedURL ?: @"");
    NSString *escapedMsg = html_escape(detail);
    NSString *html = [NSString stringWithFormat:
        @"<!doctype html><html><head><meta charset='utf-8'><title>%@</title>"
        @"<style>"
        @"html,body{margin:0;height:100%%;font-family:-apple-system,BlinkMacSystemFont,'Helvetica Neue',Arial,sans-serif;}"
        @"body{background:#fff7f5;color:#2a1414;display:flex;align-items:center;justify-content:center;}"
        @".card{max-width:600px;padding:40px 48px;background:#fff;border-radius:18px;border:1px solid #ffdcd8;box-shadow:0 18px 50px rgba(190,30,35,.14);}"
        @".badge{display:inline-block;padding:4px 10px;border-radius:999px;background:#ffe4e1;color:#b81f2b;font-size:12px;font-weight:700;margin-bottom:14px;letter-spacing:.4px;}"
        @"h2{margin:0 0 10px;font-size:26px;color:#2a1414;}"
        @"p{margin:0 0 12px;color:#6b4441;font-size:14px;line-height:1.5;}"
        @"p.warn{color:#8a3b34;}"
        @"code{background:#fff0ee;color:#b81f2b;padding:2px 6px;border-radius:6px;font-size:12px;word-break:break-all;}"
        @"a.btn{display:inline-block;margin-top:14px;padding:10px 18px;border-radius:10px;background:#c81e2b;color:#fff;text-decoration:none;font-weight:600;font-size:14px;}"
        @"a.btn.secondary{background:#fff0ee;color:#b81f2b;border:1px solid #ffd9d4;}"
        @"</style></head><body><div class='card'>"
        @"<div class='badge'>%@</div>"
        @"<h2>%@</h2>"
        @"<p><code>%@</code></p>"
        @"<p>%@</p>"
        @"%@"
        @"<p>Check the address or your connection, then try again.</p>"
        @"<a class='btn' href='%@'>Try Again</a>"
        @"</div></body></html>",
        html_escape(title), badge, html_escape(title), escapedURL, escapedMsg, extraLinks, escapedURL];
    [webView loadHTMLString:html baseURL:nil];
    [self refreshChrome];
}

- (void)showHTTPErrorForWebView:(WKWebView *)webView failedURL:(NSString *)failedURL status:(NSInteger)status {
    NSString *reason = [NSHTTPURLResponse localizedStringForStatusCode:status] ?: @"Error";
    NSString *message = [NSString stringWithFormat:@"The server returned %ld %@.", (long)status, reason];
    [self showErrorForWebView:webView failedURL:failedURL message:message kind:1 status:status host:@""];
}

/* ------------------------------------------------------------- WKUIDelegate */

- (void)webView:(WKWebView *)webView runJavaScriptAlertPanelWithMessage:(NSString *)message initiatedByFrame:(WKFrameInfo *)frame completionHandler:(void (^)(void))completionHandler {
    (void)webView; (void)frame;
    g_at_alert_count++;
    if (g_autotest) {
        completionHandler();
        return;
    }
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"This page says";
    alert.informativeText = message ?: @"";
    [alert addButtonWithTitle:@"OK"];
    [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        (void)response;
        completionHandler();
    }];
}

- (void)webView:(WKWebView *)webView runJavaScriptConfirmPanelWithMessage:(NSString *)message initiatedByFrame:(WKFrameInfo *)frame completionHandler:(void (^)(BOOL))completionHandler {
    (void)webView; (void)frame;
    g_at_confirm_count++;
    if (g_autotest) {
        completionHandler(YES);
        return;
    }
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"This page asks";
    alert.informativeText = message ?: @"";
    [alert addButtonWithTitle:@"OK"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        completionHandler(response == NSAlertFirstButtonReturn);
    }];
}

- (void)webView:(WKWebView *)webView runJavaScriptTextInputPanelWithPrompt:(NSString *)prompt defaultText:(NSString *)defaultText initiatedByFrame:(WKFrameInfo *)frame completionHandler:(void (^)(NSString *))completionHandler {
    (void)webView; (void)frame;
    g_at_prompt_count++;
    if (g_autotest) {
        completionHandler(@"autotest-answer");
        return;
    }
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"This page asks";
    alert.informativeText = prompt ?: @"";
    [alert addButtonWithTitle:@"OK"];
    [alert addButtonWithTitle:@"Cancel"];
    NSTextField *field = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 280, 24)];
    field.stringValue = defaultText ?: @"";
    alert.accessoryView = field;
    alert.window.initialFirstResponder = field;
    [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        completionHandler(response == NSAlertFirstButtonReturn ? field.stringValue : nil);
    }];
}

- (WKWebView *)webView:(WKWebView *)webView createWebViewWithConfiguration:(WKWebViewConfiguration *)configuration forNavigationAction:(WKNavigationAction *)navigationAction windowFeatures:(WKWindowFeatures *)windowFeatures {
    (void)webView; (void)windowFeatures;
    NSURL *u = navigationAction.request.URL;
    if (u == nil) return nil;
    CBTab *tab = [self createTabWithConfiguration:configuration loadURL:nil activate:YES];
    return tab.web;
}

/* ---------------------------------------------------------- WKDownloadDelegate */

- (CBDownloadItem *)itemForDownload:(WKDownload *)download {
    for (CBDownloadItem *item in self.downloadItems) {
        if (item.download == download) return item;
    }
    return nil;
}

- (void)registerDownload:(WKDownload *)download urlString:(NSString *)urlString {
    download.delegate = self;
    CBDownloadItem *item = [[CBDownloadItem alloc] init];
    item.urlString = urlString ?: (download.originalRequest.URL.absoluteString ?: @"");
    item.filename = download.originalRequest.URL.lastPathComponent.length > 0 ? download.originalRequest.URL.lastPathComponent : @"download";
    item.state = @"downloading";
    item.download = download;
    item.progress = download.progress;
    [self.downloadItems addObject:item];
    [self startDownloadTimerIfNeeded];
    [self rebuildDownloadsUI];
    [self refreshChrome];
}

- (void)webView:(WKWebView *)webView navigationAction:(WKNavigationAction *)navigationAction didBecomeDownload:(WKDownload *)download {
    (void)webView;
    [self registerDownload:download urlString:navigationAction.request.URL.absoluteString];
}

- (void)webView:(WKWebView *)webView navigationResponse:(WKNavigationResponse *)navigationResponse didBecomeDownload:(WKDownload *)download {
    (void)webView;
    [self registerDownload:download urlString:navigationResponse.response.URL.absoluteString];
}

- (NSString *)downloadsDirectory {
    NSString *dir = setting_string(@"download_dir");
    if (dir.length == 0) {
        dir = [NSHomeDirectory() stringByAppendingPathComponent:@"Downloads"];
    } else {
        dir = dir.stringByExpandingTildeInPath;
    }
    [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    return dir;
}

- (NSString *)uniquePathInDirectory:(NSString *)dir filename:(NSString *)suggested {
    NSString *name = suggested.length > 0 ? suggested : @"download";
    name = [name stringByReplacingOccurrencesOfString:@"/" withString:@"_"];
    name = [name stringByReplacingOccurrencesOfString:@":" withString:@"_"];
    NSString *candidate = [dir stringByAppendingPathComponent:name];
    if (![[NSFileManager defaultManager] fileExistsAtPath:candidate]) return candidate;
    NSString *stem = name.stringByDeletingPathExtension;
    NSString *ext = name.pathExtension;
    for (int i = 1; i < 1000; i++) {
        NSString *next = ext.length > 0 ? [NSString stringWithFormat:@"%@ (%d).%@", stem, i, ext]
                                        : [NSString stringWithFormat:@"%@ (%d)", stem, i];
        candidate = [dir stringByAppendingPathComponent:next];
        if (![[NSFileManager defaultManager] fileExistsAtPath:candidate]) return candidate;
    }
    return [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"%@-%d", name, (int)time(NULL)]];
}

- (void)download:(WKDownload *)download decideDestinationUsingResponse:(NSURLResponse *)response suggestedFilename:(NSString *)suggestedFilename completionHandler:(void (^)(NSURL *))completionHandler {
    CBDownloadItem *item = [self itemForDownload:download];
    NSString *dir = [self downloadsDirectory];
    NSString *dest = [self uniquePathInDirectory:dir filename:suggestedFilename.length > 0 ? suggestedFilename : (item.filename ?: @"download")];
    long long expected = response.expectedContentLength > 0 ? response.expectedContentLength : 0;
    if (item == nil) {
        item = [[CBDownloadItem alloc] init];
        item.urlString = response.URL.absoluteString ?: @"";
        item.state = @"downloading";
        item.download = download;
        item.progress = download.progress;
        [self.downloadItems addObject:item];
    }
    item.filename = dest.lastPathComponent;
    item.path = dest;
    item.total = expected;
    item.received = 0;
    cb_download_add(item.urlString.UTF8String, item.filename.UTF8String, item.path.UTF8String, expected);
    [self rebuildDownloadsUI];
    completionHandler([NSURL fileURLWithPath:dest]);
}

- (void)downloadDidFinish:(WKDownload *)download {
    CBDownloadItem *item = [self itemForDownload:download];
    if (item == nil) return;
    if (![item.state isEqualToString:@"cancelled"]) {
        item.state = @"completed";
        NSNumber *size = nil;
        if (item.path.length > 0) {
            size = [[NSFileManager defaultManager] attributesOfItemAtPath:item.path error:nil][NSFileSize];
        }
        if (item.total <= 0 && size != nil) item.total = size.longLongValue;
        item.received = item.total;
        if (item.path.length > 0) cb_download_update(item.path.UTF8String, item.received, item.total, "completed");
    }
    item.download = nil;
    [self rebuildDownloadsUI];
    [self startDownloadTimerIfNeeded];
    [self refreshChrome];
}

- (void)download:(WKDownload *)download didFailWithError:(NSError *)error {
    CBDownloadItem *item = [self itemForDownload:download];
    if (item == nil) return;
    if (![item.state isEqualToString:@"cancelled"]) {
        item.state = @"failed";
        item.errorMessage = error.localizedDescription;
        if (item.path.length > 0) cb_download_update(item.path.UTF8String, item.received, item.total, "failed");
    }
    item.download = nil;
    [self rebuildDownloadsUI];
    [self startDownloadTimerIfNeeded];
    [self refreshChrome];
}

- (void)download:(WKDownload *)download didReceiveAuthenticationChallenge:(NSURLAuthenticationChallenge *)challenge completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential *))completionHandler {
    (void)download; (void)challenge;
    completionHandler(NSURLSessionAuthChallengePerformDefaultHandling, nil);
}

/* --------------------------------------------------------- window delegate */

- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    if (!self.privateWindow && !g_autotest) [self persistSession];
    for (CBTab *tab in self.tabs) [self unobserveTab:tab];
    if (self.downloadTimer != nil) {
        [self.downloadTimer invalidate];
        self.downloadTimer = nil;
    }
    if (g_app != nil) [g_app.controllers removeObject:self];
    if (!g_autotest && g_app != nil && g_app.controllers.count == 0) {
        [NSApp terminate:nil];
    }
}

@end

/* ------------------------------------------------------------ autotest steps */

@implementation CBWindowController (Autotest)

- (void)atWait:(BOOL (^)(void))cond timeout:(NSTimeInterval)timeout label:(NSString *)label then:(void (^)(void))next {
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:timeout];
    __block NSTimer *timer = nil;
    timer = [NSTimer scheduledTimerWithTimeInterval:0.05 repeats:YES block:^(NSTimer *t) {
        if (g_at_finished) { [t invalidate]; return; }
        if (cond()) {
            [t invalidate];
            next();
        } else if ([deadline timeIntervalSinceNow] <= 0) {
            [t invalidate];
            cb_at_check(NO, [@"timeout waiting for " stringByAppendingString:label]);
            next();
        }
    }];
    (void)timer;
}

- (void)startAutotestWithBase:(NSString *)base tls:(NSString *)tls {
    g_autotest = YES;
    self.autotestBase = base;
    self.autotestTLS = tls;
    __weak CBWindowController *ws = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(75.0 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        if (!g_at_finished) {
            cb_at_check(NO, @"autotest watchdog (75 s)");
            cb_at_finish();
            cb_at_stop_app();
        }
    });
    [self addTabWithURL:[base stringByAppendingString:@"/page.html"] activate:YES];
    [self atWait:^BOOL{ CBTab *t = ws.activeTab; return t != nil && [t.pageURL containsString:@"/page.html"] && !t.web.loading; }
           timeout:12
             label:@"initial page load"
              then:^{ [ws atStep1]; }];
}

- (void)atStep1 {
    __weak CBWindowController *ws = self;
    CBTab *tab = [self activeTab];
    cb_at_check(ws.window != nil && ws.window.isVisible && ws.window.frame.size.width >= 300.0, @"window: created and visible");
    cb_at_check(tab.web.window == ws.window, @"window: WKWebView attached to the window");
    cb_at_check([tab.pageTitle rangeOfString:@"Autotest Home"].location != NSNotFound, @"navigation: page title");
    cb_at_check([[self currentURLString] rangeOfString:@"/page.html"].location != NSNotFound, @"navigation: current URL");
    cb_at_check(cb_history_search("page.html", 0) >= 0, @"history: visit recorded in C+ store");
    __block BOOL jsDone = NO;
    NSString *js = @"(function(){var r=[];alert('hello from page');r.push('alerted');r.push(confirm('are you sure?'));r.push(prompt('your name?','default'));return JSON.stringify(r);})()";
    [tab.web evaluateJavaScript:js completionHandler:^(id result, NSError *error) {
        (void)error;
        jsDone = YES;
        NSString *s = [result isKindOfClass:[NSString class]] ? result : @"";
        cb_at_check([s containsString:@"alerted"] && [s containsString:@"true"] && [s containsString:@"autotest-answer"], @"JS alert/confirm/prompt answers");
        cb_at_check(g_at_alert_count > 0 && g_at_confirm_count > 0 && g_at_prompt_count > 0, @"WKUIDelegate dialogs fired");
    }];
    [self atWait:^BOOL{ return jsDone; } timeout:6 label:@"JS dialogs" then:^{ [ws atStep2]; }];
}

- (void)atStep2 {
    __weak CBWindowController *ws = self;
    CBTab *tab = [self activeTab];
    NSString *js = [NSString stringWithFormat:@"window.open('%@/page2.html','_blank');", self.autotestBase];
    [tab.web evaluateJavaScript:js completionHandler:nil];
    [self atWait:^BOOL{ return ws.tabs.count >= 2; } timeout:6 label:@"window.open creates a tab" then:^{
        cb_at_check(ws.tabs.count == 2, @"window.open opened a new tab");
        [ws atWait:^BOOL{
            if (ws.tabs.count < 2) return NO;
            CBTab *t2 = ws.tabs[1];
            return [t2.pageURL containsString:@"page2.html"] && !t2.web.loading;
        } timeout:8 label:@"window.open page loads" then:^{
            CBTab *t2 = ws.tabs.count > 1 ? ws.tabs[1] : nil;
            cb_at_check(t2 != nil && [t2.pageTitle rangeOfString:@"Autotest Page 2"].location != NSNotFound, @"window.open page loaded");
            [ws showTab:1];
            cb_at_check(ws.active == 1, @"tabs: switch");
            [ws closeActiveTab:nil];
            cb_at_check(ws.tabs.count == 1, @"tabs: close");
            [ws reopenClosedTab:nil];
            [ws atWait:^BOOL{ return ws.tabs.count == 2; } timeout:6 label:@"reopen closed tab" then:^{
                NSString *reopened = ws.tabs.count > 1 ? (ws.tabs[1].web.URL.absoluteString ?: @"") : @"";
                cb_at_check(ws.tabs.count == 2 && [reopened containsString:@"page2.html"], @"tabs: reopen closed tab restores URL");
                if (ws.tabs.count > 1) {
                    [ws showTab:1];
                    [ws closeActiveTab:nil];
                }
                [ws showTab:0];
                [ws atStep3];
            }];
        }];
    }];
}

- (void)atStep3 {
    __weak CBWindowController *ws = self;
    [self loadURLString:[self.autotestBase stringByAppendingString:@"/page2.html"] inTab:[self activeTab]];
    [self atWait:^BOOL{ CBTab *t = ws.activeTab; return [t.pageURL containsString:@"page2.html"] && !t.web.loading; } timeout:8 label:@"navigate to page2" then:^{
        CBTab *t = ws.activeTab;
        cb_at_check(t.web.canGoBack, @"navigation: canGoBack true after visiting two pages");
        [ws goBack:nil];
        [ws atWait:^BOOL{ CBTab *t2 = ws.activeTab; return [t2.pageURL containsString:@"page.html"] && !t2.web.loading; } timeout:8 label:@"go back" then:^{
            cb_at_check([[ws currentURLString] containsString:@"page.html"], @"navigation: back");
            [ws goForward:nil];
            [ws atWait:^BOOL{ CBTab *t3 = ws.activeTab; return [t3.pageURL containsString:@"page2.html"] && !t3.web.loading; } timeout:8 label:@"go forward" then:^{
                cb_at_check([[ws currentURLString] containsString:@"page2.html"], @"navigation: forward");
                [ws loadURLString:[ws.autotestBase stringByAppendingString:@"/page.html"] inTab:[ws activeTab]];
                [ws atWait:^BOOL{ CBTab *t4 = ws.activeTab; return [t4.pageURL containsString:@"page.html"] && !t4.web.loading; } timeout:8 label:@"return to page" then:^{
                    [ws atStep4];
                }];
            }];
        }];
    }];
}

- (void)atStep4 {
    __weak CBWindowController *ws = self;
    [self loadURLString:[self.autotestBase stringByAppendingString:@"/missing"] inTab:[self activeTab]];
    [self atWait:^BOOL{ return ws.activeTab.showingError; } timeout:8 label:@"HTTP 404 error page" then:^{
        CBTab *t = ws.activeTab;
        cb_at_check(t.httpErrorStatus == 404, @"HTTP 404 detected from response");
        cb_at_check([t.pageTitle rangeOfString:@"404"].location != NSNotFound, @"HTTP error page shown");
        cb_at_check([t.errorURL rangeOfString:@"/missing"].location != NSNotFound, @"HTTP error page keeps failed URL");
        [ws atWait:^BOOL{ return t.web.title.length > 0 || !t.web.loading; } timeout:3 label:@"error page rendered" then:^{
            [ws loadURLString:[ws.autotestBase stringByAppendingString:@"/page.html"] inTab:t];
            [ws atWait:^BOOL{ CBTab *x = ws.activeTab; return !x.showingError && [x.pageURL containsString:@"page.html"] && !x.web.loading; } timeout:8 label:@"recover from error page" then:^{
                cb_at_check(!ws.activeTab.showingError, @"recovering from error page clears error state");
                [ws atStep5];
            }];
        }];
    }];
}

- (void)atStep5 {
    __weak CBWindowController *ws = self;
    [self loadURLString:[self.autotestBase stringByAppendingString:@"/download"] inTab:[self activeTab]];
    [self atWait:^BOOL{
        for (CBDownloadItem *i in ws.downloadItems) if ([i.filename containsString:@"sample"] && [i.state isEqualToString:@"completed"]) return YES;
        return NO;
    } timeout:12 label:@"download completes" then:^{
        CBDownloadItem *found = nil;
        for (CBDownloadItem *i in ws.downloadItems) {
            if ([i.filename containsString:@"sample"] && [i.state isEqualToString:@"completed"]) { found = i; break; }
        }
        NSString *content = (found != nil && found.path.length > 0) ? [NSString stringWithContentsOfFile:found.path encoding:NSUTF8StringEncoding error:nil] : nil;
        cb_at_check(found != nil && found.path.length > 0 && [[NSFileManager defaultManager] fileExistsAtPath:found.path], @"download: file written to disk");
        cb_at_check([content containsString:@"CBrowser download payload"], @"download: file content intact");
        BOOL ledger = NO;
        int dn = cb_download_count();
        for (int i = 0; i < dn; i++) {
            char u[2048], fn[256], p[1024], st[24];
            long long rec = 0, tot = 0;
            if (cb_download_at(i, u, sizeof(u), fn, sizeof(fn), p, sizeof(p), st, sizeof(st), &rec, &tot) &&
                strcmp(st, "completed") == 0 && found != nil && strcmp(p, found.path.UTF8String) == 0) ledger = YES;
        }
        cb_at_check(ledger, @"download: ledger persisted in C+ store");
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.25 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            [ws atStep5Slow:2];
        });
    }];
}

- (void)atStep5Slow:(int)retry {
    __weak CBWindowController *ws = self;
    [self loadURLString:[self.autotestBase stringByAppendingString:@"/slow"] inTab:[self activeTab]];
    [self atWait:^BOOL{
        for (CBDownloadItem *i in ws.downloadItems) if ([i.filename containsString:@"slow"] && [i.state isEqualToString:@"downloading"]) return YES;
        return NO;
    } timeout:3 label:@"slow download starts" then:^{
        CBDownloadItem *slow = nil;
        NSInteger idx = -1;
        for (NSInteger i = 0; i < (NSInteger)ws.downloadItems.count; i++) {
            CBDownloadItem *d = ws.downloadItems[(NSUInteger)i];
            if ([d.filename containsString:@"slow"] && [d.state isEqualToString:@"downloading"]) { slow = d; idx = i; break; }
        }
        if (slow == nil && retry > 0) {
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.25 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                [ws atStep5Slow:retry - 1];
            });
            return;
        }
        cb_at_check(slow != nil, @"download: slow download started");
        if (slow != nil) {
            NSButton *fake = [[NSButton alloc] init];
            fake.tag = idx;
            [ws cancelDownloadClicked:fake];
        }
        [ws atWait:^BOOL{
            for (CBDownloadItem *i in ws.downloadItems) if ([i.filename containsString:@"slow"] && [i.state isEqualToString:@"cancelled"]) return YES;
            return NO;
        } timeout:5 label:@"cancel download" then:^{
            cb_at_check(YES, @"download: cancel sets cancelled state");
            BOOL ledgerCancelled = NO;
            int n2 = cb_download_count();
            for (int i = 0; i < n2; i++) {
                char u[2048], fn[256], p[1024], st[24];
                long long rec = 0, tot = 0;
                if (cb_download_at(i, u, sizeof(u), fn, sizeof(fn), p, sizeof(p), st, sizeof(st), &rec, &tot) &&
                    strcmp(st, "cancelled") == 0 && strstr(fn, "slow") != NULL) ledgerCancelled = YES;
            }
            cb_at_check(ledgerCancelled, @"download: cancellation persisted in ledger");
            [ws atStep6];
        }];
    }];
}

- (void)atStep6 {
    __weak CBWindowController *ws = self;
    if (self.autotestTLS.length == 0) { [self atStep7]; return; }
    NSInteger before = (NSInteger)self.tabs.count;
    [self addTabWithURL:self.autotestTLS activate:YES];
    [self atWait:^BOOL{ CBTab *t = ws.activeTab; return t.showingError && t.errorIsTLS; } timeout:40 label:@"TLS interstitial" then:^{
        CBTab *t = ws.activeTab;
        cb_at_check(t.errorIsTLS, @"TLS: untrusted certificate shows interstitial");
        cb_at_check([t.pageTitle rangeOfString:@"Privacy"].location != NSNotFound || [t.pageTitle rangeOfString:@"certificate"].location != NSNotFound,
                    @"TLS: interstitial title set");
        NSString *host = [NSURLComponents componentsWithString:ws.autotestTLS].host ?: @"127.0.0.1";
        NSString *js = [NSString stringWithFormat:@"location.href='cbrowser-cert://proceed?host=%@'", host];
        [t.web evaluateJavaScript:js completionHandler:nil];
        [ws atWait:^BOOL{ CBTab *x = ws.activeTab; return x != nil && !x.showingError && [x.pageURL hasPrefix:@"https://"] && !x.web.loading; } timeout:8 label:@"TLS proceed" then:^{
            cb_at_check([ws.activeTab.pageTitle rangeOfString:@"TLS Page"].location != NSNotFound, @"TLS: proceed opens the page after user override");
            if ((NSInteger)ws.tabs.count > before) {
                [ws showTab:(NSInteger)ws.tabs.count - 1];
                [ws closeActiveTab:nil];
            }
            [ws showTab:0];
            [ws atStep7];
        }];
    }];
}

- (void)atStep7 {
    __weak CBWindowController *ws = self;
    int historyBefore = cb_history_count();
    CBWindowController *pw = [[CBWindowController alloc] initWithFrame:NSMakeRect(120, 120, 900, 640) title:@"CBrowser Private" private:YES];
    pw.startHTML = self.startHTML;
    [g_app.controllers addObject:pw];
    [pw addTabWithURL:[self.autotestBase stringByAppendingString:@"/page2.html"] activate:YES];
    [self atWait:^BOOL{ CBTab *t = pw.activeTab; return t != nil && [t.pageURL containsString:@"page2.html"] && !t.web.loading; } timeout:10 label:@"private window load" then:^{
        cb_at_check(pw.privateWindow, @"private: window flagged private");
        cb_at_check(cb_history_count() == historyBefore, @"private: browsing does not add history");
        [pw.window close];
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.25 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            [ws showTab:0];
            [ws atStep8];
        });
    }];
}

- (void)atStep8 {
    __weak CBWindowController *ws = self;
    [self persistSession];
    char buf[16384];
    int active = 0;
    int n = cb_session_load(buf, sizeof(buf), &active);
    NSString *s = [NSString stringWithUTF8String:buf] ?: @"";
    cb_at_check(n >= 1 && [s rangeOfString:@"/page.html"].location != NSNotFound, @"session: open tabs saved");
    cb_at_check(active >= 0 && active < n, @"session: active tab index saved");
    [self atStep9];
}

- (void)atStep9 {
    __weak CBWindowController *ws = self;
    [self loadURLString:[self.autotestBase stringByAppendingString:@"/page.html"] inTab:[self activeTab]];
    [self atWait:^BOOL{ CBTab *t = ws.activeTab; return [t.pageURL containsString:@"page.html"] && !t.web.loading; } timeout:8 label:@"page for find" then:^{
        [ws atStep9b];
    }];
}

- (void)atStep9b {
    __weak CBWindowController *ws = self;
    [self showFind:nil];
    self.findField.stringValue = @"Autotest";
    [self findNext:nil];
    [self atWait:^BOOL{
        NSString *st = ws.findStatus.stringValue;
        return st.length > 0 && [st rangeOfString:@"No matches"].location == NSNotFound;
    } timeout:4 label:@"find in page" then:^{
        cb_at_check(YES, @"find: match found in page");
        [ws zoomIn:nil];
        cb_at_check([ws.zoomLabel.stringValue isEqualToString:@"110%"], @"zoom: in to 110%");
        int stored = cb_zoom_get([ws currentURLString].UTF8String);
        cb_at_check(stored == 110, @"zoom: persisted per site");
        [ws zoomReset:nil];
        cb_at_check([ws.zoomLabel.stringValue isEqualToString:@"100%"], @"zoom: reset to 100%");
        [ws hideFind:nil];
        [ws loadURLString:[ws.autotestBase stringByAppendingString:@"/auth"] inTab:[ws activeTab]];
        [ws atWait:^BOOL{ CBTab *t = ws.activeTab; return [t.pageURL containsString:@"/auth"] && !t.web.loading && [t.pageTitle rangeOfString:@"Authenticated"].location != NSNotFound; } timeout:8 label:@"HTTP basic auth" then:^{
            cb_at_check([ws.activeTab.pageTitle rangeOfString:@"Authenticated"].location != NSNotFound, @"HTTP basic auth challenge completes");
            const char *env = getenv("CBROWSER_AUTOTEST_FILE_URL");
            NSString *fileURL = env != NULL ? [NSString stringWithUTF8String:env] : @"";
            if (fileURL.length > 0) {
                ws.address.stringValue = fileURL;
                [ws submitAddress:nil];
                [ws atWait:^BOOL{ CBTab *t = ws.activeTab; return [t.pageURL hasPrefix:@"file:"] && !t.web.loading && [t.pageTitle rangeOfString:@"Local Page"].location != NSNotFound; } timeout:8 label:@"address bar local file" then:^{
                    cb_at_check([ws.activeTab.pageTitle rangeOfString:@"Local Page"].location != NSNotFound, @"address bar: loads local file URL");
                    [ws atStep10];
                }];
            } else {
                [ws atStep10];
            }
        }];
    }];
}

- (void)atStep10 {
    cb_at_check(g_at_total > 0, @"autotest executed checks");
    cb_at_finish();
    if (self.holdMillis > 0) {
        [self toggleDownloads:nil];
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)((double)self.holdMillis / 1000.0 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            cb_at_stop_app();
        });
    } else {
        cb_at_stop_app();
    }
}

@end

/* ------------------------------------------------------------- app delegate */

@implementation CBAppDelegate

- (instancetype)init {
    self = [super init];
    if (self != nil) self.controllers = [NSMutableArray array];
    return self;
}

- (CBWindowController *)createControllerPrivate:(BOOL)priv startHTML:(NSString *)html {
    NSRect screen = NSScreen.mainScreen.visibleFrame;
    CGFloat offset = 24.0 * (CGFloat)(self.controllers.count % 5);
    NSRect frame = NSMakeRect(NSMidX(screen) - 600 + offset, NSMidY(screen) - 400 - offset, 1200, 800);
    CBWindowController *c = [[CBWindowController alloc] initWithFrame:frame title:(priv ? @"CBrowser Private" : @"CBrowser") private:priv];
    c.startHTML = html;
    [self.controllers addObject:c];
    return c;
}

- (void)newWindow:(id)sender {
    (void)sender;
    NSString *html = [NSString stringWithUTF8String:cb_start_page_html()] ?: @"";
    CBWindowController *c = [self createControllerPrivate:NO startHTML:html];
    [c addTabWithURL:@"" activate:YES];
    [c.window makeKeyAndOrderFront:nil];
}

- (void)newPrivateWindow:(id)sender {
    (void)sender;
    NSString *html = [NSString stringWithUTF8String:cb_start_page_html()] ?: @"";
    CBWindowController *c = [self createControllerPrivate:YES startHTML:html];
    [c addTabWithURL:@"" activate:YES];
    [c.window makeKeyAndOrderFront:nil];
}

- (void)openSettings:(id)sender {
    (void)sender;
    if (self.settingsController == nil) self.settingsController = [[CBSettingsController alloc] init];
    [self.settingsController show];
}

- (void)showHistory:(id)sender {
    (void)sender;
    if (self.historyController == nil) self.historyController = [[CBHistoryController alloc] init];
    CBWindowController *owner = nil;
    for (CBWindowController *c in self.controllers) {
        if (c.window.isKeyWindow) { owner = c; break; }
    }
    if (owner == nil) owner = self.controllers.lastObject;
    [self.historyController showForController:owner];
}

- (void)clearHistoryAction:(id)sender {
    (void)sender;
    cb_history_clear();
    [self.historyController reloadEntries];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return YES;
}

- (void)applicationShouldHandleReopen:(NSApplication *)sender hasVisibleWindows:(BOOL)flag {
    (void)sender;
    if (!flag) [self newWindow:nil];
}

@end

/* ------------------------------------------------------------------ menus */

static NSMenuItem *cb_menu_item(NSMenu *menu, NSString *title, SEL action, NSString *key, NSEventModifierFlags mask) {
    NSMenuItem *item = [menu addItemWithTitle:title action:action keyEquivalent:key ?: @""];
    if (key.length > 0) item.keyEquivalentModifierMask = mask;
    return item;
}

static void installMenus(CBAppDelegate *app, NSString *appName) {
    NSMenu *menubar = [[NSMenu alloc] init];
    NSEventModifierFlags cmd = NSEventModifierFlagCommand;
    NSEventModifierFlags cmdShift = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    NSEventModifierFlags cmdOpt = NSEventModifierFlagCommand | NSEventModifierFlagOption;

    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    [menubar addItem:appItem];
    NSMenu *appMenu = [[NSMenu alloc] initWithTitle:appName];
    [appMenu addItemWithTitle:[NSString stringWithFormat:@"About %@", appName] action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    NSMenuItem *settingsItem = [appMenu addItemWithTitle:@"Settings…" action:@selector(openSettings:) keyEquivalent:@","];
    settingsItem.target = app;
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:[NSString stringWithFormat:@"Hide %@", appName] action:@selector(hide:) keyEquivalent:@"h"];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:[NSString stringWithFormat:@"Quit %@", appName] action:@selector(terminate:) keyEquivalent:@"q"];
    appItem.submenu = appMenu;

    NSMenuItem *fileItem = [[NSMenuItem alloc] init];
    [menubar addItem:fileItem];
    NSMenu *fileMenu = [[NSMenu alloc] initWithTitle:@"File"];
    cb_menu_item(fileMenu, @"New Tab", @selector(newTab:), @"t", cmd);
    NSMenuItem *newWin = cb_menu_item(fileMenu, @"New Window", @selector(newWindow:), @"n", cmd);
    newWin.target = app;
    NSMenuItem *newPriv = cb_menu_item(fileMenu, @"New Private Window", @selector(newPrivateWindow:), @"n", cmdShift);
    newPriv.target = app;
    [fileMenu addItem:[NSMenuItem separatorItem]];
    cb_menu_item(fileMenu, @"Close Tab", @selector(closeActiveTab:), @"w", cmd);
    cb_menu_item(fileMenu, @"Close Window", @selector(performClose:), @"w", cmdShift);
    cb_menu_item(fileMenu, @"Reopen Closed Tab", @selector(reopenClosedTab:), @"t", cmdShift);
    [fileMenu addItem:[NSMenuItem separatorItem]];
    cb_menu_item(fileMenu, @"Home", @selector(goHome:), @"", cmd);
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
    cb_menu_item(editMenu, @"Find in Page", @selector(showFind:), @"f", cmd);
    cb_menu_item(editMenu, @"Find Next", @selector(findNext:), @"g", cmd);
    cb_menu_item(editMenu, @"Find Previous", @selector(findPrevious:), @"g", cmdShift);
    editItem.submenu = editMenu;

    NSMenuItem *navItem = [[NSMenuItem alloc] init];
    [menubar addItem:navItem];
    NSMenu *navMenu = [[NSMenu alloc] initWithTitle:@"View"];
    cb_menu_item(navMenu, @"Back", @selector(goBack:), @"[", cmd);
    cb_menu_item(navMenu, @"Forward", @selector(goForward:), @"]", cmd);
    cb_menu_item(navMenu, @"Reload", @selector(reloadOrStop:), @"r", cmd);
    cb_menu_item(navMenu, @"Reload from Origin", @selector(hardReload:), @"r", cmdShift);
    cb_menu_item(navMenu, @"Focus Address Field", @selector(focusAddress:), @"l", cmd);
    [navMenu addItem:[NSMenuItem separatorItem]];
    cb_menu_item(navMenu, @"Zoom In", @selector(zoomIn:), @"+", cmd);
    cb_menu_item(navMenu, @"Zoom Out", @selector(zoomOut:), @"-", cmd);
    cb_menu_item(navMenu, @"Actual Size", @selector(zoomReset:), @"0", cmd);
    [navMenu addItem:[NSMenuItem separatorItem]];
    cb_menu_item(navMenu, @"Show Downloads", @selector(toggleDownloads:), @"l", cmdOpt);
    cb_menu_item(navMenu, @"Show History", @selector(showHistoryAction:), @"y", cmd);
    cb_menu_item(navMenu, @"Next Tab", @selector(nextTabKey:), @"]", cmdShift);
    cb_menu_item(navMenu, @"Previous Tab", @selector(previousTabKey:), @"[", cmdShift);
    navItem.submenu = navMenu;

    NSMenuItem *bookItem = [[NSMenuItem alloc] init];
    [menubar addItem:bookItem];
    NSMenu *bookMenu = [[NSMenu alloc] initWithTitle:@"Bookmarks"];
    cb_menu_item(bookMenu, @"Add / Remove Bookmark", @selector(toggleBookmark:), @"d", cmd);
    bookItem.submenu = bookMenu;

    NSMenuItem *histItem = [[NSMenuItem alloc] init];
    [menubar addItem:histItem];
    NSMenu *histMenu = [[NSMenu alloc] initWithTitle:@"History"];
    NSMenuItem *showHist = cb_menu_item(histMenu, @"Show All History", @selector(showHistory:), @"y", cmd);
    showHist.target = app;
    NSMenuItem *clearHist = cb_menu_item(histMenu, @"Clear Browsing History", @selector(clearHistoryAction:), @"", cmd);
    clearHist.target = app;
    histItem.submenu = histMenu;

    NSMenuItem *windowItem = [[NSMenuItem alloc] init];
    [menubar addItem:windowItem];
    NSMenu *windowMenu = [[NSMenu alloc] initWithTitle:@"Window"];
    [windowMenu addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [windowMenu addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    [windowMenu addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@""];
    [windowMenu addItem:[NSMenuItem separatorItem]];
    for (int n = 1; n <= 9; n++) {
        NSString *key = [NSString stringWithFormat:@"%d", n];
        NSString *label = [NSString stringWithFormat:@"Tab %d", n];
        NSMenuItem *tabItem = [windowMenu addItemWithTitle:label action:@selector(selectTabFromMenu:) keyEquivalent:key];
        tabItem.keyEquivalentModifierMask = cmd;
        tabItem.tag = n;
        tabItem.target = nil;
    }
    windowItem.submenu = windowMenu;

    NSApp.mainMenu = menubar;
}

/* ------------------------------------------------------------- key monitor */

static id g_key_monitor = nil;

static void installKeyMonitor(void) {
    if (g_key_monitor != nil) return;
    g_key_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^NSEvent *(NSEvent *event) {
        CBWindowController *controller = nil;
        NSWindow *key = NSApp.keyWindow;
        if ([key.windowController isKindOfClass:[CBWindowController class]]) controller = (CBWindowController *)key.windowController;
        if (controller == nil) controller = g_app.controllers.lastObject;
        if (controller == nil) return event;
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
        if ([chars isEqualToString:@"t"] && shift) { [controller reopenClosedTab:nil]; return nil; }
        if ([chars isEqualToString:@"w"] && shift) return event;
        if ([chars isEqualToString:@"f"]) { [controller showFind:nil]; return nil; }
        if ([chars isEqualToString:@"d"]) { [controller toggleBookmark:nil]; return nil; }
        if ([chars isEqualToString:@"+" ] || [chars isEqualToString:@"="]) { [controller zoomIn:nil]; return nil; }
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

int cb_engine_run_ex(const char *title, const char *const *urls, int count,
                     const char *start_html, const CBOptions *opts, char *err, int errcap) {
    (void)err; (void)errcap;
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSString *appName = [NSString stringWithUTF8String:title ?: "CBrowser"];
        NSString *startHTML = [NSString stringWithUTF8String:start_html ?: ""];
        CBAppDelegate *delegate = [[CBAppDelegate alloc] init];
        g_app = delegate;
        g_allowed_cert_hosts = [NSMutableSet set];
        NSApp.delegate = delegate;
        installMenus(delegate, appName);
        installKeyMonitor();

        CBOptions o;
        memset(&o, 0, sizeof(o));
        if (opts != NULL) o = *opts;
        BOOL priv = (o.flags & CB_RUN_PRIVATE) != 0;
        BOOL noRestore = (o.flags & CB_RUN_NO_RESTORE) != 0;
        CBWindowController *controller = [delegate createControllerPrivate:priv startHTML:startHTML];

        if (count > 0 && urls != NULL) {
            for (int i = 0; i < count; i++) {
                NSString *u = urls[i] != NULL ? [NSString stringWithUTF8String:urls[i]] : @"";
                [controller addTabWithURL:u activate:(i == 0)];
            }
        } else if (!priv && !noRestore && cb_setting_int("restore_session", 1) != 0) {
            char buf[65536];
            int active = 0;
            int n = cb_session_load(buf, sizeof(buf), &active);
            if (n > 0) {
                NSString *joined = [NSString stringWithUTF8String:buf] ?: @"";
                NSArray<NSString *> *parts = [joined componentsSeparatedByString:@"\n"];
                for (NSString *part in parts) {
                    if (part.length > 0) [controller addTabWithURL:part activate:NO];
                }
                if (controller.tabs.count > 0) {
                    NSInteger target = (active >= 0 && active < (NSInteger)controller.tabs.count) ? active : 0;
                    [controller showTab:target];
                }
            }
        }
        if (controller.tabs.count == 0) [controller addTabWithURL:@"" activate:YES];

        if (o.panel == CB_PANEL_HISTORY) {
            [delegate showHistory:nil];
        } else if (o.panel == CB_PANEL_SETTINGS) {
            [delegate openSettings:nil];
        } else if (o.panel == CB_PANEL_DOWNLOADS) {
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.8 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                [controller toggleDownloads:nil];
            });
        }
        [NSApp activateIgnoringOtherApps:YES];
        [NSApp run];
        return 0;
    }
}

int cb_engine_run(const char *title, const char *const *urls, int count,
                  const char *start_html, char *err, int errcap) {
    return cb_engine_run_ex(title, urls, count, start_html, NULL, err, errcap);
}

static int cb_engine_autotest_impl(const char *base_url, const char *tls_url, int restore_only, int hold_ms,
                                   char *out, int outcap, char *err, int errcap) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        g_autotest = YES;
        g_at_log = [NSMutableArray array];
        g_at_total = 0;
        g_at_pass = 0;
        g_at_finished = NO;
        g_at_result = nil;
        g_at_alert_count = 0;
        g_at_confirm_count = 0;
        g_at_prompt_count = 0;
        g_allowed_cert_hosts = [NSMutableSet set];

        CBAppDelegate *delegate = [[CBAppDelegate alloc] init];
        g_app = delegate;
        NSApp.delegate = delegate;
        installMenus(delegate, @"CBrowser");
        installKeyMonitor();
        const char *startC = cb_start_page_html();
        NSString *startHTML = [NSString stringWithUTF8String:startC ?: ""] ?: @"";
        CBWindowController *controller = [delegate createControllerPrivate:NO startHTML:startHTML];
        controller.holdMillis = hold_ms;

        if (restore_only) {
            char buf[65536];
            int active = 0;
            int n = cb_session_load(buf, sizeof(buf), &active);
            NSString *joined = n > 0 ? ([NSString stringWithUTF8String:buf] ?: @"") : @"";
            NSMutableArray<NSString *> *valid = [NSMutableArray array];
            for (NSString *part in [joined componentsSeparatedByString:@"\n"]) {
                if (part.length > 0) [valid addObject:part];
            }
            for (NSUInteger i = 0; i < valid.count; i++) {
                [controller addTabWithURL:valid[i] activate:NO];
            }
            NSInteger expectedActive = (active >= 0 && active < (NSInteger)valid.count) ? active : 0;
            if (valid.count > 0) [controller showTab:expectedActive];
            if (controller.tabs.count == 0) [controller addTabWithURL:@"" activate:YES];
            __weak CBWindowController *wc = controller;
            [controller atWait:^BOOL{ return wc.tabs.count > 0; } timeout:2 label:@"restore" then:^{
                cb_at_check(valid.count > 0, @"restore: saved session had tabs");
                cb_at_check((NSInteger)wc.tabs.count == (NSInteger)valid.count, @"restore: all saved tabs reopened");
                if (valid.count > 0 && wc.tabs.count > 0) {
                    NSString *first = wc.tabs[0].pageURL.length > 0 ? wc.tabs[0].pageURL : wc.tabs[0].errorURL;
                    cb_at_check(first.length > 0 || wc.tabs[0].web.URL != nil, @"restore: tab URL restored");
                }
                cb_at_check(wc.active == expectedActive, @"restore: active tab restored");
                cb_at_finish();
                cb_at_stop_app();
            }];
        } else {
            NSString *base = base_url != NULL ? [NSString stringWithUTF8String:base_url] : @"";
            NSString *tls = tls_url != NULL ? [NSString stringWithUTF8String:tls_url] : @"";
            [controller startAutotestWithBase:base tls:tls];
        }
        [NSApp run];
        if (g_at_result != nil && out != NULL && outcap > 0) {
            snprintf(out, (size_t)outcap, "%s", g_at_result.UTF8String);
        }
        if (g_at_total == 0 || g_at_pass != g_at_total) {
            set_err(err, errcap, g_at_total == 0 ? @"autotest did not run" : @"autotest checks failed");
            return 1;
        }
        return 0;
    }
}

int cb_engine_autotest(const char *base_url, const char *tls_url, int restore_only,
                       int hold_ms, char *out, int outcap, char *err, int errcap) {
    return cb_engine_autotest_impl(base_url, tls_url, restore_only, hold_ms, out, outcap, err, errcap);
}

/* ---------------------------------------------------------------- snapshot */

static BOOL cb_write_png(NSBitmapImageRep *rep, NSString *path) {
    if (rep == nil) return NO;
    NSData *data = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    return data != nil && [data writeToFile:path atomically:YES];
}

static NSBitmapImageRep *cb_capture_view_rep(NSView *view) {
    NSRect bounds = view.bounds;
    if (bounds.size.width < 1 || bounds.size.height < 1) return nil;
    NSBitmapImageRep *rep = [view bitmapImageRepForCachingDisplayInRect:bounds];
    if (rep == nil) return nil;
    [view cacheDisplayInRect:bounds toBitmapImageRep:rep];
    return rep;
}

int cb_engine_snapshot(const char *url, const char *panel, const char *download_url, const char *out_path, char *err, int errcap) {
    @autoreleasepool {
        if (out_path == NULL) {
            set_err(err, errcap, @"missing snapshot output path");
            return -1;
        }
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        g_allowed_cert_hosts = [NSMutableSet set];
        g_autotest = YES;
        CBAppDelegate *delegate = [[CBAppDelegate alloc] init];
        g_app = delegate;
        NSApp.delegate = delegate;
        installMenus(delegate, @"CBrowser");
        installKeyMonitor();
        NSString *startHTML = [NSString stringWithUTF8String:cb_start_page_html()] ?: @"";
        CBWindowController *controller = [delegate createControllerPrivate:NO startHTML:startHTML];
        NSString *target = (url != NULL && url[0] != '\0') ? [NSString stringWithUTF8String:url] : @"";
        [controller addTabWithURL:target activate:YES];
        NSString *which = panel != NULL ? [NSString stringWithUTF8String:panel] : @"main";
        __weak CBWindowController *ws = controller;
        NSString *outPath = [NSString stringWithUTF8String:out_path];

        __block void (^captureMain)(void) = nil;
        void (^afterLoad)(void) = ^{
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.6 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                if ([which isEqualToString:@"find"]) {
                    [controller showFind:nil];
                    controller.findField.stringValue = @"bookmark";
                    [controller findNext:nil];
                }
                if ([which isEqualToString:@"history"]) {
                    [delegate showHistory:nil];
                    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.4 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                        NSView *view = delegate.historyController.window.contentView;
                        cb_write_png(cb_capture_view_rep(view), outPath);
                        cb_at_stop_app();
                    });
                    return;
                }
                if ([which isEqualToString:@"settings"]) {
                    [delegate openSettings:nil];
                    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.4 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                        NSView *view = delegate.settingsController.window.contentView;
                        cb_write_png(cb_capture_view_rep(view), outPath);
                        cb_at_stop_app();
                    });
                    return;
                }
                if ([which isEqualToString:@"downloads"]) {
                    [controller toggleDownloads:nil];
                    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.4 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                        NSView *view = controller.downloadsPopover.contentViewController.view;
                        cb_write_png(cb_capture_view_rep(view), outPath);
                        cb_at_stop_app();
                    });
                    return;
                }
                if ([which isEqualToString:@"find"]) {
                    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.8 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                        captureMain();
                    });
                    return;
                }
                captureMain();
            });
        };

        captureMain = ^{
                CBTab *tab = [controller activeTab];
                WKWebView *web = tab.web;
                NSView *root = controller.window.contentView;
                [web takeSnapshotWithConfiguration:nil completionHandler:^(NSImage *image, NSError *error) {
                    (void)error;
                    dispatch_async(dispatch_get_main_queue(), ^{
                        NSRect bounds = root.bounds;
                        NSBitmapImageRep *rep = [root bitmapImageRepForCachingDisplayInRect:bounds];
                        if (rep != nil) [root cacheDisplayInRect:bounds toBitmapImageRep:rep];
                        NSBitmapImageRep *rep2 = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:(NSInteger)(bounds.size.width * 2.0) pixelsHigh:(NSInteger)(bounds.size.height * 2.0) bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSCalibratedRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
                        NSImage *composite = [[NSImage alloc] initWithSize:bounds.size];
                        [composite lockFocus];
                        [[NSColor whiteColor] setFill];
                        NSRectFill(NSMakeRect(0, 0, bounds.size.width, bounds.size.height));
                        if (rep != nil) {
                            [rep drawInRect:NSMakeRect(0, 0, bounds.size.width, bounds.size.height) fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0 respectFlipped:NO hints:nil];
                        }
                        if (image != nil && web.superview != nil) {
                            NSRect webFrame = [root convertRect:web.bounds fromView:web];
                            [image drawInRect:webFrame fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0 respectFlipped:NO hints:nil];
                        }
                        if (!controller.findBar.hidden) {
                            NSBitmapImageRep *fbRep = [controller.findBar bitmapImageRepForCachingDisplayInRect:controller.findBar.bounds];
                            if (fbRep != nil) {
                                [controller.findBar cacheDisplayInRect:controller.findBar.bounds toBitmapImageRep:fbRep];
                                NSRect fbFrame = [root convertRect:controller.findBar.bounds fromView:controller.findBar];
                                [fbRep drawInRect:fbFrame fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0 respectFlipped:NO hints:nil];
                            }
                        }
                        [composite unlockFocus];
                        NSData *tiff = composite.TIFFRepresentation;
                        NSBitmapImageRep *finalRep = tiff != nil ? [NSBitmapImageRep imageRepWithData:tiff] : rep2;
                        cb_write_png(finalRep, outPath);
                        cb_at_stop_app();
                    });
                }];
        };
        if ([which isEqualToString:@"find"]) {
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(4.0 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                cb_at_stop_app();
            });
        }

        if ([which isEqualToString:@"downloads"] && download_url != NULL && download_url[0] != '\0') {
            NSString *dl = [NSString stringWithUTF8String:download_url];
            NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:10.0];
            __block NSTimer *timer = nil;
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                [controller loadURLString:dl inTab:[controller activeTab]];
                timer = [NSTimer scheduledTimerWithTimeInterval:0.1 repeats:YES block:^(NSTimer *t) {
                    BOOL done = NO;
                    for (CBDownloadItem *item in ws.downloadItems) {
                        if ([item.state isEqualToString:@"completed"]) done = YES;
                    }
                    if (done || [deadline timeIntervalSinceNow] <= 0) {
                        [t invalidate];
                        afterLoad();
                    }
                }];
            });
        } else {
            __block NSTimer *timer = nil;
            NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:8.0];
            timer = [NSTimer scheduledTimerWithTimeInterval:0.1 repeats:YES block:^(NSTimer *t) {
                CBTab *tab = [ws activeTab];
                BOOL loaded = tab != nil && ([which isEqualToString:@"history"] || [which isEqualToString:@"settings"] || ([tab.pageURL length] > 0 && !tab.web.loading));
                if (loaded || [deadline timeIntervalSinceNow] <= 0) {
                    [t invalidate];
                    afterLoad();
                }
            }];
            (void)timer;
        }
        [NSApp run];
        BOOL wrote = [[NSFileManager defaultManager] fileExistsAtPath:outPath];
        return wrote ? 0 : -1;
    }
}

/* ---------------------------------------------------------- headless fetch */

@interface CBFetch : NSObject <WKNavigationDelegate>
@property (nonatomic, strong) WKWebView *web;
@property (nonatomic, assign) BOOL done;
@property (nonatomic, assign) BOOL failed;
@property (nonatomic, assign) NSInteger httpStatus;
@end

@implementation CBFetch
- (void)webView:(WKWebView *)webView didFinishNavigation:(WKNavigation *)navigation {
    (void)webView; (void)navigation;
    self.done = YES;
}
- (void)webView:(WKWebView *)webView decidePolicyForNavigationResponse:(WKNavigationResponse *)navigationResponse decisionHandler:(void (^)(WKNavigationResponsePolicy))decisionHandler {
    (void)webView;
    if ([navigationResponse.response isKindOfClass:[NSHTTPURLResponse class]]) {
        self.httpStatus = ((NSHTTPURLResponse *)navigationResponse.response).statusCode;
    }
    if (self.httpStatus >= 400) {
        decisionHandler(WKNavigationResponsePolicyCancel);
        self.done = YES;
        self.failed = YES;
        return;
    }
    decisionHandler(WKNavigationResponsePolicyAllow);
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
            if (fetcher.httpStatus >= 400) {
                NSString *reason = [NSHTTPURLResponse localizedStringForStatusCode:fetcher.httpStatus] ?: @"";
                set_err(err, errcap, [NSString stringWithFormat:@"HTTP %ld %@", (long)fetcher.httpStatus, reason]);
            } else {
                set_err(err, errcap, @"WebKit failed to load the page");
            }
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
