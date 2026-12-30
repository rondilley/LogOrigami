/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The window that does the work: one worker process for each file, one after the other. A thread starts the workers and
   reads their messages. The result goes to a temporary file, which gets its name only at the end. Thus Cancel and an
   error do not change a file that was there before. */
#include "win32.h"
#include <stdio.h>
#include <stdlib.h>
#include <shlobj.h>
#include <shobjidl.h>

enum { WAITS, WORKS, GOOD, DAMAGE, BAD, SKIPPED, STOPPED };
typedef struct { char *log; size_t n; int state; } Row;
typedef struct {
    HWND w; Works l; Row *row; JobOpt o; int exists, now, busy, failed; HANDLE thread;
    CRITICAL_SECTION cs; Child c; LONG stop;                /* cs: for c */
    uint64_t total, before, size, at;                       /* bytes: all files, the files before this one, this file, its position */
    ULONGLONG start, paused_at, paused;
    ITaskbarList3 *bar;
} Run;
#define RUN_BEGIN (WM_APP + 1)                              /* returns 1: do the work */
#define RUN_LOG (WM_APP + 2)
#define RUN_END (WM_APP + 3)
#define RUN_DONE (WM_APP + 4)
typedef struct { int state; double seconds; } End;

void works_add(Works *l, int op, const wchar_t *src, const wchar_t *dst) {
    if (l->n == l->cap) { l->cap = l->cap * 2 + 16; l->w = need(realloc(l->w, (size_t)l->cap * sizeof *l->w)); }
    l->w[l->n++] = (Work){ .op = op, .follow = !src, .src = src ? copy_text(src) : NULL, .dst = dst ? copy_text(dst) : NULL };
}

/* ---- the thread ---- */
typedef struct { Run *r; int i; } Reader;
static void message(void *v, char *line) {
    const Reader *q = v; uint64_t at, size; const char *text;
    if (job_message(line, &at, &size, &text)) { __atomic_store_n(&q->r->at, at, __ATOMIC_RELAXED); return; }
    SendMessageW(q->r->w, RUN_LOG, (WPARAM)q->i, (LPARAM)text);
}
static void note(Run *r, int i, const wchar_t *f, const wchar_t *name, DWORD error) {
    wchar_t *why = NULL, *t;
    if (error) FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, (PWSTR)(void *)&why, 0, NULL);
    t = print_text(L"%ls%ls%ls", f, name, error ? L": " : L"");
    wchar_t *all = print_text(L"%ls%ls", t, why ? why : L""); char *u = utf8(all);
    u[strcspn(u, "\r\n")] = 0;
    SendMessageW(r->w, RUN_LOG, (WPARAM)i, (LPARAM)u);
    free(u); free(all); free(t); LocalFree(why);
}
static int do_one(Run *r, int i) {
    const Work *k = r->l.w + i; wchar_t *tmp = NULL; JobArgs a; Reader q = { r, i };
    if (k->dst) {
        wchar_t *dir = folder_of(k->dst);
        if (*dir && !is_folder(dir)) { const int e = SHCreateDirectoryExW(NULL, dir, NULL); if (e && e != ERROR_ALREADY_EXISTS) { note(r, i, L"Cannot make the folder ", dir, (DWORD)e); free(dir); return BAD; } }
        free(dir);
        for (int n = 0; !tmp || file_exists(tmp); n++) { free(tmp); tmp = print_text(L"%ls.%lu-%d.tmp", k->dst, GetCurrentProcessId(), n); }
    }
    char *src = utf8(k->src), *dst = tmp ? utf8(tmp) : NULL;
    job_args(&a, &r->o, k->op, src, dst, NULL, 0);
    EnterCriticalSection(&r->cs);
    const int runs = !r->stop && child_start(&r->c, &a, NULL); const DWORD e = GetLastError();
    LeaveCriticalSection(&r->cs);
    int state = r->stop ? STOPPED : BAD;
    if (runs) {
        child_messages(&r->c, message, &q);
        WaitForSingleObject(r->c.process, INFINITE);
        EnterCriticalSection(&r->cs);
        const int code = child_end(&r->c);
        LeaveCriticalSection(&r->cs);
        /* The result can be complete although the user selected Cancel. Then keep it. */
        state = !code ? GOOD : r->stop ? STOPPED : k->op == OP_RECOVER && tmp && file_size(tmp) ? DAMAGE : BAD;
        if (state == BAD && code > 2) note(r, i, L"The work stopped with an error of the system.", L"", (DWORD)code);
        if (state == BAD && k->op == OP_DECOMPRESS) note(r, i, L"No file was written. If the file has damage, \"Recover\" can write its good blocks.", L"", 0);
    } else if (!r->stop) note(r, i, L"Cannot start the work", L"", e);
    if (tmp && (state == GOOD || state == DAMAGE)) {
        /* RUN_BEGIN set follow to 2 if the user agrees that the old file goes away. */
        if (!MoveFileExW(tmp, k->dst, r->l.w[i].follow & 2 ? MOVEFILE_REPLACE_EXISTING : 0)) { note(r, i, L"Cannot write ", k->dst, GetLastError()); state = BAD; }
    }
    if (tmp && state != GOOD && state != DAMAGE && file_exists(tmp)) { SetFileAttributesW(tmp, FILE_ATTRIBUTE_NORMAL); DeleteFileW(tmp); }
    free(src); free(dst); free(tmp);
    return state;
}
static DWORD WINAPI work_thread(void *v) {
    Run *r = v;
    for (int i = 0; i < r->l.n; i++) {
        End e = { r->stop ? STOPPED : SKIPPED, 0 };
        if (!r->stop && SendMessageW(r->w, RUN_BEGIN, (WPARAM)i, 0)) {
            const ULONGLONG t = GetTickCount64(), p = r->paused;
            e.state = do_one(r, i);
            e.seconds = (double)(GetTickCount64() - t - (r->paused - p)) / 1000;
        } else if (r->row[i].state == BAD) e.state = BAD;
        else if (r->stop) e.state = STOPPED;
        SendMessageW(r->w, RUN_END, (WPARAM)i, (LPARAM)&e);
    }
    PostMessageW(r->w, RUN_DONE, 0, 0);
    return 0;
}

