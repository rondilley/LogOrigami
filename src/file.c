/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Decoder for files: headers, checksums, streams.
 *
 * Each thread does one full block. It holds g->rd to read the block and to add the new entries to the
 * dictionary. It then makes the text with no lock, and it writes the text when it is its turn (block
 * order). The dictionary data does not move while a different thread reads it. */
#include "lgm.h"
#include <pthread.h>
#include <stdlib.h>
#include <zstd.h>
#include <zstd_errors.h>

static const u8 magic[8] = { 0x89, 'L', 'G', 'M', '\r', '\n', 0x1a, '\n' };

/* The memory limit has these parts:
   - 1/8 for the dictionary. Its tables can use 3 times its size, and there is one buffer for its new entries.
   - 7/16 for the block that is the next to write (own). Only the thread that has the turn uses it.
   - 7/16 for all other blocks (ahead).
   A block that does not fit in the second part waits for its turn and starts again in the first. Thus no thread waits for
   memory that another thread holds, and only the size of a block alone can stop the program. Its thread then stops, so
   that the next blocks fit. */
static const char too_much[] = "a block needs too much memory. Refer to --memory";
static const char big_dict[] = "the dictionary needs too much memory. Refer to --memory";
static u32 dict_part(u64 mem) { return mem && mem / 32 < DICT_LIMIT ? (u32)(mem / 32) : DICT_LIMIT; }
static u64 block_part(u64 mem) { return mem ? mem / 16 * 7 : UINT64_MAX; }

typedef struct {
    pthread_mutex_t rd;                     /* for these: */
    FILE *in; ZSTD_DCtx *z; Mem dmem; Quota dq;
    int open, state, files, end;            /* state: 1 after the first DICT block */
    Dict d;
    u32 maxb, nb;
    u64 at, in0, lines0, blocks0, dict_at;  /* at: bytes read from this file */
    Stats *stat; u32 seq;
    int threads; u32 nthread, active; pthread_t thread[THREADS_MAX];   /* active: threads that did not stop */
    int big; u32 maxd;                      /* the dictionary limit of the file is above maxd */
    Pool own, ahead;

    pthread_mutex_t mu; pthread_cond_t cv; u32 turn;     /* the block that can use these: */
    FILE *out; const char *why;
} File;

typedef struct {
    File *g;
    ZSTD_DCtx *z;
    Mem pay, arena, text;                   /* dec.q is the limit for these also */
    Dec dec;
    int stop;                               /* there is not sufficient memory for this thread */
    Cur s[NSTREAM];
    u32 seq, raw, lines, ns, len, num, t0, s0; u8 type, no_nl; i64 first; u64 sum, paysum, limit;
} Job;

#define DICT_STREAMS (1u << S_TDEF | 1u << S_SLEN | 1u << S_SBYTES)

/* Frees the memory for the text. The payload stays. */
static void drop(Job *j) { dec_drop(&j->dec); mem_drop(&j->dec.q, &j->arena); mem_drop(&j->dec.q, &j->text); }

/* Finds the streams of the payload, and decompresses those in the mask. They can have most bytes. Returns NULL or an error. */
static const char *streams(ZSTD_DCtx *z, const u8 *pay, size_t n, u32 ns, u64 limit, u32 mask, u64 most, Quota *q, Mem *m, Cur s[NSTREAM]) {
    u64 total = 0; int last = -1;
    size_t at = (size_t)ns * DIR_ENT;
    if (ns > NSTREAM || at > n) return "bad stream directory";
    for (u32 i = 0; i < ns; i++) total += ld32(pay + i * DIR_ENT + 4);
    if (total > limit) return "the streams are too large";
    total = 0; u64 all = 0;
    for (u32 i = 0; i < ns; i++) { const u8 *d = pay + i * DIR_ENT; if (d[0] < NSTREAM && mask >> d[0] & 1) { all += ld32(d + 4); total += d[1] ? ld32(d + 4) : 0; } }
    if (all > most) return dict_large;
    if (!mem_room(q, m, total + 1)) return too_much;
    u8 *o = m->p;
    for (int i = 0; i < NSTREAM; i++) if (mask >> i & 1) s[i] = (Cur){ o, o };
    for (u32 i = 0; i < ns; i++) {
        const u8 *d = pay + i * DIR_ENT;
        u32 raw = ld32(d + 4), len = ld32(d + 8);
        if (d[0] >= NSTREAM || d[0] <= last || d[1] > 1 || d[2] || d[3] || !raw || len > n - at || (!d[1] && raw != len)) return "bad stream directory";
        last = d[0];
        if (mask >> last & 1) {
            if (!d[1]) s[last] = (Cur){ pay + at, pay + at + raw };
            else {
                if (ZSTD_findFrameCompressedSize(pay + at, len) != len || ZSTD_decompressDCtx(z, o, raw, pay + at, len) != raw) return "bad zstd data";
                s[last] = (Cur){ o, o + raw };
                o += raw;
            }
        }
        at += len;
    }
    return at == n ? NULL : "bad stream directory";
}

