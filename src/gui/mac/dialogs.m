/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The dialogs for compression, decompression, and options. */
#import "mac.h"
#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>
#include <sys/stat.h>

/* ---- the files of the selected files and folders. rel: the name below the selected folder ---- */
@interface Files : NSObject { @public NSMutableArray<NSString *> *full, *rel; } @end
@implementation Files
@end
/* lgm: 0 all files but not .lgm, 1 only .lgm, 2 .lgm in folders, and each file that the user selected */
static void add_file(Files *f, NSString *full, NSString *rel, int lgm) {
    if (lgm ? !is_lgm(full) && lgm != 2 : is_lgm(full) || [full.lowercaseString hasSuffix:@".lgi"]) return;
    if (!is_file(full)) return;                              /* a read of a pipe can wait without an end */
    [f->full addObject:full]; [f->rel addObject:rel];
}
static void add_folder(Files *f, NSString *dir, NSString *rel, int lgm) {
    for (NSString *n in names_in(dir)) @autoreleasepool {
        NSString *p = [dir stringByAppendingPathComponent:n], *r = [rel stringByAppendingPathComponent:n]; struct stat s;
        if ([n isEqual:@".DS_Store"]) continue;              /* a file of the Finder */
        if (!is_folder(p)) add_file(f, p, r, lgm ? 1 : 0);
        else if (!lstat(p.UTF8String, &s) && !S_ISLNK(s.st_mode)) add_folder(f, p, r, lgm);      /* a link can make a circle */
    }
}
static Files *expand(Paths *l, int lgm) {
    Files *f = [Files new]; f->full = [NSMutableArray new]; f->rel = [NSMutableArray new];
    for (NSString *p in l) { NSString *b = [p isEqual:@"/"] ? @"root" : p.lastPathComponent; if (is_folder(p)) add_folder(f, p, b, lgm); else add_file(f, p, b, lgm); }
    return f;
}
static int none(NSWindow *w, const Files *f, int lgm) {
    if (f->full.count) return 0;
    say(w, @"There are no files for this work", lgm ? @"Select compressed files (.lgm), or folders with these files." : @"Select files that are not compressed (.lgm), or folders with these files.");
    return 1;
}
static NSString *result_name(int op, NSString *src) {
    const size_t room = strlen(src.UTF8String) + 8; NSMutableData *o = [NSMutableData dataWithLength:room];
    return job_result_name(o.mutableBytes, room, op, src.UTF8String) ? @((const char *)o.bytes) : [src stringByAppendingString:@".txt"];
}

