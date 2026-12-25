/* smoo - AppKit window + text view shim.
 * Compiled with clang; linked by c+ through the build script.
 */
#import <Cocoa/Cocoa.h>
#include <stdio.h>

extern void smoo_stats_bytes(const char *text, size_t len, int *lines, int *words, int *chars);

@interface SmooController : NSObject <NSTextViewDelegate, NSApplicationDelegate>
@property (strong) NSWindow *window;
@property (strong) NSScrollView *scrollView;
@property (strong) NSTextView *textView;
@property (strong) NSTextField *status;
@property (copy) NSString *filePath;
@property (copy) NSString *initialPath;
@end

@implementation SmooController

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    [self buildMenu];
    NSRect frame = NSMakeRect(0, 0, 900, 620);
    self.window = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                         NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    self.window.title = @"smoo";
    [self.window center];
    self.window.minSize = NSMakeSize(520, 320);

    NSView *content = self.window.contentView;
    CGFloat statusH = 26;

    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, statusH, frame.size.width, frame.size.height - statusH)];
    scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    scroll.hasVerticalScroller = YES;
    scroll.hasHorizontalScroller = NO;
    scroll.autohidesScrollers = YES;
    scroll.borderType = NSNoBorder;

    NSTextView *tv = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height - statusH)];
    tv.autoresizingMask = NSViewWidthSizable;
    tv.minSize = NSMakeSize(0, frame.size.height - statusH);
    tv.maxSize = NSMakeSize(CGFLOAT_MAX, CGFLOAT_MAX);
    tv.verticallyResizable = YES;
    tv.horizontallyResizable = NO;
    tv.textContainer.widthTracksTextView = YES;
    tv.textContainer.containerSize = NSMakeSize(frame.size.width, CGFLOAT_MAX);
    tv.allowsUndo = YES;
    tv.richText = NO;
    tv.font = [NSFont monospacedSystemFontOfSize:13 weight:NSFontWeightRegular];
    tv.textColor = [NSColor colorWithCalibratedRed:0.10 green:0.10 blue:0.12 alpha:1.0];
    tv.backgroundColor = [NSColor colorWithCalibratedRed:0.995 green:0.992 blue:0.975 alpha:1.0];
    tv.insertionPointColor = [NSColor colorWithCalibratedRed:0.80 green:0.16 blue:0.10 alpha:1.0];
    tv.textContainerInset = NSMakeSize(14, 14);
    tv.delegate = self;
    tv.automaticQuoteSubstitutionEnabled = NO;
    tv.automaticDashSubstitutionEnabled = NO;
    tv.automaticTextReplacementEnabled = NO;
    tv.automaticSpellingCorrectionEnabled = NO;
    scroll.documentView = tv;
    [content addSubview:scroll];
    self.scrollView = scroll;
    self.textView = tv;

    NSTextField *status = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, statusH)];
    status.autoresizingMask = NSViewWidthSizable | NSViewMaxYMargin;
    status.bezeled = NO;
    status.drawsBackground = YES;
    status.backgroundColor = [NSColor colorWithCalibratedRed:0.93 green:0.92 blue:0.89 alpha:1.0];
    status.editable = NO;
    status.selectable = NO;
    status.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    status.textColor = [NSColor colorWithCalibratedRed:0.25 green:0.25 blue:0.28 alpha:1.0];
    status.stringValue = @"Ln 1, Col 1";
    [content addSubview:status];
    self.status = status;

    if (self.initialPath.length > 0) {
        [self loadPath:self.initialPath];
    } else {
        [self updateStatus];
    }
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [self.window makeFirstResponder:self.textView];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return YES;
}

