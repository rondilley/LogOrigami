/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The search window. It also shows the first lines of a file. A thread starts one worker for each file. */
#import "mac.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

#define PREVIEW_LINES 10000
@interface Find : NSObject <NSWindowDelegate, NSTableViewDataSource, NSTableViewDelegate>
@end
@implementation Find {
    @public
    NSWindow *w; ResultView *view; NSTableView *table; NSTextView *terms_text; NSButton *lines, *count, *summary, *use_index, *go, *save_button, *copy; NSTextField *status; NSProgressIndicator *spin; NSArray<NSControl *> *busy_off;
    NSMutableArray<NSString *> *list; Paths *run; JobOpt o; JobText text;
    char *terms; const char *term[JOB_TERMS]; int n, preview, busy, errors, has;
    NSTimer *timer; int save; NSString *save_name, *save_tmp;                      /* save: the file for the results, or -1 */
    pthread_mutex_t mu; Child c; int stop;                   /* mu: for c. stop 2: then close the window */
    uint64_t found, total; double start, seconds;
    int at;                                                  /* the file of this moment */
}
/* ---- the thread ---- */
typedef struct { __unsafe_unretained Find *f; const char *src; uint64_t found, total; int hit; char error[1024]; pthread_t id; } Errors;
static void message(void *v, char *line) {
    Errors *e = v; uint64_t a, b; const char *t, *p; unsigned long long x, y;
    if (job_message(line, &a, &b, &t)) return;
    if ((p = strrchr(t, ':')) && sscanf(p, ": %llu of %llu lines agree", &x, &y) == 2) {
        e->found = x; e->total = y; e->hit = 1;
        if (strchr(e->src, '\n')) e->error[0] = 0;           /* the first part of the name was not an error */
        return;
    }
    if (*t == ' ') return;                                   /* times */
    if (!e->error[0]) strlcpy(e->error, t, sizeof e->error);
}
static void *error_thread(void *v) { Errors *e = v; child_messages(&e->f->c, message, e); return NULL; }
static NSString *one_line(NSString *s) { return [s stringByReplacingOccurrencesOfString:@"\n" withString:@" "]; }
static void title(Find *f, NSString *s) { job_text_title(&f->text, one_line(s).UTF8String); }
static int stopped(Find *f) { return __atomic_load_n(&f->stop, __ATOMIC_ACQUIRE); }
static void kill_worker(Find *f) { pthread_mutex_lock(&f->mu); child_stop(&f->c); pthread_mutex_unlock(&f->mu); }
/* The bytes of P that contain N line ends, or all of them */
static size_t lines_of(const char *p, size_t k, size_t n) {
    for (size_t i = 0; i < k; i++) if (p[i] == '\n' && !--n) return i + 1;
    return k;
}
static void one_file(Find *f, NSString *path) {
    char b[1 << 16]; JobArgs a; Errors e = { .f = f, .src = path.UTF8String }; ssize_t k; int enough = 0;
    const int count = !f->preview && f->o.show == SHOW_AS_COUNT, window = f->save < 0;
    job_args(&a, &f->o, f->preview ? OP_PREVIEW : OP_SEARCH, e.src, NULL, f->term, f->n);
    if (window && !count && f->run.count > 1) title(f, path);
    pthread_mutex_lock(&f->mu);
    const int none = stopped(f); int x = none ? 0 : child_start(&f->c, &a, f->save);
    if (!none && !x && (x = pthread_create(&e.id, NULL, error_thread, &e))) { child_stop(&f->c); child_end(&f->c); }
    pthread_mutex_unlock(&f->mu);
    if (x) { f->errors++; if (window) title(f, text_f(@"Error: cannot start the work (%s): %@", strerror(x), path)); }
    if (none || x) return;
    const size_t first = f->text.n;
    while (window && ((k = read(f->c.out, b, sizeof b)) > 0 || (k < 0 && errno == EINTR)))
        if (k > 0 && !count && (!job_text_add(&f->text, b, f->preview ? lines_of(b, (size_t)k, PREVIEW_LINES - (f->text.n - first) + (size_t)f->text.open) : (size_t)k) || (f->preview && f->text.n - first >= PREVIEW_LINES))) { enough = 1; kill_worker(f); break; }
    pthread_join(e.id, NULL);
    child_wait(&f->c);
    pthread_mutex_lock(&f->mu); const int code = child_end(&f->c); pthread_mutex_unlock(&f->mu);
    if (window) job_text_end(&f->text);
    if (code <= 1 && e.hit) {
        f->found += e.found; f->total += e.total;
        if (count) { char q[32]; job_number(q, e.found); const char *l = one_line(text_f(@"%15s  %@", q, path)).UTF8String; job_text_add(&f->text, l, strlen(l)); job_text_end(&f->text); }
    }
    if ((f->preview ? code != 0 : code > 1) && !enough && !stopped(f)) { f->errors++; if (window) title(f, [@"Error: " stringByAppendingString:e.error[0] ? text_z(e.error) : path]); }
    else if (e.error[0] && window && !stopped(f)) title(f, [@"Note: " stringByAppendingString:text_z(e.error)]);        /* for example: the index is too old */
}
static double clock_now(void) { return NSProcessInfo.processInfo.systemUptime; }
static void find_thread(Find *f) {
    const double t = clock_now();
    for (NSUInteger i = 0; i < f->run.count && !stopped(f) && (f->save >= 0 || !f->text.full); i++) @autoreleasepool { __atomic_store_n(&f->at, (int)i, __ATOMIC_RELAXED); one_file(f, f->run[i]); }
    f->seconds = clock_now() - t;
    dispatch_async(dispatch_get_main_queue(), ^{ [f done]; });
}

