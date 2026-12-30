/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The window that does the work: one worker process for each file, one after the other. A thread starts the workers and
   reads their messages. The result goes to a temporary file, which gets its name only at the end. Thus Cancel and an
   error do not change a file that was there before.
   The thread sends each event to the window in sequence, and waits only for the answer to "begin". */
#import "mac.h"
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

enum { WAITS, WORKS, GOOD, DAMAGE, BAD, SKIPPED, STOPPED };
enum { SKIP, WRITE, REPLACE };                               /* the answer to "begin" */
#define LOG_MAX ((size_t)1 << 20)                            /* a damaged file can have very many messages */
#define CELLS 7
static NSString *const state_text[] = { @"", @"In work", @"OK", @"Damaged: good blocks written", @"Error", @"Skipped", @"Cancelled" };
static NSString *const op_text[] = { @"Compress", @"Extract", @"Test", @"Recover", @"Index" };

@implementation Work
@end
Work *work_new(int op, NSString *src, NSString *dst) { Work *k = [Work new]; k.op = op; k.follow = !src; k.src = src; k.dst = dst; return k; }

@interface Line : NSObject { @public NSString *cell[CELLS]; NSMutableString *log; int state; } @end
@implementation Line
@end

@interface Run : NSObject <NSWindowDelegate, NSTableViewDataSource, NSTableViewDelegate>
@end
@implementation Run {
    @public
    NSWindow *w, *question; NSTextField *name, *status; NSProgressIndicator *bar; NSTableView *table; NSTextView *log; NSButton *pause, *cancel, *close, *all;
    NSArray<Work *> *l; NSArray<Line *> *line; JobOpt o; int exists, now, busy, failed; NSTimer *timer; id<NSObject> activity;
    pthread_mutex_t mu; Child c;                             /* mu: for c */
    dispatch_semaphore_t answered; int answer, stop;
    uint64_t total, before, size, at;                        /* bytes: all files, the files before this one, this file, its position */
    double start, paused_at, paused, started;                /* seconds. started: the file in work, without the pauses */
}
static double clock_now(void) { return NSProcessInfo.processInfo.systemUptime; }
static int stopped(Run *r) { return __atomic_load_n(&r->stop, __ATOMIC_ACQUIRE); }
static void on_window(void (^f)(void)) { dispatch_async(dispatch_get_main_queue(), f); }

/* ---- the thread ---- */
typedef struct { __unsafe_unretained Run *r; int i; size_t sent; } Reader;
static void send_log(Run *r, int i, NSString *s) { on_window(^{ [r add:s to:i]; }); }
static void message(void *v, char *text) {
    Reader *q = v; uint64_t at, size; const char *t; Run *const r = q->r; const int i = q->i;
    if (job_message(text, &at, &size, &t)) { __atomic_store_n(&r->at, at, __ATOMIC_RELAXED); return; }
    if ((q->sent += strlen(t) + 1) < LOG_MAX) @autoreleasepool { send_log(r, i, text_z(t)); }
}
static int do_one(Run *r, int i, int how) {
    Work *const k = r->l[(NSUInteger)i]; NSString *tmp = nil; JobArgs a; Reader q = { r, i, 0 };
    if (k.dst) {
        NSString *d = k.dst.stringByDeletingLastPathComponent; NSError *e;
        if (![NSFileManager.defaultManager createDirectoryAtPath:d withIntermediateDirectories:YES attributes:nil error:&e]) { send_log(r, i, text_f(@"Cannot make the folder %@: %@", d, e.localizedDescription)); return BAD; }
        for (int n = 0; !tmp || file_exists(tmp); n++) tmp = text_f(@"%@.%d-%d.tmp", k.dst, getpid(), n);
    }
    NSString *src = k.src; job_args(&a, &r->o, k.op, src.UTF8String, tmp.UTF8String, NULL, 0);
    pthread_mutex_lock(&r->mu);
    const int none = stopped(r), e = none ? 0 : child_start(&r->c, &a, -1);
    pthread_mutex_unlock(&r->mu);
    int state = none ? STOPPED : BAD;
    if (e) send_log(r, i, text_f(@"Cannot start the work: %s", strerror(e)));
    if (!none && !e) {
        child_messages(&r->c, message, &q);
        child_wait(&r->c);
        pthread_mutex_lock(&r->mu); const int code = child_end(&r->c); pthread_mutex_unlock(&r->mu);
        /* The result can be complete although the user selected Cancel. Then keep it. */
        state = !code ? GOOD : stopped(r) ? STOPPED : k.op == OP_RECOVER && tmp && file_size(tmp) ? DAMAGE : BAD;
        if (state == BAD && code >= 256) send_log(r, i, text_f(@"The system stopped the work: %s", strsignal(code - 256)));
        if (state == BAD && k.op == OP_DECOMPRESS) send_log(r, i, @"No file was written. If the file has damage, \"Recover\" can write its good blocks.");
    }
    if (tmp && (state == GOOD || state == DAMAGE)) {
        const int x = put_file(tmp, k.dst, how == REPLACE);
        if (x) { send_log(r, i, text_f(@"Cannot write %@: %s", k.dst, strerror(x))); state = BAD; }
    }
    if (tmp && state != GOOD && state != DAMAGE && unlink(tmp.UTF8String) && errno != ENOENT) send_log(r, i, text_f(@"Cannot remove %@: %s", tmp, strerror(errno)));
    return state;
}
static void work_thread(Run *r) {
    for (int i = 0; i < (int)r->l.count; i++) @autoreleasepool {
        int state = STOPPED;
        if (!stopped(r)) {
            on_window(^{ [r begin:i]; });
            dispatch_semaphore_wait(r->answered, DISPATCH_TIME_FOREVER);
            /* the window wrote the state before the answer */
            state = r->answer ? do_one(r, i, r->answer) : r->line[(NSUInteger)i]->state == BAD ? BAD : stopped(r) ? STOPPED : SKIPPED;
        }
        on_window(^{ [r ended:i state:state]; });
    }
    on_window(^{ [r done]; });
}

