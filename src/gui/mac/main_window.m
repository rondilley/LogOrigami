/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The main window: the files of one folder, as in 7-Zip. A thread reads the totals at the end of each .lgm file. */
#import "mac.h"
#include <errno.h>
#include <sys/stat.h>

enum { C_NAME, C_SIZE, C_FULL, C_RATIO, C_LINES, C_TIME, C_INDEX, C_ALL };
static const Column column[C_ALL] = { { "Name", 0, 0 }, { "Size", 80, 1 }, { "Full text", 80, 1 }, { "Ratio", 60, 1 }, { "Lines", 100, 1 }, { "Modified", 150, 0 }, { "Index", 60, 0 } };

@interface Row : NSObject { @public NSString *name, *cell[C_ALL]; NSImage *icon; int dir, state, index; uint64_t size; time_t time; JobTotals t; } @end   /* state: 1 has totals, 2 is not a good .lgm */
@implementation Row
@end
@interface Main : NSObject <Commands, NSWindowDelegate, NSToolbarDelegate, NSTableViewDataSource, NSTableViewDelegate, NSTextFieldDelegate, NSUserInterfaceValidations>
- (NSMenu *)contextMenu:(NSInteger)row;
@end
@interface List : NSTableView
@end
@implementation List
- (void)keyDown:(NSEvent *)e {
    const unichar c = e.charactersIgnoringModifiers.length ? [e.charactersIgnoringModifiers characterAtIndex:0] : 0;
    if (c == '\r' || c == NSEnterCharacter) [(id<Commands>)self.delegate command:command_item(DO_OPEN)]; else [super keyDown:e];
}
- (NSMenu *)menuForEvent:(NSEvent *)e { return [(Main *)self.delegate contextMenu:[self rowAtPoint:[self convertPoint:e.locationInWindow fromView:nil]]]; }
@end

static const struct { int act; const char *icon, *text; } tool[] = { { DO_UP, "arrow.up", "Up" }, { DO_COMPRESS, "archivebox", "Compress" }, { DO_EXTRACT, "tray.and.arrow.up", "Extract" }, { DO_TEST, "checkmark.circle", "Test" }, { DO_SEARCH, "magnifyingglass", "Search" },
    { DO_INDEX, "list.bullet.rectangle", "Index" }, { DO_RECOVER, "bandage", "Recover" }, { DO_INFO, "info.circle", "Info" }, { DO_DELETE, "trash", "Delete" }, { DO_OPTIONS, "gearshape", "Options" } };
#define TOOLS (sizeof tool / sizeof *tool)

static Main *open_window;
static int scan_id;
@implementation Main {
    @public
    NSWindow *w; List *table; NSTextField *address, *state; NSArray<Row *> *rows; NSString *dir; NSDateFormatter *date;
    int hidden;                                              /* show files with a "." at the start */
    struct timespec seen;                                    /* the time of the folder when the list was made */
}

