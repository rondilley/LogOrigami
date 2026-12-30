/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Decodes a part of one block, for the search.
 *
 * dec_log decodes all values of all columns. A search needs the values of some lines only. The columns refer to
 * earlier columns, so this code works in three steps:
 *   1. part_open finds the place of each column. It decodes no values.
 *   2. From the last column to the first: which values are necessary? A link adds one value of its source column.
 *   3. From the first column to the last: read these values.
 * To go to a value, the code counts the bytes that end a varint, 8 bytes together.
 *
 * The input can be hostile: each length, count, and ID is compared with its limit before use. */
#include "lgm.h"
#include <stdlib.h>

static const char too_much[] = "a block needs too much memory";
static const char damaged[] = "a block has columns that are not correct";
#define ROOM(m, n) mem_room(&p->d->q, &(m), n)
#define GIVEN ((u64)1 << 63)                               /* this value is not a link. The other bits: its number */
enum { TIME = 1, LINES = 2 };                              /* Local.col0: the times or line numbers are necessary, or there */

static inline size_t left(const Cur *c) { return (size_t)(c->e - c->p); }
static inline int vint(Cur *c, u64 *v) {
    if (likely(c->p < c->e && *c->p < 128)) { *v = *c->p++; return 1; }
    u64 r = 0;
    for (unsigned k = 0; k < 70 && c->p < c->e; k += 7) { const u8 b = *c->p++; r |= (u64)(b & 127) << k; if (b < 128) { *v = r; return 1; } }
    return 0;
}
#define ONES 0x0101010101010101u
/* The number of varints that end in these bytes. */
static inline u32 count_ends(const u8 *q, const u8 *e) {
    u32 n = 0;
    while (e - q >= 8) {
        u64 sum = 0; size_t w = (size_t)(e - q) / 8;
        if (w > 255) w = 255;                              /* each byte of sum counts to 255 at most */
        for (size_t i = 0; i < w; i++) sum += ~ne64(q + i * 8) >> 7 & ONES;
        q += w * 8;
        n += (u32)(((sum & 0x00ff00ff00ff00ffu) + (sum >> 8 & 0x00ff00ff00ff00ffu)) * 0x0001000100010001u >> 48);
    }
    for (; q < e; q++) n += *q < 128;
    return n;
}
/* Goes over n varints. Returns 0 if they are not there. */
static inline int skip(Cur *c, u64 n) {
    const u8 *p = c->p;
    while (n >= 8 && c->e - p >= 8) {
        /* Each byte of sum counts to 255 at most. */
        u64 sum = 0; size_t w = n / 8, room = (size_t)(c->e - p) / 8;
        if (w > room) w = room;
        if (w > 255) w = 255;
        for (size_t i = 0; i < w; i++) sum += ~ne64(p + i * 8) >> 7 & ONES;
        p += w * 8;
        n -= ((sum & 0x00ff00ff00ff00ffu) + (sum >> 8 & 0x00ff00ff00ff00ffu)) * 0x0001000100010001u >> 48;
    }
    for (; n && p < c->e; p++) n -= *p < 128;
    c->p = p;
    return !n;
}
/* The number of varints that are 0. No other varint contains a byte 0. */
static inline u32 count_zeros(const u8 *q, const u8 *e) {
    u32 z = 0;
    while (e - q >= 8) {
        u64 sum = 0; size_t w = (size_t)(e - q) / 8;
        if (w > 255) w = 255;
        for (size_t i = 0; i < w; i++) { const u64 b = ne64(q + i * 8); sum += ~(((b & ~(ONES << 7)) + ~(ONES << 7)) | b) >> 7 & ONES; }
        q += w * 8;
        z += (u32)(((sum & 0x00ff00ff00ff00ffu) + (sum >> 8 & 0x00ff00ff00ff00ffu)) * 0x0001000100010001u >> 48);
    }
    for (; q < e; q++) z += !*q;
    return z;
}
/* The bits that are 1 from a to b - 1. The first bit is the low bit of the first byte. */
static u32 count_bits(const u8 *s, u64 a, u64 b) {
    u32 n = 0;
    for (; a < b && a & 7; a++) n += s[a >> 3] >> (a & 7) & 1;
    for (; b - a >= 64; a += 64) n += (u32)__builtin_popcountll(ne64(s + (a >> 3)));
    for (; b - a >= 8; a += 8) n += (u32)__builtin_popcount(s[a >> 3]);
    for (; a < b; a++) n += s[a >> 3] >> (a & 7) & 1;
    return n;
}

/* ---- streams ---- */
/* The places of the columns in the streams that are new. The address stream is done in part_open. */
static const char *places(Part *p, u32 mask) {
    Column *c = p->cols.p, *e = p->ncol ? c + p->ncol : c; u64 v;      /* without columns, c can be NULL */
    Cur s[NSTREAM];
    memcpy(s, p->x.s, sizeof s);
    for (; c < e; c++) {
        const u32 enc = c->e & 15, st = stream_of[c->ty];
        if (!c->n) continue;
        if (enc == E_TABLE && mask >> S_RANK & 1) { c->rank = (u32)(s[S_RANK].p - p->x.s[S_RANK].p); if (!skip(&s[S_RANK], c->n)) return damaged; }
        if (enc == E_INLINE) {
            if (!(mask >> S_ILEN & 1)) continue;
            c->data = (u32)(s[S_ILEN].p - p->x.s[S_ILEN].p); c->rank = (u32)(s[S_IBYTES].p - p->x.s[S_IBYTES].p);
            for (u32 i = 0; i < c->n; i++) { if (!vint(&s[S_ILEN], &v) || !v || v > left(&s[S_IBYTES])) return damaged; s[S_IBYTES].p += v; }
            continue;
        }
        if (st == S_ADDR || !(mask >> st & 1)) continue;
        Cur *d = &s[st]; u64 n = c->n;
        c->data = (u32)(d->p - p->x.s[st].p);
        if (enc == E_SPLIT) {
            if (d->p == d->e || !*d->p || *d->p > 8 || (left(d) - 1) / *d->p < n) return damaged;
            d->p += 1 + *d->p * n;
            continue;
        }
        if (enc == E_CONST) n = 1;
        if (enc == E_TABLE && (!vint(d, &n) || !n || n > c->n)) return damaged;
        if (!skip(d, n)) return damaged;
    }
    for (int i = 0; i < NSTREAM; i++) if (mask & (1u << S_RANK | 1u << S_ILEN | 1u << S_IBYTES | 1u << S_INT | 1u << S_HEX | 1u << S_SREF) & 1u << i && s[i].p != s[i].e) return damaged;
    return NULL;
}

