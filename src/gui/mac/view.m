/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Shows millions of lines. It draws only the visible lines, marks the search terms, and copies the selected lines.
   The scroll bars count lines and columns, not pixels: one view for all lines has too many pixels. */
#import "mac.h"

#define LINE_SHOWN 16384                         /* bytes of one line that it draws. Copy and Save use the full line. */

@implementation ResultView {
    NSScroller *bar_x, *bar_y; NSFont *font; double cw, ch;
    const JobText *t; const char *const *term; int terms, some; size_t a, b, lines;
    double x, y;                                 /* the first column and the first line. A part of a line is only for the wheel. */
}
- (instancetype)initWithFrame:(NSRect)r {
    if (!(self = [super initWithFrame:r])) return nil;
    font = [NSFont monospacedSystemFontOfSize:NSFont.smallSystemFontSize weight:NSFontWeightRegular];
    cw = [@"0" sizeWithAttributes:@{ NSFontAttributeName: font }].width; ch = ceil(font.ascender - font.descender + font.leading) + 2;
    const double z = [NSScroller scrollerWidthForControlSize:NSControlSizeRegular scrollerStyle:NSScrollerStyleLegacy];
    bar_x = [[NSScroller alloc] initWithFrame:NSMakeRect(0, 0, 100, z)]; bar_y = [[NSScroller alloc] initWithFrame:NSMakeRect(0, 0, z, 100)];
    for (NSScroller *s in @[bar_x, bar_y]) { s.scrollerStyle = NSScrollerStyleLegacy; s.target = self; s.action = @selector(scrolled:); [self addSubview:s]; }
    self.clipsToBounds = YES;
    self.accessibilityElement = YES; self.accessibilityRole = NSAccessibilityStaticTextRole; self.accessibilityLabel = @"Results";
    return self;
}
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)becomeFirstResponder { self.needsDisplay = YES; return YES; }
- (BOOL)resignFirstResponder { self.needsDisplay = YES; return YES; }
- (NSSize)area { return NSMakeSize(NSWidth(self.bounds) - NSWidth(bar_y.frame), NSHeight(self.bounds) - NSHeight(bar_x.frame)); }
- (double)rows { return MAX(1, floor(self.area.height / ch)); }
- (double)cols { return MAX(1, floor(self.area.width / cw)); }
- (double)widest { return t ? (double)MIN(t->widest, LINE_SHOWN) : 0; }
- (void)toX:(double)nx y:(double)ny {
    const double w = self.widest, n = (double)lines;
    x = MAX(0, MIN(nx, w - self.cols)); y = MAX(0, MIN(ny, n - self.rows));
    bar_x.enabled = w > self.cols; bar_y.enabled = n > self.rows;
    bar_x.knobProportion = bar_x.enabled ? self.cols / w : 1; bar_y.knobProportion = bar_y.enabled ? self.rows / n : 1;
    bar_x.doubleValue = bar_x.enabled ? x / (w - self.cols) : 0; bar_y.doubleValue = bar_y.enabled ? y / (n - self.rows) : 0;
    self.needsDisplay = YES;
}
- (void)setFrameSize:(NSSize)s {
    [super setFrameSize:s];
    const NSSize i = self.area;
    bar_y.frame = NSMakeRect(i.width, 0, NSWidth(bar_y.frame), MAX(0, i.height)); bar_x.frame = NSMakeRect(0, i.height, MAX(0, i.width), NSHeight(bar_x.frame));
    [self toX:x y:y];
}
- (void)scrolled:(NSScroller *)s {
    const int v = s == bar_y; const double page = v ? self.rows : self.cols; double *at = v ? &y : &x, to = *at;
    switch (s.hitPart) {
    case NSScrollerDecrementPage: to -= page; break;
    case NSScrollerIncrementPage: to += page; break;
    default: to = floor(s.doubleValue * ((v ? (double)lines : self.widest) - page) + .5);
    }
    if (v) [self toX:x y:to]; else [self toX:to y:y];
}
- (void)update {
    lines = t ? __atomic_load_n(&t->n, __ATOMIC_ACQUIRE) : 0;
    [self toX:x y:y];
}
- (void)show:(const JobText *)text terms:(const char *const *)list count:(int)n { t = text; term = list; terms = n; some = 0; a = b = 0; x = y = 0; [self update]; }

