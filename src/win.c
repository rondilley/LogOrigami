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

/* cmd.exe and PowerShell do not replace *.log with the file names. The start code of MinGW-w64 does it if this is not 0. */
int _dowildcard = -1;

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
#else
typedef int win_empty;                          /* ISO C does not permit an empty file */
#endif