/* Waits until all blocks before this one are complete. */
static void wait_turn(File *g, u32 seq) {
    pthread_mutex_lock(&g->mu);
    while (g->turn != seq) pthread_cond_wait(&g->cv, &g->mu);
    pthread_mutex_unlock(&g->mu);
}

/* The job has the turn: it can use the memory for the next block. This is the same amount for each number of threads. */
static void use_own(File *g, Job *j) {
    if (j->dec.q.pool == &g->own) return;
    drop(j); mem_drop(&j->dec.q, &j->pay); mem_trim();
    j->dec.q = (Quota){ .pool = &g->own };
}
/* The same, but the payload stays. */
static int move_own(File *g, Job *j) {
    Mem pay = j->pay;
    drop(j);
    Quota *q = &j->dec.q;
    __atomic_sub_fetch(&g->ahead.used, pay.cap, __ATOMIC_RELAXED);
    j->pay = (Mem){ 0 }; *q = (Quota){ .pool = &g->own };
    if (!mem_room(q, &j->pay, (size_t)j->len + 1)) { free(pay.p); return 0; }
    memcpy(j->pay.p, pay.p, j->len); free(pay.p);          /* a large buffer from an earlier block goes away */
    mem_trim();
    return 1;
}

/* Reads the fields of a block header. */
static const char *block_header(const u8 *h, u32 maxb, Job *j) {
    if (memcmp(h, "LGMB", 4) || ld64(h + 56) != checksum(h, 56)) return "a block header has damage";
    const u8 type = j->type = h[4];
    j->no_nl = h[5]; j->ns = ld16(h + 6); j->num = ld32(h + 8); j->raw = ld32(h + 12); j->len = ld32(h + 16); j->lines = ld32(h + 20);
    j->t0 = ld32(h + 24); j->s0 = ld32(h + 28); j->first = (i64)ld64(h + 32); j->sum = ld64(h + 40); j->paysum = ld64(h + 48);
    if (type < B_LOG || type > B_END || h[5] > (type == B_LOG) || j->raw > maxb || (type >= B_DICT ? j->raw != 0 : !j->raw) ||
        (type != B_LOG && (j->lines || j->first)) || (type >= B_DICT && j->sum != checksum("", 0))) return "bad block header";
    j->limit = type == B_DICT ? DICT_LIMIT : type == B_END ? 0 : 4 * (u64)j->raw + (1u << 20);
    return j->len > j->limit + (type == B_END ? END_PAYLOAD : NSTREAM * DIR_ENT) ? "bad block header" : NULL;
}

