/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Decoder for the streams of one block. The input can be hostile: each length, count, and ID is
   compared with its limit before use. The encoder also uses this code for the lossless check. */
#include "lgm.h"
#include <stdlib.h>

#define FAIL(m) return m
#define INL ((u64)1 << 63)          /* STR value: offset in S_IBYTES << 32 | length */

void dict_init(Dict *d, u32 max_tmpl, u32 max_dict) {
    memset(d, 0, sizeof *d);
    d->max_tmpl = max_tmpl; d->max_dict = max_dict;
    d->scap = 64;
    d->soff = xrealloc(NULL, d->scap * sizeof *d->soff);
    d->soff[0] = 0;
}
void dict_free(Dict *d) { tset_free(&d->ts); buf_free(&d->sbytes); free(d->soff); memset(d, 0, sizeof *d); }

void dec_init(Dec *d) {
    memset(d, 0, sizeof *d);
    d->val = xrealloc(NULL, 8);                             /* never NULL, also without values */
    d->day.day = INT64_MIN;
}
void dec_free(Dec *d) { free(d->val); free(d->tid); free(d->loc); free(d->v6); free(d->row); free(d->cls); free(d->miss); memset(d, 0, sizeof *d); }

static inline int vint(Cur *c, u64 *v) {
    const u8 *p = c->p;
    if (likely(p < c->e && *p < 128)) { *v = *p; c->p = p + 1; return 1; }
    u64 r = 0;
    for (unsigned k = 0; k < 70 && p < c->e; k += 7) {
        u8 b = *p++;
        if (k == 63 && b > 1) return 0;
        r |= (u64)(b & 127) << k;
        if (b < 128) { if (!b) return 0; *v = r; c->p = p; return 1; }
    }
    return 0;
}
static inline size_t left(const Cur *c) { return (size_t)(c->e - c->p); }

/* Each entry has one byte or more in its stream, and the size limit of the dictionary applies also. */
static u64 low(u64 a, u64 b) { return a < b ? a : b; }
int dict_room(Dict *d, const Cur in[NSTREAM], int move) {
    size_t t = left(&in[S_TDEF]), l = left(&in[S_SLEN]), b = left(&in[S_SBYTES]);
    size_t nt = d->ts.n + low(t, d->max_dict / 48) + 1, no = d->ts.nop + low(t, d->max_dict / 24 + 2 * TMPL_FIELDS) + 2;
    size_t ns = d->ns + low(l, d->max_dict / 5) + 2;
    if (nt <= d->ts.cap && no <= d->ts.opcap && ns <= d->scap && t <= d->ts.def.cap - d->ts.def.n && b <= d->sbytes.cap - d->sbytes.n) return 1;
    if (!move) return 0;
    if (nt > d->ts.cap) { d->ts.cap = (u32)(nt + nt / 2); d->ts.t = xrealloc(d->ts.t, d->ts.cap * sizeof *d->ts.t); }
    if (no > d->ts.opcap) { d->ts.opcap = no + no / 2; d->ts.ops = xrealloc(d->ts.ops, d->ts.opcap * sizeof *d->ts.ops); }
    if (ns > d->scap) { d->scap = (u32)(ns + ns / 2); d->soff = xrealloc(d->soff, d->scap * sizeof *d->soff); }
    buf_room(&d->ts.def, t); buf_room(&d->sbytes, b);
    return 1;
}