/* ---- the window ---- */
- (NSInteger)numberOfRowsInTableView:(NSTableView *)t { (void)t; return (NSInteger)list.count; }
- (NSView *)tableView:(NSTableView *)t viewForTableColumn:(NSTableColumn *)k row:(NSInteger)i { return cell_new(t, k, list[(NSUInteger)i], nil); }
- (void)controls {
    for (NSControl *x in busy_off) x.enabled = !busy;
    go.title = busy ? @"Stop" : @"Search";
    save_button.enabled = !busy && has && text.n; copy.enabled = text.n != 0;
    if (busy) [spin startAnimation:nil]; else [spin stopAnimation:nil];
}
- (void)addFiles:(Paths *)l { for (NSString *s in l) if (![list containsObject:s]) [list addObject:s]; [table reloadData]; }
- (void)tick {
    [view update];
    status.stringValue = text_f(@"File %d of %d.  %@ lines.  Time %@", __atomic_load_n(&at, __ATOMIC_RELAXED) + 1, (int)run.count, number_text(__atomic_load_n(&text.n, __ATOMIC_ACQUIRE)), time_text(floor(clock_now() - start)));
}
- (void)start {
    __weak Find *me = self;
    stop = 0; errors = 0; found = total = 0; at = 0; busy = 1; start = clock_now();
    [self controls];
    timer = [NSTimer timerWithTimeInterval:.1 repeats:YES block:^(NSTimer *t) { (void)t; [me tick]; }]; [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
    busy_begin(self, ^{ [me stopWork:1]; });
    [NSThread detachNewThreadWithBlock:^{ find_thread(self); }];
}
- (void)search:(int)first {
    const char *q[JOB_TERMS]; char *u = strdup(terms_text.string.UTF8String); const int k = first ? 0 : job_terms(u, q); NSIndexSet *s = table.selectedRowIndexes;
    if (!list.count || (k <= 0 && !first)) {
        free(u);
        if (!list.count) { say(w, @"There are no files", @"Use \"Add\" to select compressed files (.lgm)."); return; }
        [w makeFirstResponder:terms_text];
        if (k == -1) say(w, @"There are too many search terms", @"The maximum is 16.");
        else if (k == -2) say(w, @"A search term is too long", @"The maximum is 250 bytes.");
        else say(w, @"There is no search term", @"Write a word, a number, an address, or a text.");
        return;
    }
    [view show:NULL terms:NULL count:0];
    job_text_free(&text); free(terms);
    terms = u; n = k; memcpy(term, q, sizeof q[0] * (size_t)k); preview = first; has = 1;
    o = settings; o.use_index = is_on(use_index); o.show = is_on(count) ? SHOW_AS_COUNT : is_on(summary) ? SHOW_AS_SUMMARY : SHOW_AS_LINES;
    if (!first && (o.show != settings.show || o.use_index != settings.use_index)) { settings.show = o.show; settings.use_index = o.use_index; settings_save(); }
    run = s.count ? [list objectsAtIndexes:s] : [list copy];
    if (first) run = @[run[0]];
    [view show:&text terms:term count:n];
    [self start];
}
/* Closes the file and gives it its name. Returns 0 or errno. */
- (int)saveEnd:(int)good error:(int)error {
    if (close(save) && good) { good = 0; error = errno; }
    save = -1;
    if (good && (error = put_file(save_tmp, save_name, 1))) good = 0;
    if (!good) unlink(save_tmp.UTF8String);
    save_name = save_tmp = nil;
    return good ? 0 : error ? error : EIO;
}
- (void)done {
    NSString *e = errors ? text_f(@"  Files with an error: %d.", errors) : @"";
    [timer invalidate]; timer = nil; busy = 0;
    [view update];
    if (save >= 0) {
        const int bad = [self saveEnd:!stop && !errors error:0];
        status.stringValue = !bad ? @"The results are in the file." : stop ? @"Cancelled. No file was written." : @"Error. No file was written.";
    } else if (preview) status.stringValue = text_f(@"%@ lines%@%@", number_text(text.n), text.n >= PREVIEW_LINES ? @" from the start of the file. There can be more." : @": the full file.", e);
    else if (stop && !total) status.stringValue = text_f(@"Stopped.%@", e);
    else status.stringValue = text_f(@"%@%@ of %@ lines agree.  Time %@.%@%@", stop ? @"Stopped.  " : @"", number_text(found), number_text(total), time_text(seconds), e, text.full ? @"  The window is full: it shows only the first results. Save results writes all of them." : @"");
    [self controls]; busy_end(self);
    if (stop == 2) [w close];
}
static int write_all(int fd, const char *p, size_t n) {
    while (n) { const ssize_t k = write(fd, p, MIN(n, (size_t)1 << 24)); if (k < 0 && errno == EINTR) continue; if (k <= 0) return errno ? errno : EIO; p += k; n -= (size_t)k; }
    return 0;
}
- (void)saveTo:(NSString *)p {
    int bad = 0;
    if (busy) return;
    for (NSString *s in run) if (same_file(p, s)) { say(w, @"This is a source file", @"Select a different name."); return; }
    /* The system dialog asked the user before it accepted the name of a file that exists. */
    save_name = p; save_tmp = text_f(@"%@.%d.tmp", p, getpid());
    if ((save = open(save_tmp.UTF8String, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666)) < 0) { bad = errno; save_name = save_tmp = nil; }
    else if (text.full && !preview && o.show == SHOW_AS_LINES) { [self start]; return; }      /* the window does not have all lines: search again */
    else {
        /* The lines as they are. The names of the files are not part of the lines of a log. */
        const int all = !preview && o.show != SHOW_AS_LINES;
        for (size_t i = 0, k; i < text.n && !bad; i = k) {
            k = i + 1;
            if (!all && text.line[i] & JOB_TITLE) continue;
            while (k < text.n && (all || !(text.line[k] & JOB_TITLE))) k++;
            const size_t from = text.line[i] & ~JOB_TITLE, to = k < text.n ? text.line[k] & ~JOB_TITLE : text.size;
            bad = write_all(save, text.p + from, to - from);
        }
        bad = [self saveEnd:!bad error:bad];
    }
    if (bad) say(w, @"Cannot write the file", text_f(@"%@\n%s", p, strerror(bad))); else status.stringValue = @"The results are in the file.";
}
- (void)save:(id)sender { __weak Find *me = self; (void)sender; pick(w, PICK_SAVE, @"Save the results", [run[0].stringByDeletingLastPathComponent stringByAppendingPathComponent:@"results.txt"], 0, ^(Paths *l) { [me saveTo:l[0]]; }); }
- (void)stopWork:(int)how { if (!busy) return; __atomic_store_n(&stop, how, __ATOMIC_RELEASE); kill_worker(self); }
- (void)go:(id)sender { (void)sender; if (busy) [self stopWork:1]; else [self search:0]; }
- (void)firstLines:(id)sender { (void)sender; [self search:1]; }
- (void)add:(id)sender { __weak Find *me = self; (void)sender; pick(w, PICK_FILES, @"Add compressed files", list.firstObject, 1, ^(Paths *l) { Find *f = me; if (f && !f->busy) [f addFiles:l]; }); }
- (void)remove:(id)sender { (void)sender; [list removeObjectsAtIndexes:table.selectedRowIndexes]; [table reloadData]; }
- (void)makeIndex:(id)sender { (void)sender; if (list.count) work_now(w, list, OP_INDEX); }
- (void)options:(id)sender { (void)sender; options_window(); }
- (void)copyResults:(id)sender { (void)sender; [view copyLines]; }
- (void)show:(id)sender { (void)sender; }                    /* the same action and view make a group of the three buttons */
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)d { return busy || w.attachedSheet || !dropped_files(d).count ? NSDragOperationNone : NSDragOperationCopy; }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)d { Paths *l = lgm_files(dropped_files(d)); if (busy) return NO; [self addFiles:l]; return l.count != 0; }
- (BOOL)windowShouldClose:(NSWindow *)x { (void)x; if (!busy) return YES; [self stopWork:2]; return NO; }
- (void)dealloc { job_text_free(&text); free(terms); pthread_mutex_destroy(&mu); }