const char *part_streams(Part *p, u32 mask) {
    const Job *j = p->j;
    if (mask & (1u << S_ILEN | 1u << S_IBYTES)) mask |= 1u << S_ILEN | 1u << S_IBYTES;
    mask &= ~p->loaded;
    if (!mask) return NULL;
    if (p->narena == sizeof p->arena / sizeof *p->arena) abort();
    const char *why = streams(p->z, j->pay.p, j->len, j->ns, j->limit, mask, UINT64_MAX, &p->d->q, p->arena + p->narena++, p->x.s);
    p->loaded |= mask;
    if (mask >> S_IBYTES & 1) { p->x.ibase = p->x.s[S_IBYTES].p; if (left(&p->x.s[S_IBYTES]) >> 31) return damaged; }
    return why ? why : p->ncol ? places(p, mask) : NULL;
}

/* ---- templates and columns ---- */
static const char *count_lines(Part *p, Local *loc) {
    const Cur *t = &p->x.s[S_TID]; const u32 lines = p->j->lines, nt = p->nt;
    p->wide = nt > 127; p->have_tid = 0; p->ncounted = 0;
    if (!p->wide) {                                        /* with four tables, equal IDs do not wait for each other */
        u32 n[4][256]; const u8 *q = t->p, *e = t->e;
        if (left(t) != lines) return damaged;
        memset(n, 0, sizeof n);
        for (; e - q >= 4; q += 4) { n[0][q[0]]++; n[1][q[1]]++; n[2][q[2]]++; n[3][q[3]]++; }
        for (; q < e; q++) n[0][*q]++;
        for (u32 i = 0; i < 256; i++) { const u32 k = n[0][i] + n[1][i] + n[2][i] + n[3][i]; if (i <= nt) loc[i].cnt = k; else if (k) return damaged; }
        return NULL;
    }
    if (!ROOM(p->d->tid, (size_t)lines * 4)) return too_much;
    u32 *tid = p->d->tid.p; Cur c = *t; u64 v;
    for (u32 i = 0; i < lines; i++) { if (!vint(&c, &v) || v > nt) return damaged; tid[i] = (u32)v; loc[v].cnt++; }
    p->have_tid = 1;
    return c.p == c.e ? NULL : damaged;
}
static const char *all_tid(Part *p) {
    if (p->have_tid) return NULL;
    if (!ROOM(p->d->tid, (size_t)p->j->lines * 4)) return too_much;
    u32 *tid = p->d->tid.p; const u8 *q = p->x.s[S_TID].p;
    for (u32 i = 0; i < p->j->lines; i++) tid[i] = q[i];
    p->have_tid = 1;
    return NULL;
}

/* Sets the fields of a column, and goes over its links, SAME bits, and addresses. */
static const char *open_column(Part *p, Cur s[NSTREAM], const Local *l, u32 k, Column *c) {
    const Tset *ts = &p->d->k.ts; const u32 at = (u32)(c - (Column *)p->cols.p); const Op *o = ts->ops + c->op;
    const u32 rel = c->e >> 5, enc = c->e & 15, st = stream_of[c->ty];
    u64 v;
    c->source = 0; c->link = c->same = c->data = c->rank = 0; c->hit = c->need = 0; c->n = c->given = c->rows;
    if (rel >= R_MAX || enc >= E_MAX) return damaged;
    if (rel == R_FRAC || rel == R_SEQ) {
        c->n = c->given = 0;
        return c->e != E_REL(rel) || (rel == R_FRAC ? !k : o->type != F_DEC && o->type != F_DECW) ? damaged : NULL;
    }
    if (rel) {
        if (!vint(&s[S_REL], &v)) return damaged;
        if (rel == R_TIME) { if (st != S_INT || l->t->lt < 0 || v > 9) return damaged; c->source = (u32)v; }
        else {
            if (!v || v > at) return damaged;
            c->source = at - (u32)v;
            const Column *b = (Column *)p->cols.p + c->source;
            if (class_of(b->ty) != class_of(c->ty) || (rel == R_LINE && (b->tmpl != c->tmpl || (st != S_INT && st != S_HEX)))) return damaged;
        }
    }
    if (rel == R_LINK) {
        const u8 *b = s[S_LINK].p, *z = p->x.s[S_LINK].p;
        if (!skip(&s[S_LINK], c->rows)) return damaged;
        c->link = (u32)(b - z); c->link_end = (u32)(s[S_LINK].p - z);
        c->n = c->given = count_zeros(b, s[S_LINK].p);
        if (c->given > c->rows) return damaged;
    }
    if (!c->n) return (c->e & 31) == E_PLAIN ? NULL : damaged;
    if (c->e & E_SAME) {
        const size_t nb = ((size_t)c->n + 7) / 8; const u8 *b = s[S_SAME].p;
        if (enc == E_CONST || left(&s[S_SAME]) < nb || b[0] & 1 || (c->n & 7 && b[nb - 1] >> (c->n & 7))) return damaged;
        c->same = (u32)(b - p->x.s[S_SAME].p); s[S_SAME].p += nb;
        c->n -= count_bits(b, 0, c->n);
    }
    if (enc == E_DELTA ? st != S_INT && st != S_HEX : enc == E_SPLIT ? c->ty == F_STR : enc == E_INLINE && c->ty != F_STR) return damaged;
    if (st != S_ADDR) return NULL;
    Cur *a = &s[S_ADDR]; const u32 w = addr_width(c->ty); u64 n = enc == E_CONST ? 1 : c->n;
    c->data = (u32)(a->p - p->x.s[S_ADDR].p);
    if (enc == E_TABLE && (!vint(a, &n) || !n || n > c->n)) return damaged;
    if (enc == E_TABLE && w < 16) return skip(a, n) ? NULL : damaged;
    if (left(a) / w < n) return damaged;
    a->p += n * w;
    return NULL;
}

