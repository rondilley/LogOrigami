/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Messages, settings, paths, and the parts of the windows. */
#import "mac.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

JobOpt settings;

/* ---- text ---- */
size_t utf8_size(const char *s, size_t n) {
    const unsigned char *p = (const unsigned char *)s; const size_t k = p[0] < 0x80 ? 1 : p[0] >= 0xC2 && p[0] < 0xE0 ? 2 : (p[0] & 0xF0) == 0xE0 ? 3 : p[0] >= 0xF0 && p[0] < 0xF5 ? 4 : 0;
    if (!k || k > n) return 0;
    for (size_t i = 1; i < k; i++) if ((p[i] & 0xC0) != 0x80) return 0;
    if ((p[0] == 0xE0 && p[1] < 0xA0) || (p[0] == 0xED && p[1] > 0x9F) || (p[0] == 0xF0 && p[1] < 0x90) || (p[0] == 0xF4 && p[1] > 0x8F)) return 0;
    return k;
}
NSString *text_of(const char *p, size_t n) {
    NSString *s = memchr(p, 0, n) ? nil : [[NSString alloc] initWithBytes:p length:n encoding:NSUTF8StringEncoding];
    if (s) return s;
    NSMutableData *d = [NSMutableData dataWithCapacity:n + 16];
    for (size_t i = 0, k; i < n; i += k ? k : 1) {
        k = utf8_size(p + i, n - i);
        if (!k) [d appendBytes:"\357\277\275" length:3]; else [d appendBytes:p[i] ? p + i : " " length:k];
    }
    s = [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding];
    return s ? s : @"";
}
NSString *number_text(uint64_t n) { char b[32]; job_number(b, n); return @(b); }
NSString *bytes_text(uint64_t n) { char b[32]; job_bytes(b, n); return @(b); }
NSString *time_text(double s) { char b[32]; job_time(b, s); return @(b); }

/* ---- messages ---- */
static NSAlert *alert_new(NSString *title, NSString *text, NSString *button) { NSAlert *a = [NSAlert new]; a.messageText = title; a.informativeText = text; [a addButtonWithTitle:button]; return a; }
void say(NSWindow *w, NSString *title, NSString *text) {
    NSAlert *a = alert_new(title, text, @"OK");
    if (w.visible) [a beginSheetModalForWindow:w completionHandler:nil]; else [a runModal];
}
void ask(NSWindow *w, NSString *title, NSString *text, NSString *yes, void (^f)(void)) {
    NSAlert *a = alert_new(title, text, yes);
    [a addButtonWithTitle:@"Cancel"];
    [a beginSheetModalForWindow:w completionHandler:^(NSModalResponse r) { if (r == NSAlertFirstButtonReturn) f(); }];
}

/* ---- settings: ~/Library/Application Support/logami/gui.conf, or the file in LOGAMI_GUI_CONF for tests ---- */
static NSString *settings_path(int make) {
    const char *own = getenv("LOGAMI_GUI_CONF");
    if (own && *own) return text_z(own);
    NSString *d = [NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject stringByAppendingPathComponent:@"logami"]; NSError *e;
    if (make && ![NSFileManager.defaultManager createDirectoryAtPath:d withIntermediateDirectories:YES attributes:nil error:&e]) NSLog(@"cannot make the folder %@: %@", d, e.localizedDescription);
    return [d stringByAppendingPathComponent:@"gui.conf"];
}
void settings_load(void) { job_defaults(&settings); job_load(&settings, settings_path(0).UTF8String); }
void settings_save(void) { NSString *p = settings_path(1); if (!job_save(&settings, p.UTF8String)) NSLog(@"cannot write the settings to %@: %s", p, strerror(errno)); }

