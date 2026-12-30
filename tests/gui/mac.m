/* Test of the Cocoa program. It operates the windows from the inside, and compares each result with that of logami.
   usage: mac-test logami NEW_FOLDER [compress | folder | exists | damage | cancel | search | main | quit]
   NEW_FOLDER must not exist. The test writes only there. It does not use the settings, the clipboard, or the Trash of the user.
   The windows open on the screen for a short time. LOGAMI_TEST_PICTURES=FOLDER: write a picture of each window.
   It is linked with all files of the program but main_mac.m. tests/gui/mac.sh starts it and does a test of main_mac.m. */
#import "../../src/gui/mac/mac.h"
#import <objc/runtime.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int logami_main(int argc, char **argv);
static NSString *cli, *root; static int count, bad;

static void ok(int good, NSString *s) { count++; bad += !good; printf("%s %s\n", good ? "ok  " : "BAD ", s.UTF8String); fflush(stdout); }
static void fail(NSString *s) { printf("BAD  %s\n", s.UTF8String); exit(1); }

/* ---- parts of the system that belong to the user ---- */
static NSPasteboard *board; static NSString *picked, *trash;
static void replace(Class c, SEL s, id block) { Method m = class_getInstanceMethod(c, s); class_replaceMethod(c, s, imp_implementationWithBlock(block), method_getTypeEncoding(m)); }
static void replace_system(void) {
    board = [NSPasteboard pasteboardWithUniqueName];
    replace(object_getClass(NSPasteboard.class), @selector(generalPasteboard), ^(id c) { (void)c; return board; });
    /* the file dialog is a different process, so the test cannot operate it */
    for (Class c in @[NSSavePanel.class, NSOpenPanel.class]) {
        replace(c, @selector(URL), ^(id p) { (void)p; return [NSURL fileURLWithPath:picked]; });
        replace(c, @selector(beginSheetModalForWindow:completionHandler:), ^(id p, NSWindow *w, void (^f)(NSModalResponse)) { (void)p; (void)w; dispatch_async(dispatch_get_main_queue(), ^{ f(NSModalResponseOK); }); });
    }
    replace(NSOpenPanel.class, @selector(URLs), ^(id p) { (void)p; return @[[NSURL fileURLWithPath:picked]]; });
    replace(NSFileManager.class, @selector(trashItemAtURL:resultingItemURL:error:), ^BOOL(id m, NSURL *u, NSURL **to, NSError **e) { (void)m; (void)to; (void)e; return !rename(u.path.UTF8String, [trash stringByAppendingPathComponent:u.lastPathComponent].UTF8String); });
}

/* ---- the event loop: until X is true, 20 seconds at most ---- */
static double clock_now(void) { return NSProcessInfo.processInfo.systemUptime; }
static double limit;
static void step(void) { @autoreleasepool { NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:.002] inMode:NSDefaultRunLoopMode dequeue:YES]; if (e) [NSApp sendEvent:e]; [NSApp updateWindows]; } }
static void turn(const char *what) { if (clock_now() > limit) fail(text_f(@"TIMEOUT: %s", what)); step(); }
#define UNTIL(x) for (limit = clock_now() + 20; !(x);) turn(#x)
static void run_for(double s) { const double e = clock_now() + s; while (clock_now() < e) step(); }