/* ---- draw ---- */
static int word(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
/* One line as valid UTF-8 in o: a tab goes to the next multiple of 8, and a control character shows as a point.
   at[i]: the position of column i. mark[i]: a term is there. */
- (int)columns:(const char *)p size:(size_t)n to:(char *)o at:(int *)at mark:(char *)mark {
    static char hit[LINE_SHOWN]; int k = 0, len = 0;
    memset(hit, 0, n);
    for (int i = 0; i < terms; i++) {
        const size_t m = strlen(term[i]);
        for (size_t s = 0; m && s + m <= n;) {
            const char *f = memchr(p + s, term[i][0], n - s - m + 1);
            if (!f) break;
            s = (size_t)(f - p);
            /* as the search: "22" is not in "220" */
            if (!memcmp(f, term[i], m) && !(s && word(f[0]) && word(f[-1])) && !(s + m < n && word(f[m - 1]) && word(f[m]))) { memset(hit + s, 1, m); s += m; } else s++;
        }
    }
#define COLUMN(text, bytes) (at[k] = len, mark[k++] = hit[i], memcpy(o + len, text, bytes), len += (int)(bytes))
    for (size_t i = 0; i < n;) {
        const unsigned char c = (unsigned char)p[i]; const size_t u = utf8_size(p + i, n - i);
        if (c == '\t') do COLUMN(" ", 1); while (k % 8);
        else if (c < 32 || c == 127) COLUMN("\302\267", 2);
        else if (u) COLUMN(p + i, u);
        else COLUMN("\357\277\275", 3);
        i += u ? u : 1;
    }
#undef COLUMN
    at[k] = len;
    return k;
}
- (void)drawRect:(NSRect)dirty {
    static int at[LINE_SHOWN * 8 + 1]; static char mark[LINE_SHOWN * 8 + 1], o[LINE_SHOWN * 8 + 8];
    const NSSize in = self.area; const int left = (int)x, cols = (int)self.cols + 2, focus = self.window.firstResponder == self && self.window.keyWindow; const size_t lo = MIN(a, b), hi = MAX(a, b), top = (size_t)y;
    (void)dirty;
    [NSColor.textBackgroundColor setFill]; NSRectFill(self.bounds);
    [NSGraphicsContext saveGraphicsState]; NSRectClip(NSMakeRect(0, 0, in.width, in.height));
    for (size_t i = top; i < lines; i++) {
        const double py = ((double)i - y) * ch; size_t n;
        if (py > in.height) break;
        const int title = (t->line[i] & JOB_TITLE) != 0, sel = some && i >= lo && i <= hi;
        if (sel || title) { [sel ? focus ? NSColor.selectedContentBackgroundColor : NSColor.unemphasizedSelectedContentBackgroundColor : NSColor.quaternaryLabelColor setFill]; NSRectFillUsingOperation(NSMakeRect(0, py, in.width, ch), NSCompositingOperationSourceOver); }
        const char *q = job_text_line(t, i, &n); const int k = [self columns:q size:MIN(n, LINE_SHOWN) to:o at:at mark:mark], end = MIN(k, left + cols);
        if (left >= end) continue;
        NSMutableAttributedString *s = [NSMutableAttributedString new]; NSColor *fg = sel && focus ? NSColor.alternateSelectedControlTextColor : NSColor.textColor;
        for (int e, c = left; c < end; c = e) {
            for (e = c + 1; e < end && mark[e] == mark[c]; ) e++;
            NSDictionary *d = mark[c] && !title && !sel ? @{ NSFontAttributeName: font, NSForegroundColorAttributeName: NSColor.blackColor, NSBackgroundColorAttributeName: [NSColor colorWithSRGBRed:1 green:.886 blue:.47 alpha:1] } : @{ NSFontAttributeName: font, NSForegroundColorAttributeName: fg };
            [s appendAttributedString:[[NSAttributedString alloc] initWithString:text_of(o + at[c], (size_t)(at[e] - at[c])) attributes:d]];
        }
        [s drawAtPoint:NSMakePoint(cw / 2, py + 1)];
    }
    [NSGraphicsContext restoreGraphicsState];
    [NSColor.separatorColor setFill]; NSFrameRectWithWidthUsingOperation(self.bounds, 1, NSCompositingOperationSourceOver);
}
- (id)accessibilityValue {
    NSMutableString *s = [NSMutableString new]; size_t n;
    for (size_t i = (size_t)y; i < lines && i <= (size_t)(y + self.rows); i++) { const char *p = job_text_line(t, i, &n); [s appendFormat:@"%@\n", text_of(p, MIN(n, LINE_SHOWN))]; }
    return s;
}

/* ---- copy and select ---- */
- (void)copyLines {
    if (!lines) return;
    const size_t lo = some ? MIN(a, b) : 0, hi = some ? MAX(a, b) : lines - 1; size_t size = 0, n;
    for (size_t i = lo; i <= hi; i++) { job_text_line(t, i, &n); size += n + 1; }
    if (size > 256u << 20) { say(self.window, @"There is too much text for the clipboard", @"Select fewer lines, or use \"Save results\"."); return; }
    NSMutableData *d = [NSMutableData dataWithCapacity:size];
    for (size_t i = lo; i <= hi; i++) { const char *p = job_text_line(t, i, &n); [d appendBytes:p length:n]; if (lo != hi) [d appendBytes:"\n" length:1]; }
    NSPasteboard *board = NSPasteboard.generalPasteboard;
    [board clearContents]; [board setString:text_of(d.bytes, d.length) forType:NSPasteboardTypeString];
}
- (void)copy:(id)sender { (void)sender; [self copyLines]; }
- (void)selectAll:(id)sender { (void)sender; if (lines) { a = 0; b = lines - 1; some = 1; self.needsDisplay = YES; } }
- (BOOL)validateMenuItem:(NSMenuItem *)i { (void)i; return lines != 0; }
- (void)selectLine:(double)i more:(int)more {
    if (!lines) return;
    const double rows = self.rows;
    b = i < 0 ? 0 : i >= (double)lines ? lines - 1 : (size_t)i;
    if (!more || !some) a = b;
    some = 1;
    [self toX:x y:(double)b < y ? (double)b : (double)b >= y + rows ? (double)b - rows + 1 : y];
}
- (void)keyDown:(NSEvent *)e {
    const int shift = (e.modifierFlags & NSEventModifierFlagShift) != 0, all = (e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) != 0; const double at = some ? (double)b : y, page = self.rows; NSString *c = e.charactersIgnoringModifiers;
    switch (c.length ? [c characterAtIndex:0] : 0) {
    case NSUpArrowFunctionKey: [self selectLine:all ? 0 : at - 1 more:shift]; break;
    case NSDownArrowFunctionKey: [self selectLine:all ? (double)lines - 1 : some ? at + 1 : at more:shift]; break;
    case NSPageUpFunctionKey: [self selectLine:at - page more:shift]; break;
    case NSPageDownFunctionKey: [self selectLine:at + page more:shift]; break;
    case NSHomeFunctionKey: [self toX:x y:0]; break;         /* on macOS, Home and End do not change the selection */
    case NSEndFunctionKey: [self toX:x y:(double)lines]; break;
    case NSLeftArrowFunctionKey: [self toX:all ? 0 : x - 8 y:y]; break;
    case NSRightArrowFunctionKey: [self toX:x + 8 y:y]; break;
    default: [super keyDown:e];
    }
}
- (double)lineAt:(NSEvent *)e { return floor(y + [self convertPoint:e.locationInWindow fromView:nil].y / ch); }
- (void)mouseDown:(NSEvent *)e { [self.window makeFirstResponder:self]; [self selectLine:[self lineAt:e] more:(e.modifierFlags & NSEventModifierFlagShift) != 0]; }
- (void)mouseDragged:(NSEvent *)e { [self selectLine:MAX(0, [self lineAt:e]) more:1]; }
- (void)scrollWheel:(NSEvent *)e { const int px = e.hasPreciseScrollingDeltas; [self toX:x - (px ? e.scrollingDeltaX / cw : e.scrollingDeltaX * 10) y:y - (px ? e.scrollingDeltaY / ch : e.scrollingDeltaY * 3)]; }
- (NSMenu *)menuForEvent:(NSEvent *)e {
    NSMenu *m = [NSMenu new]; (void)e;
    [self.window makeFirstResponder:self];
    [m addItemWithTitle:@"Copy lines" action:@selector(copy:) keyEquivalent:@""]; [m addItemWithTitle:@"Select all" action:@selector(selectAll:) keyEquivalent:@""];
    return m;
}
@end