/* Reads the next LOG or PLAIN block. The caller holds g->rd. Sets g->end if there is none. */
static const char *next_block(File *g, Job *j) {
    u8 h[BLOCK_HDR];
    Stats *st = g->stat;
    for (;;) {
        if (!g->open) {
            size_t r = fread(h, 1, FILE_HDR, g->in);
            if (!r && g->files && !ferror(g->in)) { g->end = 1; return NULL; }
            if (r != FILE_HDR || memcmp(h, magic, 8)) return g->files ? "unknown data after the end of the file" : "not a logami file";
            if (h[8] != LGM_VERSION) return "the file has a different format version";
            if (ld64(h + 40) != checksum(h, 40)) return "the file header has damage";
            u32 maxt = ld32(h + 32), maxd = ld32(h + 36);
            g->maxb = ld32(h + 12);
            if (h[9] || h[10] || h[11] || ld64(h + 16) || ld64(h + 24) || !g->maxb || g->maxb > BLOCK_LIMIT || maxt > TMPL_LIMIT || maxd > DICT_LIMIT) return "bad file header";
            g->in0 = st->in; g->lines0 = st->lines; g->blocks0 = st->blocks; g->dict_at = 0;
            g->state = 0; g->nb = 0; g->at = FILE_HDR;
            g->big = maxd > g->maxd;
            dict_init(&g->d, maxt, g->big ? g->maxd : maxd); g->open = 1;
        }
        size_t r = fread(h, 1, BLOCK_HDR, g->in);
        if (r != BLOCK_HDR) return ferror(g->in) ? "cannot read the source" : "the file is not complete";
        const char *why = block_header(h, g->maxb, j);
        if (why) return why;
        if (j->num != g->nb) return "bad block header";
        const u32 ns = j->ns, raw = j->raw, len = j->len; const u8 type = j->type;
        if (!mem_room(&j->dec.q, &j->pay, (size_t)len + 1)) {
            wait_turn(g, g->seq); use_own(g, j);
            j->stop = 1;
            if (!mem_room(&j->dec.q, &j->pay, (size_t)len + 1)) return too_much;
        }
        u8 *p = j->pay.p;
        if (fread(p, 1, len, g->in) != len) return ferror(g->in) ? "cannot read the source" : "the file is not complete";
        if (j->paysum != checksum(p, len)) return "a block has damage";
        g->nb++;
        if (type == B_END) {
            if (ns || len != END_PAYLOAD || ld64(p) != st->in - g->in0 || ld64(p + 8) != st->lines - g->lines0 ||
                ld64(p + 16) != st->blocks - g->blocks0 || ld64(p + 24) != g->dict_at) return "the totals at the end are not correct";
            st->out += g->at + BLOCK_HDR + END_PAYLOAD;
            st->templates += g->d.ts.n; st->strings += g->d.ns;
            wait_turn(g, g->seq);                          /* other threads can use this dictionary */
            dict_free(&g->d); g->open = 0; g->files++;
            continue;
        }
        if (type == B_DICT) { if (!g->state) g->dict_at = g->at; g->state = 1; g->at += BLOCK_HDR + (u64)len; continue; }
        g->at += BLOCK_HDR + (u64)len;
        if (g->state) return "bad block sequence";
        if (j->t0 != g->d.ts.n || j->s0 != g->d.ns) return "a block is missing";
        why = streams(g->z, p, len, ns, j->limit, DICT_STREAMS, g->d.max_dict, &g->dq, &g->dmem, j->s);
        if (why) return why == dict_large && g->big ? big_dict : why;
        if (type == B_LOG) {
            if (!dict_room(&g->d, j->s, 0)) { wait_turn(g, g->seq); dict_room(&g->d, j->s, 1); }
            if ((why = dict_add(&g->d, j->s))) return why == dict_large && g->big ? big_dict : why;
            j->dec.k = g->d;
        } else for (int i = 0; i <= S_SBYTES; i++) if (j->s[i].p != j->s[i].e) return "bad PLAIN block";
        st->in += raw; st->lines += j->lines; st->blocks++; st->plain_blocks += type == B_PLAIN;
        return NULL;
    }
}

/* The part without a lock. */
static const char *work(Job *j, const u8 **text) {
    const char *why = streams(j->z, j->pay.p, j->len, j->ns, j->limit, ~DICT_STREAMS, UINT64_MAX, &j->dec.q, &j->arena, j->s);
    if (why) return why;
    if (j->type == B_PLAIN) {
        for (int i = S_TTAB; i < S_RBYTES; i++) if (j->s[i].p != j->s[i].e) return "bad PLAIN block";
        if ((size_t)(j->s[S_RBYTES].e - j->s[S_RBYTES].p) != j->raw) return "bad PLAIN block";
        *text = j->s[S_RBYTES].p;
    } else {
        if (!mem_room(&j->dec.q, &j->text, (size_t)j->raw + DEC_SLACK)) return too_much;
        *text = j->text.p;
        if ((why = dec_log(&j->dec, j->s, j->lines, j->raw, j->no_nl, j->first, j->text.p, NULL))) return why;
    }
    return checksum(*text, j->raw) == j->sum ? NULL : "the text does not agree with its checksum";
}