const char *part_open(Part *p) {
    const Job *j = p->j; Dec *d = p->d; const Tset *ts = &d->k.ts; const char *why; u64 v, nt, at = 0, text = 0, ncol = 0;
    Cur s[NSTREAM];
    if ((why = part_streams(p, 1u << S_TTAB | 1u << S_TID | 1u << S_ENC | 1u << S_SAME | 1u << S_ADDR | 1u << S_LINK | 1u << S_REL))) return why;
    memcpy(s, p->x.s, sizeof s);
    if (!vint(&s[S_TTAB], &nt) || nt > left(&s[S_TTAB]) || nt > j->lines || nt > ts->n) return damaged;
    p->nt = (u32)nt;
    if (!ROOM(d->loc, (nt + 1) * sizeof(Local)) || !ROOM(p->first, (nt + 2) * 4)) return too_much;
    Local *loc = d->loc.p; u32 *first = p->first.p, row = 0;
    memset(loc, 0, (nt + 1) * sizeof(Local));
    if ((why = count_lines(p, loc))) return why;
    p->x.base = 0;
    first[0] = first[1] = 0;
    row = loc[0].cnt;
    for (u64 i = 1; i <= nt; i++) {
        Local *l = loc + i;
        if (!vint(&s[S_TTAB], &v) || v >= ts->n || !l->cnt) return damaged;
        const Tmpl *t = l->t = ts->t + v;
        l->row0 = row; row += l->cnt;
        text += (u64)l->cnt * t->minlen;                   /* each field writes one byte or more: this limits the values */
        if (text > j->raw) return damaged;
        ncol += t->nval - (t->lt >= 0);
        first[i + 1] = (u32)ncol;
        if (t->lt >= 0) p->x.base = j->first;
    }
    if (!TIME_OK(p->x.base) || ncol != left(&s[S_ENC])) return damaged;
    if (!ROOM(p->cols, ncol * sizeof(Column))) return too_much;
    p->ncol = (u32)ncol; p->nrow = row;
    Column *c = p->cols.p; const u8 *enc = s[S_ENC].p;
    for (u32 i = 1; i <= nt; i++) {
        Local *l = loc + i; const Tmpl *t = l->t; int k = 0;
        for (u32 o = t->op; o < t->op + t->nop; o++) for (u32 f = 0, n = op_values(ts->ops + o); f < n; f++, k++) {
            if (k != t->lt) {
                c->at = at + (u64)l->cnt * (u32)k; c->tmpl = i; c->op = o; c->rows = l->cnt; c->ty = f ? F_DEC : ts->ops[o].type; c->e = *enc++;
                if (c->e == E_REL(R_FRAC) && (!f || k != t->lt + 1)) return damaged;
                if ((why = open_column(p, s, l, f, c))) return why;
                c++;
            }
        }
        at += (u64)l->cnt * t->nval;
    }
    p->nval = at;
    for (int i = S_TTAB; i < NSTREAM; i++) if ((1u << i & (1u << S_SAME | 1u << S_ADDR | 1u << S_LINK | 1u << S_REL)) && s[i].p != s[i].e) return damaged;
    if (s[S_TTAB].p != s[S_TTAB].e) return damaged;
    return places(p, p->loaded);                           /* some streams were necessary before the columns were known */
}

/* ---- lines and rows ----
 * With one byte for each line template, a table has the number of lines of one template before each group of lines.
 * With it, the row of a line or the line of a row needs no list of all lines. */
#define GROUP 32
static inline u32 count_equal(const u8 *q, u32 n, u8 v) {  /* n: GROUP at most. 8 bytes together. The bytes after q + n are not used. */
    const u64 x = v * ONES; u64 sum = 0; u32 i = 0;
    for (; i + 8 <= n; i += 8) { const u64 b = ne64(q + i) ^ x; sum += ~(((b & ~(ONES << 7)) + ~(ONES << 7)) | b) >> 7 & ONES; }
    u32 k = (u32)(sum * ONES >> 56);
    for (; i < n; i++) k += q[i] == v;
    return k;
}
/* Returns the table, or NULL if there is none. */
static const u32 *lines_to(Part *p, u32 tmpl) {
    const u32 lines = p->j->lines, size = lines / GROUP + 2, max = sizeof p->counted / sizeof *p->counted;
    u32 k = 0;
    if (p->wide) return NULL;
    while (k < p->ncounted && p->counted[k] != tmpl) k++;
    if (k == max || !ROOM(p->counts, (size_t)size * max * 4)) return NULL;
    u32 *t = (u32 *)p->counts.p + (size_t)size * k;
    if (k < p->ncounted) return t;
    p->counted[p->ncounted++] = tmpl;
    const u8 *q = p->x.s[S_TID].p; u32 sum = 0, i = 0;
    for (; (i + 1) * GROUP <= lines; i++) {
        u8 n = 0;
        t[i] = sum;
        for (u32 b = 0; b < GROUP; b++) n = (u8)(n + (q[i * GROUP + b] == tmpl));
        sum += n;
    }
    t[i] = sum; t[i + 1] = p->j->lines;                    /* the last one is only an end for a search */
    return t;
}