- (void)buildMenu {
    NSMenu *main = [[NSMenu alloc] init];
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    [main addItem:appItem];
    NSMenu *appMenu = [[NSMenu alloc] init];
    [appMenu addItemWithTitle:@"About smoo" action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"Quit smoo" action:@selector(terminate:) keyEquivalent:@"q"];
    appItem.submenu = appMenu;

    NSMenuItem *fileItem = [[NSMenuItem alloc] init];
    [main addItem:fileItem];
    NSMenu *fileMenu = [[NSMenu alloc] initWithTitle:@"File"];
    [fileMenu addItemWithTitle:@"Open…" action:@selector(openDoc:) keyEquivalent:@"o"];
    [fileMenu addItemWithTitle:@"Save" action:@selector(saveDoc:) keyEquivalent:@"s"];
    NSMenuItem *saveAs = [fileMenu addItemWithTitle:@"Save As…" action:@selector(saveDocAs:) keyEquivalent:@"S"];
    saveAs.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    [fileMenu addItem:[NSMenuItem separatorItem]];
    [fileMenu addItemWithTitle:@"Close Window" action:@selector(performClose:) keyEquivalent:@"w"];
    fileItem.submenu = fileMenu;

    NSMenuItem *editItem = [[NSMenuItem alloc] init];
    [main addItem:editItem];
    NSMenu *editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [editMenu addItemWithTitle:@"Undo" action:@selector(undoAction:) keyEquivalent:@"z"];
    NSMenuItem *redo = [editMenu addItemWithTitle:@"Redo" action:@selector(redoAction:) keyEquivalent:@"Z"];
    redo.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    [editMenu addItem:[NSMenuItem separatorItem]];
    [editMenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [editMenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [editMenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [editMenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    editItem.submenu = editMenu;

    NSApp.mainMenu = main;
}

- (void)loadPath:(NSString *)path {
    NSError *err = nil;
    NSString *s = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:&err];
    if (s == nil) {
        s = [NSString stringWithContentsOfFile:path encoding:NSISOLatin1StringEncoding error:&err];
    }
    if (s == nil) {
        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = @"Could not open file";
        alert.informativeText = err.localizedDescription ?: path;
        [alert runModal];
        return;
    }
    self.filePath = path;
    self.textView.string = s;
    [self.textView.undoManager removeAllActions];
    self.window.title = [NSString stringWithFormat:@"smoo — %@", path.lastPathComponent];
    [self.textView scrollRangeToVisible:NSMakeRange(0, 0)];
    [self updateStatus];
}

- (void)openDoc:(id)sender {
    (void)sender;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = NO;
    if ([panel runModal] == NSModalResponseOK && panel.URL != nil) {
        [self loadPath:panel.URL.path];
    }
}

- (BOOL)writeToPath:(NSString *)path {
    NSError *err = nil;
    BOOL ok = [self.textView.string writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:&err];
    if (!ok) {
        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = @"Could not save file";
        alert.informativeText = err.localizedDescription ?: path;
        [alert runModal];
        return NO;
    }
    self.filePath = path;
    self.window.title = [NSString stringWithFormat:@"smoo — %@", path.lastPathComponent];
    return YES;
}

- (void)saveDoc:(id)sender {
    (void)sender;
    if (self.filePath.length > 0) {
        [self writeToPath:self.filePath];
    } else {
        [self saveDocAs:sender];
    }
    [self updateStatus];
}

- (void)saveDocAs:(id)sender {
    (void)sender;
    NSSavePanel *panel = [NSSavePanel savePanel];
    if (self.filePath.length > 0) panel.nameFieldStringValue = self.filePath.lastPathComponent;
    if ([panel runModal] == NSModalResponseOK && panel.URL != nil) {
        [self writeToPath:panel.URL.path];
    }
}

- (void)undoAction:(id)sender {
    (void)sender;
    [self.textView.undoManager undo];
    [self updateStatus];
}

- (void)redoAction:(id)sender {
    (void)sender;
    [self.textView.undoManager redo];
    [self updateStatus];
}

- (void)updateStatus {
    NSString *s = self.textView.string ?: @"";
    NSData *data = [s dataUsingEncoding:NSUTF8StringEncoding];
    int lines = 0, words = 0, chars = 0;
    smoo_stats_bytes((const char *)data.bytes, data.length, &lines, &words, &chars);
    NSRange sel = self.textView.selectedRange;
    NSUInteger loc = sel.location;
    if (loc > s.length) loc = s.length;
    int ln = 1, col = 1;
    for (NSUInteger i = 0; i < loc; i++) {
        if ([s characterAtIndex:i] == '\n') { ln++; col = 1; } else { col++; }
    }
    NSString *name = self.filePath.length > 0 ? self.filePath.lastPathComponent : @"untitled";
    self.status.stringValue = [NSString stringWithFormat:@"  %@   Ln %d, Col %d   %d lines   %d words   %d chars   UTF-8",
                               name, ln, col, lines, words, chars];
}

- (void)textViewDidChangeText:(NSNotification *)notification {
    (void)notification;
    [self updateStatus];
}

- (void)textViewDidChangeSelection:(NSNotification *)notification {
    (void)notification;
    [self updateStatus];
}

@end

void smoo_run_gui(const char *path) {
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        SmooController *controller = [[SmooController alloc] init];
        if (path != NULL) controller.initialPath = [NSString stringWithUTF8String:path];
        app.delegate = controller;
        [app run];
    }
}