const char *dict_add(Dict *d, const Cur in[NSTREAM]) {
    Cur t = in[S_TDEF], l = in[S_SLEN], b = in[S_SBYTES];
    while (t.p < t.e) {
        if (d->ts.n >= d->max_tmpl) FAIL("too many templates");
        size_t n = tset_add(&d->ts, t.p, left(&t));
        if (!n) FAIL("bad template definition");
        t.p += n;
        if (dict_cost(&d->ts, d->ns, d->sbytes.n) > d->max_dict) FAIL("the dictionary is too large");
    }
    while (l.p < l.e) {
        u64 n;
        if (!vint(&l, &n) || !n || n > left(&b)) FAIL("bad string length");
        if (dict_cost(&d->ts, d->ns + 1, d->sbytes.n + n) > d->max_dict) FAIL("the dictionary is too large");
        if (d->ns + 2 > d->scap) { d->scap *= 2; d->soff = xrealloc(d->soff, d->scap * sizeof *d->soff); }
        buf_put(&d->sbytes, b.p, n); b.p += n;
        d->soff[++d->ns] = (u32)d->sbytes.n;
    }
    return b.p == b.e ? NULL : "bad string data";
}

typedef struct { u64 *v; u32 cnt, next; const Tmpl *t; u32 col0, row0, digits, seq; } Local;    /* seq: 1 + the value index of the sequence number, or 0 */    /* one template of the block */
typedef struct {
    Cur s[NSTREAM]; const u8 *ibase; u32 v6n;
    const Local *loc; u32 nloc, cur, ncol;   /* the template and the column at this time */
} Ctx;

const u8 stream_of[F_MAX] = { 0, S_INT, S_INT, S_HEX, S_HEX, S_ADDR, S_ADDR, S_ADDR, S_SREF, S_INT, S_INT, S_INT, S_INT, S_ADDR };

/* One value of a CONST, PLAIN, or TABLE column. */
static inline int value(Dec *d, Ctx *x, u8 ty, int st, u64 *v) {
    if (st != S_ADDR) return vint(&x->s[st], v) && (ty != F_STR || *v < d->k.ns);
    u32 w = addr_width(ty);
    Cur *c = &x->s[S_ADDR];
    if (left(c) < w) return 0;
    if (w == 16) {
        if (((size_t)x->v6n + 1) * 16 > d->v6cap) { d->v6cap = d->v6cap * 2 + 4096; d->v6 = xrealloc(d->v6, d->v6cap); }
        memcpy(d->v6 + (size_t)x->v6n * 16, c->p, 16);
        *v = x->v6n++;
    } else {
        u64 r = 0;
        for (u32 i = 0; i < w; i++) r = r << 8 | c->p[i];
        *v = r;
    }
    c->p += w;
    return 1;
}

