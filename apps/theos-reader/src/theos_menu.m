/*
 * theos_menu.m — native macOS menu bar for theos-reader.
 *
 * Menu items dispatch the same command IDs the C+ UI handles for keyboard
 * shortcuts (defined in theos_core.cp). Standard AppKit selectors handle
 * About / Hide / Quit / Close / Full Screen.
 */
#import <Cocoa/Cocoa.h>
#include "theos_menu.h"

extern void theos_menu_dispatch(int cmd);

enum {
    CMD_OPEN_LIBRARY = 1,
    CMD_FIND = 2,
    CMD_FIND_NEXT = 3,
    CMD_FIND_PREV = 4,
    CMD_TOGGLE_PAGED = 5,
    CMD_TOC = 6,
    CMD_ZOOM_IN = 7,
    CMD_ZOOM_OUT = 8,
    CMD_ZOOM_RESET = 9,
    CMD_THEME = 10,
    CMD_FULLSCREEN = 11,
    CMD_BOOKMARK = 12,
    CMD_HIGHLIGHT = 13,
    CMD_BM_NEXT = 14,
    CMD_BM_PREV = 15,
    CMD_MARKS = 16,
    CMD_HELP = 17
};

@interface TheosMenuTarget : NSObject
- (void)onMenuAction:(NSMenuItem *)sender;
@end

@implementation TheosMenuTarget
- (void)onMenuAction:(NSMenuItem *)sender {
    theos_menu_dispatch((int)sender.tag);
}
@end

static TheosMenuTarget *g_menu_target = nil;

static NSMenuItem *add_item(NSMenu *menu, NSString *title, id target, SEL action, NSString *key, NSEventModifierFlags mods, NSInteger tag) {
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key ? key : @""];
    if (target != nil) item.target = target;
    if (key != nil && key.length > 0) item.keyEquivalentModifierMask = mods;
    item.tag = tag;
    [menu addItem:item];
    return item;
}

static NSMenuItem *add_cmd(NSMenu *menu, NSString *title, NSString *key, NSEventModifierFlags mods, NSInteger tag) {
    return add_item(menu, title, g_menu_target, @selector(onMenuAction:), key, mods, tag);
}