static void *thread(void *p) {
    File *g = p;
    Job j;
    memset(&j, 0, sizeof j);
    j.g = g; dec_init(&j.dec); j.dec.q.pool = &g->ahead;
    if (!(j.z = ZSTD_createDCtx())) die_oom();
    for (int stop = 0; !stop;) {
        const char *why = NULL; const u8 *text = NULL;
        pthread_mutex_lock(&g->rd);
        if (!g->end) why = next_block(g, &j);
        if (why) g->end = 1;                               /* the blocks before the error are good: write them */
        else if (g->end) { pthread_mutex_unlock(&g->rd); break; }
        j.seq = g->seq++;
        /* Each thread starts the next one, so that a small file does not start threads. */
        if (!g->end && g->nthread < (u32)g->threads - 1 && !pthread_create(g->thread + g->nthread, NULL, thread, g)) { g->nthread++; g->active++; }
        pthread_mutex_unlock(&g->rd);
        if (!why) why = work(&j, &text);
        wait_turn(g, j.seq);
        if (why && j.dec.q.full && j.dec.q.pool == &g->ahead) {
            /* The dictionary streams of j.s are in use only in next_block, so the block can start again. */
            j.stop = 1;
            why = move_own(g, &j) ? work(&j, &text) : too_much;
        }
        if (why && j.dec.q.full) why = too_much;
        if (!g->why && !why && g->out && fwrite(text, 1, j.raw, g->out) != j.raw) why = "cannot write the output";
        if (!g->why) g->why = why;
        stop = g->why != NULL;
        if (j.dec.q.pool == &g->own) {                     /* before the next thread gets the turn */
            drop(&j); mem_drop(&j.dec.q, &j.pay); mem_trim();
            j.dec.q = (Quota){ .pool = &g->ahead };
        }
        pthread_mutex_lock(&g->mu);
        g->turn++;
        pthread_cond_broadcast(&g->cv);
        pthread_mutex_unlock(&g->mu);
        if (j.stop && !stop) {                             /* the last thread continues */
            pthread_mutex_lock(&g->rd);
            g->threads = 1;                                /* no new threads */
            if (g->active > 1) { g->active--; stop = 1; }
            j.stop = 0;
            pthread_mutex_unlock(&g->rd);
        }
    }
    drop(&j); mem_drop(&j.dec.q, &j.pay); dec_free(&j.dec); ZSTD_freeDCtx(j.z);
    return NULL;
}

int lgm_decompress(FILE *in, FILE *out, int threads, u64 mem, Stats *st, char err[256]) {
    File *g = calloc(1, sizeof *g);
    if (!g || !(g->z = ZSTD_createDCtx())) die_oom();
    memset(st, 0, sizeof *st);
    g->in = in; g->out = out; g->stat = st; g->threads = threads; g->active = 1;
    g->maxd = dict_part(mem); g->own.max = g->ahead.max = block_part(mem);
    pthread_mutex_init(&g->rd, NULL); pthread_mutex_init(&g->mu, NULL); pthread_cond_init(&g->cv, NULL);
    thread(g);
    for (u32 i = 0;; i++) {                                /* a thread can start one more before its end */
        pthread_mutex_lock(&g->rd);
        int more = i < g->nthread;
        pthread_mutex_unlock(&g->rd);
        if (!more) break;
        pthread_join(g->thread[i], NULL);
    }
    const char *why = g->why;
    if (out && fflush(out) && !why) why = "cannot write the output";
    if (why) snprintf(err, 256, "%s", why);
    if (g->open) dict_free(&g->d);
    pthread_mutex_destroy(&g->rd); pthread_mutex_destroy(&g->mu); pthread_cond_destroy(&g->cv);
    free(g->dmem.p); ZSTD_freeDCtx(g->z); free(g);
    return why ? -1 : 0;
}