/* ---- Compress and Extract ---- */
@interface Dialog : NSObject
@end
@implementation Dialog { NSWindow *w; NSTextField *out, *help; NSPopUpButton *level, *threads, *exists; NSComboBox *memory; NSButton *index, *verify, *recover; Files *f; int op; }
- (void)showLevel:(id)sender { const int n = level_get(level); (void)sender; help.stringValue = n == 1 ? @"Fastest. The file is larger." : n == 3 ? @"Good for most logs." : n == 9 ? @"Slowest. Uses the most memory." : @""; }
- (void)cancel:(id)sender { (void)sender; dismiss(w); }
- (void)start:(id)sender {
    JobOpt o = settings; NSMutableArray *l = [NSMutableArray new]; const int x = op == OP_DECOMPRESS && is_on(recover) ? OP_RECOVER : op; const NSUInteger n = f->full.count; NSString *t = out.stringValue; (void)sender;
    if (x == OP_COMPRESS) { o.level = level_get(level); o.verify = is_on(verify); o.index_after = is_on(index); }
    else if (!memory_get(memory, &o.memory)) return;
    o.threads = threads_get(threads);
    if (!t.length && n == 1) { say(w, @"There is no name for the result", @"Write the name of a file or a folder in \"Write to\"."); return; }
    NSString *to = t.length ? full_path(t, f->full[0].stringByDeletingLastPathComponent) : @""; const int folder = n > 1 || is_folder(to) || [t hasSuffix:@"/"];
    for (NSUInteger i = 0; i < n; i++) {
        NSString *src = f->full[i];
        [l addObject:work_new(x, src, !folder ? to : !to.length ? result_name(x, src) : [to stringByAppendingPathComponent:result_name(x, f->rel[i])])];
        if (x == OP_COMPRESS && o.index_after) [l addObject:work_new(OP_INDEX, nil, nil)];
    }
    /* A sheet closes first, so that the new window is in front. If not, the new window opens first: the program stops if there is no window. */
    const int sheet = w.sheetParent != nil, how = (int)exists.indexOfSelectedItem;
    if (sheet) dismiss(w);
    run_works(l, &o, how);
    if (!sheet) dismiss(w);
}
- (void)browse:(id)sender {
    const int one = f->full.count == 1; NSString *t = out.stringValue; NSTextField *to = out; (void)sender;
    pick(w, one ? PICK_SAVE : PICK_FOLDER, one ? @"Select the name of the result" : @"Select the folder of the results", t.length ? full_path(t, f->full[0].stringByDeletingLastPathComponent) : f->full[0], 0, ^(Paths *l) { to.stringValue = l[0]; });
}
- (void)open:(NSWindow *)owner files:(Files *)files op:(int)what {
    f = files; op = what == OP_RECOVER ? OP_DECOMPRESS : what;
    NSString *title = what == OP_COMPRESS ? @"Compress" : what == OP_RECOVER ? @"Recover" : @"Extract"; const int one = f->full.count == 1; uint64_t size = 0;
    for (NSString *p in f->full) size += file_size(p);
    out = [NSTextField textFieldWithString:one ? result_name(op, f->full[0]) : @""]; [out setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSTextField *l = label_new(one ? @"Write to this file:" : @"Write to this folder (empty: the folder of each source file):"); out.accessibilityLabel = l.stringValue;
    NSMutableArray *v = [NSMutableArray arrayWithObjects:path_label(one ? text_f(@"%@  (%@)", f->full[0], bytes_text(size)) : text_f(@"%@ files  (%@)", number_text(f->full.count), bytes_text(size))), l, row_new(@[out, button_new(@"Browse...", self, @selector(browse:))]), nil], *g = [NSMutableArray new];
    if (op == OP_COMPRESS) { level = level_new(settings.level); level.target = self; level.action = @selector(showLevel:); help = label_new(@""); [self showLevel:nil]; [g addObject:@[label_new(@"Level:"), row_new(@[level, help])]]; }
    else { memory = memory_new(settings.memory); [g addObject:@[label_new(@"Memory limit (MB):"), memory]]; }
    threads = threads_new(settings.threads); exists = popup_new(@[@"Ask me", @"Replace it", @"Skip the file", @"Keep both files"], 0);
    [g addObjectsFromArray:@[@[label_new(@"Threads:"), threads], @[label_new(@"If the file exists:"), exists]]];
    [v addObject:row_new(@[fields_new(g), space_new()])];
    if (op == OP_COMPRESS) {
        index = check_new(@"Make an index for the search", settings.index_after); verify = check_new(@"Verify: decode each block and compare it with the source (slower)", settings.verify); level.accessibilityLabel = @"Level:";
        [v addObjectsFromArray:@[index, verify, label_new(@"The source files stay. The compressed file has the same bytes for each number of threads.")]];
    } else { recover = check_new(@"Recover: the file has damage. Write all good blocks", what == OP_RECOVER); [v addObject:recover]; }
    NSButton *no = button_new(@"Cancel", self, @selector(cancel:)), *yes = button_new(title, self, @selector(start:)); no.keyEquivalent = @"\033"; yes.keyEquivalent = @"\r";
    [v addObject:row_new(@[space_new(), no, yes])];
    NSView *p = page_new(v); [p.widthAnchor constraintGreaterThanOrEqualToConstant:640].active = YES;
    w = window_new(title, p, 0); w.initialFirstResponder = out;
    present(w, owner, self);
}
@end
static void dialog(NSWindow *owner, Paths *files, int op) { Files *f = expand(files, op == OP_COMPRESS ? 0 : 2); if (!none(owner, f, op != OP_COMPRESS)) [[Dialog new] open:owner files:f op:op]; }
void compress_dialog(NSWindow *owner, Paths *files) { dialog(owner, files, OP_COMPRESS); }
void extract_dialog(NSWindow *owner, Paths *files, int recover) { dialog(owner, files, recover ? OP_RECOVER : OP_DECOMPRESS); }

/* ---- work without a dialog ---- */
void work_now(NSWindow *owner, Paths *files, int op) {
    Files *f = expand(files, op == OP_COMPRESS ? 0 : 1); NSMutableArray *l = [NSMutableArray new];
    if (none(owner, f, op != OP_COMPRESS)) return;
    for (NSString *p in f->full) { [l addObject:work_new(op, p, op == OP_TEST ? nil : result_name(op, p))]; if (op == OP_COMPRESS && settings.index_after) [l addObject:work_new(OP_INDEX, nil, nil)]; }
    run_works(l, &settings, EXISTS_ASK);
}
Paths *lgm_files(Paths *files) { return expand(files, 1)->full; }

/* ---- options and about: one window of each ---- */
@interface Options : NSObject
@end
static __weak NSWindow *options_open, *about_open;
@implementation Options { NSWindow *w; NSPopUpButton *level, *threads; NSComboBox *memory; NSButton *index; }
- (void)cancel:(id)sender { (void)sender; dismiss(w); }
- (void)done:(id)sender {
    int mb; (void)sender;
    if (!memory_get(memory, &mb)) return;
    settings.memory = mb; settings.level = level_get(level); settings.threads = threads_get(threads); settings.index_after = is_on(index);
    settings_save(); dismiss(w);
}
- (void)open {
    level = level_new(settings.level); threads = threads_new(settings.threads); memory = memory_new(settings.memory); index = check_new(@"Make an index after each compression", settings.index_after);
    NSButton *no = button_new(@"Cancel", self, @selector(cancel:)), *yes = button_new(@"OK", self, @selector(done:)); no.keyEquivalent = @"\033"; yes.keyEquivalent = @"\r";
    NSView *p = page_new(@[fields_new(@[@[label_new(@"Level:"), level], @[label_new(@"Threads:"), threads], @[label_new(@"Memory limit (MB):"), memory]]), index, row_new(@[space_new(), no, yes])]); [p.widthAnchor constraintGreaterThanOrEqualToConstant:400].active = YES;
    options_open = w = window_new(@"Options", p, 0); present(w, nil, self);
}
@end
void options_window(void) { if (options_open.visible) [options_open makeKeyAndOrderFront:nil]; else [[Options new] open]; }

/* The logo is in the program file, in the section __logo. */
static NSImage *logo(void) {
    unsigned long n; const uint8_t *p = getsectiondata(&_mh_execute_header, "__DATA", "__logo", &n); NSBitmapImageRep *s = p ? [NSBitmapImageRep imageRepWithData:[NSData dataWithBytes:p length:n]] : nil;
    if (!s) return nil;
    const NSInteger w = s.pixelsWide, h = s.pixelsHigh; NSBitmapImageRep *b = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:w pixelsHigh:h bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:w * 4 bitsPerPixel:32];
    [NSGraphicsContext saveGraphicsState]; NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:b]; [s drawInRect:NSMakeRect(0, 0, w, h)]; [NSGraphicsContext restoreGraphicsState];
    for (NSInteger i = 0; i < w * h * 4; i++) if (b.bitmapData[i] > 240) b.bitmapData[i] = 255;       /* the paper of the logo is not fully white */
    NSImage *m = [[NSImage alloc] initWithSize:NSMakeSize(330, 330.0 * (double)h / (double)w)]; [m addRepresentation:b]; b.size = m.size;
    return m;
}
void about_window(void) {
    if (about_open.visible) { [about_open makeKeyAndOrderFront:nil]; return; }
    NSImage *m = logo(); NSImageView *i = m ? [NSImageView imageViewWithImage:m] : [NSImageView new]; NSTextField *n = label_new(@"logami " PACKAGE_VERSION); NSButton *k = button_new(@"OK", nil, @selector(performClose:)); i.accessibilityLabel = @"LogOrigami logo";
    NSTextField *t = label_new(@"A lossless compressor for logs, with search in the compressed files.\n\nCopyright (c) 2026, Ron Dilley\nLicense GPLv3+: GNU GPL version 3 or later. There is NO WARRANTY.\n\nThis program contains zstd, Copyright (c) Meta Platforms, Inc. and affiliates\n(BSD license).");
    t.alignment = NSTextAlignmentCenter; n.font = [NSFont boldSystemFontOfSize:20]; k.keyEquivalent = @"\r";
    NSStackView *s = [NSStackView stackViewWithViews:@[i, n, t, k]]; s.orientation = NSUserInterfaceLayoutOrientationVertical; s.edgeInsets = NSEdgeInsetsMake(16, 24, 16, 24); s.spacing = 12;
    [s.widthAnchor constraintGreaterThanOrEqualToAnchor:t.widthAnchor constant:48].active = YES;
    NSWindow *w = about_open = window_new(@"About logami", s, 0); k.target = w;
    w.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua]; w.backgroundColor = NSColor.whiteColor;          /* the logo is black on white, so the window is also */
    present(w, nil, w);
}