void theos_install_menu(void) {
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        NSMenu *main = [[NSMenu alloc] initWithTitle:@"Main"];
        g_menu_target = [[TheosMenuTarget alloc] init];

        /* Application menu */
        NSMenuItem *app_item = add_item(main, @"theos-reader", nil, nil, nil, 0, 0);
        NSMenu *app_menu = [[NSMenu alloc] initWithTitle:@"theos-reader"];
        [add_item(app_menu, @"About theos-reader", nil, @selector(orderFrontStandardAboutPanel:), nil, 0, 0) setTarget:app];
        [app_menu addItem:[NSMenuItem separatorItem]];
        [add_item(app_menu, @"Hide theos-reader", nil, @selector(hide:), @"h", NSEventModifierFlagCommand, 0) setTarget:app];
        NSMenuItem *hide_others = add_item(app_menu, @"Hide Others", nil, @selector(hideOtherApplications:), @"h", NSEventModifierFlagCommand | NSEventModifierFlagOption, 0);
        [hide_others setTarget:app];
        NSMenuItem *show_all = add_item(app_menu, @"Show All", nil, @selector(unhideAllApplications:), nil, 0, 0);
        [show_all setTarget:app];
        [app_menu addItem:[NSMenuItem separatorItem]];
        [add_item(app_menu, @"Quit theos-reader", nil, @selector(terminate:), @"q", NSEventModifierFlagCommand, 0) setTarget:app];
        [app_item setSubmenu:app_menu];

        /* File */
        NSMenuItem *file_item = add_item(main, @"File", nil, nil, nil, 0, 0);
        NSMenu *file_menu = [[NSMenu alloc] initWithTitle:@"File"];
        add_cmd(file_menu, @"Open Library…", @"o", NSEventModifierFlagCommand, CMD_OPEN_LIBRARY);
        [file_menu addItem:[NSMenuItem separatorItem]];
        NSMenuItem *close_item = add_item(file_menu, @"Close Window", nil, @selector(performClose:), @"w", NSEventModifierFlagCommand, 0);
        [close_item setTarget:nil];
        [file_item setSubmenu:file_menu];

        /* Edit */
        NSMenuItem *edit_item = add_item(main, @"Edit", nil, nil, nil, 0, 0);
        NSMenu *edit_menu = [[NSMenu alloc] initWithTitle:@"Edit"];
        add_cmd(edit_menu, @"Find…", @"f", NSEventModifierFlagCommand, CMD_FIND);
        add_cmd(edit_menu, @"Find Next", @"g", NSEventModifierFlagCommand, CMD_FIND_NEXT);
        add_cmd(edit_menu, @"Find Previous", @"g", NSEventModifierFlagCommand | NSEventModifierFlagShift, CMD_FIND_PREV);
        [edit_item setSubmenu:edit_menu];

        /* View */
        NSMenuItem *view_item = add_item(main, @"View", nil, nil, nil, 0, 0);
        NSMenu *view_menu = [[NSMenu alloc] initWithTitle:@"View"];
        add_cmd(view_menu, @"Contents", @"t", NSEventModifierFlagCommand, CMD_TOC);
        add_cmd(view_menu, @"Paged Reading Mode", @"p", NSEventModifierFlagCommand, CMD_TOGGLE_PAGED);
        [view_menu addItem:[NSMenuItem separatorItem]];
        add_cmd(view_menu, @"Bigger Text", @"+", NSEventModifierFlagCommand, CMD_ZOOM_IN);
        add_cmd(view_menu, @"Smaller Text", @"-", NSEventModifierFlagCommand, CMD_ZOOM_OUT);
        add_cmd(view_menu, @"Actual Text Size", @"0", NSEventModifierFlagCommand, CMD_ZOOM_RESET);
        [view_menu addItem:[NSMenuItem separatorItem]];
        add_cmd(view_menu, @"Theme", @"t", NSEventModifierFlagCommand | NSEventModifierFlagShift, CMD_THEME);
        [view_menu addItem:[NSMenuItem separatorItem]];
        NSMenuItem *fs = add_item(view_menu, @"Enter Full Screen", nil, @selector(toggleFullScreen:), @"f", NSEventModifierFlagCommand | NSEventModifierFlagControl, 0);
        [fs setTarget:nil];
        [view_item setSubmenu:view_menu];

        /* Bookmarks */
        NSMenuItem *marks_item = add_item(main, @"Bookmarks", nil, nil, nil, 0, 0);
        NSMenu *marks_menu = [[NSMenu alloc] initWithTitle:@"Bookmarks"];
        add_cmd(marks_menu, @"Toggle Bookmark", @"b", NSEventModifierFlagCommand, CMD_BOOKMARK);
        add_cmd(marks_menu, @"Toggle Highlight", @"h", NSEventModifierFlagCommand, CMD_HIGHLIGHT);
        [marks_menu addItem:[NSMenuItem separatorItem]];
        add_cmd(marks_menu, @"Next Bookmark", @"]", NSEventModifierFlagCommand, CMD_BM_NEXT);
        add_cmd(marks_menu, @"Previous Bookmark", @"[", NSEventModifierFlagCommand, CMD_BM_PREV);
        [marks_menu addItem:[NSMenuItem separatorItem]];
        add_cmd(marks_menu, @"Bookmarks & Highlights", @"b", NSEventModifierFlagCommand | NSEventModifierFlagShift, CMD_MARKS);
        [marks_item setSubmenu:marks_menu];

        /* Help */
        NSMenuItem *help_item = add_item(main, @"Help", nil, nil, nil, 0, 0);
        NSMenu *help_menu = [[NSMenu alloc] initWithTitle:@"Help"];
        add_cmd(help_menu, @"Keyboard Shortcuts", @"/", NSEventModifierFlagCommand, CMD_HELP);
        [help_item setSubmenu:help_menu];

        [app setMainMenu:main];
    }
}