/* ---- the list ---- */
- (NSString *)full:(const Row *)r { return [dir stringByAppendingPathComponent:r->name]; }
- (NSArray<Row *> *)selectedRows { return [rows objectsAtIndexes:table.selectedRowIndexes]; }
- (Paths *)selected { NSMutableArray *l = [NSMutableArray new]; for (Row *r in self.selectedRows) [l addObject:[self full:r]]; return l; }
typedef struct { int n, files, lgm, some; uint64_t size; } Sum;
- (Sum)sum {
    NSArray<Row *> *l = self.selectedRows; Sum s = { .some = l.count != 0 };
    for (Row *r in s.some ? l : rows) { s.n++; if (!r->dir) { s.files++; s.size += r->size; s.lgm += is_lgm(r->name); } }
    return s;
}
- (void)showState { const Sum s = self.sum; state.stringValue = text_f(s.some ? @"%d selected, %@" : @"%d items, %@", s.n, bytes_text(s.size)); [w.toolbar validateVisibleItems]; }
#define CMP(p, q) ((p) > (q) ? 1 : (p) < (q) ? -1 : 0)
static double ratio(const Row *r) { return r->size ? (double)r->t.bytes / (double)r->size : 0; }
/* Folders are first in each sequence. */
- (NSArray<Row *> *)sorted:(NSArray<Row *> *)l {
    NSSortDescriptor *d = table.sortDescriptors.firstObject; const int k = d.key.intValue, up = !d || d.ascending;
    return [l sortedArrayUsingComparator:^NSComparisonResult(Row *a, Row *b) {
        if (a->dir != b->dir) return a->dir ? NSOrderedAscending : NSOrderedDescending;
        int c = 0;
        switch (k) {
        case C_SIZE: c = CMP(a->size, b->size); break;
        case C_FULL: c = CMP(a->t.bytes, b->t.bytes); break;
        case C_RATIO: c = CMP(ratio(a), ratio(b)); break;
        case C_LINES: c = CMP(a->t.lines, b->t.lines); break;
        case C_TIME: c = CMP(a->time, b->time); break;
        case C_INDEX: c = CMP(a->index, b->index); break;
        }
        if (!c) c = (int)[a->name localizedStandardCompare:b->name];
        return up ? c : -c;
    }];
}
- (void)show:(NSArray<Row *> *)l keep:(NSSet<NSString *> *)keep {
    NSMutableIndexSet *s = [NSMutableIndexSet new];
    rows = [self sorted:l];
    [rows enumerateObjectsUsingBlock:^(Row *r, NSUInteger i, BOOL *stop) { (void)stop; if ([keep containsObject:r->name]) [s addIndex:i]; }];
    [table reloadData]; [table selectRowIndexes:s byExtendingSelection:NO];
    if (s.count) [table scrollRowToVisible:(NSInteger)s.firstIndex];
    [self showState];
}
- (NSSet<NSString *> *)selectedNames { NSMutableSet *s = [NSMutableSet new]; for (Row *r in self.selectedRows) [s addObject:r->name]; return s; }
- (NSInteger)numberOfRowsInTableView:(NSTableView *)t { (void)t; return (NSInteger)rows.count; }
- (NSView *)tableView:(NSTableView *)t viewForTableColumn:(NSTableColumn *)k row:(NSInteger)i {
    Row *r = rows[(NSUInteger)i]; const int c = k.identifier.intValue;
    if (c == C_NAME && !r->icon) r->icon = [NSWorkspace.sharedWorkspace iconForFile:[self full:r]];       /* only for the visible rows */
    return cell_new(t, k, r->cell[c], c == C_NAME ? r->icon : nil);
}
- (NSString *)tableView:(NSTableView *)t typeSelectStringForTableColumn:(NSTableColumn *)k row:(NSInteger)i { (void)t; return k.identifier.intValue == C_NAME ? rows[(NSUInteger)i]->name : nil; }
- (void)tableViewSelectionDidChange:(NSNotification *)n { (void)n; [self showState]; }
- (void)tableView:(NSTableView *)t sortDescriptorsDidChange:(NSArray *)old { (void)t; (void)old; [self show:rows keep:self.selectedNames]; }

/* ---- the totals: a thread for each list ---- */
- (void)found:(Row *)r good:(int)good totals:(JobTotals)t {
    r->t = t; r->state = good ? 1 : 2;
    if (good) { r->cell[C_LINES] = number_text(t.lines); r->cell[C_RATIO] = text_f(@"%.1f", ratio(r)); r->cell[C_FULL] = bytes_text(t.bytes); } else r->cell[C_FULL] = @"damaged";
    const NSUInteger i = [rows indexOfObjectIdenticalTo:r];
    if (i != NSNotFound) [table reloadDataForRowIndexes:[NSIndexSet indexSetWithIndex:i] columnIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, C_ALL)]];
}
- (void)scan {
    NSMutableArray<Row *> *l = [NSMutableArray new]; NSString *d = dir; const int id = __atomic_add_fetch(&scan_id, 1, __ATOMIC_ACQ_REL);
    for (Row *r in rows) if (!r->dir && is_lgm(r->name)) [l addObject:r];
    if (l.count) [NSThread detachNewThreadWithBlock:^{
        for (Row *r in l) @autoreleasepool {
            NSString *p = [d stringByAppendingPathComponent:r->name]; JobTotals t = { 0 };
            if (__atomic_load_n(&scan_id, __ATOMIC_ACQUIRE) != id) return;
            if (!is_file(p)) continue;                       /* a read of a pipe can wait without an end */
            const int good = job_totals(p.UTF8String, &t);
            dispatch_async(dispatch_get_main_queue(), ^{ if (__atomic_load_n(&scan_id, __ATOMIC_ACQUIRE) == id) [open_window found:r good:good totals:t]; });
        }
    }];
}

