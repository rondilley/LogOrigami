/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

#include "job.h"
#include "../lgm.h"
#include <stdlib.h>

void job_defaults(JobOpt *o) { *o = (JobOpt){ .level = 3, .threads = -1, .memory = -1, .use_index = 1, .show = SHOW_AS_LINES }; }

/* ---- settings ---- */
#define SETTINGS 8
static int *setting(JobOpt *o, int i, const char **name, int *lo, int *hi) {
    static const struct { const char *name; int lo, hi; } s[SETTINGS] = { { "level", 1, 9 }, { "threads", -1, THREADS_MAX }, { "memory", -1, 1 << 24 },
        { "verify", 0, 1 }, { "index_after", 0, 1 }, { "use_index", 0, 1 }, { "show", 0, SHOW_AS_SUMMARY }, { "close_when_done", 0, 1 } };
    int *const p[SETTINGS] = { &o->level, &o->threads, &o->memory, &o->verify, &o->index_after, &o->use_index, &o->show, &o->close_when_done };
    *name = s[i].name; *lo = s[i].lo; *hi = s[i].hi;
    return p[i];
}
int job_load(JobOpt *o, const char *path) {
    char l[256]; FILE *f = fopen(path, "r");
    if (!f) return 0;
    while (fgets(l, sizeof l, f)) {
        char name[64]; long v; const char *s; int lo, hi;
        if (sscanf(l, "%63s %ld", name, &v) != 2) continue;
        for (int i = 0; i < SETTINGS; i++) { int *p = setting(o, i, &s, &lo, &hi); if (!strcmp(s, name) && v >= lo && v <= hi) *p = (int)v; }
    }
    fclose(f);
    return 1;
}
int job_save(const JobOpt *o, const char *path) {
    JobOpt c = *o; FILE *f = fopen(path, "w");
    if (!f) return 0;
    for (int i = 0; i < SETTINGS; i++) { const char *s; int lo, hi; const int *p = setting(&c, i, &s, &lo, &hi); fprintf(f, "%s %d\n", s, *p); }
    return !fclose(f);
}

/* ---- the worker ---- */
void job_args(JobArgs *a, const JobOpt *o, int op, const char *src, const char *dst, const char *const *term, int terms) {
    static const char *const level[10] = { "-3", "-1", "-2", "-3", "-4", "-5", "-6", "-7", "-8", "-9" };
    a->n = 0;
#define ARG(s) (a->v[a->n++] = (s))
    ARG("--progress");
    if (o->threads >= 0) { snprintf(a->buf[0], sizeof a->buf[0], "%d", o->threads); ARG("-T"); ARG(a->buf[0]); }
    if (o->memory >= 0 && op != OP_COMPRESS) { snprintf(a->buf[1], sizeof a->buf[1], "%d", o->memory); ARG("-M"); ARG(a->buf[1]); }
    switch (op) {
    case OP_COMPRESS: ARG("-v"); ARG("-v"); ARG(level[o->level >= 1 && o->level <= 9 ? o->level : 0]); if (o->verify) ARG("--verify"); break;
    case OP_DECOMPRESS: ARG("-v"); ARG("-d"); break;
    case OP_TEST: ARG("-v"); ARG("-t"); break;
    case OP_RECOVER: ARG("-v"); ARG("--recover"); break;
    case OP_INDEX: ARG("-v"); ARG("--index"); break;
    case OP_PREVIEW: ARG("-d"); ARG("-c"); break;
    default:
        ARG("-v");
        if (!o->use_index) ARG("--no-index");
        if (o->show == SHOW_AS_COUNT) ARG("--count");
        if (o->show == SHOW_AS_SUMMARY) ARG("--summary");
        for (int i = 0; i < terms && i < JOB_TERMS; i++) { ARG("--search"); ARG(term[i]); }
    }
    if (dst) { ARG("-o"); ARG(dst); }
    ARG("--"); ARG(src);
#undef ARG
    a->v[a->n] = NULL;
}
int job_terms(char *text, const char *term[JOB_TERMS]) {
    int n = 0;
    for (char *p = text; *p;) {
        char *e = p + strcspn(p, "\r\n"), *next = e + strspn(e, "\r\n");
        *e = 0;
        if (e > p) {
            if (n == JOB_TERMS) return -1;
            if (e - p > JOB_TERM_LEN) return -2;
            term[n++] = p;
        }
        p = next;
    }
    return n;
}
int job_message(char *line, uint64_t *at, uint64_t *size, const char **text) {
    unsigned long long a, b;
    line[strcspn(line, "\r\n")] = 0;
    if (sscanf(line, "progress %llu %llu", &a, &b) == 2) { *at = a; *size = b; return 1; }
    *text = strncmp(line, "logami: ", 8) ? line : line + 8;
    return 0;
}