- (void)open:(Paths *)files preview:(int)first {
    static const Column col[] = { { "Compressed files", 0, 0 } };
    list = [NSMutableArray new]; save = -1; c = NO_CHILD; pthread_mutex_init(&mu, NULL);
    table = table_new([NSTableView new], col, 1, self); table.allowsMultipleSelection = YES;
    terms_text = text_new(1); terms_text.accessibilityLabel = @"Search terms"; view = [[ResultView alloc] initWithFrame:NSMakeRect(0, 0, 900, 300)];
    lines = [NSButton radioButtonWithTitle:@"Lines" target:self action:@selector(show:)]; count = [NSButton radioButtonWithTitle:@"Number of lines" target:self action:@selector(show:)]; summary = [NSButton radioButtonWithTitle:@"Templates" target:self action:@selector(show:)];
    (settings.show == SHOW_AS_COUNT ? count : settings.show == SHOW_AS_SUMMARY ? summary : lines).state = NSControlStateValueOn; use_index = check_new(@"Use the index", settings.use_index);
    go = button_new(@"Search", self, @selector(go:)); go.keyEquivalent = @"\r"; go.keyEquivalentModifierMask = NSEventModifierFlagCommand; go.toolTip = @"Command+Return";
    NSButton *first_lines = button_new(@"First lines", self, @selector(firstLines:)), *opt = button_new(@"Options...", self, @selector(options:)), *plus = button_new(@"Add...", self, @selector(add:)), *minus = button_new(@"Remove", self, @selector(remove:)), *index = button_new(@"Make index", self, @selector(makeIndex:));
    copy = button_new(@"Copy", self, @selector(copyResults:)); save_button = button_new(@"Save results...", self, @selector(save:)); status = path_label(@"Write the search terms, then select Search."); status.lineBreakMode = NSLineBreakByTruncatingTail;
    spin = [NSProgressIndicator new]; spin.style = NSProgressIndicatorStyleSpinning; spin.controlSize = NSControlSizeSmall; spin.displayedWhenStopped = NO;
    busy_off = @[plus, minus, index, first_lines, opt, lines, count, summary, use_index];

    NSScrollView *a = scrolled(table, 120), *b = scrolled(terms_text, 100);
    NSStackView *left = [NSStackView stackViewWithViews:@[a, row_new(@[plus, minus, index, space_new()])]], *mid = [NSStackView stackViewWithViews:@[label_new(@"Search terms, one on each line:"), b, label_new(@"A line must contain all terms, as full words or values.")]];
    NSStackView *show = [NSStackView stackViewWithViews:@[lines, count, summary, use_index]], *act = [NSStackView stackViewWithViews:@[go, first_lines, opt, spin]];
    for (NSStackView *s in @[left, mid, show, act]) { s.orientation = NSUserInterfaceLayoutOrientationVertical; s.alignment = NSLayoutAttributeLeading; s.spacing = 6; }
    [show setCustomSpacing:14 afterView:summary]; act.alignment = NSLayoutAttributeWidth;
    for (NSView *v in left.arrangedSubviews) [v.widthAnchor constraintEqualToAnchor:left.widthAnchor].active = YES;
    [b.widthAnchor constraintEqualToAnchor:mid.widthAnchor].active = YES;
    for (NSStackView *s in @[show, act]) [s setHuggingPriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView *top = row_new(@[left, mid, show, act]); top.alignment = NSLayoutAttributeTop; top.spacing = 14;
    [left.widthAnchor constraintEqualToAnchor:mid.widthAnchor].active = YES; [view setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationVertical]; [view.heightAnchor constraintGreaterThanOrEqualToConstant:120].active = YES;
    w = window_new(@"Search", page_new(@[top, view, row_new(@[status, copy, save_button])]), 1); w.delegate = self; w.contentMinSize = NSMakeSize(820, 380); [w setContentSize:NSMakeSize(980, 640)]; w.initialFirstResponder = terms_text;
    [w registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    [self addFiles:lgm_files(files)]; [self controls];
    present(w, nil, self);
    if (first && list.count) [self search:1];
}
@end
void search_window(Paths *files, int preview) { [[Find new] open:files preview:preview]; }
