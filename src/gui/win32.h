/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Shared by the windows of the Windows program. Paths are UTF-16 here, and UTF-8 in job.c. */
#ifndef LGM_WIN32_H
#define LGM_WIN32_H
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00                      /* Windows 10 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include "job.h"
#include "res.h"

#define TITLE L"logami"
#define WIDE_(s) L##s
#define WIDE(s) WIDE_(s)
#define LPACKAGE WIDE(PACKAGE_VERSION)
#define PATH_ROOM 32768                          /* characters: the limit of Windows */

extern HINSTANCE app;
extern JobOpt settings;                          /* the defaults of the user */
extern int windows;                              /* open windows. The program stops when the last one closes. */

/* ---- texts and messages: util.c ---- */
void *need(void *p);                             /* stops the program if p is NULL */
wchar_t *wide(const char *s);                    /* the caller frees these */
char *utf8(const wchar_t *s);
wchar_t *copy_text(const wchar_t *s);
wchar_t *print_text(const wchar_t *f, ...);
void set_text(HWND w, int id, const char *s);    /* id 0: the window */
wchar_t *get_text(HWND w, int id);
int say(HWND w, PCWSTR icon, const wchar_t *title, const wchar_t *text);   /* icon: TD_... Returns 0 */
int ask(HWND w, const wchar_t *title, const wchar_t *text, const wchar_t *yes);   /* 1: yes */
int scaled(HWND w, int x);                       /* x is for 96 dpi */
HFONT ui_font(HWND w, int mono);                 /* the caller deletes it */
void settings_load(void);
void settings_save(void);

/* ---- list of paths ---- */
typedef struct { wchar_t **p; int n, cap; } Paths;
void paths_add(Paths *l, const wchar_t *s);
void paths_free(Paths *l);
const wchar_t *base_name(const wchar_t *path);
wchar_t *folder_of(const wchar_t *path);         /* without the last '\', but with it for a drive */
wchar_t *join(const wchar_t *dir, const wchar_t *name);
int is_folder(const wchar_t *path);
int file_exists(const wchar_t *path);
uint64_t file_size(const wchar_t *path);
int same_file(const wchar_t *a, const wchar_t *b);
int is_lgm(const wchar_t *path);

/* ---- system dialogs ---- */
enum { PICK_FILES, PICK_FOLDER, PICK_SAVE };
int pick(HWND w, int how, const wchar_t *title, const wchar_t *start, int lgm, Paths *to);   /* 0: cancelled */

/* ---- layout: a window that the user can make larger ---- */
enum { A_L = 1, A_T = 2, A_R = 4, A_B = 8 };     /* the edges that the control follows */
typedef struct { int id, edges; } Anchor;
void layout_start(HWND w, const Anchor *a, int n);
void layout_size(HWND w);
void layout_min(HWND w, MINMAXINFO *m);
void layout_end(HWND w);

/* ---- choices ---- */
void fill_level(HWND w, int level);
void fill_threads(HWND w, int threads);
void fill_memory(HWND w, int mb);
int get_level(HWND w);
int get_threads(HWND w);
int get_memory(HWND w, int *mb);                 /* 0: not a number. It shows a message. */

/* ---- the worker process ---- */
typedef struct { HANDLE process, group, out, err; int paused; } Child;
/* to: a handle for its output. NULL: a pipe in c->out. Returns 0 if it cannot start. */
int child_start(Child *c, const JobArgs *a, HANDLE to);
void child_stop(Child *c);                       /* at once. The caller must then use child_end. */
void child_pause(Child *c, int on);
int child_end(Child *c);                         /* waits, and returns the exit status */
/* Reads the messages of the worker to the end. */
typedef struct { char b[4096]; size_t n; } Lines;
void child_messages(Child *c, void (*line)(void *to, char *text), void *to);

/* ---- windows ---- */
enum { EXISTS_ASK, EXISTS_REPLACE, EXISTS_SKIP, EXISTS_RENAME };
/* dst NULL: no result file (test). follow: make the index of the result of the work before this one. */
typedef struct { int op, follow; wchar_t *src, *dst; } Work;
typedef struct { Work *w; int n, cap; } Works;
void works_add(Works *l, int op, const wchar_t *src, const wchar_t *dst);
void run_works(HWND owner, Works *l, const JobOpt *o, int exists);   /* takes the contents of l */

void compress_dialog(HWND owner, const Paths *files);      /* files and folders */
void extract_dialog(HWND owner, const Paths *files, int recover);
void compress_here(HWND owner, const Paths *files);
void extract_here(HWND owner, const Paths *files);
void test_files(HWND owner, const Paths *files);
void index_files(HWND owner, const Paths *files);
void search_window(HWND owner, const Paths *files, int preview);
void lgm_files(const Paths *files, Paths *to);      /* the .lgm files, also those in folders */
void options_dialog(HWND owner);
void about(HWND owner);
HWND main_window(const wchar_t *path);
void main_refresh(void);

/* ---- the text window of the results: view.c ---- */
#define VIEW_CLASS L"logami text"
#define VIEW_COPY (WM_APP + 20)                  /* copies the selected lines, or all lines */
void view_register(void);
/* The view reads t, and the caller keeps it. term: the texts to mark, UTF-8. The view keeps the pointers. */
void view_set(HWND v, const JobText *t, const char *const *term, int terms);
void view_update(HWND v);                        /* there are more lines */

/* ---- Windows Explorer: explorer.c ---- */
extern HKEY explorer_root;
int explorer_has_menu(void);
int explorer_has_type(void);
int explorer_set(int menu, int type);            /* 0: an error */
#endif
