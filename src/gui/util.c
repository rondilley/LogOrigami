/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

#include "win32.h"
#include <stdio.h>
#include <stdlib.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

HINSTANCE app;
JobOpt settings;
int windows;

/* ---- texts ---- */
void *need(void *p) {
    if (!p) { MessageBoxW(NULL, L"There is not sufficient memory.", TITLE, MB_ICONERROR); ExitProcess(3); }
    return p;
}
wchar_t *wide(const char *s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = need(malloc(((size_t)n + 1) * sizeof *w));
    w[0] = 0; MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
char *utf8(const wchar_t *s) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    char *u = need(malloc((size_t)n + 1));
    u[0] = 0; WideCharToMultiByte(CP_UTF8, 0, s, -1, u, n, NULL, NULL);
    return u;
}
wchar_t *copy_text(const wchar_t *s) { return need(_wcsdup(s)); }
wchar_t *print_text(const wchar_t *f, ...) {
    va_list a, b;
    va_start(a, f); va_copy(b, a);
    const int n = _vscwprintf(f, a);
    wchar_t *o = need(malloc(((size_t)(n < 0 ? 0 : n) + 1) * sizeof *o));
    o[0] = 0;
    if (n > 0) _vsnwprintf(o, (size_t)n + 1, f, b);
    va_end(a); va_end(b);
    return o;
}
void set_text(HWND w, int id, const char *s) {
    wchar_t *t = wide(s); HWND c = id ? GetDlgItem(w, id) : w;
    wchar_t *old = id ? get_text(w, id) : NULL;            /* the same text again makes the window flash */
    if (!old || wcscmp(old, t)) SetWindowTextW(c, t);
    free(old); free(t);
}
wchar_t *get_text(HWND w, int id) {
    HWND c = id ? GetDlgItem(w, id) : w;
    const int n = GetWindowTextLengthW(c);
    wchar_t *t = need(malloc(((size_t)n + 1) * sizeof *t));
    t[0] = 0; GetWindowTextW(c, t, n + 1);
    return t;
}
int say(HWND w, PCWSTR icon, const wchar_t *title, const wchar_t *text) {
    if (FAILED(TaskDialog(w, NULL, TITLE, title, text, TDCBF_OK_BUTTON, icon, NULL))) MessageBoxW(w, text, title, MB_OK);
    return 0;
}
int ask(HWND w, const wchar_t *title, const wchar_t *text, const wchar_t *yes) {
    int got = 0; const TASKDIALOG_BUTTON b[] = { { IDYES, yes } };
    const TASKDIALOGCONFIG c = { .cbSize = sizeof c, .hwndParent = w, .dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW, .dwCommonButtons = TDCBF_CANCEL_BUTTON,
        .pszWindowTitle = TITLE, .pszMainInstruction = title, .pszContent = text, .cButtons = 1, .pButtons = b, .nDefaultButton = IDCANCEL };
    return SUCCEEDED(TaskDialogIndirect(&c, &got, NULL, NULL)) && got == IDYES;
}
int scaled(HWND w, int x) { return MulDiv(x, (int)GetDpiForWindow(w), 96); }
HFONT ui_font(HWND w, int mono) {
    NONCLIENTMETRICSW m = { .cbSize = sizeof m };
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0, GetDpiForWindow(w));
    if (mono) { wcscpy(m.lfMessageFont.lfFaceName, L"Consolas"); m.lfMessageFont.lfPitchAndFamily = FIXED_PITCH | FF_MODERN; m.lfMessageFont.lfQuality = CLEARTYPE_QUALITY; }
    return CreateFontIndirectW(&m.lfMessageFont);
}

/* ---- settings: %APPDATA%\logami\gui.conf, or the file in LOGAMI_GUI_CONF for tests ---- */
static char *settings_path(int make) {
    wchar_t *dir; char *out = NULL; const wchar_t *own_file = _wgetenv(L"LOGAMI_GUI_CONF");
    if (own_file && *own_file) return utf8(own_file);
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_RoamingAppData, 0, NULL, &dir))) return NULL;
    wchar_t *own = join(dir, L"logami"), *f = join(own, L"gui.conf");
    if (make) CreateDirectoryW(own, NULL);
    out = utf8(f);
    free(own); free(f); CoTaskMemFree(dir);
    return out;
}
void settings_load(void) { char *p = settings_path(0); job_defaults(&settings); if (p) job_load(&settings, p); free(p); }
void settings_save(void) { char *p = settings_path(1); if (p) job_save(&settings, p); free(p); }

