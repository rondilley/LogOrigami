/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The program: the menu bar, the files that the Finder opens, and the end. */
#import "mac.h"

/* ---- the menu ---- */
#define CMD NSEventModifierFlagCommand
#define SHIFT NSEventModifierFlagShift
#define ALT NSEventModifierFlagOption
static const struct { NSString *text, *key; NSEventModifierFlags with; } act[COMMANDS] = {
    [DO_OPEN] = { @"Open", @"\uF701", CMD }, [DO_BROWSE] = { @"Open folder...", @"o", CMD }, [DO_COMPRESS] = { @"Compress...", @"n", CMD }, [DO_EXTRACT] = { @"Extract...", @"e", CMD }, [DO_EXTRACT_HERE] = { @"Extract here", @"e", CMD | SHIFT },
    [DO_TEST] = { @"Test", @"t", CMD }, [DO_DELETE] = { @"Move to Trash", @"\b", CMD }, [DO_COPY_PATH] = { @"Copy path", @"c", CMD | ALT }, [DO_INFO] = { @"Info", @"i", CMD }, [DO_UP] = { @"Up", @"\uF700", CMD }, [DO_REFRESH] = { @"Refresh", @"r", CMD },
    [DO_SEARCH] = { @"Search...", @"f", CMD }, [DO_INDEX] = { @"Make index", @"i", CMD | SHIFT }, [DO_RECOVER] = { @"Recover a damaged file...", @"", 0 }, [DO_OPTIONS] = { @"Options...", @",", CMD }, [DO_ABOUT] = { @"About logami", @"", 0 },
    [DO_ADDRESS] = { @"Go to folder", @"l", CMD }, [DO_HIDDEN] = { @"Show hidden files", @".", CMD | SHIFT } };
NSMenuItem *command_item(int c) { NSMenuItem *i = [[NSMenuItem alloc] initWithTitle:act[c].text action:@selector(command:) keyEquivalent:act[c].key]; i.keyEquivalentModifierMask = act[c].with; i.tag = c; return i; }
static NSMenu *add_menu(NSString *title) { NSMenuItem *i = [NSMenuItem new]; i.submenu = [[NSMenu alloc] initWithTitle:title]; [NSApp.mainMenu addItem:i]; return i.submenu; }
static NSMenuItem *add(NSMenu *m, NSString *s, SEL f, NSString *key) { return [m addItemWithTitle:s action:f keyEquivalent:key]; }
static void add_commands(NSMenu *m, const int *c) { for (; *c != -2; c++) [m addItem:*c < 0 ? [NSMenuItem separatorItem] : command_item(*c)]; }   /* -1: a line. -2: the end */
static void make_menu(void) {
    NSApp.mainMenu = [NSMenu new];
    NSMenu *m = add_menu(@"logami");
    add_commands(m, (const int[]){ DO_ABOUT, -1, DO_OPTIONS, -1, -2 });
    NSMenuItem *i = add(m, @"Services", nil, @""); i.submenu = NSApp.servicesMenu = [NSMenu new]; [m addItem:[NSMenuItem separatorItem]];
    add(m, @"Hide logami", @selector(hide:), @"h"); add(m, @"Hide others", @selector(hideOtherApplications:), @"h").keyEquivalentModifierMask = CMD | ALT; add(m, @"Show all", @selector(unhideAllApplications:), @"");
    [m addItem:[NSMenuItem separatorItem]]; add(m, @"Quit logami", @selector(terminate:), @"q");
    m = add_menu(@"File");
    add_commands(m, (const int[]){ DO_OPEN, DO_BROWSE, -1, DO_COMPRESS, DO_EXTRACT, DO_EXTRACT_HERE, DO_TEST, -1, DO_DELETE, DO_COPY_PATH, DO_INFO, -1, -2 }); add(m, @"Close", @selector(performClose:), @"w");
    m = add_menu(@"Edit");
    add(m, @"Undo", @selector(undo:), @"z"); add(m, @"Redo", @selector(redo:), @"Z"); [m addItem:[NSMenuItem separatorItem]];
    add(m, @"Cut", @selector(cut:), @"x"); add(m, @"Copy", @selector(copy:), @"c"); add(m, @"Paste", @selector(paste:), @"v"); add(m, @"Select all", @selector(selectAll:), @"a");
    add_commands(add_menu(@"View"), (const int[]){ DO_UP, DO_REFRESH, DO_ADDRESS, -1, DO_HIDDEN, -2 });
    add_commands(add_menu(@"Tools"), (const int[]){ DO_SEARCH, DO_INDEX, DO_RECOVER, -2 });
    m = add_menu(@"Window"); add(m, @"Minimize", @selector(performMiniaturize:), @"m"); add(m, @"Zoom", @selector(performZoom:), @""); add(m, @"Bring all to front", @selector(arrangeInFront:), @""); NSApp.windowsMenu = m;
}

