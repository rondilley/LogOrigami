/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The main window: the files of one folder, as in 7-Zip. A thread reads the totals at the end of each .lgm file. */
#include "win32.h"
#include <windowsx.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uxtheme.h>

typedef struct { wchar_t *name; uint64_t size; FILETIME time; DWORD attr; int icon, state, index; JobTotals t; } Item;   /* state: 1 has totals, 2 is not a good .lgm */
typedef struct { wchar_t *dir; wchar_t **name; int n; int id; HWND w; } Scan;
typedef struct { int id, i, good; JobTotals t; } Found;
enum { ID_LIST = 1, ID_BAR, ID_ADDRESS, ID_STATUS };
enum { C_NAME, C_SIZE, C_FULL, C_RATIO, C_LINES, C_TIME, C_INDEX, COLS };
#define SCAN_FOUND (WM_APP + 1)
#define MAIN_CLASS L"logami main"

static HWND win, list, bar, address, state_bar;
static HFONT font;
static HIMAGELIST images;
static wchar_t *dir;                                         /* "" shows the drives */
static FILETIME seen;                                       /* the time of the folder when the list was made */
static Item *item; static int items, sort_by, sort_down;
static LONG scan_id;

static const struct { int cmd; wchar_t glyph; const wchar_t *text; COLORREF color; } button[] = {
    { CMD_UP, 0xE74A, L"Up", RGB(90, 90, 90) }, { 0, 0, NULL, 0 },
    { CMD_COMPRESS, 0xE7B8, L"Compress", RGB(196, 110, 10) }, { CMD_EXTRACT, 0xE838, L"Extract", RGB(20, 120, 70) }, { CMD_TEST, 0xE73E, L"Test", RGB(20, 120, 70) }, { 0, 0, NULL, 0 },
    { CMD_SEARCH, 0xE721, L"Search", RGB(30, 90, 170) }, { CMD_INDEX, 0xE8FD, L"Index", RGB(30, 90, 170) }, { 0, 0, NULL, 0 },
    { CMD_RECOVER, 0xE90F, L"Recover", RGB(120, 70, 150) }, { CMD_INFO, 0xE946, L"Info", RGB(30, 90, 170) }, { CMD_DELETE, 0xE74D, L"Delete", RGB(180, 40, 40) }, { 0, 0, NULL, 0 }, { CMD_OPTIONS, 0xE713, L"Options", RGB(90, 90, 90) } };
#define BUTTONS (int)(sizeof button / sizeof *button)

