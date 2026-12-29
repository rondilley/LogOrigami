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
char **win_names(char **arg, int *count);        /* replaces *.log with the file names, in sequence. NULL: no memory */
double win_peak_mb(void);
int win_is_console(int fd);                     /* isatty() is also true for NUL */
int win_same_file(int fd, const char *name);    /* st_ino is always 0 */
void *win_reader(int fd);                       /* a second handle of the file: reads by position do not wait for other threads. NULL: not possible */
long long win_read_at(void *file, void *p, size_t n, unsigned long long at);   /* the number of bytes, or -1 */
void win_reader_end(void *file);
int win_is_link(const char *name);              /* symbolic link or junction */
#endif
#endif