/* ---- the window ---- */
- (double)clock { return (paused_at > 0 ? paused_at : clock_now()) - start - paused; }
- (void)cell:(int)i :(int)k set:(NSString *)s { line[(NSUInteger)i]->cell[k] = s; [table reloadDataForRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)i] columnIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)k]]; }
- (NSInteger)numberOfRowsInTableView:(NSTableView *)t { (void)t; return (NSInteger)line.count; }
- (NSView *)tableView:(NSTableView *)t viewForTableColumn:(NSTableColumn *)k row:(NSInteger)i { return cell_new(t, k, line[(NSUInteger)i]->cell[k.identifier.intValue], nil); }
- (void)tableViewSelectionDidChange:(NSNotification *)n { (void)n; [self showLog]; }
- (void)showLog { const NSInteger i = table.selectedRow; NSString *s = i >= 0 ? line[(NSUInteger)i]->log : nil; log.string = s ? s : @""; }
- (void)select:(int)i { [table selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)i] byExtendingSelection:NO]; [table scrollRowToVisible:i]; }
- (void)add:(NSString *)s to:(int)i { Line *x = line[(NSUInteger)i]; if (!x->log) x->log = [NSMutableString new]; [x->log appendFormat:@"%@\n", s]; }
- (void)reply:(int)how { answer = how; dispatch_semaphore_signal(answered); }
- (void)refuse:(NSString *)why { [self add:why to:now]; line[(NSUInteger)now]->state = BAD; [self reply:SKIP]; }
- (void)go:(int)how {
    Work *k = l[(NSUInteger)now];
    size = file_size(k.src); line[(NSUInteger)now]->state = WORKS; started = self.clock;
    [self cell:now :6 set:state_text[WORKS]]; [self cell:now :2 set:bytes_text(size)]; [self select:now];
    name.stringValue = k.dst ? text_f(@"%@: %@  >  %@", op_text[k.op], k.src, k.dst) : text_f(@"%@: %@", op_text[k.op], k.src);
    [self reply:how];
}
/* The result file is there, and the user decided. */
- (void)decided:(int)how {
    Work *k = l[(NSUInteger)now];
    if (how == EXISTS_REPLACE) { [self go:REPLACE]; return; }
    if (how == EXISTS_SKIP) { [self add:@"Skipped: the file exists." to:now]; [self reply:SKIP]; return; }
    NSString *d = k.dst, *n = nil; NSRange r = [d.lastPathComponent rangeOfString:@"." options:NSBackwardsSearch]; const NSUInteger b = d.length - d.lastPathComponent.length, stem = r.location != NSNotFound && r.location ? b + r.location : d.length;
    for (int i = 2; !n || file_exists(n); i++) n = text_f(@"%@ (%d)%@", [d substringToIndex:stem], i, [d substringFromIndex:stem]);
    k.dst = n;
    [self go:WRITE];
}
- (void)questionEnd:(NSButton *)b {
    const int how = (int)b.tag;
    if (!question) return;
    if (all && is_on(all) && how != EXISTS_ASK) exists = how;
    dismiss(question); question = nil;
    if (how == EXISTS_ASK) { __atomic_store_n(&stop, 1, __ATOMIC_RELEASE); [self reply:SKIP]; } else [self decided:how];
}
- (void)ask {
    Work *k = l[(NSUInteger)now]; NSMutableArray *b = [NSMutableArray arrayWithObject:space_new()], *v = [NSMutableArray new]; NSTextField *h = label_new(@"A file with this name exists");
    static const struct { const char *s, *key; int how; } x[] = { { "Cancel", "\033", EXISTS_ASK }, { "Keep both", "", EXISTS_RENAME }, { "Replace", "", EXISTS_REPLACE }, { "Skip", "\r", EXISTS_SKIP } };
    for (int i = 0; i < 4; i++) { NSButton *q = button_new(@(x[i].s), self, @selector(questionEnd:)); q.tag = x[i].how; q.keyEquivalent = @(x[i].key); [b addObject:q]; }
    h.font = [NSFont boldSystemFontOfSize:NSFont.systemFontSize]; all = l.count > 1 ? check_new(@"Do this for all files", 0) : nil;
    [v addObjectsFromArray:@[h, path_label(k.dst), label_new(bytes_text(file_size(k.dst)))]]; if (all) [v addObject:all];
    [v addObject:row_new(b)];
    NSView *p = page_new(v); [p.widthAnchor constraintEqualToConstant:500].active = YES;
    question = window_new(@"logami", p, 0); present(question, w, question);
}
- (void)begin:(int)i {
    Work *k = l[(NSUInteger)i];
    now = i; __atomic_store_n(&at, 0, __ATOMIC_RELAXED);
    if (stopped(self)) { [self reply:SKIP]; return; }
    if (k.follow) {                                          /* the index of the result before this one */
        if (line[(NSUInteger)i - 1]->state != GOOD) { [self add:@"Skipped: there is no new compressed file." to:i]; [self reply:SKIP]; return; }
        k.src = l[(NSUInteger)i - 1].dst; k.dst = [k.src stringByAppendingString:@".lgi"];
        [self cell:i :0 set:k.src.lastPathComponent];
    }
    if (!k.dst || !file_exists(k.dst)) [self go:WRITE];
    else if (same_file(k.src, k.dst)) [self refuse:@"The result has the same name as the source file."];
    else if (is_folder(k.dst)) [self refuse:@"The name of the result is a folder."];
    else if (k.op == OP_INDEX && is_file(k.dst) && job_is_index(k.dst.UTF8String)) [self go:REPLACE];
    else if (exists == EXISTS_ASK) [self ask];
    else [self decided:exists];
}
- (void)ended:(int)i state:(int)state {
    Work *k = l[(NSUInteger)i]; JobTotals t;
    line[(NSUInteger)i]->state = state; [self cell:i :6 set:state_text[state]];
    failed += state == BAD || state == DAMAGE;
    if (k.op != OP_INDEX) before += size;
    size = 0; __atomic_store_n(&at, 0, __ATOMIC_RELAXED);
    if (state == GOOD || state == DAMAGE) {
        const uint64_t in = file_size(k.src); uint64_t out = k.dst ? file_size(k.dst) : 0;
        if (k.op == OP_TEST && job_totals(k.src.UTF8String, &t)) out = t.bytes;
        const uint64_t big = k.op == OP_COMPRESS ? in : out, small = k.op == OP_COMPRESS ? out : in;
        [self cell:i :3 set:bytes_text(out)];
        if (k.op != OP_INDEX && small) [self cell:i :4 set:text_f(@"%.1f", (double)big / (double)small)];
        [self cell:i :5 set:time_text(self.clock - started)];
    }
    if (table.selectedRow == i) [self showLog];
}
- (void)tick {
    const int indexing = l[(NSUInteger)now].op == OP_INDEX; const uint64_t ready = before + (indexing ? 0 : __atomic_load_n(&at, __ATOMIC_RELAXED)); const double s = self.clock, part = total ? MIN(1, (double)ready / (double)total) : 0;
    if (bar.indeterminate != indexing) { bar.indeterminate = indexing; if (indexing) [bar startAnimation:nil]; else [bar stopAnimation:nil]; }
    bar.doubleValue = part;
    NSString *left = ready && s > 1 ? text_f(@", remaining %@", time_text(floor(s * (double)(total - MIN(ready, total)) / (double)ready + .5))) : @"";
    status.stringValue = text_f(@"File %d of %d.  %@ of %@.  Time %@%@.  %@/s%@", now + 1, (int)l.count, bytes_text(ready), bytes_text(total), time_text(floor(s)), left, bytes_text(s > .2 ? (uint64_t)((double)ready / s) : 0), paused_at > 0 ? @".  Paused" : @"");
    w.title = text_f(@"%d%% - logami", (int)(part * 100));
}
- (void)pauseWork:(id)sender {
    (void)sender;
    if (!busy) return;
    pthread_mutex_lock(&mu); child_pause(&c, !(paused_at > 0)); const int is = c.paused; pthread_mutex_unlock(&mu);
    if (is && !(paused_at > 0)) paused_at = clock_now();
    if (!is && paused_at > 0) { paused += clock_now() - paused_at; paused_at = 0; }
    pause.title = is ? @"Continue" : @"Pause";
}
- (void)done {
    int n[7] = { 0 }, first = -1; const double s = self.clock; const int stops = stopped(self);
    busy = 0; [timer invalidate]; timer = nil; [NSProcessInfo.processInfo endActivity:activity];
    for (int i = 0; i < (int)line.count; i++) { const int x = line[(NSUInteger)i]->state; n[x]++; if (first < 0 && (x == BAD || x == DAMAGE)) first = i; }
    status.stringValue = text_f(@"%@  %d OK, %d with an error, %d skipped, %d cancelled.  Time %@", stops ? @"Cancelled." : failed ? @"Done, with errors." : @"Done.", n[GOOD], n[BAD] + n[DAMAGE], n[SKIPPED], n[STOPPED], time_text(s));
    w.title = stops ? @"Cancelled - logami" : failed ? @"Errors - logami" : @"Done - logami";
    [bar stopAnimation:nil]; bar.indeterminate = NO; if (!stops) bar.doubleValue = 1;
    pause.enabled = NO; cancel.title = @"Close"; cancel.keyEquivalent = @"\r";
    if (first >= 0) [self select:first];
    [self showLog]; main_refresh(); busy_end(self);
    if (!failed && !stops && is_on(close)) dismiss(w);
}
/* Cancel, or the close button. The window stays open until the work stops, and shows the result. */
- (void)cancelWork {
    if (!busy) return;
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    pthread_mutex_lock(&mu); child_stop(&c); pthread_mutex_unlock(&mu);
    if (question) [self questionEnd:nil];
}
- (void)cancelOrClose:(id)sender { (void)sender; if (busy) [self cancelWork]; else dismiss(w); }
- (BOOL)windowShouldClose:(NSWindow *)x { (void)x; if (!busy) return YES; [self cancelWork]; return NO; }
- (void)closeChanged:(id)sender { (void)sender; settings.close_when_done = is_on(close); settings_save(); }
- (void)dealloc { pthread_mutex_destroy(&mu); }
- (void)start:(NSArray<Work *> *)list opt:(const JobOpt *)opt exists:(int)how {
    static const Column col[CELLS] = { { "File", 0, 0 }, { "Work", 75, 0 }, { "Size", 80, 1 }, { "Result", 80, 1 }, { "Ratio", 60, 1 }, { "Time", 65, 1 }, { "Status", 190, 0 } };
    NSMutableArray *x = [NSMutableArray new];
    l = list; o = *opt; exists = how; c = NO_CHILD; answered = dispatch_semaphore_create(0); pthread_mutex_init(&mu, NULL);
    for (Work *k in l) {
        Line *i = [Line new]; i->cell[0] = k.src.lastPathComponent; i->cell[1] = op_text[k.op]; [x addObject:i];
        if (k.src && k.op != OP_INDEX) total += file_size(k.src);
    }
    line = x;
    name = path_label(@" "); status = path_label(@" "); status.lineBreakMode = NSLineBreakByTruncatingTail; status.font = [NSFont monospacedDigitSystemFontOfSize:NSFont.systemFontSize weight:NSFontWeightRegular];
    bar = [NSProgressIndicator new]; bar.indeterminate = NO; bar.maxValue = 1;
    table = table_new([NSTableView new], col, CELLS, self); log = text_new(0); log.accessibilityLabel = @"Messages";
    pause = button_new(@"Pause", self, @selector(pauseWork:)); cancel = button_new(@"Cancel", self, @selector(cancelOrClose:)); cancel.keyEquivalent = @"\033";
    close = check_new(@"Close this window if there is no error", settings.close_when_done); close.target = self; close.action = @selector(closeChanged:);
    NSScrollView *s = scrolled(log, 90); [s.heightAnchor constraintLessThanOrEqualToConstant:160].active = YES;
    NSView *p = page_new(@[name, bar, status, scrolled(table, 160), s, row_new(@[close, space_new(), pause, cancel])]);
    w = window_new(@"logami", p, 1); w.delegate = self; w.contentMinSize = NSMakeSize(640, 380); [w setContentSize:NSMakeSize(840, 460)];
    start = clock_now(); busy = 1;
    /* without this, macOS can slow down or sleep during long work */
    activity = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiated reason:@"logami work"];
    __weak Run *me = self;
    timer = [NSTimer timerWithTimeInterval:.1 repeats:YES block:^(NSTimer *t) { (void)t; [me tick]; }]; [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
    busy_begin(self, ^{ [me cancelWork]; });
    present(w, nil, self);                                   /* no owner: this window continues when a different window closes */
    [NSThread detachNewThreadWithBlock:^{ work_thread(self); }];
}
@end
void run_works(NSArray<Work *> *l, const JobOpt *o, int exists) { if (l.count) [[Run new] start:l opt:o exists:exists]; }