/* ---- damage recovery ----
 * The first pass finds each block header with a correct checksum. The second pass decodes the good blocks.
 * If a block is lost, its new dictionary entries come from the DICT blocks. If they are not there, an entry
 * gets a definition that is not correct. The checksum of the text then refuses each block that uses it. */
typedef struct { u64 at; u32 num, len; u8 type, good; } Found;
typedef struct {
    FILE *in, *out; const char *name; u64 size, work;
    Job j; Mem dmem; Quota dq; Pool pool; u32 maxd;
    Found *f; size_t n, cap;
    u8 *win; u64 wat; size_t wcap, wn;      /* the search window */
} Rec;

static size_t read_at(FILE *in, u64 at, void *p, size_t n) { return fseeko(in, (off_t)at, SEEK_SET) ? 0 : fread(p, 1, n, in); }

/* A limit for the work, so that a small hostile file cannot use much time. n: bytes. */
static int permit(Rec *r, u64 n) { return (r->work += n) <= 64 * r->size + ((u64)1 << 30); }

/* Reads the block at this place. Returns 1 if its payload is good. */
static int read_block(Rec *r, u64 at) {
    u8 h[BLOCK_HDR];
    if (read_at(r->in, at, h, BLOCK_HDR) != BLOCK_HDR || block_header(h, BLOCK_LIMIT, &r->j) || r->j.len > r->size - at - BLOCK_HDR) return 0;
    r->j.dec.q.full = 0;
    if (!mem_room(&r->j.dec.q, &r->j.pay, (size_t)r->j.len + 1)) { drop(&r->j); if (!mem_room(&r->j.dec.q, &r->j.pay, (size_t)r->j.len + 1)) return 0; }
    u8 *p = r->j.pay.p;
    return fread(p, 1, r->j.len, r->in) == r->j.len && checksum(p, r->j.len) == r->j.paysum;
}
/* Returns the bytes of the correct file header (48) or block header (64) at this place, or 0. */
static u32 header_at(Rec *r, u64 at, u8 h[BLOCK_HDR]) {
    size_t n = read_at(r->in, at, h, BLOCK_HDR); Job t;
    if (n >= FILE_HDR && !memcmp(h, magic, 8) && ld64(h + 40) == checksum(h, 40)) return FILE_HDR;
    return n == BLOCK_HDR && !block_header(h, BLOCK_LIMIT, &t) ? BLOCK_HDR : 0;
}
/* The next place, from at, that can be a header. */
static u64 next_header(Rec *r, u64 at) {
    u8 h[BLOCK_HDR];
    while (at < r->size) {
        if (at < r->wat || at + 4 > r->wat + r->wn) { r->wat = at; r->wn = read_at(r->in, at, r->win, r->wcap); if (r->wn < 4) break; }
        const u8 *w = r->win + (at - r->wat), *e = r->win + r->wn - 3;
        while (w < e && (w = memchr(w, 'L', (size_t)(e - w))) && memcmp(w, "LGM", 3)) w++;
        if (!w || w >= e) { at = r->wat + r->wn - 3; if (r->wat + r->wn >= r->size) break; continue; }
        at = r->wat + (u64)(w - r->win);
        if (w[3] == 'B' && header_at(r, at, h)) return at;
        if (w[3] == '\r' && at && header_at(r, at - 1, h)) return at - 1;
        at++;
    }
    return r->size;
}