/* ---- pictures of the buttons: characters of the icon font of Windows ---- */
static void make_images(void) {
    const int n = scaled(win, 24); HIGHCONTRASTW hc = { .cbSize = sizeof hc };
    HDC d = CreateCompatibleDC(NULL); const BITMAPINFO bi = { .bmiHeader = { .biSize = sizeof(BITMAPINFOHEADER), .biWidth = n, .biHeight = -n, .biPlanes = 1, .biBitCount = 32 } }; DWORD *px = NULL;
    HFONT f = CreateFontW(-n * 5 / 6, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe Fluent Icons"); wchar_t face[LF_FACESIZE] = L"";
    HGDIOBJ old = SelectObject(d, f);
    GetTextFaceW(d, LF_FACESIZE, face);
    if (wcscmp(face, L"Segoe Fluent Icons")) { f = CreateFontW(-n * 5 / 6, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe MDL2 Assets"); DeleteObject(SelectObject(d, f)); }   /* Windows 10 */
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0);
    HIMAGELIST l = ImageList_Create(n, n, ILC_COLOR32, BUTTONS, 0);
    for (int i = 0; i < BUTTONS; i++) {
        HBITMAP b = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0); RECT r = { 0, 0, n, n };
        if (!b) continue;
        HGDIOBJ o = SelectObject(d, b);
        SetBkColor(d, 0); SetTextColor(d, RGB(255, 255, 255));
        if (button[i].cmd) DrawTextW(d, &button[i].glyph, 1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOCLIP);
        GdiFlush();
        const COLORREF c = hc.dwFlags & HCF_HIGHCONTRASTON ? GetSysColor(COLOR_BTNTEXT) : button[i].color;
        for (int k = 0; k < n * n; k++) { const DWORD v = px[k] & 255; px[k] = v << 24 | (GetRValue(c) * v / 255) << 16 | (GetGValue(c) * v / 255) << 8 | GetBValue(c) * v / 255; }
        SelectObject(d, o); ImageList_Add(l, b, NULL); DeleteObject(b);
    }
    SelectObject(d, old); DeleteObject(f); DeleteDC(d);
    SendMessageW(bar, TB_SETIMAGELIST, 0, (LPARAM)l);
    if (images) ImageList_Destroy(images);
    images = l;
}
static void set_fonts(void) {
    HFONT f = ui_font(win, 0);
    SendMessageW(list, WM_SETFONT, (WPARAM)f, TRUE); SendMessageW(address, WM_SETFONT, (WPARAM)f, TRUE); SendMessageW(bar, WM_SETFONT, (WPARAM)f, TRUE); SendMessageW(state_bar, WM_SETFONT, (WPARAM)f, TRUE);
    if (font) DeleteObject(font);
    font = f;
    make_images();
    SendMessageW(bar, TB_SETBUTTONSIZE, 0, MAKELPARAM(scaled(win, 68), scaled(win, 50)));
    SendMessageW(bar, TB_AUTOSIZE, 0, 0);
}
static void place(void) {
    RECT r, b, s; GetClientRect(win, &r);
    SendMessageW(bar, TB_AUTOSIZE, 0, 0); SendMessageW(state_bar, WM_SIZE, 0, 0);
    GetWindowRect(bar, &b); GetWindowRect(state_bar, &s);
    const int top = b.bottom - b.top, h = scaled(win, 24), gap = scaled(win, 4), low = r.bottom - (s.bottom - s.top);
    MoveWindow(address, gap, top + gap, r.right - 2 * gap, h, TRUE);
    MoveWindow(list, 0, top + h + 2 * gap, r.right, low - top - h - 2 * gap > 0 ? low - top - h - 2 * gap : 0, TRUE);
}

/* ---- the list ---- */
static int order(const void *x, const void *y) {
    const Item *a = x, *b = y; const int fa = !(a->attr & FILE_ATTRIBUTE_DIRECTORY), fb = !(b->attr & FILE_ATTRIBUTE_DIRECTORY); int c = 0;
    if (fa != fb) return fa - fb;                            /* folders are first */
#define CMP(p, q) ((p) > (q) ? 1 : (p) < (q) ? -1 : 0)
    switch (sort_by) {
    case C_SIZE: c = CMP(a->size, b->size); break;
    case C_FULL: c = CMP(a->t.bytes, b->t.bytes); break;
    case C_RATIO: { const double p = a->size ? (double)a->t.bytes / (double)a->size : 0, q = b->size ? (double)b->t.bytes / (double)b->size : 0; c = CMP(p, q); break; }
    case C_LINES: c = CMP(a->t.lines, b->t.lines); break;
    case C_TIME: c = CompareFileTime(&a->time, &b->time); break;
    case C_INDEX: c = CMP(a->index, b->index); break;
    }
    if (!c) c = StrCmpLogicalW(a->name, b->name);
    return sort_down ? -c : c;
}
static wchar_t *full(int i) { return *dir ? join(dir, item[i].name) : copy_text(item[i].name); }
static void selected(Paths *l) { for (int i = -1; (i = ListView_GetNextItem(list, i, LVNI_SELECTED)) >= 0;) { wchar_t *p = full(i); paths_add(l, p); free(p); } }
static void show_state(void) {
    uint64_t size = 0; int n = 0, files = 0, lgm = 0; char a[32]; wchar_t t[128];
    const int some = ListView_GetSelectedCount(list) != 0;
    for (int i = 0; i < items; i++) if (!some || ListView_GetItemState(list, i, LVIS_SELECTED)) { n++; if (!(item[i].attr & FILE_ATTRIBUTE_DIRECTORY)) { files++; size += item[i].size; lgm += is_lgm(item[i].name); } }
    job_bytes(a, size);
    swprintf(t, 128, some ? L"%d selected, %hs" : L"%d items, %hs", n, a);
    SendMessageW(state_bar, SB_SETTEXTW, 0, (LPARAM)t);
    const int folders = n - files;
    SendMessageW(bar, TB_ENABLEBUTTON, CMD_COMPRESS, some && *dir && (files > lgm || folders)); SendMessageW(bar, TB_ENABLEBUTTON, CMD_EXTRACT, some && *dir && (lgm || folders));
    SendMessageW(bar, TB_ENABLEBUTTON, CMD_TEST, some && *dir && (lgm || folders)); SendMessageW(bar, TB_ENABLEBUTTON, CMD_INDEX, some && *dir && (lgm || folders));
    SendMessageW(bar, TB_ENABLEBUTTON, CMD_RECOVER, some && *dir && lgm); SendMessageW(bar, TB_ENABLEBUTTON, CMD_INFO, n == 1 && some); SendMessageW(bar, TB_ENABLEBUTTON, CMD_UP, *dir != 0); SendMessageW(bar, TB_ENABLEBUTTON, CMD_DELETE, some && *dir);
}
static void sort_items(void) {
    HWND h = ListView_GetHeader(list);
    qsort(item, (size_t)items, sizeof *item, order);
    for (int i = 0; i < COLS; i++) { HDITEMW d = { .mask = HDI_FORMAT }; SendMessageW(h, HDM_GETITEMW, (WPARAM)i, (LPARAM)&d); d.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN); if (i == sort_by) d.fmt |= sort_down ? HDF_SORTDOWN : HDF_SORTUP; SendMessageW(h, HDM_SETITEMW, (WPARAM)i, (LPARAM)&d); }
    InvalidateRect(list, NULL, FALSE);
}