/* ---- paths ---- */
NSString *full_path(NSString *s, NSString *base) {
    if ([s isEqual:@"~"] || [s hasPrefix:@"~/"]) s = [NSHomeDirectory() stringByAppendingString:[s substringFromIndex:1]];
    if (![s hasPrefix:@"/"]) s = text_f(@"%@/%@", base, s);
    NSMutableArray *l = [NSMutableArray new];
    for (NSString *p in [s componentsSeparatedByString:@"/"]) { if ([p isEqual:@".."]) [l removeLastObject]; else if (p.length && ![p isEqual:@"."]) [l addObject:p]; }
    return [@"/" stringByAppendingString:[l componentsJoinedByString:@"/"]];
}
int is_folder(NSString *path) { struct stat s; return !stat(path.UTF8String, &s) && S_ISDIR(s.st_mode); }
int is_file(NSString *path) { struct stat s; return !stat(path.UTF8String, &s) && S_ISREG(s.st_mode); }
int file_exists(NSString *path) { struct stat s; return !lstat(path.UTF8String, &s); }
uint64_t file_size(NSString *path) { struct stat s; return !stat(path.UTF8String, &s) && S_ISREG(s.st_mode) ? (uint64_t)s.st_size : 0; }
int same_file(NSString *a, NSString *b) { struct stat x, y; return !stat(a.UTF8String, &x) && !stat(b.UTF8String, &y) && x.st_dev == y.st_dev && x.st_ino == y.st_ino; }
int is_lgm(NSString *path) { return job_is_lgm(path.lastPathComponent.UTF8String); }
Paths *names_in(NSString *folder) {
    NSMutableArray *l = [NSMutableArray new]; DIR *d = opendir(folder.UTF8String); const struct dirent *e; int bad;
    if (!d) return nil;
    while (errno = 0, (e = readdir(d))) { NSString *s = @(e->d_name); if (s && strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) [l addObject:s]; }
    bad = errno; closedir(d); errno = bad;
    return bad ? nil : l;
}
int put_file(NSString *t, NSString *d, int replace) {
    const char *tmp = t.UTF8String, *dst = d.UTF8String;
    if (replace) return rename(tmp, dst) ? errno : 0;
    /* rename() writes over a file that a different program made a moment ago. link() does not. */
    if (!link(tmp, dst)) return unlink(tmp) ? errno : 0;
    if (errno == EEXIST || file_exists(d)) return EEXIST;
    return rename(tmp, dst) ? errno : 0;                     /* a file system without links */
}

/* ---- system dialogs ---- */
void pick(NSWindow *w, int how, NSString *title, NSString *start, int lgm, void (^f)(Paths *)) {
    NSSavePanel *p; NSOpenPanel *o = nil;
    if (how == PICK_SAVE) p = [NSSavePanel savePanel];
    else { p = o = [NSOpenPanel openPanel]; o.canChooseFiles = how == PICK_FILES; o.canChooseDirectories = how == PICK_FOLDER; o.allowsMultipleSelection = how == PICK_FILES; }
    p.message = title; p.canCreateDirectories = YES;
    if (lgm) p.allowedContentTypes = @[[UTType typeWithFilenameExtension:@"lgm"]];
    if (start.length) {
        const int folder = is_folder(start);
        p.directoryURL = [NSURL fileURLWithPath:folder ? start : start.stringByDeletingLastPathComponent isDirectory:YES];
        if (how == PICK_SAVE && !folder) p.nameFieldStringValue = start.lastPathComponent;
    }
    void (^end)(NSModalResponse) = ^(NSModalResponse r) {
        NSMutableArray *l = [NSMutableArray new];
        if (r != NSModalResponseOK) return;
        for (NSURL *u in o ? o.URLs : @[p.URL]) if (u.path) [l addObject:u.path];
        if (l.count) f(l);
    };
    if (w.visible) [p beginSheetModalForWindow:w completionHandler:end]; else [p beginWithCompletionHandler:end];
}
Paths *dropped_files(id<NSDraggingInfo> d) {
    NSMutableArray *l = [NSMutableArray new];
    for (NSURL *u in [d.draggingPasteboard readObjectsForClasses:@[NSURL.class] options:@{ NSPasteboardURLReadingFileURLsOnlyKey: @YES }]) { NSString *s = u.filePathURL.path; if (s) [l addObject:s]; }
    return l;
}