static const char *find_blocks(Rec *r) {
    u8 h[BLOCK_HDR];
    for (u64 at = 0; at < r->size;) {
        const u32 n = header_at(r, at, h);
        if (!n) {
            const u64 to = next_header(r, at + 1);
            if (r->name) fprintf(stderr, "logami: %s: bytes %llu to %llu of the file: no good header\n", r->name, (unsigned long long)at, (unsigned long long)to - 1);
            at = to;
            continue;
        }
        if (n == FILE_HDR && h[8] != LGM_VERSION) return "the file has a different format version";
        if (r->n == r->cap) { r->cap = r->cap * 2 + 64; r->f = xrealloc(r->f, r->cap * sizeof *r->f); }
        Found *f = r->f + r->n++;
        *f = (Found){ .at = at, .good = 1 };               /* type 0: a file header */
        at += n;
        if (n == FILE_HDR) continue;
        f->num = ld32(h + 8); f->len = ld32(h + 16); f->type = h[4];
        /* A hostile file can have many headers with large payloads in the same place. */
        if (!permit(r, f->len)) return "there is too much damage";
        f->good = (u8)read_block(r, f->at);
        if (r->j.dec.q.full) return too_much;
        const u64 end = at + f->len;
        if (f->good || end == r->size || (end < r->size && header_at(r, end, h))) at = end;
        else at = next_header(r, at);                      /* bytes are missing, or there are too many */
    }
    return r->n ? NULL : "there are no good blocks";
}

/* Adds entries until the dictionary has nt templates and ns strings: from c, or not correct ones. In the
   second case, it sets *unknown. */
static int fill(Rec *r, Dict *d, const Dict *c, u32 nt, u32 ns, int *unknown) {
    static const u8 empty[1] = { 0 };
    if (d->ts.n > nt || d->ns > ns || !permit(r, 32 * ((u64)(nt - d->ts.n) + (ns - d->ns)))) return 0;
    while (d->ts.n < nt || d->ns < ns) {
        Cur s[NSTREAM]; u8 len[10]; const u32 t = d->ts.n, i = d->ns;
        for (int k = 0; k < NSTREAM; k++) s[k] = (Cur){ empty, empty };
        if (t < nt) {
            const int have = c && t < c->ts.n;
            const u8 *p = have ? c->ts.def.p + c->ts.t[t].def : empty;
            *unknown |= !have;
            s[S_TDEF] = (Cur){ p, p + (have ? c->ts.t[t].deflen : 1) };
        }
        if (i < ns) {
            const int have = c && i < c->ns;
            const u8 *p = have ? c->sbytes.p + c->soff[i] : (const u8 *)"?";
            const u32 n = have ? c->soff[i + 1] - c->soff[i] : 1;
            *unknown |= !have;
            s[S_SBYTES] = (Cur){ p, p + n }; s[S_SLEN] = (Cur){ len, put_vint(len, n) };
        }
        if (dict_add(d, s)) return 0;
    }
    return 1;
}

