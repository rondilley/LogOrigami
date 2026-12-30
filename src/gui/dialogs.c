/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The dialogs for compression, decompression, and options. */
#include "win32.h"
#include <stdlib.h>
#include <shlwapi.h>
#include <wincodec.h>

/* ---- the files of the selected files and folders. rel: the name below the selected folder ---- */
typedef struct { Paths full, rel; int refused; } Files;
static int is_lgi(const wchar_t *p) { const size_t n = wcslen(p); return n > 4 && !_wcsicmp(p + n - 4, L".lgi"); }
static void add_file(Files *f, const wchar_t *full, const wchar_t *rel, int lgm) {
    if (lgm ? !is_lgm(full) && lgm != 2 : is_lgm(full) || is_lgi(full)) { f->refused++; return; }
    paths_add(&f->full, full); paths_add(&f->rel, rel);
}
static void add_folder(Files *f, const wchar_t *dir, const wchar_t *rel, int lgm) {
    WIN32_FIND_DATAW d; wchar_t *all = join(dir, L"*"); HANDLE h = FindFirstFileExW(all, FindExInfoBasic, &d, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    free(all);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
        wchar_t *p = join(dir, d.cFileName), *r = join(rel, d.cFileName);
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) add_file(f, p, r, lgm ? 1 : 0);
        else if (!(d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) add_folder(f, p, r, lgm);      /* a link can make a circle */
        free(p); free(r);
    } while (FindNextFileW(h, &d));
    FindClose(h);
}
/* lgm: 0 all files but not .lgm, 1 only .lgm, 2 .lgm in folders, and each file that the user selected */
static Files expand(const Paths *l, int lgm) {
    Files f = { 0 }; HCURSOR c = SetCursor(LoadCursorW(NULL, (PCWSTR)IDC_WAIT));
    for (int i = 0; i < l->n; i++) if (is_folder(l->p[i])) add_folder(&f, l->p[i], base_name(l->p[i]), lgm); else add_file(&f, l->p[i], base_name(l->p[i]), lgm);
    SetCursor(c);
    return f;
}
static void files_free(Files *f) { paths_free(&f->full); paths_free(&f->rel); }
static int none(HWND w, const Files *f, int lgm) {
    if (f->full.n) return 0;
    say(w, TD_INFORMATION_ICON, L"There are no files for this work", lgm ? L"Select compressed files (.lgm), or folders with these files." : L"Select files that are not compressed (.lgm), or folders with these files.");
    return 1;
}
static wchar_t *result_name(int op, const wchar_t *src) {
    char *u = utf8(src); const size_t room = strlen(u) + 8; char *o = need(malloc(room));
    if (!job_result_name(o, room, op, u)) { strcpy(o, u); strcat(o, ".txt"); }
    wchar_t *w = wide(o);
    free(u); free(o);
    return w;
}

