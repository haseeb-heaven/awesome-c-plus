/* macos-launcher - AppKit panel + Carbon global hotkey shim. */
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>

typedef struct {
    int score;
    const char *name;
    const char *path;
} LchHit;

extern int launcher_query_into(const char *q, int max, LchHit *out);
extern int launcher_app_count(void);

@interface LauncherPanel : NSWindow
@end
@implementation LauncherPanel
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

@interface LauncherController : NSObject <NSApplicationDelegate, NSTextFieldDelegate, NSTableViewDataSource, NSTableViewDelegate>
@property (strong) LauncherPanel *panel;
@property (strong) NSTextField *searchField;
@property (strong) NSTableView *table;
@property (strong) NSScrollView *scroll;
@property (strong) NSTextField *hintLabel;
@property (strong) NSMutableArray<NSString *> *resultNames;
@property (strong) NSMutableArray<NSString *> *resultPaths;
@property (strong) NSMutableArray<NSNumber *> *resultScores;
@property (copy) NSString *initialQuery;
@property EventHotKeyRef hotKey;
@end

static OSStatus launcher_hotkey_handler(EventHandlerCallRef next, EventRef event, void *userData);
static LauncherController *g_hotkey_controller = nil;

@implementation LauncherController

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    self.resultNames = [NSMutableArray array];
    self.resultPaths = [NSMutableArray array];
    self.resultScores = [NSMutableArray array];

    NSRect rect = NSMakeRect(0, 0, 660, 430);
    LauncherPanel *panel = [[LauncherPanel alloc] initWithContentRect:rect
                                                             styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskFullSizeContentView)
                                                               backing:NSBackingStoreBuffered
                                                                 defer:NO];
    panel.title = @"macos-launcher";
    panel.movableByWindowBackground = YES;
    panel.level = NSNormalWindowLevel;
    panel.backgroundColor = [NSColor colorWithCalibratedRed:0.10 green:0.10 blue:0.12 alpha:1.0];
    panel.hasShadow = YES;
    self.panel = panel;

    NSView *content = panel.contentView;
    content.wantsLayer = YES;

    NSTextField *field = [[NSTextField alloc] initWithFrame:NSMakeRect(18, rect.size.height - 62, rect.size.width - 36, 42)];
    field.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    field.placeholderString = @"Search apps…";
    field.font = [NSFont systemFontOfSize:24 weight:NSFontWeightMedium];
    field.textColor = [NSColor whiteColor];
    field.backgroundColor = [NSColor colorWithCalibratedWhite:1.0 alpha:0.09];
    field.drawsBackground = YES;
    field.bezeled = NO;
    field.focusRingType = NSFocusRingTypeNone;
    field.delegate = self;
    field.cell.scrollable = YES;
    field.cell.usesSingleLineMode = YES;
    [content addSubview:field];
    self.searchField = field;

    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(10, 44, rect.size.width - 20, rect.size.height - 118)];
    scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.drawsBackground = NO;
    scroll.borderType = NSNoBorder;
    NSTableView *table = [[NSTableView alloc] initWithFrame:scroll.bounds];
    NSTableColumn *col = [[NSTableColumn alloc] initWithIdentifier:@"app"];
    col.width = rect.size.width - 30;
    [table addTableColumn:col];
    table.headerView = nil;
    table.backgroundColor = [NSColor clearColor];
    table.rowHeight = 46;
    table.intercellSpacing = NSMakeSize(0, 2);
    table.selectionHighlightStyle = NSTableViewSelectionHighlightStyleRegular;
    table.dataSource = self;
    table.delegate = self;
    table.target = self;
    table.doubleAction = @selector(rowDoubleClicked:);
    scroll.documentView = table;
    [content addSubview:scroll];
    self.table = table;
    self.scroll = scroll;

    NSTextField *hint = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 14, rect.size.width, 18)];
    hint.autoresizingMask = NSViewWidthSizable | NSViewMaxYMargin;
    hint.bezeled = NO;
    hint.drawsBackground = NO;
    hint.editable = NO;
    hint.selectable = NO;
    hint.alignment = NSTextAlignmentCenter;
    hint.font = [NSFont systemFontOfSize:11 weight:NSFontWeightRegular];
    hint.textColor = [NSColor colorWithCalibratedWhite:1.0 alpha:0.45];
    hint.stringValue = @"↑↓ choose   ⏎ launch   esc close   —   toggle anywhere with ⌥Space";
    [content addSubview:hint];
    self.hintLabel = hint;

    [panel center];
    NSRect f = panel.frame;
    f.origin.y += 220;
    [panel setFrame:f display:NO];

    [self registerHotKey];

    NSString *q = self.initialQuery ?: @"";
    field.stringValue = q;
    [self runQuery:q];
    [self showPanel];
}