const char *part_lines(Part *p, u32 tmpl, const u32 *rows, u32 n, const u32 **line) {
    Local *loc = p->d->loc.p, *l = loc + tmpl; const u32 lines = p->j->lines;
    if (!ROOM(p->d->row, (size_t)lines * 4 + 4)) return too_much;
    u32 *row = p->d->row.p, *o = row + l->row0;
    *line = o;
    if (l->col0 & LINES) return NULL;
    if (p->wide) {                                         /* all templates together */
        const u32 *tid = p->d->tid.p;
        for (u32 i = 0; i < lines; i++) { Local *m = loc + tid[i]; row[m->row0 + m->next++] = i; }
        for (u32 i = 0; i <= p->nt; i++) { loc[i].next = 0; loc[i].col0 |= LINES; }
        return NULL;
    }
    const u8 *t = p->x.s[S_TID].p; const u32 *to = n < lines / 256 ? lines_to(p, tmpl) : NULL;
    if (!to) {                                             /* no branches: this is fast also for a frequent template */
        const u32 cnt = l->cnt;
        for (u32 i = 0, k = 0; k < cnt && i < lines; i++) { o[k] = i; k += t[i] == tmpl; }
        l->col0 |= LINES;
        return NULL;
    }
    const u32 last = lines / GROUP;
    for (u32 i = 0, g = 0; i < n; i++) {                   /* the group g with to[g] <= row < to[g + 1] */
        const u32 r = rows[i]; u32 step = 1, h;
        while (g + step <= last && to[g + step] <= r) { g += step; step *= 2; }
        for (h = g + step < last + 1 ? g + step : last + 1; h - g > 1;) { const u32 m = (g + h) / 2; if (to[m] <= r) g = m; else h = m; }
        u32 k = to[g], at = g * GROUP;
        for (;; at++) { if (at >= lines) return damaged; if (t[at] == tmpl && k++ == r) break; }
        o[r] = at;
    }
    return NULL;
}

/* ---- the search for an address ---- */
/* Writes the numbers of the values that are equal, from low to high. Returns how many. */
static u32 equal_values(const u8 *q, u32 n, const u8 *v, u32 w, int split, u32 *o) {
    u32 k = 0;
    if (!split) {
        if (w == 4) { u32 x, y; memcpy(&x, v, 4); for (u32 i = 0; i < n; i++) { memcpy(&y, q + (size_t)i * 4, 4); o[k] = i; k += y == x; } }
        else for (u32 i = 0; i < n; i++) { o[k] = i; k += !memcmp(q + (size_t)i * w, v, w); }
        return k;
    }
    for (u32 at = 0; at < n; at += 256) {                  /* usually, a group has no equal values */
        const u32 m = n - at < 256 ? n - at : 256; u8 eq[256], any = 0;
        memset(eq, 1, sizeof eq);
        for (u32 b = 0; b < w; b++) { const u8 *a = q + (size_t)b * n + at, x = v[b]; for (u32 i = 0; i < m; i++) eq[i] &= a[i] == x; }
        for (u32 i = 0; i < m; i++) any |= eq[i];
        if (any) for (u32 i = 0; i < m; i++) { o[k] = at + i; k += eq[i]; }
    }
    return k;
}
/* The same, for n positions in a table: which are equal to v? It looks for the bytes of the varint. */
static u32 equal_places(Cur c, u32 n, u32 v, u32 *o) {
    u8 b[10]; const u32 len = (u32)(put_vint(b, v) - b); u32 k = 0, at = 0;
    const u8 *q = c.p;
    Cur end = c;
    if (!skip(&end, n)) return 0;
    for (; q < end.p && (q = memchr(q, b[0], (size_t)(end.p - q))); q++) {
        if ((q > c.p && q[-1] > 127) || (size_t)(end.p - q) < len || memcmp(q, b, len)) continue;
        o[k++] = (u32)(q - c.p);
    }
    /* from bytes to numbers */
    q = c.p;
    for (u32 i = 0; i < k; i++) {
        const u8 *e = c.p + o[i];
        at += count_ends(q, e); q = e;
        o[i] = at;
    }
    return k;
}