/* ---- Compress and Extract ---- */
typedef struct { Files f; int op; Works out; JobOpt o; int exists; } Dialog;
static void show_level(HWND w) {
    static const wchar_t *const s[] = { L"", L"Fastest. The file is larger.", L"", L"Good for most logs.", L"", L"", L"", L"", L"", L"Slowest. Uses the most memory." };
    SetDlgItemTextW(w, IDC_LEVEL_HELP, s[get_level(w)]);
}
static int accept(HWND w, Dialog *d) {
    wchar_t *to = get_text(w, IDC_OUT), *t = to; const int op = d->op == OP_DECOMPRESS && IsDlgButtonChecked(w, IDC_RECOVER) ? OP_RECOVER : d->op;
    while (*t == L' ' || *t == L'"') t++;
    for (size_t n = wcslen(t); n && (t[n - 1] == L' ' || t[n - 1] == L'"'); ) t[--n] = 0;
    if (op == OP_COMPRESS) { d->o.level = get_level(w); d->o.verify = (int)IsDlgButtonChecked(w, IDC_VERIFY); d->o.index_after = (int)IsDlgButtonChecked(w, IDC_INDEX); }
    else if (!get_memory(w, &d->o.memory)) { free(to); return 0; }
    d->o.threads = get_threads(w);
    d->exists = (int)SendDlgItemMessageW(w, IDC_EXISTS, CB_GETCURSEL, 0, 0);
    if (!*t && d->f.full.n == 1) { free(to); return say(w, TD_ERROR_ICON, L"There is no name for the result", L"Write the name of a file or a folder in \"Write to\"."); }
    wchar_t *home = folder_of(d->f.full.p[0]), *out = !*t || !PathIsRelativeW(t) ? copy_text(t) : join(home, t); const size_t k = wcslen(out);
    const int folder = d->f.full.n > 1 || is_folder(out) || (k && (out[k - 1] == L'\\' || out[k - 1] == L'/'));
    for (int i = 0; i < d->f.full.n; i++) {
        wchar_t *dst;
        if (!folder) dst = copy_text(out);
        else if (!k) dst = result_name(op, d->f.full.p[i]);
        else { wchar_t *n = result_name(op, d->f.rel.p[i]); dst = join(out, n); free(n); }
        works_add(&d->out, op, d->f.full.p[i], dst);
        free(dst);
        if (op == OP_COMPRESS && d->o.index_after) works_add(&d->out, OP_INDEX, NULL, NULL);
    }
    free(home); free(out); free(to);
    return 1;
}
static INT_PTR CALLBACK work_proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    Dialog *d = (Dialog *)GetWindowLongPtrW(w, DWLP_USER);
    if (m == WM_INITDIALOG) {
        d = (Dialog *)b; SetWindowLongPtrW(w, DWLP_USER, b);
        uint64_t size = 0; char s[32], c[32]; const int n = d->f.full.n, one = n == 1;
        for (int i = 0; i < n; i++) size += file_size(d->f.full.p[i]);
        job_bytes(s, size); job_number(c, (uint64_t)n);
        wchar_t *ws = wide(s), *wc = wide(c), *t = one ? print_text(L"%ls  (%ls)", d->f.full.p[0], ws) : print_text(L"%ls files  (%ls)", wc, ws), *to = one ? result_name(d->op, d->f.full.p[0]) : copy_text(L"");
        SetDlgItemTextW(w, IDC_FILES, t); SetDlgItemTextW(w, IDC_OUT, to);
        SetDlgItemTextW(w, IDC_OUT_LABEL, one ? L"&Write to this file:" : L"&Write to this folder (empty: the folder of each source file):");
        free(ws); free(wc); free(t); free(to);
        fill_threads(w, d->o.threads);
        static const wchar_t *const e[] = { L"Ask me", L"Replace it", L"Skip the file", L"Keep both files" };
        for (int i = 0; i < 4; i++) SendDlgItemMessageW(w, IDC_EXISTS, CB_ADDSTRING, 0, (LPARAM)e[i]);
        SendDlgItemMessageW(w, IDC_EXISTS, CB_SETCURSEL, 0, 0);
        if (d->op == OP_COMPRESS) { fill_level(w, d->o.level); show_level(w); CheckDlgButton(w, IDC_INDEX, (UINT)d->o.index_after); CheckDlgButton(w, IDC_VERIFY, (UINT)d->o.verify); }
        else { fill_memory(w, d->o.memory); CheckDlgButton(w, IDC_RECOVER, d->op == OP_RECOVER); if (d->op == OP_RECOVER) SetWindowTextW(w, L"Recover"); }
        if (d->op == OP_RECOVER) d->op = OP_DECOMPRESS;
        if (!GetParent(w)) SetForegroundWindow(w);
        SendDlgItemMessageW(w, IDC_OUT, EM_SETSEL, 0, -1);
        return TRUE;
    }
    if (m != WM_COMMAND || !d) return FALSE;
    switch (LOWORD(a)) {
    case IDC_LEVEL: if (HIWORD(a) == CBN_SELCHANGE) show_level(w); return TRUE;
    case IDC_BROWSE: {
        Paths p = { 0 }; wchar_t *now = get_text(w, IDC_OUT); const int one = d->f.full.n == 1;
        if (pick(w, one ? PICK_SAVE : PICK_FOLDER, one ? L"Select the name of the result" : L"Select the folder of the results", *now ? now : d->f.full.p[0], 0, &p)) SetDlgItemTextW(w, IDC_OUT, p.p[0]);
        paths_free(&p); free(now);
        return TRUE;
    }
    case IDOK: if (accept(w, d)) EndDialog(w, IDOK); return TRUE;
    case IDCANCEL: EndDialog(w, IDCANCEL); return TRUE;
    }
    return FALSE;
}
static void dialog(HWND owner, const Paths *files, int op) {
    Dialog d = { .f = expand(files, op == OP_COMPRESS ? 0 : 2), .op = op, .o = settings };
    if (!none(owner, &d.f, op != OP_COMPRESS) && DialogBoxParamW(app, MAKEINTRESOURCEW(op == OP_COMPRESS ? IDD_COMPRESS : IDD_EXTRACT), owner, work_proc, (LPARAM)&d) == IDOK) run_works(owner, &d.out, &d.o, d.exists);
    files_free(&d.f);
}
void compress_dialog(HWND owner, const Paths *files) { dialog(owner, files, OP_COMPRESS); }
void extract_dialog(HWND owner, const Paths *files, int recover) { dialog(owner, files, recover ? OP_RECOVER : OP_DECOMPRESS); }

