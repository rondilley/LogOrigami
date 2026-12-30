/* Test of src/gui/explorer.c. All keys go to a registry file (a private hive), not to the registry of the user.
   usage: explorer NEW_FILE */
#include "../../src/gui/win32.h"
#include <stdio.h>
#include <stdlib.h>
#include <shellapi.h>

static int keys(HKEY k, const wchar_t *path, int show) {
    HKEY h; wchar_t n[300], v[2048]; int c = 0; DWORD t, z, y;
    if (RegOpenKeyExW(k, path, 0, KEY_READ, &h)) return 0;
    for (DWORD i = 0; y = 300, z = sizeof v - 2, !RegEnumValueW(h, i, n, &y, NULL, &t, (BYTE *)v, &z); i++) { v[z / 2] = 0; c++; if (show) printf("%ls  [%ls] = %ls\n", path, n, v); }
    for (DWORD i = 0; y = 300, !RegEnumKeyExW(h, i, n, &y, NULL, NULL, NULL, NULL); i++) { wchar_t p[1000]; swprintf(p, 1000, *path ? L"%ls\\%ls" : L"%ls%ls", path, n); c += keys(k, p, show); }
    RegCloseKey(h);
    return c;
}
int main(void) {
    int n, bad = 0; wchar_t **a = CommandLineToArgvW(GetCommandLineW(), &n); HKEY h;
    if (n != 2 || file_exists(a[1])) { puts("usage: explorer NEW_FILE"); return 2; }
    if (RegLoadAppKeyW(a[1], &h, KEY_ALL_ACCESS, 0, 0)) { puts("cannot make the private registry"); return 2; }
#define OK(x) do { const int good_ = (x); bad += !good_; printf("%s %s\n", good_ ? "ok  " : "BAD ", #x); } while (0)
    DWORD sub = 1, val = 1;
    if (RegQueryInfoKeyW(h, NULL, NULL, NULL, &sub, NULL, NULL, &val, NULL, NULL, NULL, NULL) || sub || val) { puts("the private registry is not empty: stop"); return 2; }
    explorer_root = h;                                       /* all functions of explorer.c use only this key */
    OK(!explorer_has_menu() && !explorer_has_type());
    OK(explorer_set(1, 1)); OK(explorer_has_menu() && explorer_has_type());
    keys(h, L"", 1);
    OK(explorer_set(1, 0)); OK(explorer_has_menu() && !explorer_has_type());
    OK(explorer_set(0, 0)); OK(!explorer_has_menu() && !explorer_has_type());
    OK(!keys(h, L"", 1));                    /* no value stays */
    RegSetKeyValueW(h, L"Software\\Classes\\.lgm", NULL, REG_SZ, L"other", 12);
    RegSetKeyValueW(h, L"Software\\Classes\\*\\shell\\other", NULL, REG_SZ, L"x", 4);
    OK(explorer_set(1, 1)); OK(explorer_set(0, 0));
    OK(keys(h, L"", 0) == 2);                /* the keys of other programs stay */
    RegCloseKey(h);
    return bad != 0;
}