- (void)registerHotKey {
    EventTypeSpec spec = {kEventClassKeyboard, kEventHotKeyPressed};
    EventHandlerRef handler = NULL;
    InstallEventHandler(GetApplicationEventTarget(), launcher_hotkey_handler, 1, &spec, (__bridge void *)self, &handler);
    EventHotKeyID hk;
    hk.signature = 'LCHR';
    hk.id = 1;
    g_hotkey_controller = self;
    OSStatus st = RegisterEventHotKey(kVK_Space, optionKey, hk, GetApplicationEventTarget(), 0, &self->_hotKey);
    if (st != noErr) {
        fprintf(stderr, "launcher: RegisterEventHotKey failed: %d\n", (int)st);
    }
}

- (void)showPanel {
    [NSApp activateIgnoringOtherApps:YES];
    [self.panel makeKeyAndOrderFront:nil];
    [self.panel makeFirstResponder:self.searchField];
    [self.searchField selectText:nil];
}

- (void)hidePanel {
    [self.panel orderOut:nil];
}

- (void)togglePanel {
    if (self.panel.isVisible) {
        [self hidePanel];
    } else {
        self.searchField.stringValue = @"";
        [self runQuery:@""];
        [self showPanel];
    }
}

- (void)runQuery:(NSString *)q {
    LchHit hits[16];
    int n = launcher_query_into(q.UTF8String ?: "", 12, hits);
    [self.resultNames removeAllObjects];
    [self.resultPaths removeAllObjects];
    [self.resultScores removeAllObjects];
    for (int i = 0; i < n; i++) {
        [self.resultNames addObject:[NSString stringWithUTF8String:hits[i].name ?: ""]];
        [self.resultPaths addObject:[NSString stringWithUTF8String:hits[i].path ?: ""]];
        [self.resultScores addObject:@(hits[i].score)];
    }
    [self.table reloadData];
    if (n > 0) {
        [self.table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
        [self.table scrollRowToVisible:0];
    }
    int total = launcher_app_count();
    if (q.length == 0) {
        self.hintLabel.stringValue = [NSString stringWithFormat:@"%d apps indexed   —   ↑↓ choose   ⏎ launch   esc close   ⌥Space toggles", total];
    } else {
        self.hintLabel.stringValue = [NSString stringWithFormat:@"%d of %d apps   —   ↑↓ choose   ⏎ launch   esc close", n, total];
    }
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)textView doCommandBySelector:(SEL)sel {
    (void)control; (void)textView;
    if (sel == @selector(insertNewline:)) {
        [self launchSelected:nil];
        return YES;
    }
    if (sel == @selector(cancelOperation:)) {
        [self hidePanel];
        return YES;
    }
    if (sel == @selector(moveDown:)) {
        NSInteger row = self.table.selectedRow;
        if (row + 1 < (NSInteger)self.resultNames.count) {
            [self.table selectRowIndexes:[NSIndexSet indexSetWithIndex:row + 1] byExtendingSelection:NO];
            [self.table scrollRowToVisible:row + 1];
        }
        return YES;
    }
    if (sel == @selector(moveUp:)) {
        NSInteger row = self.table.selectedRow;
        if (row > 0) {
            [self.table selectRowIndexes:[NSIndexSet indexSetWithIndex:row - 1] byExtendingSelection:NO];
            [self.table scrollRowToVisible:row - 1];
        }
        return YES;
    }
    return NO;
}

- (void)controlTextDidChange:(NSNotification *)obj {
    (void)obj;
    [self runQuery:self.searchField.stringValue];
}

- (void)launchSelected:(id)sender {
    (void)sender;
    NSInteger row = self.table.selectedRow;
    if (row < 0 && self.resultPaths.count > 0) row = 0;
    if (row >= 0 && row < (NSInteger)self.resultPaths.count) {
        NSString *path = self.resultPaths[row];
        NSURL *url = [NSURL fileURLWithPath:path];
        [[NSWorkspace sharedWorkspace] openApplicationAtURL:url configuration:[NSWorkspaceOpenConfiguration configuration] completionHandler:nil];
    }
    [self hidePanel];
}

- (void)rowDoubleClicked:(id)sender {
    (void)sender;
    [self launchSelected:nil];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tableView {
    (void)tableView;
    return (NSInteger)self.resultNames.count;
}

- (NSView *)tableView:(NSTableView *)tableView viewForTableColumn:(NSTableColumn *)tableColumn row:(NSInteger)row {
    (void)tableView; (void)tableColumn;
    NSString *ident = @"row";
    NSTableCellView *cell = [tableView makeViewWithIdentifier:ident owner:self];
    if (cell == nil) {
        cell = [[NSTableCellView alloc] initWithFrame:NSMakeRect(0, 0, 600, 44)];
        cell.identifier = ident;
        NSTextField *name = [[NSTextField alloc] initWithFrame:NSMakeRect(14, 21, 560, 20)];
        name.tag = 1;
        name.bezeled = NO;
        name.drawsBackground = NO;
        name.editable = NO;
        name.selectable = NO;
        name.lineBreakMode = NSLineBreakByTruncatingTail;
        name.font = [NSFont systemFontOfSize:14 weight:NSFontWeightMedium];
        [cell addSubview:name];
        NSTextField *path = [[NSTextField alloc] initWithFrame:NSMakeRect(14, 4, 560, 16)];
        path.tag = 2;
        path.bezeled = NO;
        path.drawsBackground = NO;
        path.editable = NO;
        path.selectable = NO;
        path.lineBreakMode = NSLineBreakByTruncatingMiddle;
        path.font = [NSFont systemFontOfSize:11 weight:NSFontWeightRegular];
        path.textColor = [NSColor secondaryLabelColor];
        [cell addSubview:path];
        cell.textField = name;
    }
    NSTextField *nameField = (NSTextField *)[cell viewWithTag:1];
    NSTextField *pathField = (NSTextField *)[cell viewWithTag:2];
    nameField.stringValue = self.resultNames[row];
    pathField.stringValue = self.resultPaths[row];
    return cell;
}

- (void)tableViewSelectionDidChange:(NSNotification *)notification {
    (void)notification;
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return NO;
}

- (BOOL)applicationShouldHandleReopen:(NSApplication *)sender hasVisibleWindows:(BOOL)flag {
    (void)sender; (void)flag;
    [self showPanel];
    return YES;
}

@end

static OSStatus launcher_hotkey_handler(EventHandlerCallRef next, EventRef event, void *userData) {
    (void)next; (void)userData;
    EventHotKeyID hk;
    GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, NULL, sizeof(hk), NULL, &hk);
    if (g_hotkey_controller != nil) {
        [g_hotkey_controller togglePanel];
    }
    return noErr;
}

int launcher_run_gui(const char *initial_query) {
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSMenu *main = [[NSMenu alloc] init];
        NSMenuItem *appItem = [[NSMenuItem alloc] init];
        [main addItem:appItem];
        NSMenu *appMenu = [[NSMenu alloc] init];
        [appMenu addItemWithTitle:@"Quit launcher" action:@selector(terminate:) keyEquivalent:@"q"];
        appItem.submenu = appMenu;
        app.mainMenu = main;

        LauncherController *c = [[LauncherController alloc] init];
        if (initial_query != NULL) c.initialQuery = [NSString stringWithUTF8String:initial_query];
        app.delegate = c;

        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(300 * NSEC_PER_MSEC)), dispatch_get_main_queue(), ^{
            if (!c.panel.isVisible) [c showPanel];
        });
        [app run];
    }
    return 0;
}