/* The values of a column without its relation. e: the encoding. m can be 0 after R_LINK. */
static const char *values(Dec *d, Ctx *x, u8 ty, u8 e, u64 *v, u32 m) {
    int st = stream_of[ty];
    Cur *c = &x->s[st];
    u8 enc = e & 15;
    const u8 *same = NULL;
    u32 all = m;
    if (enc >= E_MAX) FAIL("unknown column encoding");
    if (!m) return e == E_PLAIN ? NULL : "bad column encoding";
    if (e & E_SAME) {
        size_t nb = ((size_t)m + 7) / 8; u32 z = 0;
        if (enc == E_CONST || left(&x->s[S_SAME]) < nb) FAIL("bad SAME bits");
        same = x->s[S_SAME].p; x->s[S_SAME].p += nb;
        for (size_t i = 0; i < nb; i++) z += (u32)__builtin_popcount(same[i]);
        if (same[0] & 1 || (m & 7 && same[nb - 1] >> (m & 7))) FAIL("bad SAME bits");
        m -= z;
    }
    switch (enc) {
    case E_CONST:
        if (!value(d, x, ty, st, v)) FAIL("bad column value");
        for (u32 i = 1; i < m; i++) v[i] = v[0];
        break;
    case E_PLAIN:
        for (u32 i = 0; i < m; i++) if (!value(d, x, ty, st, v + i)) FAIL("bad column value");
        break;
    case E_DELTA: {
        u64 p = 0, z;
        if (st != S_INT && st != S_HEX) FAIL("bad column encoding");
        for (u32 i = 0; i < m; i++) { if (!vint(c, &z)) FAIL("bad column value"); v[i] = p += (u64)unzigzag(z); }
        break;
    }
    case E_TABLE: {
        u64 n, k; Cur *r = &x->s[S_RANK];
        if (!vint(c, &n) || !n || n > m) FAIL("bad value table");
        if (d->loccap < n * 8) { d->loccap = n * 8; d->loc = xrealloc(d->loc, d->loccap); }
        u64 *tb = d->loc;
        if (ty == F_STR || addr_width(ty) == 16) { for (u64 i = 0; i < n; i++) if (!value(d, x, ty, st, tb + i)) FAIL("bad column value"); }
        else {
            u64 p = 0, bad = 0;
            for (u64 i = 0; i < n; i++) { if (!vint(c, &k)) FAIL("bad column value"); tb[i] = p += (u64)unzigzag(k); bad |= p; }
            if (ty == F_IPV4 ? bad >> 32 : ty == F_MAC ? bad >> 48 : 0) FAIL("bad column value");
        }
        for (u32 i = 0; i < m; i++) { if (!vint(r, &k) || k >= n) FAIL("bad table position"); v[i] = tb[k]; }
        break;
    }
    case E_SPLIT: {
        if (ty == F_STR) FAIL("bad column encoding");
        u32 w = addr_width(ty);
        if (!w && (c->p == c->e || !(w = *c->p++) || w > 8)) FAIL("bad column value");
        if (left(c) / w < m) FAIL("bad column value");
        const u8 *p = c->p;
        c->p += (size_t)w * m;
        if (w == 16) {
            size_t need = ((size_t)x->v6n + m) * 16;
            if (need > d->v6cap) { d->v6cap = need + need / 2; d->v6 = xrealloc(d->v6, d->v6cap); }
            u8 *a = d->v6 + (size_t)x->v6n * 16;
            for (u32 b = 0; b < 16; b++) for (u32 i = 0; i < m; i++) a[(size_t)i * 16 + b] = *p++;
            for (u32 i = 0; i < m; i++) v[i] = x->v6n++;
        } else {
            memset(v, 0, (size_t)m * 8);
            for (u32 b = 0; b < w; b++) for (u32 i = 0; i < m; i++) v[i] = v[i] << 8 | *p++;
        }
        break;
    }
    case E_INLINE: {
        Cur *b = &x->s[S_IBYTES]; u64 n;
        if (ty != F_STR) FAIL("bad column encoding");
        for (u32 i = 0; i < m; i++) {
            if (!vint(&x->s[S_ILEN], &n) || !n || n > left(b)) FAIL("bad string length");
            v[i] = INL | (u64)(b->p - x->ibase) << 32 | n;
            b->p += n;
        }
        break;
    }
    default: FAIL("unknown column encoding");
    }
    if (same) for (u32 i = all, k = m; i--;) v[i] = v[same[i >> 3] >> (i & 7) & 1 ? k - 1 : --k];
    return NULL;
}

/* Finds an earlier column from its distance. Returns NULL if it is not permitted. */
static const Local *source(const Dec *d, Ctx *x, u8 ty, u32 *k) {
    u64 back;
    if (!vint(&x->s[S_REL], &back) || !back || back > x->ncol) return NULL;
    u32 c = x->ncol - (u32)back, a = 1, b = x->cur;
    if (d->cls[c] != class_of(ty)) return NULL;
    while (a < b) { u32 h = (a + b + 1) / 2; if (x->loc[h].col0 <= c) a = h; else b = h - 1; }   /* the last with col0 <= c */
    c -= x->loc[a].col0;
    const Tmpl *t = x->loc[a].t;
    *k = t->lt >= 0 && c >= (u32)t->lt ? c + 1 : c;        /* the line time has no column here */
    return x->loc + a;
}

static void add_class(Dec *d, Ctx *x, u8 ty) {
    if (d->clscap <= x->ncol) { d->clscap = d->clscap * 2 + 256; d->cls = xrealloc(d->cls, d->clscap); }
    d->cls[x->ncol++] = class_of(ty);
}