/* ---- paths ---- */
void paths_add(Paths *l, const wchar_t *s) {
    if (l->n == l->cap) { l->cap = l->cap * 2 + 16; l->p = need(realloc(l->p, (size_t)l->cap * sizeof *l->p)); }
    l->p[l->n++] = copy_text(s);
}
void paths_free(Paths *l) { for (int i = 0; i < l->n; i++) free(l->p[i]); free(l->p); *l = (Paths){ 0 }; }
const wchar_t *base_name(const wchar_t *path) {
    const wchar_t *b = path;
    for (const wchar_t *p = path; *p; p++) if ((*p == L'\\' || *p == L'/') && p[1]) b = p + 1;
    return b;
}
wchar_t *folder_of(const wchar_t *path) {
    wchar_t *d = copy_text(path); size_t n = (size_t)(base_name(path) - path);
    d[n] = 0;
    if (n > 3 && (d[n - 1] == L'\\' || d[n - 1] == L'/')) d[n - 1] = 0;
    return d;
}
wchar_t *join(const wchar_t *dir, const wchar_t *name) {
    const size_t n = wcslen(dir);
    return print_text(n && dir[n - 1] != L'\\' && dir[n - 1] != L'/' ? L"%ls\\%ls" : L"%ls%ls", dir, name);
}
int is_folder(const wchar_t *path) { const DWORD a = GetFileAttributesW(path); return a != INVALID_FILE_ATTRIBUTES && a & FILE_ATTRIBUTE_DIRECTORY; }
int file_exists(const wchar_t *path) { return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; }
uint64_t file_size(const wchar_t *path) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    return GetFileAttributesExW(path, GetFileExInfoStandard, &a) ? (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow : 0;
}
int same_file(const wchar_t *a, const wchar_t *b) {
    BY_HANDLE_FILE_INFORMATION x, y; int same = 0;
    HANDLE f = CreateFileW(a, 0, 7, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL), g = CreateFileW(b, 0, 7, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (f != INVALID_HANDLE_VALUE && g != INVALID_HANDLE_VALUE && GetFileInformationByHandle(f, &x) && GetFileInformationByHandle(g, &y))
        same = x.dwVolumeSerialNumber == y.dwVolumeSerialNumber && x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (g != INVALID_HANDLE_VALUE) CloseHandle(g);
    return same;
}
int is_lgm(const wchar_t *path) { const size_t n = wcslen(path); return n > 4 && !_wcsicmp(path + n - 4, L".lgm"); }

/* ---- system dialogs ---- */
int pick(HWND w, int how, const wchar_t *title, const wchar_t *start, int lgm, Paths *to) {
    IFileDialog *d = NULL; int got = 0;
    if (FAILED(CoCreateInstance(how == PICK_SAVE ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, how == PICK_SAVE ? &IID_IFileSaveDialog : &IID_IFileOpenDialog, (void **)&d))) return 0;
    FILEOPENDIALOGOPTIONS f = 0;
    IFileDialog_GetOptions(d, &f);
    f |= FOS_FORCEFILESYSTEM | (how == PICK_FOLDER ? FOS_PICKFOLDERS : how == PICK_FILES ? FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST : 0);
    if (how == PICK_SAVE) f &= ~(FILEOPENDIALOGOPTIONS)FOS_OVERWRITEPROMPT;     /* the program asks before it writes */
    IFileDialog_SetOptions(d, f); IFileDialog_SetTitle(d, title);
    if (lgm) { const COMDLG_FILTERSPEC s[] = { { L"Compressed logs (*.lgm)", L"*.lgm" }, { L"All files", L"*.*" } }; IFileDialog_SetFileTypes(d, 2, s); }
    if (start && *start) {
        wchar_t *dir = is_folder(start) ? copy_text(start) : folder_of(start); IShellItem *i;
        if (*dir && SUCCEEDED(SHCreateItemFromParsingName(dir, NULL, &IID_IShellItem, (void **)&i))) { IFileDialog_SetFolder(d, i); IShellItem_Release(i); }
        if (how == PICK_SAVE) IFileDialog_SetFileName(d, base_name(start));
        free(dir);
    }
    if (SUCCEEDED(IFileDialog_Show(d, w))) {
        IShellItem *i; wchar_t *s; IShellItemArray *a; DWORD n = 0;
        if (how == PICK_FILES) {
            if (SUCCEEDED(IFileOpenDialog_GetResults((IFileOpenDialog *)d, &a))) {
                IShellItemArray_GetCount(a, &n);
                for (DWORD k = 0; k < n; k++) if (SUCCEEDED(IShellItemArray_GetItemAt(a, k, &i))) {
                    if (SUCCEEDED(IShellItem_GetDisplayName(i, SIGDN_FILESYSPATH, &s))) { paths_add(to, s); CoTaskMemFree(s); got = 1; }
                    IShellItem_Release(i);
                }
                IShellItemArray_Release(a);
            }
        } else if (SUCCEEDED(IFileDialog_GetResult(d, &i))) {
            if (SUCCEEDED(IShellItem_GetDisplayName(i, SIGDN_FILESYSPATH, &s))) { paths_add(to, s); CoTaskMemFree(s); got = 1; }
            IShellItem_Release(i);
        }
    }
    IFileDialog_Release(d);
    return got;
}

/* ---- layout ---- */
typedef struct { const Anchor *a; int n; UINT dpi; SIZE client, window; RECT r[]; } Layout;
#define LAYOUT L"logami layout"
void layout_start(HWND w, const Anchor *a, int n) {
    Layout *l = need(calloc(1, sizeof *l + (size_t)n * sizeof(RECT))); RECT r;
    l->a = a; l->n = n; l->dpi = GetDpiForWindow(w);
    GetClientRect(w, &r); l->client = (SIZE){ r.right, r.bottom };
    GetWindowRect(w, &r); l->window = (SIZE){ r.right - r.left, r.bottom - r.top };
    for (int i = 0; i < n; i++) { GetWindowRect(GetDlgItem(w, a[i].id), l->r + i); MapWindowPoints(NULL, w, (POINT *)(void *)(l->r + i), 2); }
    SetPropW(w, LAYOUT, l);
}
void layout_size(HWND w) {
    const Layout *l = GetPropW(w, LAYOUT); RECT c;
    if (!l) return;
    const int dpi = (int)GetDpiForWindow(w), was = (int)l->dpi;
#define AT(x) MulDiv((int)(x), dpi, was)
    GetClientRect(w, &c);
    const int dx = c.right - AT(l->client.cx), dy = c.bottom - AT(l->client.cy);
    HDWP h = BeginDeferWindowPos(l->n);
    for (int i = 0; i < l->n; i++) {
        const int e = l->a[i].edges; RECT r = { AT(l->r[i].left), AT(l->r[i].top), AT(l->r[i].right), AT(l->r[i].bottom) };
        if (e & A_R) { r.right += dx; if (!(e & A_L)) r.left += dx; }
        if (e & A_B) { r.bottom += dy; if (!(e & A_T)) r.top += dy; }
        if (h) h = DeferWindowPos(h, GetDlgItem(w, l->a[i].id), NULL, r.left, r.top, r.right > r.left ? r.right - r.left : 0, r.bottom > r.top ? r.bottom - r.top : 0, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (h) EndDeferWindowPos(h);
#undef AT
}
void layout_min(HWND w, MINMAXINFO *m) {
    const Layout *l = GetPropW(w, LAYOUT);
    if (l) m->ptMinTrackSize = (POINT){ MulDiv((int)l->window.cx, (int)GetDpiForWindow(w), (int)l->dpi) * 3 / 4, MulDiv((int)l->window.cy, (int)GetDpiForWindow(w), (int)l->dpi) * 3 / 4 };
}
void layout_end(HWND w) { free(RemovePropW(w, LAYOUT)); }

/* ---- choices ---- */
static HWND item(HWND w, int id) { return GetDlgItem(w, id); }
static void add_choice(HWND c, const wchar_t *s, int value) { SendMessageW(c, CB_SETITEMDATA, (WPARAM)SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)s), value); }
static void select_value(HWND c, int value) {
    const int n = (int)SendMessageW(c, CB_GETCOUNT, 0, 0);
    for (int i = 0; i < n; i++) if ((int)SendMessageW(c, CB_GETITEMDATA, (WPARAM)i, 0) == value) { SendMessageW(c, CB_SETCURSEL, (WPARAM)i, 0); return; }
}
static int selected_value(HWND c, int none) {
    const int i = (int)SendMessageW(c, CB_GETCURSEL, 0, 0);
    return i < 0 ? none : (int)SendMessageW(c, CB_GETITEMDATA, (WPARAM)i, 0);
}
void fill_level(HWND w, int level) {
    static const wchar_t *const s[] = { L"1 - fastest", L"2", L"3 - default", L"4", L"5", L"6", L"7", L"8", L"9 - smallest file" };
    for (int i = 0; i < 9; i++) add_choice(item(w, IDC_LEVEL), s[i], i + 1);
    select_value(item(w, IDC_LEVEL), level);
}
void fill_threads(HWND w, int threads) {
    HWND c = item(w, IDC_THREADS); const int cpus = (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS), n = cpus > 256 ? 256 : cpus;
    add_choice(c, L"Automatic", -1); add_choice(c, L"All CPUs", 0);
    for (int i = 1; i <= (threads > n ? threads : n); i++) { wchar_t b[16]; swprintf(b, 16, L"%d", i); add_choice(c, b, i); }
    select_value(c, threads);
}
void fill_memory(HWND w, int mb) {
    HWND c = item(w, IDC_MEMORY); wchar_t b[16];
    static const int v[] = { 1024, 2048, 4096, 8192, 16384 };
    add_choice(c, L"Automatic", -1); add_choice(c, L"No limit", 0);
    for (int i = 0; i < 5; i++) { swprintf(b, 16, L"%d", v[i]); add_choice(c, b, v[i]); }
    swprintf(b, 16, L"%d", mb);
    SetWindowTextW(c, mb < 0 ? L"Automatic" : mb ? b : L"No limit");
}
int get_level(HWND w) { return selected_value(item(w, IDC_LEVEL), 3); }
int get_threads(HWND w) { return selected_value(item(w, IDC_THREADS), -1); }
int get_memory(HWND w, int *mb) {
    wchar_t *t = get_text(w, IDC_MEMORY), *e; const long v = wcstol(t, &e, 10); int good = 1;
    while (*e == L' ') e++;
    if (!*t || !_wcsicmp(t, L"Automatic")) *mb = -1;
    else if (!_wcsicmp(t, L"No limit")) *mb = 0;
    else if (e == t || *e || v < 0 || v > 1 << 24) good = say(w, TD_ERROR_ICON, L"The memory limit is not correct", L"Write a number of megabytes from 0 to 16777216, or select \"Automatic\" or \"No limit\".");
    else *mb = (int)v;
    free(t);
    return good;
}

/* ---- the worker process ---- */
/* Adds one argument, in the form that CommandLineToArgvW reads. */
static wchar_t *quote(wchar_t *o, const wchar_t *s) {
    *o++ = L' '; *o++ = L'"';
    for (;; s++) {
        size_t k = 0;
        while (*s == L'\\') { s++; k++; }
        if (!*s) { for (k *= 2; k; k--) *o++ = L'\\'; break; }
        if (*s == L'"') k = 2 * k + 1;
        for (; k; k--) *o++ = L'\\';
        *o++ = *s;
    }
    *o++ = L'"'; *o = 0;
    return o;
}
int child_start(Child *c, const JobArgs *a, HANDLE to) {
    SECURITY_ATTRIBUTES sa = { .nLength = sizeof sa, .bInheritHandle = TRUE };
    HANDLE in, out = NULL, err = NULL, h[3]; SIZE_T room = 0; size_t n = 64; int good = 0;
    wchar_t *exe = need(malloc(PATH_ROOM * sizeof *exe)), **w = need(calloc((size_t)a->n, sizeof *w));
    *c = (Child){ 0 };
    GetModuleFileNameW(NULL, exe, PATH_ROOM);
    for (int i = 0; i < a->n; i++) { w[i] = wide(a->v[i]); n += 2 * wcslen(w[i]) + 4; }
    wchar_t *line = need(malloc((n + 2 * wcslen(exe)) * sizeof *line)), *o = quote(line, exe);
    o = quote(o, L"--worker");
    for (int i = 0; i < a->n; i++) { o = quote(o, w[i]); free(w[i]); }
    free(w);
    in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    if (to) DuplicateHandle(GetCurrentProcess(), to, GetCurrentProcess(), &out, 0, TRUE, DUPLICATE_SAME_ACCESS);
    else if (CreatePipe(&c->out, &out, &sa, 1 << 20)) SetHandleInformation(c->out, HANDLE_FLAG_INHERIT, 0);
    if (CreatePipe(&c->err, &err, &sa, 0)) SetHandleInformation(c->err, HANDLE_FLAG_INHERIT, 0);
    h[0] = in; h[1] = out; h[2] = err;
    InitializeProcThreadAttributeList(NULL, 1, 0, &room);
    STARTUPINFOEXW si = { .StartupInfo = { .cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = in, .hStdOutput = out, .hStdError = err }, .lpAttributeList = need(malloc(room)) };
    PROCESS_INFORMATION pi;
    /* The worker gets only these three handles, and it stops if this program stops. */
    if (out && err && in != INVALID_HANDLE_VALUE && InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &room)) {
        if (UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, h, sizeof h, NULL, NULL) && wcslen(line) < 32767 &&
            CreateProcessW(exe, line + 1, NULL, NULL, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, NULL, NULL, &si.StartupInfo, &pi)) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = { .BasicLimitInformation = { .LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE } };
            c->group = CreateJobObjectW(NULL, NULL);
            if (c->group) { SetInformationJobObject(c->group, JobObjectExtendedLimitInformation, &li, sizeof li); AssignProcessToJobObject(c->group, pi.hProcess); }
            c->process = pi.hProcess;
            ResumeThread(pi.hThread); CloseHandle(pi.hThread);
            good = 1;
        }
        DeleteProcThreadAttributeList(si.lpAttributeList);
    }
    free(si.lpAttributeList); free(line); free(exe);
    if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
    if (out) CloseHandle(out);
    if (err) CloseHandle(err);
    if (!good) { if (c->out) CloseHandle(c->out); if (c->err) CloseHandle(c->err); *c = (Child){ 0 }; }
    return good;
}
void child_stop(Child *c) { if (c->process) TerminateProcess(c->process, 255); }
/* Windows has no documented function for a full process. All debuggers use these two. */
void child_pause(Child *c, int on) {
    typedef LONG (WINAPI *Fn)(HANDLE);
    if (!c->process || c->paused == on) return;
    Fn f = (Fn)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), on ? "NtSuspendProcess" : "NtResumeProcess");
    if (f && f(c->process) >= 0) c->paused = on;
}
int child_end(Child *c) {
    DWORD code = 255;
    if (c->out) CloseHandle(c->out);
    if (c->err) CloseHandle(c->err);
    if (c->process) { WaitForSingleObject(c->process, INFINITE); GetExitCodeProcess(c->process, &code); CloseHandle(c->process); }
    if (c->group) CloseHandle(c->group);
    *c = (Child){ 0 };
    return (int)code;
}
void child_messages(Child *c, void (*line)(void *to, char *text), void *to) {
    Lines l = { .n = 0 }; DWORD k;
    while (ReadFile(c->err, l.b + l.n, (DWORD)(sizeof l.b - 1 - l.n), &k, NULL) && k) {
        l.n += k; l.b[l.n] = 0;
        for (char *e; (e = strchr(l.b, '\n')) || l.n == sizeof l.b - 1;) {
            const size_t used = e ? (size_t)(e - l.b) + 1 : l.n; char s[sizeof l.b];
            memcpy(s, l.b, used); s[used < sizeof s ? used : sizeof s - 1] = 0;
            line(to, s);
            l.n -= used; memmove(l.b, l.b + used, l.n + 1);
        }
    }
    if (l.n) line(to, l.b);
}