/* ---- the window ---- */
static const wchar_t *const state_text[] = { L"", L"In work", L"OK", L"Damaged: good blocks written", L"Error", L"Skipped", L"Cancelled" };
static const wchar_t *const op_text[] = { L"Compress", L"Extract", L"Test", L"Recover", L"Index" };
static void cell(HWND l, int i, int c, const wchar_t *s) { const LVITEMW it = { .iSubItem = c, .pszText = (PWSTR)s }; SendMessageW(l, LVM_SETITEMTEXTW, (WPARAM)i, (LPARAM)&it); }
static void cell8(HWND l, int i, int c, const char *s) { wchar_t *t = wide(s); cell(l, i, c, t); free(t); }
static void show_log(Run *r) {
    const int i = ListView_GetNextItem(GetDlgItem(r->w, IDC_LIST), -1, LVNI_SELECTED); HWND e = GetDlgItem(r->w, IDC_LOG);
    set_text(r->w, IDC_LOG, i >= 0 && r->row[i].log ? r->row[i].log : "");
    SendMessageW(e, EM_SETSEL, 0, 0);
}
static void add_log(Run *r, int i, const char *s) {
    Row *w = r->row + i; const size_t k = strlen(s);
    if (w->n + k > 1 << 20) return;                          /* a damaged file can have very many messages */
    w->log = need(realloc(w->log, w->n + k + 3));
    memcpy(w->log + w->n, s, k); memcpy(w->log + w->n + k, "\r\n", 3); w->n += k + 2;
}

