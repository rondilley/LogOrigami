/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The menu of Windows Explorer and the file type .lgm. All keys are for this user only, below HKEY_CURRENT_USER, and
   all their names are constants. The program changes them only if the user selects this in the options. */
#include "win32.h"
#include <stdlib.h>
#include <shlobj.h>

HKEY explorer_root = HKEY_CURRENT_USER;                 /* the test has a different one */
#define CLASSES L"Software\\Classes\\"
#define FILE_MENU CLASSES L"*\\shell\\logami"
#define LGM_MENU CLASSES L"SystemFileAssociations\\.lgm\\shell\\logami"
#define FOLDER_MENU CLASSES L"Directory\\shell\\logami"
#define TYPE CLASSES L"logami.lgm"
#define EXTENSION CLASSES L".lgm"

static int set(const wchar_t *key, const wchar_t *name, const wchar_t *value) {
    return !RegSetKeyValueW(explorer_root, key, name, REG_SZ, value, (DWORD)((wcslen(value) + 1) * sizeof *value));
}
static int has(const wchar_t *key) {
    HKEY k;
    if (RegOpenKeyExW(explorer_root, key, 0, KEY_READ, &k)) return 0;
    RegCloseKey(k);
    return 1;
}
int explorer_has_menu(void) { return has(FILE_MENU) || has(LGM_MENU); }
int explorer_has_type(void) { return has(TYPE); }

/* One item of a submenu. The items are in the sequence of their key names. */
static int verb(const wchar_t *menu, int i, const wchar_t *text, const wchar_t *option, const wchar_t *exe) {
    wchar_t *k = print_text(L"%ls\\shell\\%02d", menu, i), *c = print_text(L"%ls\\command", k), *v = print_text(L"\"%ls\" %ls \"%%1\"", exe, option);
    const int good = set(k, L"MUIVerb", text) && set(k, L"MultiSelectModel", L"Player") && set(c, NULL, v);
    free(k); free(c); free(v);
    return good;
}
static int menu(const wchar_t *key, const wchar_t *exe) {
    return set(key, L"MUIVerb", L"logami") && set(key, L"Icon", exe) && set(key, L"SubCommands", L"") && set(key, L"MultiSelectModel", L"Player");
}
int explorer_set(int want_menu, int want_type) {
    wchar_t *exe = need(malloc(PATH_ROOM * sizeof *exe)); int good = 1;
    GetModuleFileNameW(NULL, exe, PATH_ROOM);
    if (want_menu) {
        good &= menu(FILE_MENU, exe) && set(FILE_MENU, L"AppliesTo", L"NOT System.FileExtension:=\".lgm\"");
        good &= verb(FILE_MENU, 1, L"Compress...", L"--add", exe) && verb(FILE_MENU, 2, L"Compress here", L"--add-here", exe);
        good &= menu(LGM_MENU, exe) && verb(LGM_MENU, 1, L"Open and search", L"--search", exe) && verb(LGM_MENU, 2, L"Extract...", L"--extract", exe) &&
            verb(LGM_MENU, 3, L"Extract here", L"--extract-here", exe) && verb(LGM_MENU, 4, L"Test", L"--test", exe) && verb(LGM_MENU, 5, L"Make an index", L"--index", exe);
        good &= menu(FOLDER_MENU, exe) && verb(FOLDER_MENU, 1, L"Open", L"--open", exe) && verb(FOLDER_MENU, 2, L"Compress all files...", L"--add", exe) &&
            verb(FOLDER_MENU, 3, L"Search all .lgm files", L"--search", exe);
    } else {
        if (has(FILE_MENU)) good &= !RegDeleteTreeW(explorer_root, FILE_MENU);
        if (has(LGM_MENU)) good &= !RegDeleteTreeW(explorer_root, LGM_MENU);
        if (has(FOLDER_MENU)) good &= !RegDeleteTreeW(explorer_root, FOLDER_MENU);
    }
    if (want_type) {
        wchar_t *icon = print_text(L"%ls,0", exe), *open = print_text(L"\"%ls\" \"%%1\"", exe), old[64]; DWORD n = sizeof old;
        good &= set(TYPE, NULL, L"Compressed log") && set(TYPE L"\\DefaultIcon", NULL, icon) && set(TYPE L"\\shell\\open\\command", NULL, open);
        good &= set(EXTENSION L"\\OpenWithProgids", L"logami.lgm", L"");
        /* A different program can already have the type. Then Windows asks the user. */
        if (RegGetValueW(explorer_root, EXTENSION, NULL, RRF_RT_REG_SZ, NULL, old, &n) || !*old) good &= set(EXTENSION, NULL, L"logami.lgm");
        free(icon); free(open);
    } else {
        wchar_t old[64]; DWORD n = sizeof old;
        if (has(TYPE)) good &= !RegDeleteTreeW(explorer_root, TYPE);
        RegDeleteKeyValueW(explorer_root, EXTENSION L"\\OpenWithProgids", L"logami.lgm");
        if (!RegGetValueW(explorer_root, EXTENSION, NULL, RRF_RT_REG_SZ, NULL, old, &n) && !wcscmp(old, L"logami.lgm")) RegDeleteKeyValueW(explorer_root, EXTENSION, NULL);
    }
    free(exe);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    return good;
}
