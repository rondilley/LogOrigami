/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The system functions that Windows does not have, or that operate differently there. Names are UTF-8:
   the manifest (logami.manifest) selects that code page for the program. */
#ifndef LGM_WIN_H
#define LGM_WIN_H
#ifdef _WIN32
#include <stddef.h>
int getentropy(void *p, size_t n);
int win_cores(void);
double win_peak_mb(void);
int win_is_console(int fd);                     /* isatty() is also true for NUL */
int win_same_file(int fd, const char *name);    /* st_ino is always 0 */
int win_is_link(const char *name);              /* symbolic link or junction */
#endif
#endif