/* ---- files ---- */
int job_is_lgm(const char *name) {
    const size_t n = strlen(name);
    if (n < 5) return 0;
    const char *e = name + n - 4;
    return e[0] == '.' && (e[1] | 32) == 'l' && (e[2] | 32) == 'g' && (e[3] | 32) == 'm';
}
int job_is_index(const char *path) {
    u8 b[8]; FILE *f = fopen(path, "rb");
    if (!f) return 0;
    const int is = fread(b, 1, 8, f) == 8 && !memcmp(b, lgi_magic, 8);
    fclose(f);
    return is;
}
int job_result_name(char *to, size_t room, int op, const char *src) {
    const size_t n = strlen(src);
    if (n + 5 > room) return 0;
    memcpy(to, src, n + 1);
    if (op == OP_COMPRESS) memcpy(to + n, ".lgm", 5);
    else if (op == OP_INDEX) memcpy(to + n, ".lgi", 5);
    else if (job_is_lgm(src)) to[n - 4] = 0;
    else return 0;
    return 1;
}
int job_totals(const char *path, JobTotals *t) {
    u8 e[BLOCK_HDR + END_PAYLOAD], m[8]; Job j; int good = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    setvbuf(f, NULL, _IONBF, 0);
    memset(&j, 0, sizeof j);
    if (fread(m, 1, 8, f) == 8 && !memcmp(m, lgm_magic, 8) && !fseeko(f, -(off_t)sizeof e, SEEK_END) && fread(e, 1, sizeof e, f) == sizeof e &&
        !block_header(e, BLOCK_LIMIT, &j) && j.type == B_END && j.paysum == checksum(e + BLOCK_HDR, END_PAYLOAD)) {
        *t = (JobTotals){ ld64(e + BLOCK_HDR), ld64(e + BLOCK_HDR + 8), ld64(e + BLOCK_HDR + 16) };
        good = 1;
    }
    fclose(f);
    return good;
}

/* ---- numbers ---- */
void job_number(char to[32], uint64_t n) {
    char b[24]; const int k = snprintf(b, sizeof b, "%llu", (unsigned long long)n); int o = 0;
    for (int i = 0; i < k; i++) { if (i && (k - i) % 3 == 0) to[o++] = ','; to[o++] = b[i]; }
    to[o] = 0;
}
void job_bytes(char to[32], uint64_t n) {
    static const char *const unit[] = { "bytes", "KB", "MB", "GB", "TB", "PB", "EB" };
    double v = (double)n; int u = 0;
    while (v >= 999.5 && u < 6) { v /= 1000; u++; }
    if (!u) snprintf(to, 32, "%llu bytes", (unsigned long long)n);
    else snprintf(to, 32, "%.*f %s", v < 9.995 ? 2 : v < 99.95 ? 1 : 0, v, unit[u]);
}
void job_time(char to[32], double s) {
    if (s < 0) s = 0;
    if (s < 60) { snprintf(to, 32, "%.*f s", s < 10 ? 2 : 0, s); return; }
    const unsigned long long t = s < 1e15 ? (unsigned long long)s : 0;
    if (t < 3600) snprintf(to, 32, "%llu:%02llu", t / 60, t % 60);
    else snprintf(to, 32, "%llu:%02llu:%02llu", t / 3600, t / 60 % 60, t % 60);
}

/* ---- text with many lines ---- */
int job_text_add(JobText *t, const char *p, size_t n) {
    while (n) {
        const char *nl = memchr(p, '\n', n);
        size_t k = nl ? (size_t)(nl - p) + 1 : n;
        if (t->full || t->size + k > JOB_TEXT_MAX || (!t->open && t->n == JOB_LINES_MAX) || !job_text_room(t, t->size + k, t->n + 1)) { t->full = 1; return 0; }
        memcpy(t->p + t->size, p, k);
        const size_t from = t->open ? t->line[t->n - 1] & ~JOB_TITLE : t->size;
        if (!t->open) t->line[t->n] = (uint32_t)t->size;
        __atomic_store_n(&t->size, t->size + k, __ATOMIC_RELEASE);
        if (!t->open) __atomic_store_n(&t->n, t->n + 1, __ATOMIC_RELEASE);
        if (t->size - from > t->widest) t->widest = t->size - from;
        t->open = !nl;
        p += k; n -= k;
    }
    return 1;
}
void job_text_end(JobText *t) { if (t->open) job_text_add(t, "\n", 1); }
int job_text_title(JobText *t, const char *title) {
    job_text_end(t);
    const size_t at = t->n;
    if (!job_text_add(t, title, strlen(title)) || !job_text_add(t, "\n", 1)) return 0;
    t->line[at] |= JOB_TITLE;
    return 1;
}
const char *job_text_line(const JobText *t, size_t i, size_t *n) {
    const size_t lines = __atomic_load_n(&t->n, __ATOMIC_ACQUIRE), size = __atomic_load_n(&t->size, __ATOMIC_ACQUIRE);
    if (i >= lines) { *n = 0; return ""; }
    const size_t a = t->line[i] & ~JOB_TITLE; size_t e = i + 1 < lines ? t->line[i + 1] & ~JOB_TITLE : size;
    while (e > a && (t->p[e - 1] == '\n' || t->p[e - 1] == '\r')) e--;
    *n = e - a;
    return t->p + a;
}