/* ---- the folder ---- */
static struct timespec folder_time(NSString *p) { struct stat s; return stat(p.UTF8String, &s) ? (struct timespec){ 0 } : s.st_mtimespec; }
/* Shows a folder, and selects the items with the names in keep. Returns 0 if the folder does not open. */
- (int)goTo:(NSString *)d keep:(NSSet<NSString *> *)keep {
    const struct timespec time = folder_time(d); Paths *names = names_in(d);
    if (!names) { say(w, @"Cannot open the folder", text_f(@"%@\n%s", d, strerror(errno))); return 0; }
    NSSet *all = [NSSet setWithArray:names]; NSMutableArray<Row *> *l = [NSMutableArray new];
    for (NSString *n in names) {
        Row *r = [Row new]; struct stat s; NSString *p = [d stringByAppendingPathComponent:n];
        if (!hidden && [n hasPrefix:@"."]) continue;
        if (stat(p.UTF8String, &s) && lstat(p.UTF8String, &s)) continue;             /* the file is gone */
        r->name = r->cell[C_NAME] = n; r->dir = S_ISDIR(s.st_mode); r->size = r->dir ? 0 : (uint64_t)s.st_size; r->time = s.st_mtimespec.tv_sec;
        if (!r->dir) r->cell[C_SIZE] = bytes_text(r->size);
        r->cell[C_TIME] = [date stringFromDate:[NSDate dateWithTimeIntervalSince1970:(double)r->time]];
        if (is_lgm(n) && (r->index = [all containsObject:[n stringByAppendingString:@".lgi"]])) r->cell[C_INDEX] = @"yes";
        [l addObject:r];
    }
    dir = d; seen = time;
    [self show:l keep:keep]; [self scan];
    address.stringValue = d; w.title = text_f(@"%@ - logami", d.lastPathComponent);
    return 1;
}
- (int)open:(NSString *)p { return is_folder(p) ? [self goTo:p keep:nil] : [self goTo:p.stringByDeletingLastPathComponent keep:[NSSet setWithObject:p.lastPathComponent]]; }
- (void)refresh { if (is_folder(dir)) [self goTo:dir keep:self.selectedNames]; }
- (void)addressDone:(id)sender {
    NSString *t = address.stringValue, *p = full_path(t.length ? t : @"/", dir); (void)sender;
    [self open:p]; address.stringValue = dir; [w makeFirstResponder:table];
}
- (BOOL)control:(NSControl *)c textView:(NSTextView *)t doCommandBySelector:(SEL)s {
    (void)c; (void)t;
    if (s != @selector(cancelOperation:)) return NO;
    address.stringValue = dir; [w makeFirstResponder:table];
    return YES;
}

