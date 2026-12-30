/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Shared by the windows of the Cocoa program, for macOS. A path is an NSString with the same characters as in the file
   system: do not use fileSystemRepresentation, because it changes the form of some characters. */
#ifndef LGM_MAC_H
#define LGM_MAC_H
#include <sys/types.h>
#include "../job.h"

/* ---- the worker process: child.c ---- */
typedef struct { pid_t pid; int out, err, paused; } Child;
#define NO_CHILD ((Child){ .out = -1, .err = -1 })
int child_start(Child *c, const JobArgs *a, int to);   /* to: a file for its output. -1: a pipe in c->out. Returns 0 or errno. */
void child_stop(Child *c);                       /* at once. The caller must then use child_end. */
void child_pause(Child *c, int on);
void child_wait(const Child *c);                 /* waits, but does not end the use of c. No lock is necessary. */
int child_end(Child *c);                         /* the exit status, or 256 and the number of the signal */
void child_messages(Child *c, void (*line)(void *to, char *text), void *to);   /* reads the messages to the end */
void child_follow(void);                         /* in the worker: stop if the windows stop */
void job_text_free(JobText *t);

/* ---- text: util.m ---- */
size_t utf8_size(const char *p, size_t n);       /* the bytes of the character at p, or 0 if it is not correct */

#ifdef __OBJC__
#import <Cocoa/Cocoa.h>

extern JobOpt settings;                          /* the defaults of the user */
typedef NSArray<NSString *> Paths;

NSString *text_of(const char *p, size_t n);      /* a byte that is not correct becomes U+FFFD, and NUL becomes a space */
#define text_z(s) text_of(s, strlen(s))
#define text_f(...) [NSString stringWithFormat:__VA_ARGS__]
NSString *number_text(uint64_t n);
NSString *bytes_text(uint64_t n);
NSString *time_text(double seconds);

/* ---- messages and settings ---- */
void say(NSWindow *w, NSString *title, NSString *text);
void ask(NSWindow *w, NSString *title, NSString *text, NSString *yes, void (^f)(void));   /* f: only for yes */
void settings_load(void);
void settings_save(void);

/* ---- paths ---- */
NSString *full_path(NSString *s, NSString *base);   /* from the root, without "." and "..". "~" is the folder of the user. */
int is_folder(NSString *path);
int is_file(NSString *path);                     /* a usual file: not a folder, a device, or a pipe */
int file_exists(NSString *path);                 /* also a symbolic link to nothing */
uint64_t file_size(NSString *path);
int same_file(NSString *a, NSString *b);
int is_lgm(NSString *path);
Paths *names_in(NSString *folder);     /* nil: errno has the cause */
int put_file(NSString *tmp, NSString *dst, int replace);   /* gives the temporary file its name. Returns 0 or errno. */

/* ---- system dialogs, and files that the user drops on a window. f gets the paths only if there are some. ---- */
enum { PICK_FILES, PICK_FOLDER, PICK_SAVE };
void pick(NSWindow *w, int how, NSString *title, NSString *start, int lgm, void (^f)(Paths *l));
Paths *dropped_files(id<NSDraggingInfo> d);

/* ---- windows ---- */
NSWindow *window_new(NSString *title, NSView *page, int resize);
void present(NSWindow *w, NSWindow *owner, id keep);   /* with an owner, it is a sheet. keep stays until the end. */
void dismiss(NSWindow *w);

/* ---- parts of the windows ---- */
NSTextField *label_new(NSString *s);
NSTextField *path_label(NSString *s);            /* it cuts a long text in the center */
NSButton *button_new(NSString *s, id target, SEL f);
NSButton *check_new(NSString *s, int on);
NSPopUpButton *popup_new(NSArray<NSString *> *l, NSInteger at);
NSView *space_new(void);                         /* gets the remaining width of a row */
NSStackView *row_new(NSArray<NSView *> *l);
NSStackView *page_new(NSArray<NSView *> *l);     /* one below the other, each with the full width */
NSGridView *fields_new(NSArray<NSArray<NSView *> *> *l);   /* labels and controls */
NSScrollView *scrolled(NSView *v, double h);     /* h: the minimum height */
NSTextView *text_new(int edit);
typedef struct { const char *title; int width, right; } Column;
NSTableView *table_new(NSTableView *t, const Column *c, int n, id owner);   /* the first column gets the remaining width */
NSView *cell_new(NSTableView *t, NSTableColumn *c, NSString *s, NSImage *icon);
NSPopUpButton *level_new(int level);
NSPopUpButton *threads_new(int threads);
NSComboBox *memory_new(int mb);
#define level_get(w) ((int)(w).indexOfSelectedItem + 1)
#define threads_get(w) ((int)(w).indexOfSelectedItem - 1)
int memory_get(NSComboBox *w, int *mb);          /* 0: not a number. It shows a message. */
#define is_on(w) ((w).state == NSControlStateValueOn)

/* ---- the work ---- */
enum { EXISTS_ASK, EXISTS_REPLACE, EXISTS_SKIP, EXISTS_RENAME };
/* dst nil: no result file (test). follow: make the index of the result of the work before this one. */
@interface Work : NSObject
@property int op, follow;
@property NSString *src, *dst;
@end
Work *work_new(int op, NSString *src, NSString *dst);
void run_works(NSArray<Work *> *l, const JobOpt *o, int exists);

void compress_dialog(NSWindow *owner, Paths *files);   /* files and folders */
void extract_dialog(NSWindow *owner, Paths *files, int recover);
void work_now(NSWindow *owner, Paths *files, int op);  /* without a dialog */
Paths *lgm_files(Paths *files);                  /* the .lgm files, also those in folders */
void search_window(Paths *files, int preview);
void options_window(void);
void about_window(void);
void main_window(NSString *path);
void main_refresh(void);

/* ---- the program: app.m ---- */
/* Commands of the menu and the tool bar. The number is the tag of the item. */
enum { DO_OPEN, DO_BROWSE, DO_COMPRESS, DO_EXTRACT, DO_EXTRACT_HERE, DO_TEST, DO_DELETE, DO_COPY_PATH, DO_INFO, DO_UP, DO_REFRESH, DO_SEARCH, DO_INDEX, DO_RECOVER, DO_OPTIONS, DO_ABOUT, DO_ADDRESS, DO_HIDDEN, COMMANDS };
@protocol Commands
- (void)command:(id)sender;
@end
NSMenuItem *command_item(int c);
void open_paths(int what, Paths *l);             /* what: the number of the verb in the command line, or -1 */
void app_start(int what, Paths *l);              /* runs the program to its end */
/* Work in a window. Before the program stops, it asks the user, and uses stop. */
void busy_begin(id who, void (^stop)(void));
void busy_end(id who);

/* ---- the text of the results: view.m ---- */
@interface ResultView : NSView
/* The view reads t, and the caller keeps it. term: the texts to mark. The view keeps the pointers. */
- (void)show:(const JobText *)t terms:(const char *const *)term count:(int)n;
- (void)update;                                  /* there are more lines */
- (void)copyLines;                               /* the selected lines, or all lines */
@end
#endif
#endif