/* ---- work without a dialog ---- */
static void direct(HWND owner, const Paths *files, int op) {
    Files f = expand(files, op == OP_COMPRESS ? 0 : 1); Works l = { 0 };
    if (!none(owner, &f, op != OP_COMPRESS)) for (int i = 0; i < f.full.n; i++) {
        wchar_t *dst = op == OP_TEST ? NULL : result_name(op, f.full.p[i]);
        works_add(&l, op, f.full.p[i], dst);
        if (op == OP_COMPRESS && settings.index_after) works_add(&l, OP_INDEX, NULL, NULL);
        free(dst);
    }
    files_free(&f);
    run_works(owner, &l, &settings, EXISTS_ASK);
}
void compress_here(HWND owner, const Paths *files) { direct(owner, files, OP_COMPRESS); }
void extract_here(HWND owner, const Paths *files) { direct(owner, files, OP_DECOMPRESS); }
void test_files(HWND owner, const Paths *files) { direct(owner, files, OP_TEST); }
void index_files(HWND owner, const Paths *files) { direct(owner, files, OP_INDEX); }
void lgm_files(const Paths *files, Paths *to) {
    Files f = expand(files, 1);
    for (int i = 0; i < f.full.n; i++) paths_add(to, f.full.p[i]);
    files_free(&f);
}

/* ---- options ---- */
static INT_PTR CALLBACK options_proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    (void)b;
    if (m == WM_INITDIALOG) {
        fill_level(w, settings.level); fill_threads(w, settings.threads); fill_memory(w, settings.memory);
        CheckDlgButton(w, IDC_INDEX, (UINT)settings.index_after); CheckDlgButton(w, IDC_MENU, (UINT)explorer_has_menu()); CheckDlgButton(w, IDC_ASSOC, (UINT)explorer_has_type());
        return TRUE;
    }
    if (m != WM_COMMAND) return FALSE;
    if (LOWORD(a) == IDCANCEL) { EndDialog(w, IDCANCEL); return TRUE; }
    if (LOWORD(a) != IDOK) return FALSE;
    int mb;
    if (!get_memory(w, &mb)) return TRUE;
    settings.memory = mb; settings.level = get_level(w); settings.threads = get_threads(w); settings.index_after = (int)IsDlgButtonChecked(w, IDC_INDEX);
    settings_save();
    const int menu = (int)IsDlgButtonChecked(w, IDC_MENU), type = (int)IsDlgButtonChecked(w, IDC_ASSOC);
    if ((menu != explorer_has_menu() || type != explorer_has_type()) && !explorer_set(menu, type)) say(w, TD_ERROR_ICON, L"Windows Explorer did not accept all changes", L"The registry of this user is possibly read-only.");
    EndDialog(w, IDOK);
    return TRUE;
}
void options_dialog(HWND owner) { DialogBoxParamW(app, MAKEINTRESOURCEW(IDD_OPTIONS), owner, options_proc, 0); }

