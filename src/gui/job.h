/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The part of the graphical program that is the same on all systems: options, file names, the command line of the
   worker process, and its messages. All names and texts are UTF-8. The windows are in one file for each system. */
#ifndef LGM_JOB_H
#define LGM_JOB_H
#include <stddef.h>
#include <stdint.h>

enum { OP_COMPRESS, OP_DECOMPRESS, OP_TEST, OP_RECOVER, OP_INDEX, OP_SEARCH, OP_PREVIEW };
enum { SHOW_AS_LINES, SHOW_AS_COUNT, SHOW_AS_SUMMARY };
#define JOB_TERMS 16
#define JOB_TERM_LEN 250

typedef struct {
    int level;                /* 1 to 9 */
    int threads;              /* -1: the default of logami. 0: all CPUs */
    int memory;               /* MB. -1: the default of logami. 0: no limit */
    int verify, index_after;  /* compression: decode each block to examine it, make an index */
    int use_index, show;      /* search */
    int close_when_done;
} JobOpt;
void job_defaults(JobOpt *o);

/* The settings file: one "name value" on each line. An unknown name or a bad value has no effect. */
int job_load(JobOpt *o, const char *path);
int job_save(const JobOpt *o, const char *path);

/* The command line of the worker, without the program name. It ends with NULL. The texts are those of the caller, or in buf. */
typedef struct { const char *v[2 * JOB_TERMS + 24]; int n; char buf[3][16]; } JobArgs;
void job_args(JobArgs *a, const JobOpt *o, int op, const char *src, const char *dst, const char *const *term, int terms);

/* Cuts the text into terms, one for each line that is not empty. Changes the text. Returns the number of terms,
   -1 for too many, or -2 for a term that is too long. */
int job_terms(char *text, const char *term[JOB_TERMS]);

int job_is_lgm(const char *name);                              /* the name ends with .lgm */
int job_is_index(const char *path);                            /* the file starts as an index does */
/* The usual name of the result. Returns 0 if there is none: decompression of a name without .lgm. */
int job_result_name(char *to, size_t room, int op, const char *src);

/* The totals at the end of a .lgm file. Returns 0 if they are not there. They are not proof that the file is good. */
typedef struct { uint64_t bytes, lines, blocks; } JobTotals;
int job_totals(const char *path, JobTotals *t);

/* One line that the worker wrote to stderr. Returns 1 if it is the progress. If not, *text is the message, without
   the name of the program. */
int job_message(char *line, uint64_t *at, uint64_t *size, const char **text);

void job_number(char to[32], uint64_t n);                      /* 1,234,567 */
void job_bytes(char to[32], uint64_t n);                       /* 1.21 MB */
void job_time(char to[32], double seconds);                    /* 1:02:03, or 0.12 s */

/* Text with many lines, for the results of a search. The data does not move, so one thread can read it while a different
   thread adds to it. Only n and size say how much is there. */
typedef struct {
    char *p; uint32_t *line;  /* line: the start of each line. JOB_TITLE: it is a title, not a result */
    size_t size, n, widest;   /* widest: the bytes of the longest line */
    int full, open;           /* open: the last line has no end at this time */
} JobText;
#define JOB_TITLE 0x80000000u
#define JOB_TEXT_MAX ((size_t)512 << 20)
#define JOB_LINES_MAX ((size_t)4000000)
int job_text_room(JobText *t, size_t bytes, size_t lines);     /* gives the memory. Each system has its own. 0: there is none */
int job_text_add(JobText *t, const char *p, size_t n);         /* 0: it is full */
int job_text_title(JobText *t, const char *title);
void job_text_end(JobText *t);                                 /* the end of one source file */
const char *job_text_line(const JobText *t, size_t i, size_t *n);
#endif
