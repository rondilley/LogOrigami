/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* System functions for Windows. On other systems, this file is empty. */
#ifdef _WIN32
#define _CRT_RAND_S
#define PSAPI_VERSION 2                         /* GetProcessMemoryInfo is in kernel32 */
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <windows.h>
#include <psapi.h>
#include "win.h"

/* cmd.exe and PowerShell do not replace *.log with the file names. The start code of MinGW-w64 can do it, but it also
   changes a search term with '*' or '?'. Thus it is off, and main does it for the file names only. */
int _dowildcard = 0;
static int by_name(const void *a, const void *b) { return _stricmp(*(char *const *)a, *(char *const *)b); }
char **win_names(char **arg, int *count) {
    char **out = NULL; int n = 0, cap = 0;
    for (int i = 0; i < *count; i++) {
        WIN32_FIND_DATAA f; const char *s = arg[i], *name = s; HANDLE h = INVALID_HANDLE_VALUE; const int first = n;
        for (const char *p = s; *p; p++) if (*p == '/' || *p == '\\' || *p == ':') name = p + 1;
        if (strpbrk(name, "*?")) h = FindFirstFileA(s, &f);
        do {
            const int found = h != INVALID_HANDLE_VALUE;
            if (found && (!strcmp(f.cFileName, ".") || !strcmp(f.cFileName, ".."))) continue;
            if (n == cap) { cap = cap ? 2 * cap : 64; out = realloc(out, (size_t)cap * sizeof *out); if (!out) return NULL; }
            const size_t dir = (size_t)(name - s), len = found ? strlen(f.cFileName) : strlen(name);
            char *o = malloc(dir + len + 1);
            if (!o) return NULL;
            memcpy(o, s, dir); memcpy(o + dir, found ? f.cFileName : name, len); o[dir + len] = 0;
            out[n++] = o;
        } while (h != INVALID_HANDLE_VALUE && FindNextFileA(h, &f));
        if (h != INVALID_HANDLE_VALUE) { FindClose(h); if (n > first) qsort(out + first, (size_t)(n - first), sizeof *out, by_name); }
    }
    *count = n;
    return out;
}

int getentropy(void *p, size_t n) {
    unsigned v;
    for (unsigned char *o = p; n;) {
        size_t k = n < sizeof v ? n : sizeof v;
        if (rand_s(&v)) return -1;
        memcpy(o, &v, k); o += k; n -= k;
    }
    return 0;
}

int win_cores(void) { return (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS); }

double win_peak_mb(void) {
    PROCESS_MEMORY_COUNTERS m = { .cb = sizeof m };
    return GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m) ? (double)m.PeakWorkingSetSize / 1048576 : 0;
}

int win_is_console(int fd) {
    DWORD mode;
    return GetConsoleMode((HANDLE)_get_osfhandle(fd), &mode) != 0;
}

int win_same_file(int fd, const char *name) {
    BY_HANDLE_FILE_INFORMATION a, b;
    HANDLE h = CreateFileA(name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int same = GetFileInformationByHandle(h, &b) && GetFileInformationByHandle((HANDLE)_get_osfhandle(fd), &a) &&
        a.dwVolumeSerialNumber == b.dwVolumeSerialNumber && a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
    CloseHandle(h);
    return same;
}

/* Other reparse points, for example OneDrive files, are not links. */
int win_is_link(const char *name) {
    FILE_ATTRIBUTE_TAG_INFO t;
    HANDLE h = CreateFileA(name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int link = GetFileInformationByHandleEx(h, FileAttributeTagInfo, &t, sizeof t) &&
        t.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT && IsReparseTagNameSurrogate(t.ReparseTag);
    CloseHandle(h);
    return link;
}

void *win_reader(int fd) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE || GetFileType(h) != FILE_TYPE_DISK) return NULL;
    h = ReOpenFile(h, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0);
    return h == INVALID_HANDLE_VALUE ? NULL : h;
}
long long win_read_at(void *file, void *p, size_t n, unsigned long long at) {
    size_t r = 0;
    while (r < n) {
        OVERLAPPED o = { .Offset = (DWORD)(at + r), .OffsetHigh = (DWORD)((at + r) >> 32) }; DWORD k = 0;
        if (!ReadFile((HANDLE)file, (char *)p + r, n - r > 1u << 30 ? 1u << 30 : (DWORD)(n - r), &k, &o) && GetLastError() != ERROR_HANDLE_EOF) return -1;
        if (!k) break;
        r += k;
    }
    return (long long)r;
}
void win_reader_end(void *file) { CloseHandle((HANDLE)file); }
#else
typedef int win_empty;                          /* ISO C does not permit an empty file */
#endif
