/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Shows millions of lines. It draws only the visible lines, marks the search terms, and copies the selected lines. */
#include "win32.h"
#include <windowsx.h>
#include <stdlib.h>

#define LINE_SHOWN 16384                         /* bytes of one line that it draws. Copy and Save use the full line. */
typedef struct { const JobText *t; const char *const *term; int terms, drag; HFONT font; int cw, ch, top, left; size_t a, b, lines; int some; } View;

static View *view(HWND w) { return (View *)GetWindowLongPtrW(w, GWLP_USERDATA); }
static void set_font(HWND w, View *v) {
    HDC d = GetDC(w); TEXTMETRICW m;
    if (v->font) DeleteObject(v->font);
    v->font = ui_font(w, 1);
    HGDIOBJ old = SelectObject(d, v->font);
    GetTextMetricsW(d, &m);
    SelectObject(d, old); ReleaseDC(w, d);
    v->cw = m.tmAveCharWidth > 0 ? m.tmAveCharWidth : 8; v->ch = m.tmHeight + 2;
}
static void bars(HWND w, View *v) {
    RECT r; GetClientRect(w, &r);
    const size_t wide_line = v->t ? v->t->widest : 0;
    const int rows = r.bottom / v->ch, cols = r.right / v->cw, widest = (int)(wide_line > LINE_SHOWN ? LINE_SHOWN : wide_line);
    SCROLLINFO s = { .cbSize = sizeof s, .fMask = SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL, .nMax = v->lines ? (int)v->lines - 1 : 0, .nPage = (UINT)(rows > 0 ? rows : 1), .nPos = v->top };
    v->top = SetScrollInfo(w, SB_VERT, &s, TRUE);
    s.nMax = widest; s.nPage = (UINT)(cols > 0 ? cols : 1); s.nPos = v->left;
    v->left = SetScrollInfo(w, SB_HORZ, &s, TRUE);
}
void view_update(HWND w) {
    View *v = view(w);
    const size_t n = v->t ? __atomic_load_n(&v->t->n, __ATOMIC_ACQUIRE) : 0, was = v->lines;
    RECT r; GetClientRect(w, &r);
    v->lines = n;
    bars(w, v);
    if (was <= (size_t)v->top + (size_t)(r.bottom / v->ch) + 1 || n < was) InvalidateRect(w, NULL, FALSE);
}
void view_set(HWND w, const JobText *t, const char *const *term, int terms) {
    View *v = view(w);
    v->t = t; v->term = term; v->terms = terms; v->top = v->left = v->some = 0; v->a = v->b = v->lines = 0;
    view_update(w);
    InvalidateRect(w, NULL, FALSE);
}
static int word(char c) { return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z'); }
/* UTF-8 to columns: a tab goes to the next multiple of 8, and a control character shows as a point. mark[i]: a term is there. */
static int columns(const View *v, const char *p, size_t n, wchar_t *o, char *mark) {
    static char hit[LINE_SHOWN]; int k = 0;
    memset(hit, 0, n);
    for (int i = 0; i < v->terms; i++) {
        const size_t m = strlen(v->term[i]);
        for (size_t at = 0; m && at + m <= n;) {
            const char *f = memchr(p + at, v->term[i][0], n - at - m + 1);
            if (!f) break;
            at = (size_t)(f - p);
            /* as the search: "22" is not in "220" */
            if (!memcmp(f, v->term[i], m) && !(at && word(f[0]) && word(f[-1])) && !(at + m < n && word(f[m - 1]) && word(f[m]))) { memset(hit + at, 1, m); at += m; } else at++;
        }
    }
    for (size_t i = 0; i < n;) {
        const unsigned char c = (unsigned char)p[i]; const int len = c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        if (c == '\t') do { o[k] = L' '; mark[k++] = hit[i]; } while (k % 8);
        else if (c < 32 || c == 127) { o[k] = 0xB7; mark[k++] = hit[i]; }
        else if (c < 128) { o[k] = c; mark[k++] = hit[i]; }
        else {
            const int got = i + (size_t)len <= n ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, p + i, len, o + k, 2) : 0;
            if (got) { for (int j = 0; j < got; j++) mark[k++] = hit[i]; i += (size_t)len; continue; }
            o[k] = 0xFFFD; mark[k++] = hit[i];
        }
        i++;
    }
    return k;
}
static void paint(HWND w, View *v) {
    static wchar_t o[LINE_SHOWN * 8 + 8]; static char mark[LINE_SHOWN * 8 + 8];
    PAINTSTRUCT ps; HDC d = BeginPaint(w, &ps); RECT r; GetClientRect(w, &r);
    HGDIOBJ old = SelectObject(d, v->font);
    const int rows = r.bottom / v->ch + 1, cols = r.right / v->cw + 2, pad = v->cw / 2, focus = GetFocus() == w;
    for (int y = 0; y <= rows; y++) {
        const size_t i = (size_t)v->top + (size_t)y; RECT l = { 0, y * v->ch, r.right, (y + 1) * v->ch };
        if (l.top >= ps.rcPaint.bottom || l.bottom <= ps.rcPaint.top) continue;
        const int in = i < v->lines, title = in && v->t->line[i] & JOB_TITLE, sel = in && v->some && i >= (v->a < v->b ? v->a : v->b) && i <= (v->a < v->b ? v->b : v->a);
        const COLORREF back = GetSysColor(sel ? focus ? COLOR_HIGHLIGHT : COLOR_BTNFACE : title ? COLOR_BTNFACE : COLOR_WINDOW), text = GetSysColor(sel && focus ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT);
        SetBkColor(d, back); SetTextColor(d, text);
        ExtTextOutW(d, 0, 0, ETO_OPAQUE, &l, NULL, 0, NULL);
        if (!in) continue;
        size_t n; const char *p = job_text_line(v->t, i, &n);
        const int k = columns(v, p, n > LINE_SHOWN ? LINE_SHOWN : n, o, mark);
        for (int c = v->left; c < k && c < v->left + cols;) {
            int e = c; const int m = !title && mark[c];
            while (e < k && e < v->left + cols && (!title && mark[e]) == m) e++;
            SetBkColor(d, m && !sel ? RGB(255, 226, 120) : back); SetTextColor(d, m && !sel ? RGB(0, 0, 0) : text);
            TextOutW(d, pad + (c - v->left) * v->cw, l.top + 1, o + c, e - c);
            c = e;
        }
    }
    SelectObject(d, old); EndPaint(w, &ps);
}
static void copy(HWND w, const View *v) {
    if (!v->lines) return;
    size_t a = 0, b = v->lines - 1, size = 1, n;
    if (v->some) { a = v->a < v->b ? v->a : v->b; b = v->a < v->b ? v->b : v->a; }
    for (size_t i = a; i <= b; i++) { job_text_line(v->t, i, &n); size += n + 2; }
    if (size > 256u << 20) { say(w, TD_WARNING_ICON, L"There is too much text for the clipboard", L"Select fewer lines, or use \"Save results\"."); return; }
    char *s = malloc(size), *o = s;
    if (!s) return;
    for (size_t i = a; i <= b; i++) {
        const char *p = job_text_line(v->t, i, &n);
        for (size_t k = 0; k < n; k++) *o++ = p[k] ? p[k] : ' ';
        if (a != b) { *o++ = '\r'; *o++ = '\n'; }
    }
    *o = 0;
    const int k = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0); HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (size_t)k * sizeof(wchar_t));
    if (g) { MultiByteToWideChar(CP_UTF8, 0, s, -1, GlobalLock(g), k); GlobalUnlock(g); }
    if (g && OpenClipboard(w)) { EmptyClipboard(); if (SetClipboardData(CF_UNICODETEXT, g)) g = NULL; CloseClipboard(); }
    if (g) GlobalFree(g);
    free(s);
}
static void scroll(HWND w, View *v, int top, int left) {
    v->top = top < 0 ? 0 : top; v->left = left < 0 ? 0 : left;
    bars(w, v); InvalidateRect(w, NULL, FALSE);
}
static void on_scroll(HWND w, View *v, int bar, int code) {
    SCROLLINFO s = { .cbSize = sizeof s, .fMask = SIF_ALL };
    GetScrollInfo(w, bar, &s);
    int p = s.nPos;
    switch (code) {
    case SB_LINEUP: p -= bar == SB_VERT ? 1 : 4; break;
    case SB_LINEDOWN: p += bar == SB_VERT ? 1 : 4; break;
    case SB_PAGEUP: p -= (int)s.nPage; break;
    case SB_PAGEDOWN: p += (int)s.nPage; break;
    case SB_THUMBTRACK: case SB_THUMBPOSITION: p = s.nTrackPos; break;
    case SB_TOP: p = 0; break;
    case SB_BOTTOM: p = s.nMax; break;
    default: return;
    }
    if (bar == SB_VERT) scroll(w, v, p, v->left); else scroll(w, v, v->top, p);
}
static void select_line(HWND w, View *v, long long i, int more) {
    RECT r; GetClientRect(w, &r);
    if (!v->lines) return;
    const int rows = r.bottom / v->ch > 1 ? r.bottom / v->ch : 1;
    v->b = i < 0 ? 0 : i >= (long long)v->lines ? v->lines - 1 : (size_t)i;
    if (!more || !v->some) v->a = v->b;
    v->some = 1;
    scroll(w, v, (int)v->b < v->top ? (int)v->b : (int)v->b >= v->top + rows ? (int)v->b - rows + 1 : v->top, v->left);
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    View *v = view(w);
    if (m == WM_NCCREATE) { SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)need(calloc(1, sizeof *v))); return DefWindowProcW(w, m, a, b); }
    if (!v) return DefWindowProcW(w, m, a, b);
    const int shift = GetKeyState(VK_SHIFT) < 0, ctrl = GetKeyState(VK_CONTROL) < 0;
    switch (m) {
    case WM_CREATE: case WM_DPICHANGED_AFTERPARENT: set_font(w, v); bars(w, v); return 0;
    case WM_NCDESTROY: DeleteObject(v->font); free(v); SetWindowLongPtrW(w, GWLP_USERDATA, 0); return 0;
    case WM_PAINT: paint(w, v); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: bars(w, v); InvalidateRect(w, NULL, FALSE); return 0;
    case WM_SETFOCUS: case WM_KILLFOCUS: InvalidateRect(w, NULL, FALSE); return 0;
    case WM_GETDLGCODE: return DLGC_WANTARROWS;
    case WM_VSCROLL: on_scroll(w, v, SB_VERT, LOWORD(a)); return 0;
    case WM_HSCROLL: on_scroll(w, v, SB_HORZ, LOWORD(a)); return 0;
    case WM_MOUSEWHEEL: if (shift) scroll(w, v, v->top, v->left - GET_WHEEL_DELTA_WPARAM(a) / 12); else scroll(w, v, v->top - GET_WHEEL_DELTA_WPARAM(a) / 40, v->left); return 0;
    case WM_MOUSEHWHEEL: scroll(w, v, v->top, v->left + GET_WHEEL_DELTA_WPARAM(a) / 12); return 0;
    case WM_LBUTTONDOWN: SetFocus(w); SetCapture(w); v->drag = 1; select_line(w, v, (long long)v->top + GET_Y_LPARAM(b) / v->ch, shift); return 0;
    case WM_MOUSEMOVE: if (v->drag) { const int y = GET_Y_LPARAM(b); select_line(w, v, y < 0 ? (long long)v->top - 1 : (long long)v->top + y / v->ch, 1); } return 0;
    case WM_LBUTTONUP: if (v->drag) { v->drag = 0; ReleaseCapture(); } return 0;
    case WM_CAPTURECHANGED: v->drag = 0; return 0;
    case WM_KEYDOWN: {
        RECT r; GetClientRect(w, &r);
        const long long at = v->some ? (long long)v->b : v->top, page = r.bottom / v->ch;
        switch (a) {
        case VK_UP: select_line(w, v, at - 1, shift); break;
        case VK_DOWN: select_line(w, v, v->some ? at + 1 : at, shift); break;
        case VK_PRIOR: select_line(w, v, at - page, shift); break;
        case VK_NEXT: select_line(w, v, at + page, shift); break;
        case VK_HOME: if (ctrl) select_line(w, v, 0, shift); else scroll(w, v, v->top, 0); break;
        case VK_END: if (ctrl) select_line(w, v, (long long)v->lines - 1, shift); break;
        case VK_LEFT: scroll(w, v, v->top, v->left - 8); break;
        case VK_RIGHT: scroll(w, v, v->top, v->left + 8); break;
        case 'A': if (ctrl && v->lines) { v->a = 0; v->b = v->lines - 1; v->some = 1; InvalidateRect(w, NULL, FALSE); } break;
        case 'C': if (ctrl) copy(w, v); break;
        }
        return 0;
    }
    case WM_CONTEXTMENU: {
        HMENU h = CreatePopupMenu(); POINT p = { GET_X_LPARAM(b), GET_Y_LPARAM(b) };
        AppendMenuW(h, MF_STRING, 1, v->some ? L"Copy the selected lines\tCtrl+C" : L"Copy all lines\tCtrl+C"); AppendMenuW(h, MF_STRING, 2, L"Select all\tCtrl+A");
        if (b == -1) { p = (POINT){ 8, 8 }; ClientToScreen(w, &p); }
        const int c = TrackPopupMenu(h, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, w, NULL);
        DestroyMenu(h);
        if (c == 1) copy(w, v);
        if (c == 2 && v->lines) { v->a = 0; v->b = v->lines - 1; v->some = 1; InvalidateRect(w, NULL, FALSE); }
        return 0;
    }
    case VIEW_COPY: copy(w, v); return 0;
    }
    return DefWindowProcW(w, m, a, b);
}
void view_register(void) {
    const WNDCLASSEXW c = { .cbSize = sizeof c, .lpfnWndProc = proc, .hInstance = app, .hCursor = LoadCursorW(NULL, (PCWSTR)IDC_ARROW), .lpszClassName = VIEW_CLASS };
    RegisterClassExW(&c);
}