/* ---- about ---- */
/* Draws the logo in r, as large as possible, on white. The logo is a JPEG file in the resources. */
static void draw_logo(HDC dc, const RECT *r) {
    const HRSRC res = FindResourceW(app, MAKEINTRESOURCEW(IDR_LOGO), MAKEINTRESOURCEW(10));   /* RCDATA */
    IWICImagingFactory *f = NULL; IStream *in = NULL; IWICBitmapDecoder *d = NULL; IWICBitmapFrameDecode *frame = NULL; IWICBitmapScaler *scale = NULL; IWICFormatConverter *to = NULL;
    BYTE *px = NULL; UINT w = 0, h = 0; const int rw = (int)(r->right - r->left), rh = (int)(r->bottom - r->top);
    FillRect(dc, r, (HBRUSH)GetStockObject(WHITE_BRUSH));
    if (!res || rw < 1 || rh < 1 || !(in = SHCreateMemStream(LockResource(LoadResource(app, res)), SizeofResource(app, res)))) return;
    if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f))
        && SUCCEEDED(IWICImagingFactory_CreateDecoderFromStream(f, in, NULL, WICDecodeMetadataCacheOnDemand, &d)) && SUCCEEDED(IWICBitmapDecoder_GetFrame(d, 0, &frame))
        && SUCCEEDED(IWICBitmapFrameDecode_GetSize(frame, &w, &h)) && w && h) {
        int x = rw, y = MulDiv(rw, (int)h, (int)w);
        if (y > rh) { y = rh; x = MulDiv(rh, (int)w, (int)h); }
        if (x > 0 && y > 0 && SUCCEEDED(IWICImagingFactory_CreateBitmapScaler(f, &scale)) && SUCCEEDED(IWICBitmapScaler_Initialize(scale, (IWICBitmapSource *)frame, (UINT)x, (UINT)y, WICBitmapInterpolationModeFant))
            && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(f, &to)) && SUCCEEDED(IWICFormatConverter_Initialize(to, (IWICBitmapSource *)scale, &GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom))) {
            const UINT size = (UINT)x * (UINT)y * 4;
            const BITMAPINFO b = { .bmiHeader = { .biSize = sizeof b.bmiHeader, .biWidth = x, .biHeight = -y, .biPlanes = 1, .biBitCount = 32 } };
            px = need(malloc(size));
            if (SUCCEEDED(IWICFormatConverter_CopyPixels(to, NULL, (UINT)x * 4, size, px))) {
                for (UINT i = 0; i < size; i++) if (px[i] > 240) px[i] = 255;                 /* the paper of the logo is not fully white */
                SetDIBitsToDevice(dc, r->left + (rw - x) / 2, r->top + (rh - y) / 2, (DWORD)x, (DWORD)y, 0, 0, 0, (UINT)y, px, &b, DIB_RGB_COLORS);
            }
        }
    }
    free(px);
    if (to) IWICFormatConverter_Release(to);
    if (scale) IWICBitmapScaler_Release(scale);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (d) IWICBitmapDecoder_Release(d);
    if (f) IWICImagingFactory_Release(f);
    IStream_Release(in);
}
static INT_PTR CALLBACK about_proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    switch (m) {
    case WM_INITDIALOG: {
        LOGFONTW f;
        SetDlgItemTextW(w, IDC_NAME, L"logami " LPACKAGE);
        if (GetObjectW((HFONT)SendMessageW(w, WM_GETFONT, 0, 0), sizeof f, &f)) {
            f.lfHeight = f.lfHeight * 3 / 2; f.lfWeight = FW_SEMIBOLD;
            SetWindowLongPtrW(w, DWLP_USER, (LONG_PTR)CreateFontIndirectW(&f));
            SendDlgItemMessageW(w, IDC_NAME, WM_SETFONT, (WPARAM)GetWindowLongPtrW(w, DWLP_USER), 0);
        }
        return TRUE;
    }
    case WM_DRAWITEM: draw_logo(((const DRAWITEMSTRUCT *)b)->hDC, &((const DRAWITEMSTRUCT *)b)->rcItem); return TRUE;
    case WM_CTLCOLORDLG: case WM_CTLCOLORSTATIC: case WM_CTLCOLORBTN:                         /* the logo is black on white, so the window is also */
        SetTextColor((HDC)a, RGB(0, 0, 0)); SetBkColor((HDC)a, RGB(255, 255, 255));
        return (INT_PTR)GetStockObject(WHITE_BRUSH);
    case WM_COMMAND: if (LOWORD(a) == IDOK || LOWORD(a) == IDCANCEL) EndDialog(w, IDOK); return TRUE;
    case WM_DESTROY: { const HFONT f = (HFONT)GetWindowLongPtrW(w, DWLP_USER); if (f) DeleteObject(f); return FALSE; }
    }
    return FALSE;
}
void about(HWND owner) { DialogBoxParamW(app, MAKEINTRESOURCEW(IDD_ABOUT), owner, about_proc, 0); }