/* ---- memory for the results ---- */
/* The address space is for the largest text. Windows gives memory only for the used part, and the data does not move. */
int job_text_room(JobText *t, size_t bytes, size_t lines) {
    if (!t->p) {
        t->p = VirtualAlloc(NULL, JOB_TEXT_MAX, MEM_RESERVE, PAGE_READWRITE);
        t->line = VirtualAlloc(NULL, JOB_LINES_MAX * sizeof *t->line, MEM_RESERVE, PAGE_READWRITE);
        if (!t->p || !t->line) return 0;
    }
    const size_t step = 1 << 20, l0 = t->n * sizeof *t->line, l1 = lines * sizeof *t->line;
    /* commit again has no effect on pages with data */
    if ((!t->size || (bytes - 1) / step != (t->size - 1) / step) && bytes) { const size_t a = t->size ? (t->size - 1) / step * step : 0; if (!VirtualAlloc(t->p + a, ((bytes - 1) / step + 1) * step - a, MEM_COMMIT, PAGE_READWRITE)) return 0; }
    if (!t->n || (l1 - 1) / step != (l0 - 1) / step) {
        const size_t a = t->n ? (l0 - 1) / step * step : 0; size_t b = ((l1 - 1) / step + 1) * step;
        if (b > JOB_LINES_MAX * sizeof *t->line) b = JOB_LINES_MAX * sizeof *t->line;
        if (!VirtualAlloc((char *)t->line + a, b - a, MEM_COMMIT, PAGE_READWRITE)) return 0;
    }
    return 1;
}