/* One logami file: the blocks a to b - 1. Returns 1 if all text is there, 0 if not, -1 for a write error. */
static int recover_file(Rec *r, size_t a, size_t b, Stats *st) {
    Job *j = &r->j; Dict d, c; const u64 in0 = st->in; u64 total = 0;
    int copy = 0, end = 0, bad = 0, unknown = 0, no_copy = 0; u32 next = 0;
#define SAY(...) do { if (r->name) { fprintf(stderr, "logami: %s: ", r->name); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)
    dict_init(&d, TMPL_LIMIT, r->maxd); dict_init(&c, TMPL_LIMIT, r->maxd);
    for (size_t i = a; i < b && !bad; i++) {
        const Found *f = r->f + i;
        if (!f->type) continue;
        if (f->num == next + 1) SAY("block %u is lost, and its size is not known", next);
        else if (f->num > next) SAY("blocks %u to %u are lost, and their size is not known", next, f->num - 1);
        next = f->num + 1;
        u8 h[BLOCK_HDR];
        const int good = read_block(r, f->at) && f->good;
        if (!good) {
            if (read_at(r->in, f->at, h, BLOCK_HDR) != BLOCK_HDR || block_header(h, BLOCK_LIMIT, j)) SAY("block %u is lost", f->num);
            else if (f->type == B_DICT) SAY("block %u has damage. It has no text, only a copy of the dictionary", f->num);
            else if (f->type == B_END) SAY("the end block has damage");
            else SAY("block %u is lost: %u bytes, %u lines", f->num, j->raw, j->lines);
            continue;
        }
        if (f->type == B_DICT) continue;
        if (f->type == B_END) { if (j->len == END_PAYLOAD) { end = 1; total = ld64(j->pay.p); } continue; }
        const char *why = NULL; const u8 *text = NULL;
        if (f->type == B_LOG) {
            if (!copy && (d.ts.n < j->t0 || d.ns < j->s0)) {   /* a block before this one is lost: get the copy */
                copy = 1;
                for (size_t k = i + 1; k < b; k++) if (r->f[k].type == B_DICT && r->f[k].good && read_block(r, r->f[k].at) && fill(r, &c, NULL, j->t0, j->s0, &no_copy) &&
                    !streams(j->z, j->pay.p, j->len, j->ns, j->limit, DICT_STREAMS, r->maxd, &r->dq, &r->dmem, j->s)) dict_add(&c, j->s);
                if (!read_block(r, f->at)) why = "cannot read the source";
            }
            if (!why && !fill(r, &d, &c, j->t0, j->s0, &unknown)) why = "its dictionary entries are not correct";
        }
        if (!why) why = streams(j->z, j->pay.p, j->len, j->ns, j->limit, DICT_STREAMS, r->maxd, &r->dq, &r->dmem, j->s);
        if (!why && f->type == B_LOG) { why = dict_add(&d, j->s); j->dec.k = d; }
        if (!why && (why = work(j, &text)) && j->dec.q.full) { j->dec.q.full = 0; drop(j); why = work(j, &text); }   /* without old buffers */
        if (why && j->dec.q.full) why = too_much;
        else if (why && f->type == B_LOG && unknown) why = "it uses dictionary entries that are lost";
        if (why) { SAY("block %u is lost: %u bytes, %u lines (%s)", f->num, j->raw, j->lines, why); continue; }
        if (r->out && fwrite(text, 1, j->raw, r->out) != j->raw) bad = 1;
        st->in += j->raw; st->lines += j->lines; st->blocks++; st->plain_blocks += f->type == B_PLAIN;
    }
    const u64 got = st->in - in0;
    st->templates += d.ts.n; st->strings += d.ns;
    dict_free(&d); dict_free(&c);
    if (bad) return -1;
    if (!end) { SAY("recovered %llu bytes. The end block is lost, so the full size is not known", (unsigned long long)got); return 0; }
    SAY("recovered %llu of %llu bytes", (unsigned long long)got, (unsigned long long)total);
    return got == total;
#undef SAY
}

int lgm_recover(FILE *in, FILE *out, const char *name, u64 mem, Stats *st, char err[256]) {
    Rec r; const char *why = NULL; int all = 1;
    memset(&r, 0, sizeof r); memset(st, 0, sizeof *st);
    r.in = in; r.out = out; r.name = name;
    const off_t size = fseeko(in, 0, SEEK_END) ? -1 : ftello(in);
    if (size < 0) { snprintf(err, 256, "recovery is not possible from a pipe. Use a file"); return -1; }
    r.size = st->out = (u64)size;
    r.wcap = r.size < 1u << 20 ? (size_t)r.size + 1 : (size_t)1 << 20;
    r.win = xrealloc(NULL, r.wcap); dec_init(&r.j.dec);
    r.maxd = dict_part(mem); r.pool.max = block_part(mem); r.j.dec.q.pool = &r.pool;
    if (!(r.j.z = ZSTD_createDCtx())) die_oom();
    why = find_blocks(&r);
    for (size_t a = 0, b; !why && a < r.n; a = b) {
        /* A new file starts at its header, after an END block, or where the block numbers start again. */
        u32 last = r.f[a].num; int blocks = r.f[a].type != 0;
        for (b = a + 1; b < r.n && r.f[b].type && r.f[b - 1].type != B_END && (!blocks || r.f[b].num > last); b++) { last = r.f[b].num; blocks = 1; }
        const int k = recover_file(&r, a, b, st);
        if (k < 0) why = "cannot write the output";
        all &= k > 0;
    }
    if (!why && out && fflush(out)) why = "cannot write the output";
    if (why) snprintf(err, 256, "%s", why); else if (!all) snprintf(err, 256, "a part of the text is lost");
    drop(&r.j); mem_drop(&r.j.dec.q, &r.j.pay); dec_free(&r.j.dec); free(r.dmem.p); free(r.f); free(r.win); ZSTD_freeDCtx(r.j.z);
    return why ? -1 : !all;
}