/* ---- the work of each window ---- */
static NSMapTable<id, void (^)(void)> *busy; static int quits;
void busy_begin(id who, void (^stop)(void)) { if (!busy) busy = [NSMapTable strongToStrongObjectsMapTable]; [busy setObject:stop forKey:who]; }
void busy_end(id who) { [busy removeObjectForKey:who]; if (quits && !busy.count) { quits = 0; [NSApp replyToApplicationShouldTerminate:YES]; } }

/* ---- the start ---- */
void open_paths(int what, Paths *l) {
    int lgm = l.count != 0;
    if (!l.count) what = -1;
    for (NSString *p in l) lgm &= is_lgm(p) && !is_folder(p);
    switch (what) {
    case 0: compress_dialog(nil, l); break;
    case 1: work_now(nil, l, OP_COMPRESS); break;
    case 2: extract_dialog(nil, l, 0); break;
    case 3: work_now(nil, l, OP_DECOMPRESS); break;
    case 4: extract_dialog(nil, l, 1); break;
    case 5: work_now(nil, l, OP_TEST); break;
    case 6: work_now(nil, l, OP_INDEX); break;
    case 7: search_window(l, 0); break;
    case 8: main_window(l[0]); break;
    default: if (lgm) search_window(l, l.count == 1); else main_window(l.count ? l[0] : NSHomeDirectory());
    }
}
static int visible(void) { for (NSWindow *w in NSApp.windows) if (w.visible || w.miniaturized) return 1; return 0; }

@interface App : NSObject <NSApplicationDelegate, Commands, NSUserInterfaceValidations> { @public int what, opened; Paths *given; } @end
@implementation App
- (void)applicationWillFinishLaunching:(NSNotification *)n { (void)n; make_menu(); }
- (void)application:(NSApplication *)a openURLs:(NSArray<NSURL *> *)urls {
    NSMutableArray *l = [NSMutableArray new]; int lgm = 1, folder = 0; (void)a;
    for (NSURL *u in urls) if (u.fileURL && u.path) { [l addObject:u.path]; folder |= is_folder(u.path); lgm &= is_lgm(u.path); }
    if (!l.count) return;
    opened = 1;
    if (lgm || (folder && l.count == 1)) open_paths(-1, l); else compress_dialog(nil, l);        /* files that the user drops on the icon */
}
- (void)applicationDidFinishLaunching:(NSNotification *)n {
    (void)n;
    if (!opened) open_paths(what, given);
    if (!visible()) [NSApp terminate:nil];                   /* for example: a message that there are no files */
    [NSApp activateIgnoringOtherApps:YES];
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)a hasVisibleWindows:(BOOL)some { (void)a; if (!some) open_paths(-1, @[]); return YES; }
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)a { (void)a; return YES; }
- (BOOL)applicationSupportsSecureRestorableState:(NSApplication *)a { (void)a; return YES; }
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)a {
    (void)a;
    if (!busy.count) return NSTerminateNow;
    NSAlert *q = [NSAlert new]; q.messageText = @"Stop the work?"; q.informativeText = @"logami does not keep results that are not complete. The source files stay."; [q addButtonWithTitle:@"Stop and quit"]; [q addButtonWithTitle:@"Continue"];
    if ([q runModal] != NSAlertFirstButtonReturn) return NSTerminateCancel;
    if (!busy.count) return NSTerminateNow;                  /* the work ended during the question */
    quits = 1;
    for (void (^stop)(void) in busy.objectEnumerator.allObjects) stop();
    return NSTerminateLater;
}
/* Without the main window in front, only these commands operate. */
- (void)command:(id)sender {
    switch ([sender tag]) {
    case DO_BROWSE: pick(nil, PICK_FOLDER, @"Open a folder", nil, 0, ^(Paths *l) { main_window(l[0]); }); break;
    case DO_SEARCH: search_window(@[], 0); break;
    case DO_OPTIONS: options_window(); break;
    case DO_ABOUT: about_window(); break;
    }
}
- (BOOL)validateUserInterfaceItem:(id<NSValidatedUserInterfaceItem>)i { const NSInteger c = i.tag; return i.action != @selector(command:) || c == DO_BROWSE || c == DO_SEARCH || c == DO_OPTIONS || c == DO_ABOUT; }
@end
void app_start(int what, Paths *l) {
    static App *d;
    [NSUserDefaults.standardUserDefaults registerDefaults:@{ @"NSTreatUnknownArgumentsAsOpen": @"NO" }];        /* main() reads the command line */
    [NSApplication sharedApplication]; NSApp.activationPolicy = NSApplicationActivationPolicyRegular;
    d = [App new]; d->what = what; d->given = l; NSApp.delegate = d;
    settings_load();
    [NSApp run];
}
