/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The start of the Windows program.
     logami-gui [FOLDER | FILE.lgm]                  the main window, or the search window with the file
     logami-gui --add | --add-here | --extract | --extract-here | --recover | --test | --index | --search | --open PATH...
     logami-gui --worker ...                         the command line program, without a window */
#include "win32.h"
#include <stdio.h>
#include <stdlib.h>
#include <shellapi.h>
#include <shlobj.h>

int logami_main(int argc, char **argv);

static const wchar_t *const verb[] = { L"--add", L"--add-here", L"--extract", L"--extract-here", L"--recover", L"--test", L"--index", L"--search", L"--open" };
static void start(int v, const Paths *l) {
    switch (v) {
    case 0: compress_dialog(NULL, l); break;
    case 1: compress_here(NULL, l); break;
    case 2: extract_dialog(NULL, l, 0); break;
    case 3: extract_here(NULL, l); break;
    case 4: extract_dialog(NULL, l, 1); break;
    case 5: test_files(NULL, l); break;
    case 6: index_files(NULL, l); break;
    case 7: search_window(NULL, l, 0); break;
    default: main_window(l->n ? l->p[0] : L"");
    }
}

/* Windows Explorer starts one program for each selected file. The first one collects the names of the others. */
#define COLLECT L"logami collect"
static Paths collected;
static LRESULT CALLBACK collect_proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_COPYDATA) {
        const COPYDATASTRUCT *c = (const COPYDATASTRUCT *)b; const size_t n = c->cbData / sizeof(wchar_t); const wchar_t *s = c->lpData;
        if (!n || n > PATH_ROOM || s[n - 1]) return FALSE;
        paths_add(&collected, s); SetTimer(w, 1, 400, NULL);
        return TRUE;
    }
    if (m == WM_TIMER) { DestroyWindow(w); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(w, m, a, b);
}
/* Returns 0 if a different process got the names. */
static int collect(int v, const Paths *l) {
    wchar_t name[64]; swprintf(name, 64, L"Local\\logami-collect-%d", v);
    HANDLE mu = CreateMutexW(NULL, FALSE, name);
    for (int k = 0; mu && k < 100; k++) {
        const DWORD r = WaitForSingleObject(mu, 0);
        if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) {
            const WNDCLASSEXW c = { .cbSize = sizeof c, .lpfnWndProc = collect_proc, .hInstance = app, .lpszClassName = COLLECT }; MSG m;
            RegisterClassExW(&c);
            HWND w = CreateWindowExW(0, COLLECT, name, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, app, NULL);
            for (int i = 0; i < l->n; i++) paths_add(&collected, l->p[i]);
            if (w) { SetTimer(w, 1, 400, NULL); while (GetMessageW(&m, NULL, 0, 0) > 0) DispatchMessageW(&m); }
            ReleaseMutex(mu); CloseHandle(mu);
            return 1;
        }
        HWND w = FindWindowExW(HWND_MESSAGE, NULL, COLLECT, name); int sent = w != NULL;
        for (int i = 0; w && i < l->n; i++) { const COPYDATASTRUCT c = { .cbData = (DWORD)((wcslen(l->p[i]) + 1) * sizeof(wchar_t)), .lpData = l->p[i] }; sent &= SendMessageW(w, WM_COPYDATA, 0, (LPARAM)&c) == TRUE; }
        if (sent) { CloseHandle(mu); return 0; }
        Sleep(20);
    }
    if (mu) CloseHandle(mu);
    for (int i = 0; i < l->n; i++) paths_add(&collected, l->p[i]);
    return 1;
}

int WINAPI WinMain(HINSTANCE h, HINSTANCE p, LPSTR line, int show) {
    int n, v = -1; wchar_t **a = CommandLineToArgvW(GetCommandLineW(), &n); Paths l = { 0 };
    (void)p; (void)line; (void)show;
    app = h; need(a);
    if (n > 1 && !wcscmp(a[1], L"--worker")) {
        char **u = need(calloc((size_t)n, sizeof *u));
        u[0] = utf8(L"logami");
        for (int i = 2; i < n; i++) u[i - 1] = utf8(a[i]);
        return logami_main(n - 1, u);
    }
    for (int i = 1; i < n; i++) {
        if (i == 1) for (int k = 0; k < 9; k++) if (!wcscmp(a[1], verb[k])) v = k;
        if (i == 1 && v >= 0) continue;
        wchar_t *f = need(malloc(PATH_ROOM * sizeof *f));      /* the work must not depend on the current folder */
        paths_add(&l, GetFullPathNameW(a[i], PATH_ROOM, f, NULL) ? f : a[i]); free(f);
    }
    SetErrorMode(SEM_FAILCRITICALERRORS);
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 3;
    const INITCOMMONCONTROLSEX ic = { sizeof ic, ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&ic);
    settings_load(); view_register();
    if (v >= 0 && v < 8 && l.n) { if (!collect(v, &l)) return 0; start(v, &collected); }
    else if (v < 0 && l.n == 1 && is_lgm(l.p[0]) && !is_folder(l.p[0])) search_window(NULL, &l, 1);
    else {
        wchar_t *home = NULL;
        if (!l.n && SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_Documents, 0, NULL, &home))) paths_add(&l, home);
        CoTaskMemFree(home);
        start(8, &l);
    }
    HACCEL keys = LoadAcceleratorsW(app, MAKEINTRESOURCEW(IDR_MAIN)); MSG m;
    while (windows && GetMessageW(&m, NULL, 0, 0) > 0) {
        HWND root = m.hwnd ? GetAncestor(m.hwnd, GA_ROOT) : NULL; wchar_t c[32] = L"";
        if (root) GetClassNameW(root, c, 32);
        if (!wcscmp(c, L"logami main")) { if (TranslateAcceleratorW(root, keys, &m)) continue; }
        else if (!wcscmp(c, L"#32770") && IsDialogMessageW(root, &m)) continue;
        TranslateMessage(&m); DispatchMessageW(&m);
    }
    CoUninitialize();
    return 0;
}