/* ---- commands ---- */
- (void)openRow:(const Row *)r {
    NSString *p = [self full:r];
    if (r->dir) [self goTo:p keep:nil];
    else if (is_lgm(p)) search_window(@[p], 1);
    else if (![NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:p]]) say(w, @"Cannot open the file", p);
}
- (void)doubleClick:(id)sender { (void)sender; if (table.clickedRow >= 0) [self openRow:rows[(NSUInteger)table.clickedRow]]; }
- (void)info:(const Row *)r {
    NSString *p = [self full:r], *t, *size = number_text(r->size), *time = r->cell[C_TIME];
    if (r->dir) t = text_f(@"%@\n\nFolder\nModified: %@", p, time);
    else if (!is_lgm(p)) t = text_f(@"%@\n\nSize: %@ bytes\nModified: %@", p, size, time);
    else if (r->state == 1) t = text_f(@"%@\n\nCompressed: %@ bytes\nFull text: %@ bytes\nRatio: %.2f times smaller\nLines: %@\nBlocks: %@\nIndex: %@\n\nThese numbers are from the end of the file. \"Test\" examines all data.", p, size, number_text(r->t.bytes), ratio(r), number_text(r->t.lines), number_text(r->t.blocks), r->index ? @"yes" : @"no");
    else t = text_f(@"%@\n\nCompressed: %@ bytes\n\n%@", p, size, r->state ? @"The end of the file is not correct. The file is damaged, is not complete, or is not a .lgm file. \"Recover\" can possibly write its good blocks." : @"The totals are not known.");
    say(w, r->name, t);
}
- (void)trash:(Paths *)l {
    ask(w, @"Move to the Trash?", l.count == 1 ? l[0] : text_f(@"%d items in %@", (int)l.count, dir), @"Move", ^{
        NSMutableString *bad = [NSMutableString new]; NSError *e;
        for (NSString *p in l) if (![NSFileManager.defaultManager trashItemAtURL:[NSURL fileURLWithPath:p] resultingItemURL:nil error:&e] && bad.length < 1000) [bad appendFormat:@"%@\n", e.localizedDescription];
        [self refresh];
        if (bad.length) say(self->w, @"Some items did not go to the Trash", bad);
    });
}
- (void)work:(int)c files:(Paths *)l {
    switch (c) {
    case DO_COMPRESS: compress_dialog(w, l); break;
    case DO_EXTRACT: case DO_RECOVER: extract_dialog(w, l, c == DO_RECOVER); break;
    case DO_EXTRACT_HERE: work_now(w, l, OP_DECOMPRESS); break;
    case DO_TEST: work_now(w, l, OP_TEST); break;
    case DO_INDEX: work_now(w, l, OP_INDEX); break;
    }
}
- (void)command:(id)sender {
    Paths *l = self.selected; const int c = (int)[sender tag];
    switch (c) {
    case DO_COMPRESS: case DO_EXTRACT: case DO_EXTRACT_HERE: case DO_TEST: case DO_INDEX: case DO_RECOVER:
        if (l.count) [self work:c files:l]; else { pick(w, PICK_FILES, @"Select the files", dir, c == DO_TEST || c == DO_INDEX, ^(Paths *p) { [self work:c files:p]; }); }
        break;
    case DO_OPEN: if (l.count) [self openRow:self.selectedRows[0]]; break;
    case DO_BROWSE: { pick(w, PICK_FOLDER, @"Open a folder", dir, 0, ^(Paths *p) { [self goTo:p[0] keep:nil]; }); break; }
    case DO_DELETE: if (l.count) [self trash:l]; break;
    case DO_COPY_PATH: if (l.count) { NSPasteboard *b = NSPasteboard.generalPasteboard; [b clearContents]; [b setString:[l componentsJoinedByString:@"\n"] forType:NSPasteboardTypeString]; } break;
    case DO_INFO: if (l.count) [self info:self.selectedRows[0]]; break;
    case DO_UP: if (![dir isEqual:@"/"]) [self goTo:dir.stringByDeletingLastPathComponent keep:[NSSet setWithObject:dir.lastPathComponent]]; break;
    case DO_REFRESH: [self refresh]; break;
    case DO_SEARCH: search_window(l, 0); break;
    case DO_OPTIONS: options_window(); break;
    case DO_ABOUT: about_window(); break;
    case DO_ADDRESS: [w makeFirstResponder:address]; break;
    case DO_HIDDEN: hidden = !hidden; [self refresh]; break;
    }
}
- (void)copy:(id)sender { (void)sender; [self command:command_item(DO_COPY_PATH)]; }
/* The menu and the tool bar use this. Without a selection, the commands of the menu ask for the files. */
- (BOOL)validateUserInterfaceItem:(id<NSValidatedUserInterfaceItem>)i {
    const Sum s = self.sum; const int folders = s.n - s.files, bar = [(id)i isKindOfClass:NSToolbarItem.class], c = i.action == @selector(copy:) ? DO_COPY_PATH : (int)i.tag;
    if (w.attachedSheet) return NO;
    switch (c) {
    case DO_UP: return ![dir isEqual:@"/"];
    case DO_COMPRESS: return s.some ? s.files > s.lgm || folders : !bar;
    case DO_EXTRACT: case DO_EXTRACT_HERE: case DO_TEST: case DO_INDEX: return s.some ? s.lgm || folders || (!bar && c == DO_EXTRACT) : !bar;
    case DO_RECOVER: return s.some ? s.lgm != 0 : !bar;
    case DO_OPEN: case DO_INFO: return s.some && s.n == 1;
    case DO_DELETE: case DO_COPY_PATH: return s.some;
    case DO_HIDDEN: if ([(id)i isKindOfClass:NSMenuItem.class]) ((NSMenuItem *)i).state = hidden ? NSControlStateValueOn : NSControlStateValueOff;
    }
    return YES;
}
- (NSMenu *)contextMenu:(NSInteger)row {
    if (row < 0) [table deselectAll:nil]; else if (![table isRowSelected:row]) [table selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)row] byExtendingSelection:NO];
    const Sum s = self.sum; const int folders = s.some ? s.n - s.files : 0, lgm = s.some ? s.lgm : 0, other = s.some ? s.files - s.lgm : 0; int a[16], n = 0; NSMenu *m = [NSMenu new];
    if (s.some) { a[n++] = DO_OPEN; a[n++] = -1; } else { a[n++] = DO_REFRESH; a[n++] = DO_UP; }
    if (other + folders) a[n++] = DO_COMPRESS;
    if (lgm + folders) { a[n++] = DO_EXTRACT; a[n++] = DO_EXTRACT_HERE; a[n++] = DO_TEST; a[n++] = DO_SEARCH; a[n++] = DO_INDEX; if (lgm) a[n++] = DO_RECOVER; }
    if (s.some) { a[n++] = -1; a[n++] = DO_COPY_PATH; a[n++] = DO_DELETE; a[n++] = DO_INFO; }
    for (int i = 0; i < n; i++) { NSMenuItem *x = a[i] < 0 ? [NSMenuItem separatorItem] : command_item(a[i]); x.keyEquivalent = @""; if (a[i] >= 0) x.target = self; [m addItem:x]; }
    return m;
}