static const char *column(Dec *d, Ctx *x, u8 ty, u64 *v, u32 m) {
    if (x->s[S_ENC].p == x->s[S_ENC].e) FAIL("no column encoding");
    const u8 e = *x->s[S_ENC].p++, rel = e >> 5;
    const Local *l = x->loc + x->cur, *s;
    const char *err; u32 k; u64 z;
    switch (rel) {
    case R_NONE: err = values(d, x, ty, e, v, m); break;
    case R_TIME: {
        if (stream_of[ty] != S_INT || l->t->lt < 0 || !vint(&x->s[S_REL], &z) || z > 9) FAIL("bad relation");
        const u64 *t = l->v + (size_t)m * (u32)l->t->lt, f = pow10tab[z];
        if ((err = values(d, x, ty, e & 31, v, m))) return err;
        for (u32 i = 0; i < m; i++) v[i] = t[i] * f + (u64)unzigzag(v[i]);
        break;
    }
    case R_LINE: {
        if ((stream_of[ty] != S_INT && stream_of[ty] != S_HEX) || !(s = source(d, x, ty, &k)) || s != l) FAIL("bad relation");
        const u64 *w = l->v + (size_t)m * k;
        if ((err = values(d, x, ty, e & 31, v, m))) return err;
        for (u32 i = 0; i < m; i++) v[i] = w[i] + (u64)unzigzag(v[i]);
        break;
    }
    case R_LINK: {
        if (!(s = source(d, x, ty, &k))) FAIL("bad relation");
        const u64 *w = s->v + (size_t)s->cnt * k, *q;
        const u32 *a = d->row + l->row0, *b = d->row + s->row0, n = s->cnt;
        Cur *c = &x->s[S_LINK], c0 = *c;
        u32 miss = 0;
        for (u32 i = 0; i < m; i++) { if (!vint(c, &z)) FAIL("bad link"); miss += !z; }
        if (d->misscap < miss) { d->misscap = miss; free(d->miss); d->miss = xrealloc(NULL, (size_t)miss * 8); }
        if ((err = values(d, x, ty, e & 31, d->miss, miss))) return err;
        q = d->miss;
        /* cur: the number of source lines up to this line. The search is for a source with many more lines. */
        for (u32 i = 0, cur = 0; i < m; i++) {
            if (n / 16 > m) { u32 h = n; while (cur < h) { u32 g = (cur + h) / 2; if (b[g] <= a[i]) cur = g + 1; else h = g; } }
            else while (cur < n && b[cur] <= a[i]) cur++;
            vint(&c0, &z);
            if (!z) { v[i] = *q++; continue; }
            u64 at = (u64)cur - 1 - (u64)unzigzag(z - 1);
            if (at >= n) FAIL("bad link");
            v[i] = w[at];
        }
        break;
    }
    default: FAIL("unknown relation");
    }
    add_class(d, x, ty);
    return err;
}

/* Range tests, one time for each column, so that the text loop needs no tests. */
static const char *range(const Op *o, const u64 *v, u32 m) {
    u64 hi;
    switch (o->type) {
    case F_DECW: hi = pow10tab[o->a] - 1; break;
    case F_HEXL: case F_HEXU: hi = o->a && o->a < 16 ? ((u64)1 << o->a * 4) - 1 : UINT64_MAX; break;
    default: return NULL;
    }
    u64 bad = 0;
    for (u32 i = 0; i < m; i++) bad |= v[i] > hi;
    return bad ? "a value does not fit its width" : NULL;
}