/* The bits of one column. */
static const char *match_column(Part *p, Column *c, const u8 *val, u64 num) {
    const Column *src = c->e >> 5 == R_LINK ? (Column *)p->cols.p + c->source : NULL;
    const u32 w = addr_width(c->ty), enc = c->e & 15; const char *why; u64 v;
    u32 n = 0;                                             /* the number of equal values */
    if (!ROOM(p->eq, 2 * (size_t)c->rows * 4 + 16)) return too_much;
    u32 *eq = p->eq.p;
    if (c->n) {
        Cur a = { p->x.s[S_ADDR].p + c->data, p->x.s[S_ADDR].e };
        if (enc == E_CONST) { if (!memcmp(a.p, val, w)) for (; n < c->n; n++) eq[n] = n; }
        else if (enc != E_TABLE) n = equal_values(a.p, c->n, val, w, enc == E_SPLIT, eq);
        else {
            u64 size, q = 0; u32 found = 0, *place = eq + c->rows;   /* size is not more than c->n */
            if (!vint(&a, &size)) return damaged;
            if (w == 16) found = equal_values(a.p, (u32)size, val, w, 0, place);
            else for (u64 i = 0; i < size; i++) { if (!vint(&a, &v)) return damaged; q += (u64)unzigzag(v); place[found] = (u32)i; found += q == num; }
            if (found) {
                if ((why = part_streams(p, 1u << S_RANK))) return why;
                Cur r = { p->x.s[S_RANK].p + c->rank, p->x.s[S_RANK].e };
                if (found == 1) n = equal_places(r, c->n, place[0], eq);
                else {                                     /* the encoder does not write a value two times in a table */
                    u32 *first = place, *last = place + found;
                    for (u32 i = 0; i < c->n; i++) { if (!vint(&r, &v)) return damaged; for (const u32 *f = first; f < last; f++) if (*f == v) { eq[n++] = i; break; } }
                }
            }
        }
    }
    if (!n && !(src && src->hit)) return NULL;
    if (!(p->loaded >> 31)) {                              /* the first one of this block */
        if (!ROOM(p->hits, (p->nval / 64 + 1) * 8)) return too_much;
        memset(p->hits.p, 0, (p->nval / 64 + 1) * 8);
        p->loaded |= 1u << 31;
    }
    u64 *hits = p->hits.p;
    c->hit = 1;
    /* The bits for the values. With links, they are first at the start of the places of this column. */
    if (c->e & E_SAME) {                                   /* a value is at a bit 0, and at the bits 1 after it */
        const u8 *same = p->x.s[S_SAME].p + c->same; u32 at = 0, k = 0;   /* k: bits 0 before at */
        for (u32 i = 0; i < n; i++) {
            while (c->given - at >= 72 && !(at & 7)) { const u32 z = 64 - (u32)__builtin_popcountll(ne64(same + (at >> 3))); if (k + z > eq[i]) break; k += z; at += 64; }
            for (; at < c->given; at++) if (!(same[at >> 3] >> (at & 7) & 1) && k++ == eq[i]) break;
            do set_bit(hits, c->at + at++); while (at < c->given && same[at >> 3] >> (at & 7) & 1);
        }
    } else for (u32 i = 0; i < n; i++) set_bit(hits, c->at + eq[i]);
    if (!src) return NULL;
    Cur z = { p->x.s[S_LINK].p + c->link, p->x.s[S_LINK].e };
    u8 *is = p->eq.p; u32 given = 0;                       /* then they go to their rows */
    for (u32 i = 0; i < c->given; i++) is[i] = (u8)bit(hits, c->at + i);
    for (u32 i = 0; i < c->given; i++) hits[(c->at + i) >> 6] &= ~((u64)1 << ((c->at + i) & 63));
    if (!src->hit) { for (u32 i = 0; i < c->rows; i++) { if (!vint(&z, &v)) return damaged; if (!v && is[given++]) set_bit(hits, c->at + i); } return NULL; }
    const int own = src->tmpl == c->tmpl; const u32 *a = NULL, *b = NULL, size = src->rows; u32 cur = 0;   /* cur: the source lines up to this line */
    if (!own && ((why = part_lines(p, src->tmpl, NULL, UINT32_MAX, &b)) || (why = part_lines(p, c->tmpl, NULL, UINT32_MAX, &a)))) return why;
    for (u32 i = 0; i < c->rows; i++) {
        if (own) cur = i + 1;
        else if (size / 16 > c->rows) { u32 h = size; while (cur < h) { const u32 g = (cur + h) / 2; if (b[g] <= a[i]) cur = g + 1; else h = g; } }
        else while (cur < size && b[cur] <= a[i]) cur++;
        if (!vint(&z, &v)) return damaged;
        if (!v) { if (is[given++]) set_bit(hits, c->at + i); continue; }
        const u64 g = (u64)cur - 1 - (u64)unzigzag(v - 1);
        if (g >= size) return damaged;
        if (bit(hits, src->at + g)) set_bit(hits, c->at + i);
    }
    return NULL;
}
const char *part_match(Part *p, u8 ty, const u8 *val, u64 num, int *hit) {
    Column *c = p->cols.p; const char *why;
    for (u32 i = 0; i < p->ncol; i++) c[i].hit = 0;        /* there can be a term before this one */
    p->loaded &= ~(1u << 31);
    if (p->ncol) for (Column *e = c + p->ncol; c < e; c++) if (c->ty == ty && c->e >> 5 != R_FRAC && c->e >> 5 != R_SEQ) { if ((why = match_column(p, c, val, num))) return why; *hit |= c->hit; }
    return NULL;
}

static inline u64 be(const u8 *p, u32 n) { u64 v = 0; while (n--) v = v << 8 | *p++; return v; }
void part_addresses(Part *p, void (*put)(void *to, u8 ty, u64 hi, u64 lo), void *to) {
    if (p->ncol) for (const Column *c = p->cols.p, *e = c + p->ncol; c < e; c++) {
        const u32 w = addr_width(c->ty), enc = c->e & 15; u64 n = enc == E_CONST ? 1 : c->n, v, q = 0;
        Cur a = { p->x.s[S_ADDR].p + c->data, p->x.s[S_ADDR].e };
        if (!w || !c->n) continue;
        if (enc == E_TABLE && !vint(&a, &n)) continue;     /* open_column did all these tests */
        if (enc == E_TABLE && w < 16) { while (n-- && vint(&a, &v)) put(to, c->ty, 0, q += (u64)unzigzag(v)); continue; }
        for (u64 i = 0; i < n; i++) {
            u8 b[16]; const u8 *s = a.p + i * w;
            if (enc == E_SPLIT) { for (u32 k = 0; k < w; k++) b[k] = a.p[k * n + i]; s = b; }
            if (w == 16) put(to, c->ty, be(s, 8), be(s + 8, 8)); else put(to, c->ty, 0, be(s, w));
        }
    }
}

/* ---- the values of the selected lines ---- */
const char *part_select(Part *p) {
    if (!ROOM(p->sel, ((size_t)p->nrow / 64 + 1) * 8) || !ROOM(p->need, (p->nval / 64 + 1) * 8) || !ROOM(p->d->val, p->nval * 8 + 8)) return too_much;
    memset(p->sel.p, 0, ((size_t)p->nrow / 64 + 1) * 8);
    Local *loc = p->d->loc.p; u64 *v = p->d->val.p;
    for (u32 i = 1; i <= p->nt; i++) { loc[i].v = v; v += (size_t)loc[i].cnt * loc[i].t->nval; }
    return NULL;
}
int part_hits(Part *p, u32 tmpl) {
    int any = 0;
    const u32 *first = p->first.p; const Local *l = (Local *)p->d->loc.p + tmpl;
    for (const Column *c = (Column *)p->cols.p + first[tmpl], *e = (Column *)p->cols.p + first[tmpl + 1]; c < e; c++) if (c->hit) {
        any = 1;
        for (u64 i = c->at, end = c->at + c->rows; (i = next_bit(p->hits.p, i, end)) < end; i++) set_bit(p->sel.p, l->row0 + (i - c->at));
    }
    return any;
}