/* ---- the window ---- */
- (NSArray<NSToolbarItemIdentifier> *)toolbarAllowedItemIdentifiers:(NSToolbar *)t { NSMutableArray *l = [NSMutableArray new]; (void)t; for (size_t i = 0; i < TOOLS; i++) { [l addObject:@(tool[i].text)]; if (i == 0 || i == 3 || i == 5) [l addObject:NSToolbarSpaceItemIdentifier]; if (i == 6) [l addObject:NSToolbarFlexibleSpaceItemIdentifier]; } return l; }
- (NSArray<NSToolbarItemIdentifier> *)toolbarDefaultItemIdentifiers:(NSToolbar *)t { return [self toolbarAllowedItemIdentifiers:t]; }
- (NSToolbarItem *)toolbar:(NSToolbar *)t itemForItemIdentifier:(NSToolbarItemIdentifier)s willBeInsertedIntoToolbar:(BOOL)f {
    (void)t; (void)f;
    for (size_t i = 0; i < TOOLS; i++) if ([s isEqual:@(tool[i].text)]) {
        NSToolbarItem *x = [[NSToolbarItem alloc] initWithItemIdentifier:s];
        x.label = x.paletteLabel = x.toolTip = s; x.image = [NSImage imageWithSystemSymbolName:@(tool[i].icon) accessibilityDescription:s]; x.tag = tool[i].act; x.target = self; x.action = @selector(command:); x.bordered = YES;
        return x;
    }
    return nil;
}
- (void)windowDidBecomeKey:(NSNotification *)n { const struct timespec t = folder_time(dir); (void)n; if (t.tv_sec != seen.tv_sec || t.tv_nsec != seen.tv_nsec) [self refresh]; }
- (void)windowWillClose:(NSNotification *)n { (void)n; __atomic_add_fetch(&scan_id, 1, __ATOMIC_ACQ_REL); open_window = nil; }
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)d { return w.attachedSheet || !dropped_files(d).count ? NSDragOperationNone : NSDragOperationCopy; }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)d {
    Paths *l = dropped_files(d); int lgm = 1;
    for (NSString *p in l) lgm &= is_lgm(p);
    if (!l.count) return NO;
    if (l.count == 1 && is_folder(l[0])) [self goTo:l[0] keep:nil]; else if (lgm) extract_dialog(w, l, 0); else compress_dialog(w, l);
    return YES;
}
- (void)start:(NSString *)path {
    dir = @"/"; rows = @[]; date = [NSDateFormatter new]; date.dateStyle = NSDateFormatterShortStyle; date.timeStyle = NSDateFormatterShortStyle;
    table = [List new]; table_new(table, column, C_ALL, self); table.allowsMultipleSelection = YES; table.target = self; table.doubleAction = @selector(doubleClick:); table.accessibilityLabel = @"Files";
    for (NSTableColumn *k in table.tableColumns) k.sortDescriptorPrototype = [NSSortDescriptor sortDescriptorWithKey:k.identifier ascending:YES];
    table.sortDescriptors = @[table.tableColumns[0].sortDescriptorPrototype];
    address = [NSTextField textFieldWithString:@"/"]; address.target = self; address.action = @selector(addressDone:); address.delegate = self; address.accessibilityLabel = @"Folder"; ((NSTextFieldCell *)address.cell).sendsActionOnEndEditing = NO;
    state = path_label(@" ");
    NSStackView *p = page_new(@[address, scrolled(table, 200), state]); p.edgeInsets = NSEdgeInsetsMake(8, 16, 8, 16); p.spacing = 8;
    w = window_new(@"logami", p, 1); w.delegate = self; w.contentMinSize = NSMakeSize(720, 320); [w setContentSize:NSMakeSize(980, 580)]; w.initialFirstResponder = table;
    NSToolbar *t = [[NSToolbar alloc] initWithIdentifier:@"main"]; t.delegate = self; t.displayMode = NSToolbarDisplayModeIconAndLabel; w.toolbar = t; w.toolbarStyle = NSWindowToolbarStyleExpanded;
    [w registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    present(w, nil, self);
    if (![self open:path]) [self goTo:@"/" keep:nil];
}
@end
void main_window(NSString *path) {
    if (open_window) { [open_window->w makeKeyAndOrderFront:nil]; if (!open_window->w.attachedSheet) [open_window open:path]; return; }
    open_window = [Main new]; [open_window start:path];
}
void main_refresh(void) { [open_window refresh]; }