/* ---- windows and controls ---- */
static NSWindow *window(NSString *title) { for (NSWindow *w in NSApp.windows) if (w.visible && [w.title containsString:title]) return w; return nil; }
static void picture(NSWindow *w, NSString *name) {
    static int n; const char *to = getenv("LOGAMI_TEST_PICTURES"); NSView *v = w.contentView.superview;
    if (!to) return;
    run_for(.3); NSBitmapImageRep *b = [v bitmapImageRepForCachingDisplayInRect:v.bounds]; [v cacheDisplayInRect:v.bounds toBitmapImageRep:b];
    [[b representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:text_f(@"%s/%d-%d-%@.png", to, getpid(), ++n, name) atomically:NO];
}
static NSWindow *wait_window(NSString *title) { NSWindow *w; UNTIL((w = window(title))); return w; }
static int windows(void) { int n = 0; for (NSWindow *w in NSApp.windows) n += w.visible; return n; }
static NSString *label(NSView *v) { return [v isKindOfClass:NSPopUpButton.class] ? @"" : [v isKindOfClass:NSButton.class] ? ((NSButton *)v).title : [v isKindOfClass:NSTextField.class] ? ((NSTextField *)v).stringValue : @""; }
/* The nth control of a type. text: the start of its label */
static NSView *find(NSView *v, Class c, NSString *text, int *n) {
    if ([v isKindOfClass:c] && (!text || [label(v) hasPrefix:text]) && !(*n)--) return v;
    for (NSView *s in v.subviews) { NSView *r = find(s, c, text, n); if (r) return r; }
    return nil;
}
static id get(NSWindow *w, Class c, NSString *text, int n) { id r = find(w.contentView, c, text, &n); if (!r) fail(text_f(@"no control: %@ %@", c, text)); return r; }
static NSButton *button(NSWindow *w, NSString *text) { NSButton *b; for (int n = 0, k; k = n, (b = (NSButton *)find(w.contentView, NSButton.class, text, &k)); n++) if ([b.title isEqual:text]) return b; return get(w, NSButton.class, text, 0); }     /* "Close" is also the start of a longer label */
static void click(NSWindow *w, NSString *text) { NSButton *b = button(w, text); if (!b.enabled) fail(text_f(@"the button is off: %@", text)); [b performClick:nil]; }
static void check(NSWindow *w, NSString *text, int on) { NSButton *b = get(w, NSButton.class, text, 0); if (is_on(b) != on) [b performClick:nil]; }
static void choose(NSWindow *w, int n, int k) { NSPopUpButton *b = get(w, NSPopUpButton.class, nil, n); [b selectItemAtIndex:k]; if (b.action) [NSApp sendAction:b.action to:b.target from:b]; }
static NSTextField *entry(NSWindow *w) { NSTextField *t; for (int n = 0; !(t = get(w, NSTextField.class, nil, n)).editable; n++) { } return t; }
static int has(NSWindow *w, NSString *s) { NSView *l; int k; for (int n = 0; k = n, (l = find(w.contentView, NSTextField.class, nil, &k)); n++) if ([label(l) containsString:s]) return 1; return 0; }
static NSWindow *window_with(NSString *s) { for (NSWindow *w in NSApp.windows) if (w.visible && has(w, s)) return w; return nil; }
static NSTextView *text_in(NSWindow *w) { for (int n = 0;; n++) { NSTextView *t = get(w, NSTextView.class, nil, n); if (!t.fieldEditor) return t; } }
/* Waits for the end of the work, does a test of the status, and closes the window. Returns the messages. */
static NSString *finish(NSString *state, NSString *want, NSString *what) {
    NSWindow *w = wait_window(state); NSString *s = [text_in(w).string copy];
    if (want) { ok(has(w, want), text_f(@"%@: %@", what, want)); picture(w, @"progress"); }
    click(w, @"Close"); UNTIL(!window(state));
    return s;
}

/* ---- files ---- */
static NSString *path(NSString *a) { return [root stringByAppendingPathComponent:a]; }
static NSData *slurp(NSString *p) { return [NSData dataWithContentsOfFile:p]; }
static NSData *data(NSString *s) { return [s dataUsingEncoding:NSUTF8StringEncoding]; }
static int holds(NSString *p, NSData *d) { NSData *x = slurp(p); return x && d && [x isEqual:d]; }
static NSData *make(NSString *p, NSData *d) {
    if (![NSFileManager.defaultManager createDirectoryAtPath:p.stringByDeletingLastPathComponent withIntermediateDirectories:YES attributes:nil error:nil] || ![d writeToFile:p options:0 error:nil]) fail([@"cannot write " stringByAppendingString:p]);
    return d;
}
static int code;                                             /* of the last run() */
/* not NSTask: it changes the form of some characters */
static NSData *run(NSArray<NSString *> *a) {
    const char *v[24] = { cli.UTF8String }; int n = 1, p[2], s = 0; pid_t id; posix_spawn_file_actions_t f; NSMutableData *d = [NSMutableData new]; char b[1 << 16]; ssize_t k;
    for (NSString *x in a) v[n++] = x.UTF8String;
    if (pipe(p) || posix_spawn_file_actions_init(&f) || posix_spawn_file_actions_adddup2(&f, p[1], 1) || posix_spawn_file_actions_addopen(&f, 2, "/dev/null", O_WRONLY, 0) || posix_spawn_file_actions_addclose(&f, p[0]) || posix_spawn(&id, v[0], &f, NULL, (char *const *)v, NULL)) fail([@"cannot start " stringByAppendingString:cli]);
    close(p[1]); posix_spawn_file_actions_destroy(&f);
    while ((k = read(p[0], b, sizeof b)) > 0) [d appendBytes:b length:(NSUInteger)k];
    close(p[0]); waitpid(id, &s, 0); code = WIFEXITED(s) ? WEXITSTATUS(s) : -1;
    return d;
}
static NSData *web(int n, unsigned r) {
    NSMutableData *d = [NSMutableData new]; static const int st[] = { 200, 200, 404, 500 }; char b[200]; r = r * 7919 + 1;
#define R(m) ((int)((r = r * 1103515245u + 12345u) >> 8 & 0x7FFFFF) % (m))
    for (int i = 0; i < n; i++) { const int a = R(4), c = R(250), p = R(900), s = st[R(4)], z = R(9000); [d appendBytes:b length:(NSUInteger)snprintf(b, sizeof b, "10.1.%d.%d - - [29/Dec/2026:12:%02d:%02d +0000] \"GET /page/%d HTTP/1.1\" %d %d\n", a, c, i / 60 % 60, i % 60, p, s, z)]; }
    return d;
}
static NSData *uni(void) { NSMutableString *s = [NSMutableString new]; for (int i = 0; i < 3000; i++) [s appendFormat:@"Dec 29 10:00:%02d host app[%d]: user m\u00FCller%d opened\tfile %d\r\n", i % 60, i, i % 7, i * 3]; return data(s); }
static int temporary(NSString *d) { int k = 0; for (NSString *n in [NSFileManager.defaultManager enumeratorAtPath:d]) k += [n hasSuffix:@".tmp"]; return k; }

/* ---- tests ---- */
static void t_compress(void) {
    NSArray *name = @[@"gr\u00F6\u00DFe \u65E5\u672C & (1) $HOME 'x'.log", @"decomposed o\u0308.log", @"two\nlines -v.log"];
    for (int i = 0; i < 3; i++) {
        const int level = (const int[]){ 1, 3, 9 }[i]; NSString *src = [path(@"compress") stringByAppendingPathComponent:name[(NSUInteger)i]], *lgm = [src stringByAppendingString:@".lgm"], *lgi = [lgm stringByAppendingString:@".lgi"]; NSData *text = make(src, web(20000, (unsigned)level));
        compress_dialog(nil, @[src]); NSWindow *d = wait_window(@"Compress"); picture(d, @"compress");
        choose(d, 0, level - 1); check(d, @"Verify", level == 3); check(d, @"Make an index", level == 9); click(d, @"Compress"); finish(@"Done - ", nil, nil);
        ok(holds(lgm, run(@[text_f(@"-%d", level), @"-c", src])), text_f(@"compression, level %d: the same bytes as logami", level));
        ok([names_in(path(@"compress")) containsObject:lgm.lastPathComponent], @"compression: the name of the result has the same characters");
        ok(file_exists(lgi) == (level == 9), text_f(@"compression, level %d: index only if selected", level));
        if (level == 9) ok(holds(lgi, run(@[@"--index", @"-c", lgm])), @"index after compression: the same bytes as logami");
        make(src, data(@"x")); extract_dialog(nil, @[lgm], 0); d = wait_window(@"Extract"); picture(d, @"extract"); choose(d, 1, 1); click(d, @"Extract"); finish(@"Done - ", nil, nil);
        ok(holds(src, text), text_f(@"extraction, name %d: the same bytes as the source", i + 1));
    }
    ok(!temporary(path(@"compress")), @"compression: no temporary files");
}
static void t_folder(void) {
    NSString *in = path(@"folder/in"), *out = path(@"folder/out"), *back = path(@"folder/back"); NSData *a = make(path(@"folder/in/a.log"), web(500, 1)), *b = make(path(@"folder/in/x/y/b.log"), uni()), *none = make(path(@"folder/in/empty.log"), [NSData data]);
    make(path(@"folder/in/.DS_Store"), data(@"Finder")); ok(!mkfifo(path(@"folder/in/pipe").UTF8String, 0600) && !symlink("..", path(@"folder/in/circle").UTF8String), @"folder: made a pipe and a link");
    compress_dialog(nil, @[in]); NSWindow *d = wait_window(@"Compress"); entry(d).stringValue = out; click(d, @"Compress"); finish(@"Done - ", @"3 OK, 0 with", @"folder with a pipe, a circle of links, and a file of the Finder");
    extract_dialog(nil, @[out], 0); d = wait_window(@"Extract"); entry(d).stringValue = back; click(d, @"Extract"); finish(@"Done - ", nil, nil);
    ok(holds(path(@"folder/back/out/in/a.log"), a) && holds(path(@"folder/back/out/in/x/y/b.log"), b) && holds(path(@"folder/back/out/in/empty.log"), none), @"folder: compression and extraction give the same files");
    /* a question for more than one file, and one answer for all */
    compress_dialog(nil, @[in]); d = wait_window(@"Compress"); entry(d).stringValue = out; click(d, @"Compress"); NSWindow *q; UNTIL((q = window_with(@"A file with this name"))); check(q, @"Do this for all", 1); click(q, @"Skip"); finish(@"Done - ", @"3 skipped", @"one answer for all files");
}
static void t_exists(void) {
    NSString *src = path(@"exists/a.log"), *old = path(@"exists/a.log.lgm"), *two = path(@"exists/a.log (2).lgm"), *s; NSData *w = make(src, web(300, 2)), *was = data(@"old file"), *want = run(@[@"-c", src]); NSWindow *d, *q;
    static const struct { int choice; const char *button, *state; } t[] = { { 2, NULL, "Done - " }, { 3, NULL, "Done - " }, { 1, NULL, "Done - " }, { 0, "Skip", "Done - " }, { 0, "Keep both", "Done - " }, { 0, "Cancel", "Cancelled - " }, { 0, "Replace", "Done - " } };
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
        const char *b = t[i].button ? t[i].button : ""; const int keep = t[i].choice == 3 || !strcmp(b, "Keep both"), over = t[i].choice == 1 || !strcmp(b, "Replace");
        make(old, was); unlink(two.UTF8String);
        compress_dialog(nil, @[src]); d = wait_window(@"Compress"); choose(d, 2, t[i].choice); click(d, @"Compress");
        if (*b) { UNTIL((q = window_with(@"A file with this name"))); if (i == 3) picture(q, @"question"); click(q, @(b)); }
        finish(@(t[i].state), nil, nil);
        ok(holds(old, over ? want : was) && (keep ? holds(two, want) : !file_exists(two)), text_f(@"the file exists: %s", *b ? b : t[i].choice == 1 ? "choice, replace" : t[i].choice == 2 ? "choice, skip" : "choice, keep both"));
    }
    compress_dialog(nil, @[src]); d = wait_window(@"Compress"); entry(d).stringValue = src; choose(d, 2, 1); click(d, @"Compress"); s = finish(@"Errors - ", nil, nil);
    ok(holds(src, w) && [s containsString:@"same name"], @"the result has the name of the source: refused");
    /* A link: the program replaces the link, not the file that it shows */
    NSString *target = path(@"exists/target"), *c = path(@"exists/c.log"), *link = path(@"exists/c.log.lgm"); struct stat st; make(target, data(@"keep")); make(c, w); ok(!symlink("target", link.UTF8String), @"made a link");
    compress_dialog(nil, @[c]); d = wait_window(@"Compress"); choose(d, 2, 1); click(d, @"Compress"); finish(@"Done - ", nil, nil);
    ok(holds(target, data(@"keep")) && holds(link, want) && !lstat(link.UTF8String, &st) && !S_ISLNK(st.st_mode), @"replace a link: the file behind it is the same");
    NSString *x = path(@"exists/x"), *y = path(@"exists/y"); make(x, data(@"new")); make(y, data(@"other")); ok(put_file(x, y, 0) && holds(y, data(@"other")) && holds(x, data(@"new")), @"a file that a different program makes at the last moment stays");
    ok(!temporary(path(@"exists")), @"the file exists: no temporary files");
}
static void t_damage(void) {
    NSString *src = path(@"damage/a.log"), *file = path(@"damage/bad.lgm"), *part = path(@"damage/part.txt"), *want = path(@"damage/cli.txt"), *good = path(@"damage/good.lgm"), *s; NSWindow *d;
    make(src, web(300000, 3)); NSData *b = run(@[@"-c", src]); NSMutableData *x = [b mutableCopy]; ((char *)x.mutableBytes)[x.length / 2] ^= (char)0xFF; make(file, x);
    run(@[@"--recover", @"-o", want, file]); const int recover = code;
    work_now(nil, @[file], OP_TEST); s = finish(@"Errors - ", @"1 with an error", @"test of a damaged file"); ok(s.length > 5, @"test of a damaged file: a message");
    work_now(nil, @[file], OP_DECOMPRESS); s = finish(@"Errors - ", nil, nil); ok(!file_exists(path(@"damage/bad")) && !temporary(path(@"damage")) && [s containsString:@"Recover"], @"extraction of a damaged file: no file");
    extract_dialog(nil, @[file], 1); d = wait_window(@"Recover"); entry(d).stringValue = @"part.txt"; click(d, @"Recover"); finish(@"Errors - ", nil, nil);
    ok(recover == 1 && file_size(part) > 0 && holds(part, slurp(want)), @"recovery: the same bytes as logami");
    make(good, b); work_now(nil, @[good], OP_TEST); finish(@"Done - ", @"1 OK", @"test of a good file");
    search_window(@[good], 1); d = wait_window(@"Search"); UNTIL(has(d, @"from the start of the file")); ok(has(d, @"10,000 lines from the start"), @"the first 10,000 lines of a file"); picture(d, @"first");
    [d performClose:nil]; UNTIL(!window(@"Search"));
}
static void t_cancel(void) {
    NSString *src = path(@"cancel/big.log"), *old = path(@"cancel/big.log.lgm"), *a; NSData *b = web(100000, 4); NSMutableData *s = [NSMutableData new]; NSWindow *d, *w;
    for (int i = 0; i < 60; i++) [s appendData:b];
    make(src, s); make(old, data(@"old file"));
    compress_dialog(nil, @[src]); d = wait_window(@"Compress"); choose(d, 0, 7); choose(d, 1, 2); choose(d, 2, 1); click(d, @"Compress"); w = wait_window(@"% - logami");
    UNTIL(![w.title hasPrefix:@"0"]); click(w, @"Pause"); UNTIL(has(w, @"Paused")); run_for(.4); a = w.title; run_for(1);
    ok([a isEqual:w.title], [@"Pause stops the work: " stringByAppendingString:a]);
    picture(w, @"pause"); click(w, @"Continue"); UNTIL(![a isEqual:w.title]); ok(1, @"Continue");
    click(w, @"Pause"); UNTIL(has(w, @"Paused")); click(w, @"Cancel"); finish(@"Cancelled - ", @"1 cancelled", @"Cancel in a pause");
    ok(holds(old, data(@"old file")) && !temporary(path(@"cancel")), @"Cancel: the old file is the same, no temporary file");
    /* the close button during the work: Cancel, and the window stays */
    compress_dialog(nil, @[src]); d = wait_window(@"Compress"); choose(d, 0, 7); choose(d, 1, 2); choose(d, 2, 1); click(d, @"Compress"); w = wait_window(@"% - logami"); UNTIL(![w.title hasPrefix:@"0"]);
    [w performClose:nil]; finish(@"Cancelled - ", @"1 cancelled", @"the close button during the work"); ok(holds(old, data(@"old file")) && !temporary(path(@"cancel")), @"the close button: the old file is the same");
}
static NSData *saved(NSWindow *w) { static int n; NSString *p = picked = path(text_f(@"search/result %d.txt", ++n)); click(w, @"Save results"); UNTIL(file_exists(p) && has(w, @"in the file")); return slurp(p); }
static void search(NSWindow *w, NSString *terms, NSString *show, int index) {
    text_in(w).string = terms;
    [(NSButton *)get(w, NSButton.class, show, 0) performClick:nil]; check(w, @"Use the index", index); click(w, @"Search"); UNTIL(has(w, @"lines agree") && find(w.contentView, NSButton.class, @"Search", &(int){ 0 }));
}
static NSData *both(NSArray *a, NSString *x, NSString *y) { NSMutableData *d = [run([a arrayByAddingObject:x]) mutableCopy]; [d appendData:run([a arrayByAddingObject:y])]; return d; }
static int inside(NSData *d, NSData *part) { return part.length && [d rangeOfData:part options:0 range:NSMakeRange(0, d.length)].location != NSNotFound; }
static void t_search(void) {
    NSString *a = path(@"search/a.lgm"), *b = path(@"search/b.lgm"), *la = path(@"search/a.log"), *lb = path(@"search/two\nb.log"); NSData *r;
    make(la, web(50000, 5)); make(lb, uni()); make(a, run(@[@"-c", la])); make(b, run(@[@"-c", lb])); run(@[@"--index", a]);
    search_window(@[a, b], 0); NSWindow *w = wait_window(@"Search"); ResultView *v = get(w, ResultView.class, nil, 0);
    for (NSArray<NSString *> *t in @[@[@"10.1.2.77"], @[@"404", @"10.1.3.9"], @[@"m\u00FCller3"], @[@"notthere"]]) for (int index = 1; index >= 0; index--) {
        NSMutableArray *g = [NSMutableArray new]; for (NSString *s in t) [g addObjectsFromArray:@[@"--search", s]];
        NSString *name = [t componentsJoinedByString:@" + "]; search(w, [t componentsJoinedByString:@"\n"], @"Lines", index); ok(has(w, @"of 53,000 lines agree"), text_f(@"search, %@: the status", name));
        if (index) { NSData *want = both(g, a, b); r = saved(w); ok([r isEqual:want], text_f(@"search, %@: the same lines as logami, %d bytes", name, (int)want.length)); }
    }
    search(w, @"404", @"Number of lines", 1); r = saved(w); NSData *q = run(@[@"--count", @"--search", @"404", a]); NSString *k = text_of(q.bytes, q.length); k = number_text(strtoull(k.UTF8String, NULL, 10)); ok(inside(r, data(k)), [@"number of lines: " stringByAppendingString:k]);
    search(w, @"404", @"Templates", 1); r = saved(w); ok(inside(r, run(@[@"--summary", @"--search", @"404", a])), @"templates: the same as logami");
    search(w, @"m\u00FCller3", @"Lines", 1); ok([v.accessibilityValue containsString:@"m\u00FCller3"], @"the view shows the lines"); [w makeFirstResponder:v]; picture(w, @"search"); search(w, @"10.1.2.77", @"Lines", 1); picture(w, @"search"); click(w, @"Copy"); ok([[board stringForType:NSPasteboardTypeString] containsString:@"10.1.2.77"], @"Copy: the lines are in the clipboard");
    text_in(w).string = @""; click(w, @"Search"); UNTIL(w.attachedSheet); ok(has(w.attachedSheet, @"There is no search term"), @"search without a term: a message"); click(w.attachedSheet, @"OK"); UNTIL(!w.attachedSheet);
    picked = la; search(w, @"404", @"Lines", 1); picked = a; click(w, @"Save results"); UNTIL(w.attachedSheet); ok(has(w.attachedSheet, @"This is a source file"), @"Save results does not write over a source file"); click(w.attachedSheet, @"OK"); UNTIL(!w.attachedSheet);
    [w performClose:nil]; UNTIL(!window(@"Search")); ok(1, @"search: the window closes");
    /* The largest text: 4 million lines, and no more */
    JobText j = { 0 }; char *big = malloc(1 << 20); int more = 1; memset(big, '\n', 1 << 20); for (int i = 0; i < 5 && more; i++) more = job_text_add(&j, big, 1 << 20); ok(!more && j.full && j.n == JOB_LINES_MAX, @"text of the results: the limit of lines"); job_text_free(&j);
    memset(big, 'x', (1 << 20) - 1); for (more = 1; more;) more = job_text_add(&j, big, 1 << 20); ok(j.full && j.size == JOB_TEXT_MAX, @"text of the results: the limit of bytes"); job_text_free(&j); free(big);
    /* hostile text in the view: control characters, bytes that are not UTF-8, tabs, and a very long line */
    ResultView *x = [[ResultView alloc] initWithFrame:NSMakeRect(0, 0, 500, 300)]; char *raw = malloc(300000); for (int i = 0; i < 300000; i++) raw[i] = i > 100000 && i < 200000 ? '\t' : (char)((unsigned)i * 7919u >> 3); job_text_add(&j, raw, 300000); job_text_end(&j);
    const char *t[] = { "\t", "a", "\377" }; [x show:&j terms:t count:3]; NSBitmapImageRep *p = [x bitmapImageRepForCachingDisplayInRect:x.bounds];
    for (int i = 0; i < 40; i++) { [x scrollWheel:[NSEvent eventWithCGEvent:(__bridge CGEventRef)CFBridgingRelease(CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitLine, 2, -i, i % 3 ? 0 : -300))]]; [x cacheDisplayInRect:x.bounds toBitmapImageRep:p]; }
    [x selectAll:nil]; [x copyLines]; ok([board stringForType:NSPasteboardTypeString].length > 1000, @"the view shows and copies bytes that are not text"); [x show:NULL terms:NULL count:0]; job_text_free(&j); free(raw);
}
static void do_command(NSWindow *w, int c) { [(id<Commands>)w.delegate command:command_item(c)]; }
static int enabled(NSWindow *w, int c) { return [(id<NSUserInterfaceValidations>)w.delegate validateUserInterfaceItem:command_item(c)]; }
static void go_to(NSWindow *w, NSString *p) { NSTextField *t = entry(w); t.stringValue = p; [NSApp sendAction:t.action to:t.target from:t]; }
static void t_main(void) {
    NSString *src = path(@"main/a.log"), *lgm = path(@"main/a.log.lgm"), *dir = path(@"main"); make(src, web(500, 6)); make(path(@"main/.hidden"), data(@"x")); make(path(@"main/sub/c.log"), data(@"x\n"));
    main_window(dir); NSWindow *w = wait_window(@"main - logami"), *d; UNTIL(has(w, @"2 items")); NSTableView *v = get(w, NSTableView.class, nil, 0);
    ok(!enabled(w, DO_DELETE) && !enabled(w, DO_OPEN) && enabled(w, DO_COMPRESS), @"main window: the commands without a selection");
    [v selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO]; UNTIL(has(w, @"1 selected")); NSToolbarItem *b = nil, *e = nil; for (NSToolbarItem *i in w.toolbar.items) { if (i.tag == DO_COMPRESS && i.action) b = i; if (i.tag == DO_EXTRACT && i.action) e = i; }
    ok(b.enabled && !e.enabled && b.image, @"main window: the buttons agree with the selection"); [NSApp sendAction:b.action to:b.target from:b]; d = wait_window(@"Compress"); ok(d.sheetParent == w && !enabled(w, DO_COMPRESS), @"main window: the dialog is a sheet"); click(d, @"Compress"); finish(@"Done - ", nil, nil);
    ok(holds(lgm, run(@[@"-c", src])), @"main window: compression"); UNTIL(v.numberOfRows == 3); ok(has(w, @"1 selected"), @"main window: the list shows the new file, and the selection stays");
    UNTIL(has(w, @"500")); ok(1, @"main window: the totals of the .lgm file"); picture(w, @"main");
    do_command(w, DO_HIDDEN); ok(v.numberOfRows == 4, @"main window: hidden files"); do_command(w, DO_HIDDEN);
    int first = 1; for (NSTableColumn *k in v.tableColumns) for (int up = 0; up < 2; up++) { v.sortDescriptors = @[[NSSortDescriptor sortDescriptorWithKey:k.identifier ascending:up]]; NSTableCellView *c = [v viewAtColumn:0 row:0 makeIfNecessary:YES]; first &= [c.textField.stringValue isEqual:@"sub"]; }
    ok(first, @"main window: folders are first in each sequence");
    v.sortDescriptors = @[v.tableColumns[0].sortDescriptorPrototype]; [v selectRowIndexes:[NSIndexSet indexSetWithIndex:2] byExtendingSelection:NO]; UNTIL(has(w, @"500")); do_command(w, DO_INFO); UNTIL(w.attachedSheet); picture(w.attachedSheet, @"info"); ok(has(w.attachedSheet, @"Lines: 500"), @"Info: the totals"); click(w.attachedSheet, @"OK"); UNTIL(!w.attachedSheet);
    do_command(w, DO_COPY_PATH); ok([[board stringForType:NSPasteboardTypeString] isEqual:lgm], @"Copy path");
    do_command(w, DO_DELETE); UNTIL(w.attachedSheet); click(w.attachedSheet, @"Cancel"); UNTIL(!w.attachedSheet); ok(file_exists(lgm), @"Move to Trash: Cancel"); do_command(w, DO_DELETE); UNTIL(w.attachedSheet); click(w.attachedSheet, @"Move"); UNTIL(v.numberOfRows == 2); ok(!file_exists(lgm) && file_exists([trash stringByAppendingPathComponent:@"a.log.lgm"]), @"Move to Trash");
    do_command(w, DO_ABOUT); d = wait_window(@"About logami"); NSImageView *m = get(d, NSImageView.class, nil, 0); ok(m.image.representations.firstObject.pixelsWide == 1152, @"About: the logo"); picture(d, @"about"); click(d, @"OK"); UNTIL(!window(@"About logami"));
    settings.memory = 4096; do_command(w, DO_OPTIONS); d = wait_window(@"Options"); picture(d, @"options"); choose(d, 0, 4); NSComboBox *c = get(d, NSComboBox.class, nil, 0); c.stringValue = @"many"; click(d, @"OK"); UNTIL(d.attachedSheet); ok(has(d.attachedSheet, @"The memory limit is not correct"), @"Options: a bad number"); click(d.attachedSheet, @"OK"); UNTIL(!d.attachedSheet);
    c.stringValue = @"3000"; click(d, @"OK"); UNTIL(!window(@"Options")); JobOpt o; job_defaults(&o); ok(job_load(&o, getenv("LOGAMI_GUI_CONF")) && o.level == 5 && o.memory == 3000, @"Options: the settings are in the file");
    for (int k = 0; k < 25; k++) {                           /* the list changes many times, while threads read the totals */
        for (int i = 0; i < 12; i++) do_command(w, DO_UP);
        go_to(w, dir); do_command(w, DO_REFRESH); if (k % 5 == 0) run_for(.02);
    }
    ok([w.title hasPrefix:@"main"], @"main window: many changes of the folder"); go_to(w, @"sub/../sub/./"); ok([w.title hasPrefix:@"sub"], @"main window: a path from this folder"); go_to(w, path(@"nothing/here")); UNTIL(w.attachedSheet); ok([entry(w).stringValue isEqual:path(@"main/sub")], @"main window: a folder that is not there"); click(w.attachedSheet, @"OK"); UNTIL(!w.attachedSheet);
    for (int i = 0; i < 12; i++) do_command(w, DO_UP);
    ok([entry(w).stringValue isEqual:@"/"] && !enabled(w, DO_UP), @"main window: Up to the root");
    [w performClose:nil]; UNTIL(!window(@"logami")); run_for(.3); ok(windows() == 0, @"all windows closed");
}