/* Which values of the source columns does this column use? Writes the place of each source value, or GIVEN and the
   number of the value in this column. */
static const char *follow(Part *p, Column *c) {
    Local *loc = p->d->loc.p; u64 *need = p->need.p, *val = (u64 *)p->d->val.p + c->at, v;
    const u32 rel = c->e >> 5; const char *why;
    if (rel == R_TIME) loc[c->tmpl].col0 |= TIME;
    if (rel != R_LINE && rel != R_LINK) return NULL;
    Column *src = (Column *)p->cols.p + c->source;
    const u64 end = c->at + c->rows;
    if (rel == R_LINE) { src->need = 1; for (u64 i = c->at; (i = next_bit(need, i, end)) < end; i++) set_bit(need, src->at + (i - c->at)); return NULL; }
    /* The number of source lines up to the line of each row. In the same template, it is the row plus 1. */
    if (!ROOM(p->eq, (size_t)c->rows * 4)) return too_much;
    const int own = src->tmpl == c->tmpl; const u32 *a = NULL, *b = NULL, *to = NULL, size = src->rows; u32 *rows = p->eq.p, n = 0, cur = 0;
    const u8 *tid = p->x.s[S_TID].p;
    for (u64 i = c->at; (i = next_bit(need, i, end)) < end; i++) rows[n++] = (u32)(i - c->at);
    if (!own) {
        if ((why = part_lines(p, c->tmpl, rows, n, &a))) return why;
        if (!(to = lines_to(p, src->tmpl)) && (why = part_lines(p, src->tmpl, NULL, UINT32_MAX, &b))) return why;
    }
    const u8 *q = p->x.s[S_LINK].p + c->link, *z0 = q; Cur z = { q, p->x.s[S_LINK].e }; u32 at = 0, given = 0;   /* given: the links 0 before z0 */
    const int bytes = c->link_end - c->link == c->rows;    /* each link has one byte */
    for (u32 i = 0; i < n; i++) {
        const u32 r = rows[i];
        if (bytes) v = q[r];
        else { if (r > at && !skip(&z, r - at)) return damaged; at = r + 1; if (!vint(&z, &v)) return damaged; }
        if (!v) { const u8 *e = bytes ? q + r : z.p - 1; given += count_zeros(z0, e); z0 = e; val[r] = GIVEN | given; continue; }
        if (own) cur = r + 1;
        else if (to) cur = to[a[r] / GROUP] + count_equal(tid + a[r] / GROUP * GROUP, a[r] % GROUP + 1, (u8)src->tmpl);
        else {
            u32 step = 1, h;                               /* near the last place */
            while (cur + step <= size && b[cur + step - 1] <= a[r]) { cur += step; step *= 2; }
            for (h = cur + step - 1 < size ? cur + step - 1 : size; cur < h;) { const u32 g = (cur + h) / 2; if (b[g] <= a[r]) cur = g + 1; else h = g; }
        }
        const u64 g = (u64)cur - 1 - (u64)unzigzag(v - 1);
        if (g >= size) return damaged;
        val[r] = g; src->need = 1;
        set_bit(need, src->at + g);
    }
    return NULL;
}

static const char *times(Part *p) {
    Local *loc = p->d->loc.p; Cur c = p->x.s[S_TIME]; const char *why; u64 v; i64 now = p->x.base;
    const u32 lines = p->j->lines;
    if (c.p == c.e || *c.p > T_COLUMNS) return damaged;
    const u8 form = *c.p++;
#define NEXT_TIME() do { if (!vint(&c, &v)) return damaged; now = (i64)((u64)now + (u64)unzigzag(v)); if (!TIME_OK(now)) return damaged; } while (0)
    if (form == T_COLUMNS) {
        for (u32 i = 1; i <= p->nt; i++) {
            const Local *l = loc + i;
            if (l->t->lt < 0) continue;
            if (!(l->col0 & TIME)) { if (!skip(&c, l->cnt)) return damaged; continue; }
            u64 *o = l->v + (size_t)l->cnt * (u32)l->t->lt;
            now = p->x.base;
            for (u32 k = 0; k < l->cnt; k++) { NEXT_TIME(); o[k] = (u64)now; }
        }
        return NULL;
    }
    if ((why = all_tid(p))) return why;
    const u32 *tid = p->d->tid.p; const u8 *bits = NULL; u32 k = 0;
    if (form == T_BITS) {
        u64 n = 0;
        for (u32 i = 1; i <= p->nt; i++) if (loc[i].t->lt >= 0) n += loc[i].cnt;
        if (left(&c) < (n + 7) / 8) return damaged;
        bits = c.p; c.p += (n + 7) / 8;
    }
    for (u32 i = 0; i < lines; i++) {
        Local *l = loc + tid[i];
        if (!tid[i] || l->t->lt < 0) continue;
        if (!bits || bits[k >> 3] >> (k & 7) & 1) NEXT_TIME();
        k++;
        if (l->col0 & TIME) l->v[(size_t)l->cnt * (u32)l->t->lt + l->next++] = (u64)now;
    }
#undef NEXT_TIME
    for (u32 i = 1; i <= p->nt; i++) loc[i].next = 0;
    return NULL;
}