/* ---- the thread for the totals. It uses names only, and the window finds the item again ---- */
static DWORD WINAPI scan_thread(void *v) {
    Scan *s = v;
    for (int i = 0; i < s->n; i++) {
        if (__atomic_load_n(&scan_id, __ATOMIC_RELAXED) == s->id) {
            wchar_t *p = join(s->dir, s->name[i]); char *u = utf8(p); Found f = { .id = s->id, .i = i };
            f.good = job_totals(u, &f.t);
            free(p); free(u);
            SendMessageW(s->w, SCAN_FOUND, (WPARAM)s->name[i], (LPARAM)&f);
        }
        free(s->name[i]);
    }
    free(s->name); free(s->dir); free(s);
    return 0;
}
static void scan_start(void) {
    Scan *s = need(calloc(1, sizeof *s));
    s->id = (int)InterlockedIncrement(&scan_id); s->dir = copy_text(dir); s->w = win; s->name = need(calloc((size_t)items + 1, sizeof *s->name));
    /* A read of a file that is only in the cloud starts its download. */
    for (int i = 0; i < items; i++) if (is_lgm(item[i].name) && !(item[i].attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN))) s->name[s->n++] = copy_text(item[i].name);
    HANDLE t = CreateThread(NULL, 0, scan_thread, s, 0, NULL);
    if (t) CloseHandle(t);
}
static void found(const wchar_t *name, const Found *f) {
    if (f->id != scan_id) return;
    for (int i = 0; i < items; i++) if (!wcscmp(item[i].name, name)) { item[i].t = f->t; item[i].state = f->good ? 1 : 2; ListView_RedrawItems(list, i, i); return; }
}

