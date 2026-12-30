/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Shared by the windows of the GTK program, for Linux and FreeBSD. A path is bytes, as the system gives it. It is possibly
   not UTF-8, so only shown() makes text for a window from it. */
#ifndef LGM_GTK_H
#define LGM_GTK_H
#include <gtk/gtk.h>
#include <sys/types.h>
#include "../job.h"

#define APP_ID "com.rondilley.logami"
#define RESOURCES "/com/rondilley/logami/"

extern GtkApplication *app;
extern JobOpt settings;                          /* the defaults of the user */

/* ---- messages and settings: util.c. The functions with a callback return at once. ---- */
void say(GtkWindow *w, const char *title, const char *text);
void ask(GtkWindow *w, const char *title, const char *text, const char *yes, void (*f)(void *data), void *data);   /* f: only for yes */
void settings_load(void);
void settings_save(void);

/* ---- paths ---- */
typedef GPtrArray Paths;                         /* of char *, which it owns */
Paths *paths_new(void);
void paths_add(Paths *l, const char *s);
#define path_at(l, i) ((const char *)(l)->pdata[i])
const char *base_name(const char *path);
char *shown(const char *path);                   /* UTF-8. The caller frees it with g_free. */
int is_folder(const char *path);
int is_file(const char *path);                   /* a usual file: not a folder, a device, or a pipe */
int file_exists(const char *path);               /* also a symbolic link to nothing */
uint64_t file_size(const char *path);
int same_file(const char *a, const char *b);
int is_lgm(const char *path);
int put_file(const char *tmp, const char *dst, int replace);   /* gives the temporary file its name. Returns 0 or errno. */

/* ---- system dialogs. f gets the paths only if the user selected some. ---- */
enum { PICK_FILES, PICK_FOLDER, PICK_SAVE };
void pick(GtkWindow *w, int how, const char *title, const char *start, int lgm, void (*f)(void *data, Paths *l), void *data);
void accept_files(GtkWidget *w, void (*f)(void *data, Paths *l), void *data);   /* files that the user drops on w */

/* ---- one line of a table ---- */
#define CELLS 7
G_DECLARE_FINAL_TYPE(Row, row, LGM, ROW, GObject)
struct _Row {
    GObject parent;
    char *cell[CELLS]; GIcon *icon;              /* what the table shows */
    char *name, *key;                            /* a path, and the text for the sequence of the names */
    int dir, state, index; uint64_t size; int64_t time; JobTotals t;   /* main window. state: 1 has totals, 2 is not a good .lgm */
};
Row *row_new(const char *name);
void row_set(Row *r, int c, const char *s);
typedef struct { const char *title; int width, right; } Column;
GtkWidget *table(GtkSelectionModel *m, const Column *c, int n, int icons);   /* takes m. The first column gets the remaining width. */

/* ---- parts of the windows ---- */
GtkWidget *window_new(GtkWindow *owner, const char *title, int w, int h);   /* with an owner, it is a modal dialog */
GtkWidget *text_label(const char *s);            /* at the left. "_" marks the key */
GtkWidget *button_new(const char *s, GCallback f, void *data);
GtkWidget *field(GtkGrid *g, int row, const char *s, GtkWidget *w);         /* a label and a control. Returns w. */
GtkWidget *level_new(int level);
GtkWidget *threads_new(int threads);
GtkWidget *memory_new(int mb);
int level_get(GtkWidget *w);
int threads_get(GtkWidget *w);
int memory_get(GtkWidget *w, int *mb);           /* 0: not a number. It shows a message. */
#define is_on(w) gtk_check_button_get_active(GTK_CHECK_BUTTON(w))

/* ---- the worker process: child.c ---- */
typedef struct { pid_t pid; int out, err, paused; } Child;
int child_start(Child *c, const JobArgs *a, int to);   /* to: a file for its output. -1: a pipe in c->out. Returns 0 or errno. */
void child_stop(Child *c);                       /* at once. The caller must then use child_end. */
void child_pause(Child *c, int on);
void child_wait(const Child *c);                 /* waits, but does not end the use of c. No lock is necessary. */
int child_end(Child *c);                         /* the exit status, or 256 and the number of the signal */
void child_messages(Child *c, void (*line)(void *to, char *text), void *to);   /* reads the messages to the end */
void job_text_free(JobText *t);

/* ---- windows ---- */
enum { EXISTS_ASK, EXISTS_REPLACE, EXISTS_SKIP, EXISTS_RENAME };
/* dst NULL: no result file (test). follow: make the index of the result of the work before this one. */
typedef struct { int op, follow; char *src, *dst; } Work;
typedef struct { Work *w; int n, cap; } Works;
void works_add(Works *l, int op, const char *src, const char *dst);
void run_works(Works *l, const JobOpt *o, int exists);   /* takes the contents of l */

void compress_dialog(GtkWindow *owner, const Paths *files);      /* files and folders */
void extract_dialog(GtkWindow *owner, const Paths *files, int recover);
void work_now(GtkWindow *owner, const Paths *files, int op);     /* without a dialog */
Paths *lgm_files(const Paths *files);            /* the .lgm files, also those in folders */
void search_window(const Paths *files, int preview);
void options_dialog(GtkWindow *owner);
void about(GtkWindow *owner);
void main_window(const char *path);
void main_refresh(void);

/* ---- the text of the results: view.c ---- */
GtkWidget *view_new(void);
/* The view reads t, and the caller keeps it. term: the texts to mark. The view keeps the pointers. */
void view_set(GtkWidget *w, const JobText *t, const char *const *term, int terms);
void view_update(GtkWidget *w);                  /* there are more lines */
void view_copy(GtkWidget *w);                    /* the selected lines, or all lines */
#endif