/* The real start of the program (app.m), its menu, and Quit during the work. The program stops itself, so the results come from its end. */
static NSString *big; static int asked;
static void key(NSString *k) { [NSApp.mainMenu performKeyEquivalent:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:NSEventModifierFlagCommand timestamp:clock_now() windowNumber:0 context:nil characters:k charactersIgnoringModifiers:k isARepeat:NO keyCode:0]]; }
static void quit_end(void) { @autoreleasepool {
    ok(asked, @"Quit: a question during the work"); ok(!file_exists([big stringByAppendingString:@".lgm"]) && !temporary(big.stringByDeletingLastPathComponent), @"Quit: no result and no temporary file");
    printf("%d of %d tests are correct\n", count - bad, count); fflush(stdout); if (bad) _exit(1);
} }
static void t_quit(void) {
    NSData *b = web(100000, 7); NSMutableData *s = [NSMutableData new]; for (int i = 0; i < 20; i++) [s appendData:b];
    make(big = path(@"quit/big.log"), s); make(path(@"gui.conf"), data(@"level 9\nthreads 1\n")); atexit(quit_end);
    __block int at = 0; const double end = clock_now() + 20;
    [NSRunLoop.mainRunLoop addTimer:[NSTimer timerWithTimeInterval:.1 repeats:YES block:^(NSTimer *t) {
        (void)t; NSWindow *w;
        if (clock_now() > end) { printf("BAD  TIMEOUT: quit, step %d\n", at); fflush(stdout); _exit(1); }
        switch (at) {
        case 0: if ((w = window(@"% - logami"))) { if (find(w.contentView, NSButton.class, @"Pause", &(int){ 0 })) click(w, @"Pause"); else if (has(w, @"Paused")) { key(@"f"); at++; } } break;      /* in a pause, the work cannot end before Quit */
        case 1: if ((w = window(@"Search"))) { ok(1, @"menu: Command+F opens the search"); [w performClose:nil]; key(@","); at++; } break;
        case 2: if ((w = window(@"Options"))) { ok(1, @"menu: Command+, opens the options"); click(w, @"Cancel"); at++; [NSRunLoop.mainRunLoop addTimer:[NSTimer timerWithTimeInterval:.1 repeats:NO block:^(NSTimer *q) { (void)q; key(@"q"); }] forMode:NSRunLoopCommonModes]; } break;      /* its own timer: the question stops the timer that asks */
        case 3: if ((w = NSApp.modalWindow)) { asked = 1; at++; click(w, @"Stop and quit"); } break;
        }
    }] forMode:NSRunLoopCommonModes];
    app_start(1, @[big]);
}