/* The shell functions can handle messages of the window. So the list on the screen must stay correct until the new one is complete. */
typedef struct { Item *p; int n, cap; } Items;
static int going;
static void show_items(Items l) {
    Item *old = item; const int n = items;
    ListView_SetItemCountEx(list, 0, 0);
    item = l.p; items = l.n;
    ListView_SetItemCountEx(list, items, 0);
    for (int i = 0; i < n; i++) free(old[i].name);
    free(old);
}
static void add_item(Items *l, const wchar_t *name, DWORD attr, uint64_t size, FILETIME t, const wchar_t *icon_of) {
    SHFILEINFOW si = { 0 };
    if (l->n == l->cap) { l->cap = l->cap * 2 + 64; l->p = need(realloc(l->p, (size_t)l->cap * sizeof *l->p)); }
    SHGetFileInfoW(icon_of ? icon_of : name, attr, &si, sizeof si, SHGFI_SYSICONINDEX | SHGFI_SMALLICON | (icon_of ? 0 : SHGFI_USEFILEATTRIBUTES));
    l->p[l->n++] = (Item){ .name = copy_text(name), .attr = attr, .size = size, .time = t, .icon = si.iIcon };
}
static FILETIME folder_time(const wchar_t *p) { WIN32_FILE_ATTRIBUTE_DATA a; return *p && GetFileAttributesExW(p, GetFileExInfoStandard, &a) ? a.ftLastWriteTime : (FILETIME){ 0 }; }
/* Shows a folder. select: the name of the item to select, or NULL */
static int go(const wchar_t *to, const wchar_t *select) {
    if (going || !win) return 0;
    wchar_t *d = need(malloc(PATH_ROOM * sizeof *d)); WIN32_FIND_DATAW f; HANDLE h = INVALID_HANDLE_VALUE;
    d[0] = 0;
    if (*to) {
        if (!GetFullPathNameW(to, PATH_ROOM, d, NULL)) d[0] = 0;
        size_t n = wcslen(d);
        if (n == 2 && d[1] == L':') { wcscat(d, L"\\"); n++; }
        if (n > 3 && d[n - 1] == L'\\') d[n - 1] = 0;
        wchar_t *all = join(d, L"*");
        h = FindFirstFileExW(all, FindExInfoBasic, &f, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
        const DWORD e = GetLastError();
        free(all);
        if (h == INVALID_HANDLE_VALUE && (e != ERROR_FILE_NOT_FOUND || !is_folder(d))) { free(d); say(win, TD_ERROR_ICON, L"Cannot open the folder", to); return 0; }
    }
    HCURSOR c = SetCursor(LoadCursorW(NULL, (PCWSTR)IDC_WAIT));
    Items l = { 0 }; const FILETIME time = folder_time(d);
    going = 1;
    if (!*d) {
        wchar_t s[512]; const DWORD n = GetLogicalDriveStringsW(511, s);
        for (wchar_t *p = s; p < s + n && *p; p += wcslen(p) + 1) add_item(&l, p, FILE_ATTRIBUTE_DIRECTORY, 0, (FILETIME){ 0 }, p);
    }
    if (h != INVALID_HANDLE_VALUE) {
        do if (wcscmp(f.cFileName, L".") && wcscmp(f.cFileName, L"..") && !(f.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN && f.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM))
            add_item(&l, f.cFileName, f.dwFileAttributes, (uint64_t)f.nFileSizeHigh << 32 | f.nFileSizeLow, f.ftLastWriteTime, NULL);
        while (FindNextFileW(h, &f));
        FindClose(h);
    }
    for (int i = 0; i < l.n; i++) if (is_lgm(l.p[i].name)) { wchar_t *p = join(d, l.p[i].name), *x = print_text(L"%ls.lgi", p); l.p[i].index = file_exists(x); free(p); free(x); }
    going = 0;
    if (!win) { for (int i = 0; i < l.n; i++) free(l.p[i].name); free(l.p); free(d); return 0; }      /* the window closed */
    free(dir); dir = d; seen = time;
    show_items(l);
    ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    sort_items();
    SetWindowTextW(address, *dir ? dir : L"Computer");
    wchar_t *t = print_text(L"%ls - logami", *dir ? base_name(dir) : L"Computer"); SetWindowTextW(win, t); free(t);
    int at = 0;
    if (select) for (int i = 0; i < items; i++) if (!_wcsicmp(item[i].name, select)) at = i;
    if (items) { ListView_SetItemState(list, at, LVIS_FOCUSED | (select ? LVIS_SELECTED : 0), LVIS_SELECTED | LVIS_FOCUSED); ListView_EnsureVisible(list, at, FALSE); }
    show_state(); SetCursor(c);
    scan_start();
    return 1;
}
static void refresh(void) {
    Paths keep = { 0 }; const int top = ListView_GetTopIndex(list);
    for (int i = -1; (i = ListView_GetNextItem(list, i, LVNI_SELECTED)) >= 0;) paths_add(&keep, item[i].name);
    wchar_t *d = copy_text(dir);
    if (!*d || is_folder(d)) go(d, NULL);
    for (int i = 0; i < items && keep.n; i++) for (int k = 0; k < keep.n; k++) if (!wcscmp(item[i].name, keep.p[k])) { ListView_SetItemState(list, i, LVIS_SELECTED, LVIS_SELECTED); break; }
    if (top > 0 && items) { ListView_EnsureVisible(list, items - 1, FALSE); ListView_EnsureVisible(list, top < items ? top : items - 1, FALSE); }
    paths_free(&keep); free(d); show_state();
}
void main_refresh(void) { if (win) refresh(); }
static void up(void) {
    if (!*dir) return;
    wchar_t *d = wcslen(dir) <= 3 ? copy_text(L"") : folder_of(dir), *was = *d ? copy_text(base_name(dir)) : copy_text(dir);
    go(d, was);
    free(d); free(was);
}
static void open_item(void) {
    const int i = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    if (i < 0) return;
    wchar_t *p = full(i);
    if (item[i].attr & FILE_ATTRIBUTE_DIRECTORY) go(p, NULL);
    else if (is_lgm(p)) { Paths l = { 0 }; paths_add(&l, p); search_window(win, &l, 1); paths_free(&l); }
    else ShellExecuteW(win, NULL, p, NULL, dir, SW_SHOWNORMAL);
    free(p);
}
static void info(void) {
    const int i = ListView_GetNextItem(list, -1, LVNI_SELECTED); char a[32], b[32], c[32], d[32];
    if (i < 0) return;
    const Item *k = item + i; wchar_t *p = full(i), *t;
    if (k->attr & FILE_ATTRIBUTE_DIRECTORY || !is_lgm(p)) { SHObjectProperties(win, SHOP_FILEPATH, p, NULL); free(p); return; }
    job_number(a, k->size); job_number(b, k->t.bytes); job_number(c, k->t.lines); job_number(d, k->t.blocks);
    if (k->state == 1) t = print_text(L"%ls\n\nCompressed: %hs bytes\nFull text: %hs bytes\nRatio: %.2f times smaller\nLines: %hs\nBlocks: %hs\nIndex: %ls\n\nThese numbers are from the end of the file. \"Test\" examines all data.", p, a, b, k->size ? (double)k->t.bytes / (double)k->size : 0, c, d, k->index ? L"yes" : L"no");
    else t = print_text(L"%ls\n\nCompressed: %hs bytes\n\n%ls", p, a, k->state ? L"The end of the file is not correct. The file is damaged, is not complete, or is not a .lgm file. \"Recover\" can possibly write its good blocks." : L"The totals are not known.");
    say(win, k->state == 2 ? TD_WARNING_ICON : TD_INFORMATION_ICON, base_name(p), t);      /* the list can change at this time: no pointers to it */
    free(p); free(t);
}
/* Moves the files to the recycle bin. Windows asks the user first. */
static void remove_files(const Paths *l) {
    size_t n = 1; for (int i = 0; i < l->n; i++) n += wcslen(l->p[i]) + 1;
    wchar_t *s = need(calloc(n, sizeof *s)), *o = s;
    for (int i = 0; i < l->n; i++) { wcscpy(o, l->p[i]); o += wcslen(o) + 1; }
    char c[32]; job_number(c, (uint64_t)l->n); wchar_t *t = l->n == 1 ? copy_text(l->p[0]) : print_text(L"%hs items in %ls", c, dir);
    if (ask(win, L"Move to the recycle bin?", t, L"Move")) { SHFILEOPSTRUCTW f = { .hwnd = win, .wFunc = FO_DELETE, .pFrom = s, .fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING }; SHFileOperationW(&f); refresh(); }
    free(t); free(s);
}
static void copy_paths(const Paths *l) {
    size_t n = 1; for (int i = 0; i < l->n; i++) n += wcslen(l->p[i]) + 2;
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n * sizeof(wchar_t)); wchar_t *o = g ? GlobalLock(g) : NULL;
    if (!o) return;
    *o = 0;
    for (int i = 0; i < l->n; i++) { if (i) wcscat(o, L"\r\n"); wcscat(o, l->p[i]); }
    GlobalUnlock(g);
    if (OpenClipboard(win)) { EmptyClipboard(); if (SetClipboardData(CF_UNICODETEXT, g)) g = NULL; CloseClipboard(); }
    if (g) GlobalFree(g);
}
static void command(int c) {
    Paths l = { 0 };
    if (*dir) selected(&l);
    switch (c) {
    case CMD_COMPRESS: case CMD_EXTRACT: case CMD_RECOVER: case CMD_TEST: case CMD_INDEX: case CMD_EXTRACT_HERE:
        if (!l.n && !pick(win, PICK_FILES, L"Select the files", dir, c != CMD_COMPRESS, &l)) break;
        if (c == CMD_COMPRESS) compress_dialog(win, &l);
        else if (c == CMD_TEST) test_files(win, &l);
        else if (c == CMD_INDEX) index_files(win, &l);
        else if (c == CMD_EXTRACT_HERE) extract_here(win, &l);
        else extract_dialog(win, &l, c == CMD_RECOVER);
        break;
    case CMD_SEARCH: search_window(win, &l, 0); break;
    case CMD_INFO: info(); break;
    case CMD_DELETE: if (l.n) remove_files(&l); break;
    case CMD_COPY_PATH: if (l.n) copy_paths(&l); break;
    case CMD_OPTIONS: options_dialog(win); break;
    case CMD_REFRESH: refresh(); break;
    case CMD_UP: up(); break;
    case CMD_OPEN: open_item(); break;
    case CMD_ALL: ListView_SetItemState(list, -1, LVIS_SELECTED, LVIS_SELECTED); break;
    case CMD_BROWSE: { Paths d = { 0 }; if (pick(win, PICK_FOLDER, L"Open a folder", dir, 0, &d)) go(d.p[0], NULL); paths_free(&d); break; }
    case CMD_ADDRESS: SetFocus(address); SendMessageW(address, EM_SETSEL, 0, -1); break;
    case CMD_ABOUT: about(win); break;
    case CMD_EXIT: DestroyWindow(win); break;
    }
    paths_free(&l);
}
static void context_menu(int x, int y) {
    HMENU h = CreatePopupMenu(); int files = 0, lgm = 0, folders = 0;
    for (int i = -1; (i = ListView_GetNextItem(list, i, LVNI_SELECTED)) >= 0;) { if (item[i].attr & FILE_ATTRIBUTE_DIRECTORY) folders++; else if (is_lgm(item[i].name)) lgm++; else files++; }
#define ADD(c, s) AppendMenuW(h, MF_STRING, c, s)
    if (files + lgm + folders) { ADD(CMD_OPEN, L"Open\tEnter"); SetMenuDefaultItem(h, CMD_OPEN, FALSE); }
    if (*dir) {
        if (files + folders) ADD(CMD_COMPRESS, L"Compress...\tCtrl+N");
        if (lgm + folders) { ADD(CMD_EXTRACT, L"Extract...\tCtrl+E"); ADD(CMD_EXTRACT_HERE, L"Extract here"); ADD(CMD_TEST, L"Test\tCtrl+T"); ADD(CMD_SEARCH, L"Search...\tCtrl+F"); ADD(CMD_INDEX, L"Make an index\tCtrl+I"); ADD(CMD_RECOVER, L"Recover..."); }
        if (files + lgm + folders) { AppendMenuW(h, MF_SEPARATOR, 0, NULL); ADD(CMD_COPY_PATH, L"Copy path\tCtrl+Shift+C"); ADD(CMD_DELETE, L"Delete\tDel"); ADD(CMD_INFO, L"Properties\tAlt+Enter"); }
    }
    if (!(files + lgm + folders)) { ADD(CMD_REFRESH, L"Refresh\tF5"); ADD(CMD_UP, L"Up\tBackspace"); }
    TrackPopupMenu(h, TPM_RIGHTBUTTON, x, y, 0, win, NULL);
    DestroyMenu(h);
}
static void show_cell(LVITEMW *l) {
    if (l->iItem < 0 || l->iItem >= items) { if (l->mask & LVIF_TEXT) l->pszText = (PWSTR)L""; return; }
    static wchar_t b[64]; const Item *k = item + l->iItem; const int is_dir = (k->attr & FILE_ATTRIBUTE_DIRECTORY) != 0; char t[32] = "";
    if (l->mask & LVIF_IMAGE) l->iImage = k->icon;
    if (!(l->mask & LVIF_TEXT)) return;
    if (l->iSubItem == C_NAME) { l->pszText = k->name; return; }
    switch (l->iSubItem) {
    case C_SIZE: if (!is_dir) job_bytes(t, k->size); break;
    case C_FULL: if (k->state == 1) job_bytes(t, k->t.bytes); else if (k->state == 2) strcpy(t, "damaged"); break;
    case C_RATIO: if (k->state == 1 && k->size) { swprintf(b, 64, L"%.1f", (double)k->t.bytes / (double)k->size); l->pszText = b; return; } break;
    case C_LINES: if (k->state == 1) job_number(t, k->t.lines); break;
    case C_INDEX: if (k->index) strcpy(t, "yes"); break;
    case C_TIME: {
        SYSTEMTIME s, u; wchar_t d[32] = L"", c[24] = L"";
        if (k->time.dwLowDateTime | k->time.dwHighDateTime && FileTimeToSystemTime(&k->time, &u) && SystemTimeToTzSpecificLocalTime(NULL, &u, &s)) {
            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &s, NULL, d, 32, NULL); GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &s, NULL, c, 24);
        }
        swprintf(b, 64, L"%ls %ls", d, c); l->pszText = b;
        return;
    }
    }
    swprintf(b, 64, L"%hs", t); l->pszText = b;
}
static LRESULT notify(const NMHDR *h, LPARAM b) {
    if (h->hwndFrom == list) switch (h->code) {
    case LVN_GETDISPINFOW: show_cell(&((NMLVDISPINFOW *)b)->item); break;
    case LVN_ITEMCHANGED: case LVN_ODSTATECHANGED: show_state(); break;
    case NM_DBLCLK: case NM_RETURN: if (GetKeyState(VK_MENU) >= 0) open_item(); break;
    case LVN_COLUMNCLICK: { const int c = ((NMLISTVIEW *)b)->iSubItem; sort_down = c == sort_by ? !sort_down : c && c != C_INDEX; sort_by = c; ListView_SetItemState(list, -1, 0, LVIS_SELECTED); sort_items(); break; }
    case LVN_KEYDOWN: switch (((NMLVKEYDOWN *)b)->wVKey) { case VK_BACK: up(); break; case VK_DELETE: command(CMD_DELETE); break; case 'A': if (GetKeyState(VK_CONTROL) < 0) command(CMD_ALL); break; } break;
    case LVN_ODFINDITEMW: {
        const NMLVFINDITEMW *f = (const NMLVFINDITEMW *)b; const size_t n = f->lvfi.psz ? wcslen(f->lvfi.psz) : 0;
        if (f->lvfi.flags & (LVFI_STRING | LVFI_PARTIAL)) for (int i = 0; i < items; i++) { const int k = (f->iStart + i) % items; if (!_wcsnicmp(item[k].name, f->lvfi.psz, n)) return k; }
        return -1;
    }
    }
    return 0;
}
static LRESULT CALLBACK address_proc(HWND w, UINT m, WPARAM a, LPARAM b, UINT_PTR id, DWORD_PTR x) {
    (void)id; (void)x;
    if (m == WM_KEYDOWN && a == VK_RETURN) {
        wchar_t *t = get_text(w, 0);
        if (!_wcsicmp(t, L"Computer") || !*t) go(L"", NULL);
        else if (!file_exists(t) || is_folder(t)) go(t, NULL);
        else { wchar_t *d = folder_of(t), *n = copy_text(base_name(t)); go(d, n); free(d); free(n); }
        SetFocus(list); free(t);
        return 0;
    }
    if (m == WM_KEYDOWN && a == VK_ESCAPE) { SetWindowTextW(w, *dir ? dir : L"Computer"); SetFocus(list); return 0; }
    if (m == WM_KEYDOWN && a == VK_TAB) { SetFocus(list); return 0; }
    if (m == WM_CHAR && (a == VK_RETURN || a == VK_ESCAPE || a == VK_TAB)) return 0;
    return DefSubclassProc(w, m, a, b);
}
static void create(HWND w) {
    static const struct { const wchar_t *s; int width; } col[COLS] = { { L"Name", 300 }, { L"Size", 80 }, { L"Full text", 80 }, { L"Ratio", 55 }, { L"Lines", 90 }, { L"Modified", 130 }, { L"Index", 50 } };
    SHFILEINFOW si;
    win = w;
    bar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE | TBSTYLE_FLAT | TBSTYLE_TRANSPARENT | CCS_TOP | CCS_NODIVIDER, 0, 0, 0, 0, w, (HMENU)ID_BAR, app, NULL);
    address = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0, w, (HMENU)ID_ADDRESS, app, NULL);
    list = CreateWindowExW(0, WC_LISTVIEWW, L"Files", WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS, 0, 0, 0, 0, w, (HMENU)ID_LIST, app, NULL);
    state_bar = CreateWindowExW(0, STATUSCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0, w, (HMENU)ID_STATUS, app, NULL);
    SetWindowSubclass(address, address_proc, 1, 0);
    SHAutoComplete(address, SHACF_FILESYS_DIRS);
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP | LVS_EX_INFOTIP);
    SetWindowTheme(list, L"Explorer", NULL);
    SendMessageW(list, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)SHGetFileInfoW(L"x.log", FILE_ATTRIBUTE_NORMAL, &si, sizeof si, SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES));
    for (int i = 0; i < COLS; i++) { const LVCOLUMNW c = { .mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT, .fmt = i && i != C_TIME && i != C_INDEX ? LVCFMT_RIGHT : LVCFMT_LEFT, .cx = scaled(w, col[i].width), .pszText = (PWSTR)col[i].s }; SendMessageW(list, LVM_INSERTCOLUMNW, (WPARAM)i, (LPARAM)&c); }
    SendMessageW(bar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    set_fonts();
    for (int i = 0; i < BUTTONS; i++) { const TBBUTTON b = { .iBitmap = i, .idCommand = button[i].cmd, .fsState = TBSTATE_ENABLED, .fsStyle = button[i].cmd ? BTNS_BUTTON : BTNS_SEP, .iString = (INT_PTR)button[i].text }; TBBUTTON s = b; if (!button[i].cmd) s.iBitmap = scaled(w, 8); SendMessageW(bar, TB_ADDBUTTONSW, 1, (LPARAM)&s); }
    SendMessageW(bar, TB_SETBUTTONSIZE, 0, MAKELPARAM(scaled(w, 68), scaled(w, 50)));
    DragAcceptFiles(w, TRUE);
}
static void dropped(HDROP h) {
    Paths l = { 0 }; const UINT n = DragQueryFileW(h, 0xFFFFFFFF, NULL, 0); wchar_t *p = need(malloc(PATH_ROOM * sizeof *p)); int lgm = 1;
    for (UINT i = 0; i < n; i++) if (DragQueryFileW(h, i, p, PATH_ROOM)) { paths_add(&l, p); lgm &= is_lgm(p); }
    DragFinish(h); free(p); SetForegroundWindow(win);
    if (l.n == 1 && is_folder(l.p[0])) go(l.p[0], NULL);
    else if (l.n && lgm) extract_dialog(win, &l, 0);
    else if (l.n) compress_dialog(win, &l);
    paths_free(&l);
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    switch (m) {
    case WM_CREATE: create(w); windows++; return 0;
    case WM_SIZE: place(); return 0;
    case WM_SETFOCUS: SetFocus(list); return 0;
    case WM_ACTIVATE: if (LOWORD(a) && dir && *dir) { const FILETIME t = folder_time(dir); if (CompareFileTime(&t, &seen)) PostMessageW(w, WM_COMMAND, CMD_REFRESH, 0); } break;
    case WM_COMMAND: command(LOWORD(a)); return 0;
    case WM_NOTIFY: return notify((const NMHDR *)b, b);
    case WM_CONTEXTMENU: if ((HWND)a == list) { int x = GET_X_LPARAM(b), y = GET_Y_LPARAM(b); if (b == -1) { POINT p = { scaled(w, 40), scaled(w, 40) }; ClientToScreen(list, &p); x = p.x; y = p.y; } context_menu(x, y); return 0; } break;
    case WM_DROPFILES: dropped((HDROP)a); return 0;
    case SCAN_FOUND: found((const wchar_t *)a, (const Found *)b); return 0;
    case WM_DPICHANGED: { const RECT *r = (const RECT *)b; set_fonts(); SetWindowPos(w, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); return 0; }
    case WM_SYSCOLORCHANGE: case WM_THEMECHANGED: make_images(); break;
    case WM_GETMINMAXINFO: ((MINMAXINFO *)b)->ptMinTrackSize = (POINT){ scaled(w, 480), scaled(w, 300) }; return 0;
    case WM_DESTROY: InterlockedIncrement(&scan_id); win = NULL; if (!--windows) PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, a, b);
}
HWND main_window(const wchar_t *path) {
    const WNDCLASSEXW c = { .cbSize = sizeof c, .lpfnWndProc = proc, .hInstance = app, .hIcon = LoadIconW(app, MAKEINTRESOURCEW(IDI_APP)), .hCursor = LoadCursorW(NULL, (PCWSTR)IDC_ARROW), .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1), .lpszMenuName = MAKEINTRESOURCEW(IDR_MAIN), .lpszClassName = MAIN_CLASS,
        .hIconSm = LoadImageW(app, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0) };
    RegisterClassExW(&c);
    dir = copy_text(L"");
    const UINT dpi = GetDpiForSystem();
    HWND w = CreateWindowExW(0, MAIN_CLASS, TITLE, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(860, (int)dpi, 96), MulDiv(560, (int)dpi, 96), NULL, NULL, app, NULL);
    if (!w) return NULL;
    ShowWindow(w, SW_SHOW);
    if (is_folder(path)) go(path, NULL);
    else { wchar_t *d = folder_of(path); if (!*path || !go(d, base_name(path))) go(L"", NULL); free(d); }
    SetFocus(list);
    return w;
}
