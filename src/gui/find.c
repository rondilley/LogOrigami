/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The search window. It also shows the first lines of a file. A thread starts one worker for each file. */
#include "win32.h"
#include <windowsx.h>
#include <stdio.h>
#include <stdlib.h>
#include <shellapi.h>

#define PREVIEW_LINES 10000
#define FIND_DONE (WM_APP + 1)
typedef struct {
    HWND w, view; Paths files, run; JobOpt o; JobText text;
    char *terms; const char *term[JOB_TERMS]; int n, preview, busy, errors, has;
    HANDLE thread, save; wchar_t *save_name, *save_tmp;
    CRITICAL_SECTION cs; Child c; LONG stop;
    uint64_t found, lines; ULONGLONG start; double seconds;
    int at;                                                  /* the file of this moment */
} Find;

static void text_free(JobText *t) { if (t->p) VirtualFree(t->p, 0, MEM_RELEASE); if (t->line) VirtualFree(t->line, 0, MEM_RELEASE); *t = (JobText){ 0 }; }

/* ---- the thread ---- */
typedef struct { Find *f; const char *src; uint64_t found, lines; int hit; char error[1024]; } Errors;
static void message(void *v, char *line) {
    Errors *e = v; uint64_t a, b; const char *t; unsigned long long x, y;
    if (job_message(line, &a, &b, &t)) return;
    const size_t k = strlen(e->src);
    if (!strncmp(t, e->src, k) && sscanf(t + k, ": %llu of %llu lines agree", &x, &y) == 2) { e->found = x; e->lines = y; e->hit = 1; return; }
    if (*t == ' ') return;                                   /* times */
    if (!e->error[0]) snprintf(e->error, sizeof e->error, "%s", t);
}
static DWORD WINAPI error_thread(void *v) { Errors *e = v; child_messages(&e->f->c, message, e); return 0; }
static void title(Find *f, const char *a, const char *b) {
    const size_t n = strlen(a) + strlen(b) + 1; char *t = need(malloc(n));
    snprintf(t, n, "%s%s", a, b); job_text_title(&f->text, t); free(t);
}
static int stopped(Find *f) { return __atomic_load_n(&f->stop, __ATOMIC_RELAXED) != 0; }
static void one_file(Find *f, const wchar_t *path) {
    char *src = utf8(path), b[1 << 16]; JobArgs a; Errors e = { .f = f, .src = src }; DWORD k; size_t n = 0; int enough = 0;
    const int count = !f->preview && f->o.show == SHOW_AS_COUNT;
    job_args(&a, &f->o, f->preview ? OP_PREVIEW : OP_SEARCH, src, NULL, f->term, f->n);
    if (!f->save && !count && f->run.n > 1) title(f, src, "");
    EnterCriticalSection(&f->cs);
    const int runs = !stopped(f) && child_start(&f->c, &a, f->save);
    LeaveCriticalSection(&f->cs);
    if (!runs) { if (!stopped(f)) { if (!f->save) title(f, "Error: cannot start the work: ", src); f->errors++; } free(src); return; }
    HANDLE t = CreateThread(NULL, 0, error_thread, &e, 0, NULL);
    need(t);
    const size_t first = f->text.n;
    if (!f->save) while (ReadFile(f->c.out, b + n, (DWORD)(sizeof b - 1 - n), &k, NULL) && k) {
        if (count) { n += k; if (n >= 64) n = 64; continue; }
        if (!job_text_add(&f->text, b, k) || (f->preview && f->text.n - first >= PREVIEW_LINES)) { enough = 1; EnterCriticalSection(&f->cs); child_stop(&f->c); LeaveCriticalSection(&f->cs); break; }
    }
    WaitForSingleObject(t, INFINITE); CloseHandle(t);
    WaitForSingleObject(f->c.process, INFINITE);
    EnterCriticalSection(&f->cs); const int code = child_end(&f->c); LeaveCriticalSection(&f->cs);
    if (!f->save) job_text_end(&f->text);
    if (code <= 1 && e.hit) {
        f->found += e.found; f->lines += e.lines;
        if (count) { char c[32], o[64]; job_number(c, e.found); snprintf(o, sizeof o, "%15s  ", c); const size_t s = strlen(o) + strlen(src) + 2; char *l = need(malloc(s)); snprintf(l, s, "%s%s\n", o, src); job_text_add(&f->text, l, strlen(l)); free(l); }
    }
    const int bad = f->preview ? code != 0 : code > 1;
    if (bad && !enough && !stopped(f)) { f->errors++; if (!f->save) title(f, "Error: ", e.error[0] ? e.error : src); }
    else if (e.error[0] && !f->save && !stopped(f)) title(f, "Note: ", e.error);        /* for example: the index is too old */
    free(src);
}
static DWORD WINAPI find_thread(void *v) {
    Find *f = v; LARGE_INTEGER a, b, q;
    QueryPerformanceFrequency(&q); QueryPerformanceCounter(&a);
    for (int i = 0; i < f->run.n && !stopped(f) && (f->save || !f->text.full); i++) { __atomic_store_n(&f->at, i, __ATOMIC_RELAXED); one_file(f, f->run.p[i]); }
    QueryPerformanceCounter(&b);
    f->seconds = (double)(b.QuadPart - a.QuadPart) / (double)q.QuadPart;
    PostMessageW(f->w, FIND_DONE, 0, 0);
    return 0;
}