/* The fractions of the line times, from S_FRAC. The next fields of loc must be 0. */
static const char *fractions(Ctx *x, const Tset *ts, Local *loc, u64 nt, const u32 *tid, u32 lines) {
    Cur *c = &x->s[S_FRAC];
    size_t n = 0; u32 max = 0;
    for (u64 i = 1; i <= nt; i++) {
        if ((loc[i].digits = line_digits(ts, loc[i].t))) n += loc[i].cnt;
        if (loc[i].digits > max) max = loc[i].digits;
    }
    if (left(c) < 2 || c->p[0] > FR_COLUMNS || !n) FAIL("bad fractions");
    const u32 form = c->p[0], w = c->p[1];
    if (!w || w > 4 || (left(c) - 2) / w < n) FAIL("bad fractions");
    const u8 *p = c->p + 2;
    c->p += 2 + w * n;
#define FRACTION(at) (w == 1 ? p[at] : w == 2 ? (u64)p[at] << 8 | p[n + (at)] : w == 3 ? (u64)p[at] << 16 | (u64)p[n + (at)] << 8 | p[2 * n + (at)] \
                      : (u64)p[at] << 24 | (u64)p[n + (at)] << 16 | (u64)p[2 * n + (at)] << 8 | p[3 * n + (at)])
    if (form == FR_COLUMNS) {
        size_t at = 0;
        for (u64 i = 1; i <= nt; i++) if (loc[i].digits) {
            u64 *v = loc[i].v + (size_t)loc[i].cnt * ((u32)loc[i].t->lt + 1);
            for (u32 k = 0; k < loc[i].cnt; k++) v[k] = FRACTION(at + k);
            at += loc[i].cnt;
        }
    }
    PrevFrac last = { 0, max };
    size_t at = 0;
    for (u32 i = 0; i < lines; i++) {
        Local *l = loc + tid[i];
        const u32 g = l->digits;
        if (!g) continue;
        u64 *v = l->v + (size_t)l->cnt * ((u32)l->t->lt + 1) + l->next++, r = form == FR_LINES ? FRACTION(at) : *v;
        const u64 one = pow10tab[g];
        at++;
        if (r >= one) FAIL("bad fractions");
        r += prev_frac(&last, g);
        *v = last.v = r >= one ? r - one : r; last.digits = g;
    }
#undef FRACTION
    for (u64 i = 1; i <= nt; i++) loc[i].next = 0;
    return NULL;
}

/* The sequence numbers, from S_SEQ. S_ENC has one byte for each column, so it shows the columns with this relation. */
static const char *sequence(Ctx *x, const Tset *ts, Local *loc, u64 nt, const u32 *tid, u32 lines) {
    Cur *c = &x->s[S_SEQ];
    const u8 *q = x->s[S_ENC].p, *end = x->s[S_ENC].e;
    u64 n = 0, z, last = 0;
    for (u64 i = 1; i <= nt; i++) {
        const Tmpl *t = loc[i].t;
        u32 k = 0;
        for (const Op *o = ts->ops + t->op, *oe = o + t->nop; o < oe; o++)
            for (u32 j = op_values(o); j; j--, k++) {
                if ((int)k == t->lt) continue;
                if (q == end) FAIL("no column encoding");
                const u8 e = *q++;
                if (e >> 5 != R_SEQ) continue;
                if (e != E_REL(R_SEQ) || loc[i].seq || (o->type != F_DEC && o->type != F_DECW)) FAIL("bad sequence numbers");
                loc[i].seq = k + 1; n += loc[i].cnt;
            }
    }
    if (!n || *c->p > FR_COLUMNS) FAIL("bad sequence numbers");
    const u8 form = *c->p++;
    if (form == FR_COLUMNS) for (u64 i = 1; i <= nt; i++) if (loc[i].seq) {
        u64 *v = loc[i].v + (size_t)loc[i].cnt * (loc[i].seq - 1);
        for (u32 k = 0; k < loc[i].cnt; k++) if (!vint(c, v + k)) FAIL("bad sequence numbers");
    }
    for (u32 i = 0; i < lines; i++) {
        Local *l = loc + tid[i];
        if (!l->seq) continue;
        u64 *v = l->v + (size_t)l->cnt * (l->seq - 1) + l->next++;
        if (form == FR_COLUMNS) z = *v; else if (!vint(c, &z)) FAIL("bad sequence numbers");
        *v = last += (u64)unzigzag(z);
    }
    for (u64 i = 1; i <= nt; i++) loc[i].next = 0;
    return NULL;
}