/* The result file is there. Returns 0 (skip), 1 (write), or 2 (write over it). */
static int ask_exists(Run *r, Work *k) {
    int how = r->exists;
    if (same_file(k->src, k->dst)) { add_log(r, r->now, "The result has the same name as the source file."); r->row[r->now].state = BAD; return 0; }
    if (is_folder(k->dst)) { add_log(r, r->now, "The name of the result is a folder."); r->row[r->now].state = BAD; return 0; }
    if (k->op == OP_INDEX) { char *u = utf8(k->dst); const int old = job_is_index(u); free(u); if (old) return 2; }
    if (how == EXISTS_ASK) {
        BOOL all = FALSE; int got = IDCANCEL; const TASKDIALOG_BUTTON b[] = { { 100, L"Replace\nWrite the new file over it" }, { 101, L"Keep both\nGive the new file a different name" }, { 102, L"Skip\nDo not write this file" } };
        char u[32]; job_bytes(u, file_size(k->dst)); wchar_t *z = wide(u), *t = print_text(L"%ls\n%ls", k->dst, z);
        const TASKDIALOGCONFIG c = { .cbSize = sizeof c, .hwndParent = r->w, .dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_USE_COMMAND_LINKS | TDF_POSITION_RELATIVE_TO_WINDOW, .dwCommonButtons = TDCBF_CANCEL_BUTTON,
            .pszWindowTitle = TITLE, .pszMainIcon = TD_WARNING_ICON, .pszMainInstruction = L"A file with this name exists", .pszContent = t, .cButtons = 3, .pButtons = b, .nDefaultButton = 102,
            .pszVerificationText = r->l.n > 1 ? L"Do this for all files" : NULL };
        TaskDialogIndirect(&c, &got, NULL, &all);
        free(z); free(t);
        if (got == IDCANCEL) { r->stop = 1; return 0; }
        how = got == 100 ? EXISTS_REPLACE : got == 101 ? EXISTS_RENAME : EXISTS_SKIP;
        if (all) r->exists = how;
    }
    if (how == EXISTS_REPLACE) return 2;
    if (how == EXISTS_SKIP) { add_log(r, r->now, "Skipped: the file exists."); return 0; }
    const wchar_t *b = base_name(k->dst), *dot = wcsrchr(b, L'.'); const int stem = (int)((dot && dot != b ? dot : b + wcslen(b)) - k->dst);
    wchar_t *n = NULL;
    for (int i = 2; !n || file_exists(n); i++) { free(n); n = print_text(L"%.*ls (%d)%ls", stem, k->dst, i, k->dst + stem); }
    free(k->dst); k->dst = n;
    return 1;
}
static int begin(Run *r, int i) {
    Work *k = r->l.w + i; HWND l = GetDlgItem(r->w, IDC_LIST); int go = 1; char u[32];
    r->now = i; r->at = 0;
    if (k->follow) {                                         /* the index of the result before this one */
        const Work *p = k - 1;
        if (r->row[i - 1].state != GOOD) { add_log(r, i, "Skipped: there is no new compressed file."); return 0; }
        free(k->src); free(k->dst);
        k->src = copy_text(p->dst); k->dst = print_text(L"%ls.lgi", p->dst); k->follow = 0;
        cell(l, i, 0, base_name(k->src));
    }
    if (k->dst && file_exists(k->dst)) go = ask_exists(r, k);
    if (go == 2) k->follow = 2;
    if (!go) return 0;
    r->size = file_size(k->src);
    r->row[i].state = WORKS;
    cell(l, i, 6, state_text[WORKS]); job_bytes(u, r->size); cell8(l, i, 2, u);
    ListView_EnsureVisible(l, i, FALSE); ListView_SetItemState(l, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    wchar_t *t = print_text(k->dst ? L"%ls: %ls  >  %ls" : L"%ls: %ls", op_text[k->op], k->src, k->dst);
    SetDlgItemTextW(r->w, IDC_NAME, t); free(t);
    const LONG_PTR s = GetWindowLongPtrW(GetDlgItem(r->w, IDC_BAR), GWL_STYLE);
    SetWindowLongPtrW(GetDlgItem(r->w, IDC_BAR), GWL_STYLE, k->op == OP_INDEX ? s | PBS_MARQUEE : s & ~PBS_MARQUEE);
    SendDlgItemMessageW(r->w, IDC_BAR, PBM_SETMARQUEE, k->op == OP_INDEX, 0);
    return 1;
}
static void ended(Run *r, int i, const End *e) {
    HWND l = GetDlgItem(r->w, IDC_LIST); const Work *k = r->l.w + i; char b[32]; JobTotals t;
    r->row[i].state = e->state;
    cell(l, i, 6, state_text[e->state]);
    r->failed += e->state == BAD || e->state == DAMAGE;
    if (k->op != OP_INDEX) r->before += r->size;             /* the total does not include the index */
    r->size = r->at = 0;
    if (e->state == GOOD || e->state == DAMAGE) {
        const uint64_t in = file_size(k->src); uint64_t out = k->dst ? file_size(k->dst) : 0;
        if (k->op == OP_TEST) { char *u = utf8(k->src); if (job_totals(u, &t)) out = t.bytes; free(u); }
        const uint64_t big = k->op == OP_COMPRESS ? in : out, small = k->op == OP_COMPRESS ? out : in;
        job_bytes(b, out); cell8(l, i, 3, b);
        if (k->op != OP_INDEX && small) { snprintf(b, sizeof b, "%.1f", (double)big / (double)small); cell8(l, i, 4, b); }
        job_time(b, e->seconds); cell8(l, i, 5, b);
    }
    if (ListView_GetNextItem(l, -1, LVNI_SELECTED) == i) show_log(r);
}
static void tick(Run *r) {
    const int indexing = r->l.w[r->now].op == OP_INDEX;
    const uint64_t done = r->before + (indexing ? 0 : __atomic_load_n(&r->at, __ATOMIC_RELAXED));
    const ULONGLONG t = (r->paused_at ? r->paused_at : GetTickCount64()) - r->start - r->paused; const double s = (double)t / 1000;
    const int part = r->total ? (int)((double)done / (double)r->total * 1000) : 0;
    char a[32], b[32], el[32], left[32], v[32]; wchar_t title[64];
    if (!indexing) SendDlgItemMessageW(r->w, IDC_BAR, PBM_SETPOS, (WPARAM)part, 0);
    job_bytes(a, done); job_bytes(b, r->total); job_time(el, (double)(t / 1000)); job_bytes(v, s > 0.2 ? (uint64_t)((double)done / s) : 0);
    job_time(left, done && s > 1 ? (double)(uint64_t)(s * (double)(r->total - (done < r->total ? done : r->total)) / (double)done + 0.5) : 0);
    char o[256]; snprintf(o, sizeof o, "File %d of %d.  %s of %s.  Time %s%s%s.  %s/s%s", r->now + 1, r->l.n, a, b, el, done && s > 1 ? ", remaining " : "", done && s > 1 ? left : "", v, r->paused_at ? ".  Paused" : "");
    set_text(r->w, IDC_STATUS, o);
    swprintf(title, 64, L"%d%% - logami", part / 10); SetWindowTextW(r->w, title);
    if (r->bar) ITaskbarList3_SetProgressValue(r->bar, r->w, (ULONGLONG)part, 1000);
}
static void pause_work(Run *r, int on) {
    EnterCriticalSection(&r->cs); child_pause(&r->c, on); const int is = r->c.paused; LeaveCriticalSection(&r->cs);
    if (is && !r->paused_at) r->paused_at = GetTickCount64();
    if (!is && r->paused_at) { r->paused += GetTickCount64() - r->paused_at; r->paused_at = 0; }
    SetDlgItemTextW(r->w, IDC_PAUSE, is ? L"&Continue" : L"&Pause");
    if (r->bar) ITaskbarList3_SetProgressState(r->bar, r->w, is ? TBPF_PAUSED : TBPF_NORMAL);
}
static void done(Run *r) {
    int n[7] = { 0 }; char o[256], el[32]; const double s = (double)(GetTickCount64() - r->start - r->paused) / 1000;
    KillTimer(r->w, 1); WaitForSingleObject(r->thread, INFINITE); CloseHandle(r->thread); r->thread = NULL; r->busy = 0;
    for (int i = 0; i < r->l.n; i++) n[r->row[i].state]++;
    job_time(el, s);
    snprintf(o, sizeof o, "%s  %d OK, %d with an error, %d skipped, %d cancelled.  Time %s", r->stop ? "Cancelled." : r->failed ? "Done, with errors." : "Done.", n[GOOD], n[BAD] + n[DAMAGE], n[SKIPPED], n[STOPPED], el);
    set_text(r->w, IDC_STATUS, o); SetWindowTextW(r->w, r->stop ? L"Cancelled - logami" : r->failed ? L"Errors - logami" : L"Done - logami");
    HWND b = GetDlgItem(r->w, IDC_BAR);
    SetWindowLongPtrW(b, GWL_STYLE, GetWindowLongPtrW(b, GWL_STYLE) & ~PBS_MARQUEE);
    SendMessageW(b, PBM_SETMARQUEE, 0, 0); SendMessageW(b, PBM_SETSTATE, r->failed || r->stop ? PBST_ERROR : PBST_NORMAL, 0); SendMessageW(b, PBM_SETPOS, 1000, 0); SendMessageW(b, PBM_SETPOS, 999, 0); SendMessageW(b, PBM_SETPOS, 1000, 0);   /* a step back has no animation */
    if (r->bar) ITaskbarList3_SetProgressState(r->bar, r->w, r->failed ? TBPF_ERROR : TBPF_NOPROGRESS);
    EnableWindow(GetDlgItem(r->w, IDC_PAUSE), FALSE); SetDlgItemTextW(r->w, IDCANCEL, L"Close"); SetFocus(GetDlgItem(r->w, IDCANCEL));
    HWND l = GetDlgItem(r->w, IDC_LIST);
    for (int i = 0; i < r->l.n; i++) if (r->row[i].state == BAD || r->row[i].state == DAMAGE) { ListView_SetItemState(l, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED); ListView_EnsureVisible(l, i, FALSE); break; }
    main_refresh();
    if (GetForegroundWindow() != r->w) FlashWindowEx(&(FLASHWINFO){ sizeof(FLASHWINFO), r->w, FLASHW_TRAY | FLASHW_TIMERNOFG, 3, 0 });
    if (!r->failed && !r->stop && IsDlgButtonChecked(r->w, IDC_CLOSE_DONE)) DestroyWindow(r->w);
}
static const Anchor anchor[] = { { IDC_NAME, A_L | A_T | A_R }, { IDC_BAR, A_L | A_T | A_R }, { IDC_STATUS, A_L | A_T | A_R }, { IDC_LIST, A_L | A_T | A_R | A_B }, { IDC_LOG, A_L | A_R | A_B },
    { IDC_CLOSE_DONE, A_L | A_B }, { IDC_PAUSE, A_R | A_B }, { IDCANCEL, A_R | A_B } };
static void init(Run *r, HWND w) {
    static const struct { const wchar_t *s; int width, fmt; } col[] = { { L"File", 250, 0 }, { L"Work", 65, 0 }, { L"Size", 75, 1 }, { L"Result", 75, 1 }, { L"Ratio", 50, 1 }, { L"Time", 60, 1 }, { L"Status", 100, 0 } };
    HWND l = GetDlgItem(w, IDC_LIST);
    r->w = w;
    layout_start(w, anchor, sizeof anchor / sizeof *anchor);
    SendMessageW(w, WM_SETICON, ICON_BIG, (LPARAM)LoadIconW(app, MAKEINTRESOURCEW(IDI_APP)));
    SendMessageW(w, WM_SETICON, ICON_SMALL, (LPARAM)LoadImageW(app, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    ListView_SetExtendedListViewStyle(l, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
    for (int i = 0; i < 7; i++) { const LVCOLUMNW c = { .mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT, .fmt = col[i].fmt ? LVCFMT_RIGHT : LVCFMT_LEFT, .cx = scaled(w, col[i].width), .pszText = (PWSTR)col[i].s }; SendMessageW(l, LVM_INSERTCOLUMNW, (WPARAM)i, (LPARAM)&c); }
    for (int i = 0; i < r->l.n; i++) {
        const Work *k = r->l.w + i; const LVITEMW it = { .mask = LVIF_TEXT, .iItem = i, .pszText = (PWSTR)(k->src ? base_name(k->src) : L"") };
        SendMessageW(l, LVM_INSERTITEMW, 0, (LPARAM)&it); cell(l, i, 1, op_text[k->op]);
        if (k->src && k->op != OP_INDEX) r->total += file_size(k->src);
    }
    SendDlgItemMessageW(w, IDC_BAR, PBM_SETRANGE32, 0, 1000);
    CheckDlgButton(w, IDC_CLOSE_DONE, settings.close_when_done);
    if (SUCCEEDED(CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskbarList3, (void **)&r->bar))) ITaskbarList3_HrInit(r->bar); else r->bar = NULL;
    InitializeCriticalSection(&r->cs);
    r->start = GetTickCount64(); r->busy = 1;
    SetTimer(w, 1, 100, NULL);
    r->thread = CreateThread(NULL, 0, work_thread, r, 0, NULL);
    need(r->thread);
}
static INT_PTR CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    Run *r = (Run *)GetWindowLongPtrW(w, DWLP_USER);
    if (m == WM_INITDIALOG) { SetWindowLongPtrW(w, DWLP_USER, b); windows++; init((Run *)b, w); return TRUE; }
    if (!r) return FALSE;
    switch (m) {
    case RUN_BEGIN: SetWindowLongPtrW(w, DWLP_MSGRESULT, begin(r, (int)a)); return TRUE;
    case RUN_LOG: add_log(r, (int)a, (const char *)b); return TRUE;
    case RUN_END: ended(r, (int)a, (const End *)b); return TRUE;
    case RUN_DONE: done(r); return TRUE;
    case WM_TIMER: tick(r); return TRUE;
    case WM_SIZE: layout_size(w); return TRUE;
    case WM_GETMINMAXINFO: layout_min(w, (MINMAXINFO *)b); return TRUE;
    case WM_NOTIFY: if (((NMHDR *)b)->idFrom == IDC_LIST && ((NMHDR *)b)->code == LVN_ITEMCHANGED && ((NMLISTVIEW *)b)->uNewState & LVIS_SELECTED) show_log(r); return FALSE;
    case WM_COMMAND: switch (LOWORD(a)) {
        case IDC_PAUSE: if (r->busy) pause_work(r, !r->paused_at); return TRUE;
        case IDC_CLOSE_DONE: settings.close_when_done = (int)IsDlgButtonChecked(w, IDC_CLOSE_DONE); settings_save(); return TRUE;
        case IDCANCEL:
            if (!r->busy) { DestroyWindow(w); return TRUE; }
            InterlockedExchange(&r->stop, 1);
            EnterCriticalSection(&r->cs); child_stop(&r->c); LeaveCriticalSection(&r->cs);
            return TRUE;
        }
        return FALSE;
    case WM_NCDESTROY:
        SetWindowLongPtrW(w, DWLP_USER, 0); layout_end(w);
        if (r->bar) ITaskbarList3_Release(r->bar);
        DeleteCriticalSection(&r->cs);
        for (int i = 0; i < r->l.n; i++) { free(r->l.w[i].src); free(r->l.w[i].dst); free(r->row[i].log); }
        free(r->l.w); free(r->row); free(r);
        if (!--windows) PostQuitMessage(0);
        return FALSE;
    }
    return FALSE;
}
void run_works(HWND owner, Works *l, const JobOpt *o, int exists) {
    if (!l->n) return;
    Run *r = need(calloc(1, sizeof *r));
    r->l = *l; r->o = *o; r->exists = exists; r->row = need(calloc((size_t)l->n, sizeof *r->row));
    *l = (Works){ 0 };
    (void)owner;                                             /* this window continues when the owner closes */
    HWND w = CreateDialogParamW(app, MAKEINTRESOURCEW(IDD_PROGRESS), NULL, proc, (LPARAM)r);
    if (w) { ShowWindow(w, SW_SHOW); SetForegroundWindow(w); }
}