/* Reads n values of a column. num: their numbers, from low to high. row: where to write each one. */
static const char *read_values(Part *p, const Column *c, u64 *val, const u32 *row, const u32 *num, u32 n) {
    Dec *d = p->d; const u32 enc = c->e & 15, st = enc == E_INLINE ? S_ILEN : stream_of[c->ty], w = addr_width(c->ty);
    Cur a = { p->x.s[st].p + c->data, p->x.s[st].e }, r; u64 v = 0, sum = 0; u8 *v6 = d->v6.p;
    u32 at = 0;                                            /* the number of the next value at a.p */
#define STRING_OK(v) (c->ty != F_STR || (v) < d->k.ns)
    switch (enc) {
    case E_CONST:
        if (w == 16) { memcpy(v6 + (size_t)p->x.v6n * 16, a.p, 16); v = p->x.v6n++; }
        else if (w) for (u32 i = 0; i < w; i++) v = v << 8 | a.p[i];
        else if (!vint(&a, &v) || !STRING_OK(v)) return damaged;
        for (u32 i = 0; i < n; i++) val[row[i]] = v;
        return NULL;
    case E_PLAIN:
        for (u32 i = 0; i < n; i++) {
            if (num[i] >= at) {
                if (w) {
                    const u8 *q = a.p + (size_t)num[i] * w;
                    if (w == 16) { memcpy(v6 + (size_t)p->x.v6n * 16, q, 16); v = p->x.v6n++; } else { v = 0; for (u32 k = 0; k < w; k++) v = v << 8 | q[k]; }
                } else if ((num[i] > at && !skip(&a, num[i] - at)) || !vint(&a, &v) || !STRING_OK(v)) return damaged;
                at = num[i] + 1;
            }
            val[row[i]] = v;
        }
        return NULL;
    case E_DELTA:
        for (u32 i = 0; i < n; i++) {
            for (; at <= num[i]; at++) { if (!vint(&a, &v)) return damaged; sum += (u64)unzigzag(v); }
            val[row[i]] = sum;
        }
        return NULL;
    case E_TABLE: {
        u64 size, k = 0; const u32 v0 = p->x.v6n;
        if (!vint(&a, &size)) return damaged;
        if (w == 16) { memcpy(v6 + (size_t)v0 * 16, a.p, size * 16); p->x.v6n += (u32)size; }
        else if (!ROOM(d->table, size * 8)) return too_much;
        u64 *tb = d->table.p; u32 have = 0;                /* only the start of the table, up to the highest place */
        r = (Cur){ p->x.s[S_RANK].p + c->rank, p->x.s[S_RANK].e };
        for (u32 i = 0; i < n; i++) {
            if (num[i] >= at) { if ((num[i] > at && !skip(&r, num[i] - at)) || !vint(&r, &k) || k >= size) return damaged; at = num[i] + 1; }
            if (w == 16) { val[row[i]] = v0 + k; continue; }
            if (c->ty == F_STR) for (; have <= k; have++) { if (!vint(&a, &v) || !STRING_OK(v)) return damaged; tb[have] = v; }
            else for (; have <= k; have++) { if (!vint(&a, &v)) return damaged; tb[have] = sum += (u64)unzigzag(v); }
            val[row[i]] = tb[k];
        }
        return NULL;
    }
    case E_SPLIT: {
        const u32 b = w ? w : *a.p++;
        for (u32 i = 0; i < n; i++) {
            if (b == 16) {
                if (num[i] >= at) { u8 *o = v6 + (size_t)p->x.v6n * 16; for (u32 k = 0; k < 16; k++) o[k] = a.p[(size_t)k * c->n + num[i]]; v = p->x.v6n++; at = num[i] + 1; }
            } else { v = 0; for (u32 k = 0; k < b; k++) v = v << 8 | a.p[(size_t)k * c->n + num[i]]; }
            val[row[i]] = v;
        }
        return NULL;
    }
    default:                                               /* E_INLINE */
        sum = c->rank;
        for (u32 i = 0; i < n; i++) {
            for (; at <= num[i]; at++) { sum += v; if (!vint(&a, &v)) return damaged; }
            val[row[i]] = STR_INLINE | sum << 32 | v;
        }
        return NULL;
    }
#undef STRING_OK
}

static const char *fill(Part *p, const Column *c) {
    const Local *loc = p->d->loc.p, *l = loc + c->tmpl; const Op *o = p->d->k.ts.ops + c->op;
    u64 *val = (u64 *)p->d->val.p + c->at, bad = 0; const u64 *need = p->need.p, end = c->at + c->rows;
    const u32 rel = c->e >> 5; u32 all = 0, n = 0; const char *why;
    if (!ROOM(p->eq, (size_t)c->rows * 12)) return too_much;
    u32 *rows = p->eq.p, *row = rows + c->rows, *num = row + c->rows;   /* rows: all. row and num: those with a value here */
    for (u64 i = c->at; (i = next_bit(need, i, end)) < end; i++) rows[all++] = (u32)(i - c->at);
    if (rel == R_LINK) {
        const u64 *w = (u64 *)p->d->val.p + ((Column *)p->cols.p)[c->source].at;
        for (u32 i = 0; i < all; i++) { const u32 r = rows[i]; if (val[r] & GIVEN) { row[n] = r; num[n++] = (u32)val[r]; } else val[r] = w[val[r]]; }
    } else if (rel != R_FRAC && rel != R_SEQ) { memcpy(row, rows, (size_t)all * 4); memcpy(num, rows, (size_t)all * 4); n = all; }
    if (n) {
        if (c->e & E_SAME) {
            const u8 *same = p->x.s[S_SAME].p + c->same; u32 zeros = 0, at = 0;   /* zeros: in the first at bits */
            for (u32 i = 0; i < n; i++) { const u32 q = num[i] + 1; zeros += q - at - count_bits(same, at, q); at = q; num[i] = zeros - 1; }
        }
        if ((why = read_values(p, c, val, row, num, n))) return why;
    }
    if (rel == R_TIME) { const u64 *t = l->v + (size_t)l->cnt * (u32)l->t->lt, f = pow10tab[c->source]; for (u32 i = 0; i < all; i++) val[rows[i]] = t[rows[i]] * f + (u64)unzigzag(val[rows[i]]); }
    if (rel == R_LINE) { const u64 *w = (u64 *)p->d->val.p + ((Column *)p->cols.p)[c->source].at; for (u32 i = 0; i < all; i++) val[rows[i]] = w[rows[i]] + (u64)unzigzag(val[rows[i]]); }
    /* A value above its width would write too much text. */
    const u64 hi = o->type == F_DECW ? pow10tab[o->a] - 1 : o->type == F_TIME && c->ty == F_DEC ? pow10tab[o->b] - 1 :
                   (o->type == F_HEXL || o->type == F_HEXU) && o->a && o->a < 16 ? ((u64)1 << o->a * 4) - 1 : UINT64_MAX;
    for (u32 i = 0; i < all; i++) bad |= val[rows[i]] > hi;
    return bad ? "a value does not fit its width" : NULL;
}