/* ---- windows. The list "alive" keeps the object of each open window. ---- */
static NSMutableArray *alive;
static void let_go(id o) { dispatch_async(dispatch_get_main_queue(), ^{ [alive removeObjectIdenticalTo:o]; }); }   /* later: a function of o is possibly in work */
NSWindow *window_new(NSString *title, NSView *page, int resize) {
    NSWindow *w = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 400, 200) styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | (resize ? NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable : 0) backing:NSBackingStoreBuffered defer:YES];
    w.releasedWhenClosed = NO; w.title = title; w.tabbingMode = NSWindowTabbingModeDisallowed; w.contentView = page;
    [w setContentSize:page.fittingSize];
    return w;
}
void present(NSWindow *w, NSWindow *owner, id keep) {
    if (!alive) alive = [NSMutableArray new];
    [alive addObject:keep];
    if (owner.visible) { [owner beginSheet:w completionHandler:^(NSModalResponse r) { (void)r; let_go(keep); }]; return; }
    __block id seen = [NSNotificationCenter.defaultCenter addObserverForName:NSWindowWillCloseNotification object:w queue:nil usingBlock:^(NSNotification *n) {
        (void)n;
        if (seen) { [NSNotificationCenter.defaultCenter removeObserver:seen]; seen = nil; let_go(keep); }
    }];
    static NSPoint at;
    [w center]; at = [w cascadeTopLeftFromPoint:at];
    [w makeKeyAndOrderFront:nil];
}
void dismiss(NSWindow *w) { NSWindow *up = w.sheetParent; if (up) { [up endSheet:w]; [w orderOut:nil]; } else [w close]; }

/* ---- parts of the windows ---- */
NSTextField *label_new(NSString *s) { return [NSTextField labelWithString:s]; }
NSTextField *path_label(NSString *s) {
    NSTextField *l = label_new(s);
    l.lineBreakMode = NSLineBreakByTruncatingMiddle; [l setContentCompressionResistancePriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal]; [l setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    return l;
}
NSButton *button_new(NSString *s, id target, SEL f) { return [NSButton buttonWithTitle:s target:target action:f]; }
NSButton *check_new(NSString *s, int on) { NSButton *b = [NSButton checkboxWithTitle:s target:nil action:nil]; b.state = on ? NSControlStateValueOn : NSControlStateValueOff; return b; }
NSPopUpButton *popup_new(NSArray<NSString *> *l, NSInteger at) { NSPopUpButton *b = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO]; [b addItemsWithTitles:l]; [b selectItemAtIndex:at]; return b; }
NSView *space_new(void) { NSView *v = [NSView new]; [v setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal]; return v; }
NSStackView *row_new(NSArray<NSView *> *l) { NSStackView *s = [NSStackView stackViewWithViews:l]; s.distribution = NSStackViewDistributionFill; [s setHuggingPriority:NSLayoutPriorityDefaultHigh forOrientation:NSLayoutConstraintOrientationVertical]; return s; }
NSStackView *page_new(NSArray<NSView *> *l) {
    NSStackView *s = [NSStackView stackViewWithViews:l];
    s.orientation = NSUserInterfaceLayoutOrientationVertical; s.alignment = NSLayoutAttributeLeading; s.distribution = NSStackViewDistributionFill; s.edgeInsets = NSEdgeInsetsMake(16, 16, 16, 16); s.spacing = 10;
    for (NSView *v in l) [v.widthAnchor constraintEqualToAnchor:s.widthAnchor constant:-32].active = YES;
    return s;
}
NSGridView *fields_new(NSArray<NSArray<NSView *> *> *l) {
    NSGridView *g = [NSGridView gridViewWithViews:l];
    [g columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing; g.rowAlignment = NSGridRowAlignmentFirstBaseline; g.columnSpacing = 8; g.rowSpacing = 8;
    for (NSArray<NSView *> *r in l) if ([r[0] isKindOfClass:NSTextField.class]) r[1].accessibilityLabel = ((NSTextField *)r[0]).stringValue;
    return g;
}
NSScrollView *scrolled(NSView *v, double h) {
    NSScrollView *s = [NSScrollView new];
    s.documentView = v; s.hasVerticalScroller = YES; s.autohidesScrollers = YES; s.borderType = NSBezelBorder;
    [s.heightAnchor constraintGreaterThanOrEqualToConstant:h].active = YES;
    return s;
}
NSTextView *text_new(int edit) {
    NSTextView *t = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 100, 50)];
    t.autoresizingMask = NSViewWidthSizable; t.verticallyResizable = YES; t.maxSize = NSMakeSize(1e7, 1e7); t.textContainer.widthTracksTextView = YES;
    t.richText = NO; t.editable = edit; t.allowsUndo = edit; t.font = [NSFont monospacedSystemFontOfSize:NSFont.smallSystemFontSize weight:NSFontWeightRegular];
    /* a search term must stay as the user writes it */
    t.automaticQuoteSubstitutionEnabled = t.automaticDashSubstitutionEnabled = t.automaticTextReplacementEnabled = t.automaticSpellingCorrectionEnabled = t.continuousSpellCheckingEnabled = NO;
    return t;
}