/* ---- the window ---- */
static void status(Find *f, const char *s) { set_text(f->w, IDC_STATUS, s); }
static void controls(Find *f) {
    static const int id[] = { IDC_ADD, IDC_REMOVE, IDC_MAKE_INDEX, IDC_PREVIEW, IDC_FILES, IDC_TERMS, IDC_LINES, IDC_COUNT, IDC_SUMMARY, IDC_USE_INDEX, CMD_OPTIONS };
    for (size_t i = 0; i < sizeof id / sizeof *id; i++) EnableWindow(GetDlgItem(f->w, id[i]), !f->busy);
    SetDlgItemTextW(f->w, IDOK, f->busy ? L"&Stop" : L"&Search");
    EnableWindow(GetDlgItem(f->w, IDC_SAVE), !f->busy && f->has && f->text.n); EnableWindow(GetDlgItem(f->w, IDC_COPY), f->text.n != 0);
    ShowWindow(GetDlgItem(f->w, IDC_BAR), f->busy ? SW_SHOW : SW_HIDE); SendDlgItemMessageW(f->w, IDC_BAR, PBM_SETMARQUEE, (WPARAM)f->busy, 0);
}
static void show_files(Find *f) {
    HWND l = GetDlgItem(f->w, IDC_FILES); HDC d = GetDC(l); HGDIOBJ old = SelectObject(d, (HFONT)SendMessageW(l, WM_GETFONT, 0, 0)); int widest = 0;
    SendMessageW(l, WM_SETREDRAW, FALSE, 0); SendMessageW(l, LB_RESETCONTENT, 0, 0);
    for (int i = 0; i < f->files.n; i++) {
        SIZE s; SendMessageW(l, LB_ADDSTRING, 0, (LPARAM)f->files.p[i]);
        if (i < 1000 && GetTextExtentPoint32W(d, f->files.p[i], (int)wcslen(f->files.p[i]), &s) && s.cx > widest) widest = s.cx;
    }
    SelectObject(d, old); ReleaseDC(l, d);
    SendMessageW(l, LB_SETHORIZONTALEXTENT, (WPARAM)widest + 8, 0); SendMessageW(l, WM_SETREDRAW, TRUE, 0); InvalidateRect(l, NULL, TRUE);
}
static void add_files(Find *f, const Paths *l) {
    for (int i = 0; i < l->n; i++) { int is = 0; for (int k = 0; k < f->files.n && f->files.n < 5000; k++) is |= !_wcsicmp(f->files.p[k], l->p[i]); if (!is) paths_add(&f->files, l->p[i]); }
    show_files(f);
}
static void start(Find *f) {
    f->stop = 0; f->errors = 0; f->found = f->lines = 0; f->at = 0; f->busy = 1; f->start = GetTickCount64();
    controls(f); SetTimer(f->w, 1, 100, NULL);
    f->thread = CreateThread(NULL, 0, find_thread, f, 0, NULL);
    need(f->thread);
}
static void search(Find *f, int preview) {
    if (!f->files.n) { say(f->w, TD_INFORMATION_ICON, L"There are no files", L"Use \"Add\" to select compressed files (.lgm)."); return; }
    wchar_t *t = get_text(f->w, IDC_TERMS); char *u = utf8(t); const char *term[JOB_TERMS];
    free(t);
    const int n = preview ? 0 : job_terms(u, term);
    if (n <= 0 && !preview) {
        free(u); SetFocus(GetDlgItem(f->w, IDC_TERMS));
        if (n == -1) say(f->w, TD_ERROR_ICON, L"There are too many search terms", L"The maximum is 16.");
        else if (n == -2) say(f->w, TD_ERROR_ICON, L"A search term is too long", L"The maximum is 250 bytes.");
        else say(f->w, TD_INFORMATION_ICON, L"There is no search term", L"Write a word, a number, an address, or a text.");
        return;
    }
    view_set(f->view, NULL, NULL, 0);
    text_free(&f->text); free(f->terms); paths_free(&f->run);
    f->terms = u; f->n = n; memcpy(f->term, term, sizeof term[0] * (size_t)n); f->preview = preview; f->has = 1;
    f->o = settings; f->o.use_index = (int)IsDlgButtonChecked(f->w, IDC_USE_INDEX);
    f->o.show = IsDlgButtonChecked(f->w, IDC_COUNT) ? SHOW_AS_COUNT : IsDlgButtonChecked(f->w, IDC_SUMMARY) ? SHOW_AS_SUMMARY : SHOW_AS_LINES;
    if (!preview && (f->o.show != settings.show || f->o.use_index != settings.use_index)) { settings.show = f->o.show; settings.use_index = f->o.use_index; settings_save(); }
    HWND l = GetDlgItem(f->w, IDC_FILES); const int some = (int)SendMessageW(l, LB_GETSELCOUNT, 0, 0);
    for (int i = 0; i < f->files.n; i++) if (some <= 0 || SendMessageW(l, LB_GETSEL, (WPARAM)i, 0) > 0) { paths_add(&f->run, f->files.p[i]); if (preview) break; }
    view_set(f->view, &f->text, f->term, f->n);
    start(f);
}
static void tick(Find *f) {
    char n[32], t[32], o[256]; view_update(f->view);
    job_number(n, __atomic_load_n(&f->text.n, __ATOMIC_ACQUIRE)); job_time(t, (double)((GetTickCount64() - f->start) / 1000));
    snprintf(o, sizeof o, "File %d of %d.  %s lines.  Time %s", __atomic_load_n(&f->at, __ATOMIC_RELAXED) + 1, f->run.n, n, t);
    status(f, o);
}
static void done(Find *f) {
    char a[32], b[32], t[32], e[48] = "", o[320]; const char *full = f->text.full ? "  The window is full: it shows only the first results. Save results writes all of them." : "";
    KillTimer(f->w, 1); WaitForSingleObject(f->thread, INFINITE); CloseHandle(f->thread); f->thread = NULL; f->busy = 0;
    view_update(f->view); InvalidateRect(f->view, NULL, FALSE);
    job_number(a, f->found); job_number(b, f->lines); job_time(t, f->seconds);
    if (f->errors) snprintf(e, sizeof e, "  Files with an error: %d.", f->errors);
    if (f->save) {
        CloseHandle(f->save); f->save = NULL;
        const int good = !f->stop && !f->errors && MoveFileExW(f->save_tmp, f->save_name, MOVEFILE_REPLACE_EXISTING);
        if (!good) DeleteFileW(f->save_tmp);
        status(f, good ? "The results are in the file." : f->stop ? "Cancelled. No file was written." : "Error. No file was written.");
        free(f->save_name); free(f->save_tmp); f->save_name = f->save_tmp = NULL;
    } else {
        if (f->preview) { job_number(a, f->text.n); snprintf(o, sizeof o, "%s lines%s%s", a, f->text.n >= PREVIEW_LINES ? " from the start of the file. There can be more." : ": the full file.", e); }
        else snprintf(o, sizeof o, "%s%s of %s lines agree.  Time %s.%s%s", f->stop ? "Stopped.  " : "", a, b, t, e, full);
        if (f->stop && !f->lines) snprintf(o, sizeof o, "Stopped.%s", e);
        status(f, o);
    }
    controls(f);
}
static void save(Find *f) {
    Paths p = { 0 }; wchar_t *dir = folder_of(f->run.p[0]), *start_name = join(dir, L"results.txt");
    if (!pick(f->w, PICK_SAVE, L"Save the results", start_name, 0, &p)) { free(dir); free(start_name); return; }
    free(dir); free(start_name);
    for (int i = 0; i < f->run.n; i++) if (same_file(p.p[0], f->run.p[i])) { say(f->w, TD_ERROR_ICON, L"This is a source file", L"Select a different name."); paths_free(&p); return; }
    if (file_exists(p.p[0]) && !ask(f->w, L"Replace the file?", p.p[0], L"Replace")) { paths_free(&p); return; }
    f->save_name = copy_text(p.p[0]); f->save_tmp = print_text(L"%ls.%lu.tmp", p.p[0], GetCurrentProcessId());
    paths_free(&p);
    HANDLE h = CreateFileW(f->save_tmp, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_NEW, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { say(f->w, TD_ERROR_ICON, L"Cannot write the file", f->save_name); free(f->save_name); free(f->save_tmp); f->save_name = f->save_tmp = NULL; return; }
    f->save = h;
    if (f->text.full && !f->preview && f->o.show == SHOW_AS_LINES) { start(f); return; }       /* the window does not have all lines: search again */
    /* The lines as they are. The names of the files are not part of the lines of a log. */
    const int all = f->preview ? 0 : f->o.show != SHOW_AS_LINES; int good = 1;
    for (size_t i = 0; i < f->text.n && good;) {
        size_t k = i; DWORD w;
        if (!all && f->text.line[i] & JOB_TITLE) { i++; continue; }
        while (k < f->text.n && (all || !(f->text.line[k] & JOB_TITLE)) && (f->text.line[k] & ~JOB_TITLE) - (f->text.line[i] & ~JOB_TITLE) < 1u << 24) k++;
        const size_t from = f->text.line[i] & ~JOB_TITLE, to = k < f->text.n ? f->text.line[k] & ~JOB_TITLE : f->text.size;
        good = WriteFile(h, f->text.p + from, (DWORD)(to - from), &w, NULL) && w == to - from;
        i = k;
    }
    good &= CloseHandle(h); f->save = NULL;
    good = good && MoveFileExW(f->save_tmp, f->save_name, MOVEFILE_REPLACE_EXISTING);
    if (!good) { DeleteFileW(f->save_tmp); say(f->w, TD_ERROR_ICON, L"Cannot write the file", f->save_name); }
    else status(f, "The results are in the file.");
    free(f->save_name); free(f->save_tmp); f->save_name = f->save_tmp = NULL;
}
static const Anchor anchor[] = { { IDC_FILES, A_L | A_T }, { IDC_LIST, A_L | A_T | A_R | A_B }, { IDC_STATUS, A_L | A_R | A_B }, { IDC_COPY, A_R | A_B }, { IDC_SAVE, A_R | A_B } };
static void init(Find *f, HWND w) {
    RECT r = { 8, 90, 512, 296 };
    f->w = w; InitializeCriticalSection(&f->cs);
    MapDialogRect(w, &r);
    f->view = CreateWindowExW(WS_EX_CLIENTEDGE, VIEW_CLASS, L"Results", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL, r.left, r.top, r.right - r.left, r.bottom - r.top, w, (HMENU)(INT_PTR)IDC_LIST, app, NULL);
    SetWindowPos(f->view, GetDlgItem(w, IDC_BAR), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    layout_start(w, anchor, sizeof anchor / sizeof *anchor);
    SendMessageW(w, WM_SETICON, ICON_BIG, (LPARAM)LoadIconW(app, MAKEINTRESOURCEW(IDI_APP)));
    SendMessageW(w, WM_SETICON, ICON_SMALL, (LPARAM)LoadImageW(app, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    CheckRadioButton(w, IDC_LINES, IDC_SUMMARY, settings.show == SHOW_AS_COUNT ? IDC_COUNT : settings.show == SHOW_AS_SUMMARY ? IDC_SUMMARY : IDC_LINES);
    CheckDlgButton(w, IDC_USE_INDEX, (UINT)settings.use_index);
    DragAcceptFiles(w, TRUE);
    show_files(f); controls(f); status(f, "Write the search terms, then select Search.");
    SetFocus(GetDlgItem(w, IDC_TERMS));
}
static INT_PTR CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    Find *f = (Find *)GetWindowLongPtrW(w, DWLP_USER);
    if (m == WM_INITDIALOG) { SetWindowLongPtrW(w, DWLP_USER, b); windows++; init((Find *)b, w); return FALSE; }
    if (!f) return FALSE;
    switch (m) {
    case FIND_DONE: done(f); if (f->stop == 2) DestroyWindow(w); return TRUE;
    case WM_TIMER: tick(f); return TRUE;
    case WM_SIZE: layout_size(w); return TRUE;
    case WM_GETMINMAXINFO: layout_min(w, (MINMAXINFO *)b); return TRUE;
    case WM_DROPFILES: {
        HDROP h = (HDROP)a; Paths l = { 0 }, g = { 0 }; const UINT n = DragQueryFileW(h, 0xFFFFFFFF, NULL, 0); wchar_t *p = need(malloc(PATH_ROOM * sizeof *p));
        for (UINT i = 0; i < n; i++) if (DragQueryFileW(h, i, p, PATH_ROOM)) paths_add(&l, p);
        DragFinish(h); lgm_files(&l, &g);
        if (!f->busy) add_files(f, &g);
        paths_free(&l); paths_free(&g); free(p);
        return TRUE;
    }
    case WM_COMMAND: switch (LOWORD(a)) {
        case IDOK: if (f->busy) { InterlockedExchange(&f->stop, 1); EnterCriticalSection(&f->cs); child_stop(&f->c); LeaveCriticalSection(&f->cs); } else search(f, 0); return TRUE;
        case IDC_PREVIEW: search(f, 1); return TRUE;
        case IDC_ADD: { Paths l = { 0 }; if (pick(w, PICK_FILES, L"Add compressed files", f->files.n ? f->files.p[0] : NULL, 1, &l)) add_files(f, &l); paths_free(&l); return TRUE; }
        case IDC_REMOVE: {
            HWND l = GetDlgItem(w, IDC_FILES); Paths k = { 0 };
            for (int i = 0; i < f->files.n; i++) if (SendMessageW(l, LB_GETSEL, (WPARAM)i, 0) <= 0) paths_add(&k, f->files.p[i]);
            paths_free(&f->files); f->files = k; show_files(f);
            return TRUE;
        }
        case IDC_MAKE_INDEX: if (f->files.n) index_files(w, &f->files); return TRUE;
        case CMD_OPTIONS: options_dialog(w); return TRUE;
        case IDC_COPY: SendMessageW(f->view, VIEW_COPY, 0, 0); return TRUE;
        case IDC_SAVE: save(f); return TRUE;
        case IDCANCEL:
            if (!f->busy) { DestroyWindow(w); return TRUE; }
            InterlockedExchange(&f->stop, 2); EnterCriticalSection(&f->cs); child_stop(&f->c); LeaveCriticalSection(&f->cs);
            return TRUE;
        }
        return FALSE;
    case WM_NCDESTROY:
        SetWindowLongPtrW(w, DWLP_USER, 0); layout_end(w); DeleteCriticalSection(&f->cs);
        text_free(&f->text); paths_free(&f->files); paths_free(&f->run); free(f->terms); free(f);
        if (!--windows) PostQuitMessage(0);
        return FALSE;
    }
    return FALSE;
}
void search_window(HWND owner, const Paths *files, int preview) {
    Find *f = need(calloc(1, sizeof *f));
    (void)owner;
    if (files) lgm_files(files, &f->files);
    HWND w = CreateDialogParamW(app, MAKEINTRESOURCEW(IDD_SEARCH), NULL, proc, (LPARAM)f);
    if (!w) return;
    ShowWindow(w, SW_SHOW); SetForegroundWindow(w); SetFocus(GetDlgItem(w, IDC_TERMS));
    if (preview && f->files.n) search(f, 1);
}