/* The fractions and the sequence numbers are running sums over the lines. Gets the number of lines up to the last
   line with a necessary value of this type. */
static const char *last_line(Part *p, u32 *lines) {
    Local *loc = p->d->loc.p; const u32 *tid = p->d->tid.p; const u64 *need = p->need.p; u32 i = p->j->lines;
    if (!ROOM(p->eq, ((size_t)p->nt + 1) * 4)) return too_much;
    u32 *end = p->eq.p;                                    /* for each template: the last necessary row plus 1 */
    memset(end, 0, ((size_t)p->nt + 1) * 4);
    if (p->ncol) for (const Column *c = p->cols.p, *e = c + p->ncol; c < e; c++) if (c->need && (c->e >> 5 == R_FRAC || c->e >> 5 == R_SEQ)) {
        u32 r = c->rows;
        while (r > end[c->tmpl] && !bit(need, c->at + r - 1)) r--;
        end[c->tmpl] = r;                                  /* not less than before */
    }
    for (; i; i--) { const u32 t = tid[i - 1]; if (loc[t].cnt - loc[t].next++ == end[t]) break; }
    for (u32 t = 0; t <= p->nt; t++) loc[t].next = 0;
    *lines = i;
    return NULL;
}

/* Decodes the values with a bit in need, and those that they use. */
static const char *decode(Part *p) {
    Column *col = p->cols.p; Local *loc = p->d->loc.p; const char *why; u32 mask = 0;
    for (u32 i = p->ncol; i--;) {
        const u32 rel = col[i].e >> 5, enc = col[i].e & 15;
        if (!col[i].need) continue;
        if ((why = follow(p, col + i))) return why;
        if (rel == R_FRAC) mask |= 1u << S_FRAC;
        else if (rel == R_SEQ) mask |= 1u << S_SEQ;
        else if (col[i].n) mask |= enc == E_INLINE ? 1u << S_ILEN : 1u << stream_of[col[i].ty] | (enc == E_TABLE ? 1u << S_RANK : 0);
    }
    for (u32 i = 1; i <= p->nt; i++) if (loc[i].col0 & TIME) mask |= 1u << S_TIME;
    if ((why = part_streams(p, mask))) return why;
    p->x.v6n = 0;
    if (!ROOM(p->d->v6, left(&p->x.s[S_ADDR]) + 16)) return too_much;
    if (mask >> S_TIME & 1 && (why = times(p))) return why;
    if (mask & (1u << S_FRAC | 1u << S_SEQ)) {
        Ctx x = p->x; u32 lines;
        if ((why = all_tid(p)) || (why = last_line(p, &lines))) return why;
        if (mask >> S_FRAC & 1 && (why = dec_fractions(&x, &p->d->k.ts, loc, p->nt, p->d->tid.p, lines))) return why;
        for (u32 i = 1; i <= p->nt; i++) loc[i].seq = 0;
        if (mask >> S_SEQ & 1 && (left(&x.s[S_SEQ]) == 0 || (why = dec_sequence(&x, &p->d->k.ts, loc, p->nt, p->d->tid.p, lines)))) return why ? why : damaged;
    }
    for (u32 i = 0; i < p->ncol; i++) if (col[i].need && (why = fill(p, col + i))) return why;
    return NULL;
}
static void clear(Part *p) {
    memset(p->need.p, 0, (p->nval / 64 + 1) * 8);
    if (p->ncol) for (Column *c = p->cols.p, *e = c + p->ncol; c < e; c++) c->need = 0;
}
int part_wants(const Part *p, const Column *c, u8 what) {
    if (c->ty == F_STR) return what & P_STRINGS;
    return what & P_NUMBERS && c->ty >= F_DEC && c->ty <= F_HEXU && p->d->k.ts.ops[c->op].type != F_TIME;   /* not a fraction */
}
const char *part_fields(Part *p, const u8 *what) {
    clear(p);
    if (p->ncol) for (Column *c = p->cols.p, *e = c + p->ncol; c < e; c++) if (part_wants(p, c, what[c->tmpl])) { c->need = 1; for (u64 i = 0; i < c->rows; i++) set_bit(p->need.p, c->at + i); }
    return decode(p);
}
const char *part_times(Part *p) {
    Local *loc = p->d->loc.p;
    clear(p);
    for (u32 i = 1; i <= p->nt; i++) if (loc[i].t->lt >= 0 && next_bit(p->sel.p, loc[i].row0, (u64)loc[i].row0 + loc[i].cnt) < (u64)loc[i].row0 + loc[i].cnt) loc[i].col0 |= TIME;
    return decode(p);
}
const char *part_values(Part *p) {
    Local *loc = p->d->loc.p; const u32 *first = p->first.p; Column *col = p->cols.p; u64 *need = p->need.p;
    clear(p);
    for (u32 i = 1; i <= p->nt; i++) {
        const u64 a = loc[i].row0, end = a + loc[i].cnt;
        if (next_bit(p->sel.p, a, end) == end) continue;
        if (loc[i].t->lt >= 0) loc[i].col0 |= TIME;
        if (p->ncol) for (Column *c = col + first[i], *e = col + first[i + 1]; c < e; c++) {
            c->need = 1;
            for (u64 r = a; (r = next_bit(p->sel.p, r, end)) < end; r++) set_bit(need, c->at + (r - a));
        }
    }
    return decode(p);
}