/* ---- tables ---- */
NSTableView *table_new(NSTableView *t, const Column *c, int n, id owner) {
    for (int i = 0; i < n; i++) {
        NSTableColumn *k = [[NSTableColumn alloc] initWithIdentifier:@(i).stringValue];
        k.title = @(c[i].title); k.width = i ? c[i].width : 200; k.minWidth = i ? 40 : 120;
        if (c[i].right) k.headerCell.alignment = NSTextAlignmentRight;
        [t addTableColumn:k];
    }
    t.columnAutoresizingStyle = NSTableViewFirstColumnOnlyAutoresizingStyle; t.usesAlternatingRowBackgroundColors = YES; t.style = NSTableViewStyleFullWidth; t.rowHeight = 20;
    t.dataSource = owner; t.delegate = owner;
    return t;
}
NSView *cell_new(NSTableView *t, NSTableColumn *c, NSString *s, NSImage *icon) {
    NSTableCellView *v = [t makeViewWithIdentifier:c.identifier owner:nil];
    if (!v) {
        NSTextField *l = path_label(@""); NSImageView *m = icon ? [NSImageView new] : nil; v = [NSTableCellView new];
        v.identifier = c.identifier; l.alignment = c.headerCell.alignment; l.translatesAutoresizingMaskIntoConstraints = NO; [v addSubview:l]; v.textField = l;
        if (c.headerCell.alignment == NSTextAlignmentRight) l.font = [NSFont monospacedDigitSystemFontOfSize:NSFont.systemFontSize weight:NSFontWeightRegular];
        if (m) { m.translatesAutoresizingMaskIntoConstraints = NO; [v addSubview:m]; v.imageView = m; [NSLayoutConstraint activateConstraints:@[[m.leadingAnchor constraintEqualToAnchor:v.leadingAnchor constant:2], [m.centerYAnchor constraintEqualToAnchor:v.centerYAnchor], [m.widthAnchor constraintEqualToConstant:16], [m.heightAnchor constraintEqualToConstant:16]]]; }
        [NSLayoutConstraint activateConstraints:@[[l.leadingAnchor constraintEqualToAnchor:m ? m.trailingAnchor : v.leadingAnchor constant:m ? 5 : 2], [l.trailingAnchor constraintEqualToAnchor:v.trailingAnchor constant:-2], [l.centerYAnchor constraintEqualToAnchor:v.centerYAnchor]]];
    }
    v.textField.stringValue = s ? s : @""; v.imageView.image = icon;
    return v;
}

/* ---- the fields of more than one window ---- */
NSPopUpButton *level_new(int level) { return popup_new(@[@"1 - fastest", @"2", @"3 - default", @"4", @"5", @"6", @"7", @"8", @"9 - smallest file"], level - 1); }
NSPopUpButton *threads_new(int threads) {
    NSMutableArray *l = [NSMutableArray arrayWithObjects:@"Automatic", @"All CPUs", nil]; const int cpus = (int)MIN(NSProcessInfo.processInfo.activeProcessorCount, 256u);
    for (int i = 1; i <= MAX(threads, cpus); i++) [l addObject:@(i).stringValue];
    return popup_new(l, threads + 1);
}
NSComboBox *memory_new(int mb) {
    NSComboBox *c = [NSComboBox new];
    [c addItemsWithObjectValues:@[@"Automatic", @"No limit", @"1024", @"2048", @"4096", @"8192", @"16384"]];
    c.stringValue = mb < 0 ? @"Automatic" : mb ? @(mb).stringValue : @"No limit";
    [c.widthAnchor constraintGreaterThanOrEqualToConstant:140].active = YES;
    return c;
}
int memory_get(NSComboBox *w, int *mb) {
    NSString *t = [w.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]; const char *s = t.UTF8String; char *e; const long v = strtol(s, &e, 10);
    if (!*s || ![t caseInsensitiveCompare:@"Automatic"]) *mb = -1;
    else if (![t caseInsensitiveCompare:@"No limit"]) *mb = 0;
    else if (*e || v < 0 || v > 1 << 24) { say(w.window, @"The memory limit is not correct", @"Write a number of megabytes from 0 to 16777216, or select \"Automatic\" or \"No limit\"."); return 0; }
    else *mb = (int)v;
    return 1;
}