static inline i64 floor_day(i64 s) { i64 d = s / 86400; return d - (s % 86400 < 0); }

const char *dec_log(Dec *d, const Cur in[NSTREAM], u32 lines, u32 raw, int no_nl, i64 first, u8 *out, const u8 *cmp) {
    Ctx x; const char *err;
    memcpy(x.s, in, sizeof x.s);
    x.ibase = in[S_IBYTES].p; x.v6n = 0;
    u64 nt, v;
    if (!lines || lines > (u64)raw + 1 || !vint(&x.s[S_TTAB], &nt) || nt > lines || nt > d->k.ts.n) FAIL("bad template table");
    if ((size_t)(in[S_IBYTES].e - in[S_IBYTES].p) >> 31) FAIL("too many string bytes");

    size_t lneed = (nt + 1) * sizeof(Local);
    Local *loc = xrealloc(NULL, lneed);
#define BAD(m) do { err = m; goto done; } while (0)
    memset(loc, 0, lneed);
    for (u64 i = 1; i <= nt; i++) {
        if (!vint(&x.s[S_TTAB], &v) || v >= d->k.ts.n) BAD("bad template ID");
        loc[i].t = d->k.ts.t + v;
    }
    if (d->tidcap < lines) { d->tidcap = lines; d->tid = xrealloc(d->tid, d->tidcap * sizeof *d->tid); }
    u32 *tid = d->tid;
    for (u32 i = 0; i < lines; i++) {
        if (!vint(&x.s[S_TID], &v) || v > nt) BAD("bad line template");
        tid[i] = (u32)v; loc[v].cnt++;
    }
    /* Each field writes one byte or more. Thus the source size is a limit for the number of values. */
    u64 text = lines - (u32)no_nl, nval = 0; int have = 0;
    for (u64 i = 1; i <= nt; i++) {
        if (!loc[i].cnt) BAD("a template does not occur");
        text += (u64)loc[i].cnt * loc[i].t->minlen; nval += (u64)loc[i].cnt * loc[i].t->nval;
        if (text > raw) BAD("the block has too much text");
        have |= loc[i].t->lt >= 0;
    }
    if (d->valcap < nval) { free(d->val); d->valcap = nval; d->val = xrealloc(NULL, nval * 8); }
    u64 *vp = d->val;
    const i64 base = have ? first : 0;                     /* the first line time of the block */
    if (!TIME_OK(base) || (!have && first)) BAD("bad line time");
    for (u64 i = 1; i <= nt; i++) { loc[i].v = vp; vp += (size_t)loc[i].cnt * loc[i].t->nval; }
    if (have) {
        i64 now = base;
        Cur *c = &x.s[S_TIME];
        const u8 *bits = NULL; u32 k = 0, n = 0;
        if (c->p == c->e || *c->p > T_COLUMNS) BAD("bad line time");
        const u8 form = *c->p++;
        if (form == T_COLUMNS) for (u64 i = 1; i <= nt; i++) {
            const Local *l = loc + i;
            if (l->t->lt < 0) continue;
            u64 *w = l->v + (size_t)l->cnt * (u32)l->t->lt;
            now = base;
            for (u32 j = 0; j < l->cnt; j++) {
                if (!vint(c, &v)) BAD("bad line time");
                now = (i64)((u64)now + (u64)unzigzag(v));
                if (!TIME_OK(now)) BAD("bad line time");
                w[j] = (u64)now;
            }
        } else {
            if (form == T_BITS) {
                for (u64 i = 1; i <= nt; i++) if (loc[i].t->lt >= 0) n += loc[i].cnt;
                if (left(c) < ((size_t)n + 7) / 8) BAD("bad line time");
                bits = c->p; c->p += ((size_t)n + 7) / 8;
                if (n & 7 && bits[n >> 3] >> (n & 7)) BAD("bad line time");
            }
            for (u32 i = 0; i < lines; i++) {
                Local *l = loc + tid[i];
                if (!tid[i] || l->t->lt < 0) continue;
                if (!bits || bits[k >> 3] >> (k & 7) & 1) {
                    if (!vint(c, &v)) BAD("bad line time");
                    now = (i64)((u64)now + (u64)unzigzag(v));
                    if (!TIME_OK(now)) BAD("bad line time");
                }
                k++;
                l->v[(size_t)l->cnt * (u32)l->t->lt + l->next++] = (u64)now;
            }
            for (u64 i = 1; i <= nt; i++) loc[i].next = 0;
        }
    }
    const int infrac = x.s[S_FRAC].p != x.s[S_FRAC].e;
    if (infrac && (err = fractions(&x, &d->k.ts, loc, nt, tid, lines))) goto done;
    if (x.s[S_SEQ].p != x.s[S_SEQ].e && (err = sequence(&x, &d->k.ts, loc, nt, tid, lines))) goto done;
    if (x.s[S_LINK].p != x.s[S_LINK].e) {
        if (d->rowcap < lines) { d->rowcap = lines; free(d->row); d->row = xrealloc(NULL, (size_t)lines * 4); }
        for (u32 i = 1, at = 0; i <= nt; i++) { loc[i].row0 = at; at += loc[i].cnt; }
        for (u32 i = 0; i < lines; i++) if (tid[i]) { Local *l = loc + tid[i]; d->row[l->row0 + l->next++] = i; }
        for (u64 i = 1; i <= nt; i++) loc[i].next = 0;
    }
    x.loc = loc; x.nloc = (u32)nt; x.ncol = 0;
    for (u64 i = 1; i <= nt; i++) {
        const Tmpl *t = loc[i].t; u32 m = loc[i].cnt, c = 0;
        vp = loc[i].v; x.cur = (u32)i; loc[i].col0 = x.ncol;
        for (const Op *o = d->k.ts.ops + t->op, *oe = o + t->nop; o < oe; o++) {
            if (!op_values(o)) continue;
            if (loc[i].seq == c + 1) {                      /* the values are here. The column can be a source. */
                x.s[S_ENC].p++;
                add_class(d, &x, o->type);
                if ((err = range(o, vp, m))) goto done;
            } else if ((int)c != t->lt) {
                if ((err = column(d, &x, o->type, vp, m)) || (err = range(o, vp, m))) goto done;
            }
            vp += m; c++;
            if (o->type == F_TIME && o->b) {                /* the fraction column */
                if (infrac && (int)c - 1 == t->lt) {           /* the values are here. The column can be a source. */
                    if (x.s[S_ENC].p == x.s[S_ENC].e || *x.s[S_ENC].p++ != E_REL(R_FRAC)) BAD("bad column encoding");
                    add_class(d, &x, F_DEC);
                    vp += m; c++;
                    continue;
                }
                if ((err = column(d, &x, F_DEC, vp, m))) goto done;
                u64 hi = pow10tab[o->b], bad = 0;
                for (u32 k = 0; k < m; k++) bad |= vp[k] >= hi;
                if (bad) BAD("a value does not fit its width");
                vp += m; c++;
            }
        }
    }
    {
        u8 *o = out, *lim = out + raw;
        const u8 *def = d->k.ts.def.p;
        const Op *ops = d->k.ts.ops;
        for (u32 i = 0; i < lines; i++) {
            Local *l = loc + tid[i];
            if (!tid[i]) {
                if (!vint(&x.s[S_RLEN], &v) || v > left(&x.s[S_RBYTES]) || v > (u64)(lim - o)) BAD("bad raw line");
                if (v) memcpy(o, x.s[S_RBYTES].p, v);
                x.s[S_RBYTES].p += v; o += v;
            } else {
                const Tmpl *t = l->t; u32 m = l->cnt;
                const u64 *vl = l->v + l->next++;
                const i64 lt = t->lt >= 0 ? (i64)vl[(size_t)m * (u32)t->lt] : base;
                int c = 0; u64 num = 0;                    /* the last DEC value */
                for (const Op *p = ops + t->op, *pe = p + t->nop; p < pe; p++) {
                    if (p->type == F_LIT) {
                        const u8 *s = def + p->off;
                        if (p->len <= 16 && likely(p->off + 16 <= d->k.ts.def.n)) memcpy(o, s, 16); else memcpy(o, s, p->len);
                        o += p->len;
                        continue;
                    }
                    if (p->type == F_SIZE) { o = size_render(o, num, p->a); continue; }
                    v = *vl; vl += m;
                    switch (p->type) {
                    case F_DEC: num = v; o = dec_render(o, v); break;
                    case F_DECW: o = decw_render(o, v, p->a); break;
                    case F_HEXL: o = hex_render(o, v, p->a, 0); break;
                    case F_HEXU: o = hex_render(o, v, p->a, 1); break;
                    case F_IPV4: o = ipv4_render(o, (u32)v); break;
                    case F_UUID: o = uuid_render(o, d->v6 + v * 16, p->a); break;
                    case F_IPV6: o = ipv6_render(o, d->v6 + v * 16); break;
                    case F_MAC: o = mac_render(o, v, p->a, p->b); break;
                    case F_STR: {
                        const u8 *s; size_t n;
                        if (v & INL) { s = x.ibase + (v >> 32 & 0x7fffffff); n = (u32)v; }
                        else { s = d->k.sbytes.p + d->k.soff[v]; n = d->k.soff[v + 1] - d->k.soff[v]; }
                        if (o > lim || n > (size_t)(lim - o)) BAD("the block has too much text");
                        memcpy(o, s, n); o += n;
                        break;
                    }
                    case F_TIME: {
                        TimeFmt f = { p->a, p->b, p->c, p->d, (int)p->len };
                        i64 s = c == t->lt ? lt : (i64)((u64)lt + (u64)unzigzag(v));
                        u32 fr = 0;
                        if (!TIME_OK(s) || (p->a == T_EPOCH && !EPOCH_OK(s))) BAD("bad time");
                        if (p->b) { fr = (u32)*vl; vl += m; c++; }
                        o = time_render(o, &f, s, fr, &d->day);
                        break;
                    }
                    case F_DATE: {
                        i64 s = (i64)((u64)floor_day(lt) + (u64)unzigzag(v));
                        if (s < DAY_MIN || s > DAY_MAX) BAD("bad date");
                        o = date_render(o, s, &d->day);
                        break;
                    }
                    default: {
                        i64 s = (i64)((u64)(lt - floor_day(lt) * 86400) + (u64)unzigzag(v));
                        if (s < 0 || s >= 86400) BAD("bad time");
                        o = clock_render(o, (u32)s);
                    }
                    }
                    c++;
                }
            }
            if (o > lim) BAD("the block has too much text");
            if (i + 1 < lines || !no_nl) *o++ = '\n';
            if (cmp && (o - out >= 32768 || i + 1 == lines)) {   /* the text stays in the CPU cache */
                size_t n = (size_t)(o - out);
                if (o > lim || memcmp(out, cmp, n)) BAD("the text is not the same");
                cmp += n; lim -= n; o = out;
            }
        }
        if (o != lim) BAD("the block has the wrong length");
    }
    for (int i = S_TTAB; i < NSTREAM; i++) if (x.s[i].p != x.s[i].e) BAD("a stream has too many bytes");
    err = NULL;
done:
    free(loc);
    return err;
#undef BAD
}