int main(int argc, char **argv) {
    static const struct { const char *name; void (*f)(void); } t[] = { { "compress", t_compress }, { "folder", t_folder }, { "exists", t_exists }, { "damage", t_damage }, { "cancel", t_cancel }, { "search", t_search }, { "main", t_main }, { "quit", t_quit } };
    if (argc > 1 && !strcmp(argv[1], "--worker")) { child_follow(); return logami_main(argc - 1, argv + 1); }
    if (argc < 3 || argc > 4 || mkdir(argv[2], 0755)) { fprintf(stderr, "usage: mac-test logami NEW_FOLDER [GROUP]\n"); return 2; }
    @autoreleasepool {
        cli = @(realpath(argv[1], NULL)); root = @(realpath(argv[2], NULL)); trash = path(@"trash"); mkdir(trash.UTF8String, 0755);
        setenv("LOGAMI_GUI_CONF", path(@"gui.conf").UTF8String, 1); settings_load(); settings.close_when_done = 0;
        alarm(100);                                          /* the system stops the test if it hangs, so no window stays on the screen */
        [NSApplication sharedApplication]; NSApp.activationPolicy = NSApplicationActivationPolicyAccessory; [NSApp finishLaunching]; replace_system();
        for (size_t i = 0; i < sizeof t / sizeof *t; i++) if ((argc == 3 && t[i].f != t_quit) || !strcmp(argv[3], t[i].name)) t[i].f();
        [board releaseGlobally];
    }
    if (!count) { fprintf(stderr, "there is no test %s\n", argv[3]); return 2; }
    printf("%d of %d tests are correct\n", count - bad, count);
    return bad != 0;
}
