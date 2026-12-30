/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Encoder: lines -> templates and columns -> streams -> zstd.
 *
 * Each thread does one full block. It holds g->rd to read the block. It then parses and compresses
 * with no lock. For this, it has its own template table, and the streams do not contain IDs of the
 * file dictionary. Last, it waits for its turn (block order). There it changes the references into
 * file IDs, makes the five streams that contain them, and writes the block.
 *
 * The output does not change with the number of threads: no decision before the turn uses data from
 * a different block. */
#include "lgm.h"
#include <pthread.h>
#include <stdlib.h>
#include <zstd.h>

#define RAW_LINE UINT32_MAX

/* A hash table of IDs. The items are in arrays outside of it. */
typedef struct { struct Slot { u32 hash, id; } *s; u32 mask, n; } Hash;      /* id 0 = free */

typedef struct { u64 key; u32 count, id; } Item;                              /* one different value */
typedef struct { u32 used, item; } Probe;

typedef struct { u32 off, len, hash, cost; } Final;                           /* a definition for the file, in fdef */
typedef struct { const u64 *v, *key; const u32 *row; u32 m, r; u8 cls; } Col; /* a column that a relation can use */
typedef struct { u64 key; u32 first, last, used, pad; } Seen;                 /* the columns that contain a value */
typedef struct { size_t cost; u8 enc, made; } Pick;                           /* made: the data is in e->pk */
typedef struct { u32 at, len, hash; } Ref;                                    /* a string in the block. len 0: the number at */

/* The file: input, output, and the dictionary. */
typedef struct {
    const EncOpt *o;
    pthread_mutex_t rd;                     /* for these: */
    FILE *in; int eof, read_error; u8 *carry; size_t ncarry; u32 seq;
    u32 nthread; pthread_t thread[THREADS_MAX];

    pthread_mutex_t mu; pthread_cond_t cv; u32 turn;     /* the block that can use these: */
    Tset ts; Hash th; Buf sb; u32 *soff; u32 ns, scap; Hash sh;
    FILE *out; Stats *stat; int bad;        /* bad: -1 output error, NOT_LOSSLESS */
    u32 nblock, dict_t, dict_s;
    Dict check; u8 *back; size_t backcap; Dec dec;       /* --verify */
} File;

/* One thread. */
typedef struct {
    const EncOpt *o; File *g;
    u8 *buf, *p; u32 n, seq; int structured;
    Lex lx;
    Tset ts; Buf keys; Hash th;             /* templates: only for this thread */
    u32 *succ, *cnt, *gid; u32 tcap;        /* for each template: expected next, lines, file ID */
    u32 *used, *rank, *by_place; u32 nused; u64 cost; int full;   /* templates of the block by first line; places by frequency; size */
    Final *fin; Buf fdef, body, lit;        /* definitions with the fixed fields as text */
    Buf holes; struct { u32 from, n; } *hole_at; u32 nhole;    /* the holes of all templates of this thread */
    Tset mts; struct Member { u32 lead, ins; u64 word; } *mem; u32 *out; int nomerge;    /* merged templates */
    Buf ban; int inline_all, closed;        /* the file dictionary is full. closed: only templates that fit */
    Ref *ref; u32 nref, refcap;             /* contents of S_SREF */
    u32 *tid; size_t ntid, tidcap; u32 last; int chosen;     /* chosen: Lex.quote has its value for this block */
    u64 *val; size_t nval, valcap;
    u64 *col; size_t colcap;
    Buf st[NSTREAM], z[NSTREAM], zp, def, pay, fr[2];
    Item *item; size_t itemcap; Probe *probe; size_t probecap; u32 gen, psize;
    u32 *idx; u64 *tmp; size_t idxcap; u64 *sort; size_t sortcap;
    Col *cols; size_t colscap; u32 *row; size_t rowcap;
    Seen *seen; u32 seencap, nseen, sgen; u32 *vote; size_t votecap;
    u32 *far; size_t farcap;                /* link_far() */
    u64 *skey; size_t nskey, skeycap;       /* hash of each string value */
    u64 *v6id; size_t v6cap;                /* the place of each IPv6 address in lx.v6 */
    u64 *r1, *r2, *r3, *r4, *code, *code2; size_t rcap;      /* residuals and links */
    Buf t1, t2, t3, tz;                     /* trials */
    struct Data { Buf val, rank, same; } pk, col_best;      /* data of the best trial: of pick(), of the column */
    ZSTD_CCtx *cctx; int zlevel;
    i64 first; int have; u32 no_nl; size_t zplain; int zquick;
    u64 rng, raw_lines, guided, sum;
} Enc;

#define BANNED UINT32_MAX                   /* in cnt */
#define NOT_LOSSLESS (-2)
#define NEW_ID (RAW_LINE - 1)               /* in gid: not in the file dictionary, but it fits */
#define PLAIN_TEST (1u << 20)               /* compare smaller blocks with zstd alone */
/* These streams are approximately 1% of the source, so they get a higher zstd level. */
#define FINE_STREAMS (1u << S_TID | 1u << S_TIME | 1u << S_TDEF)
#define FINE(e) ((e)->zlevel == 3 ? 6 : (e)->zlevel)
#define TRIAL(e) ((e)->zlevel <= 3 ? -3 : 3)                     /* the comparison of encodings needs no high level */
#define ID_STREAMS (1u << S_TDEF | 1u << S_SLEN | 1u << S_SBYTES | 1u << S_TTAB | 1u << S_SREF)

void enc_defaults(EncOpt *o) {
    *o = (EncOpt){ .level = 3, .block = BLOCK_DEFAULT, .fast = FP_ALL, .max_tmpl = TMPL_DEFAULT, .max_dict = DICT_LIMIT, .threads = 1 };
}

/* ---- dictionaries ---- */
static void hash_put(Hash *h, u32 hash, u32 id) {
    if ((h->n + 1) * 2 > h->mask) {
        Hash g = { .mask = h->mask ? h->mask * 2 + 1 : 1023 };
        g.s = calloc((size_t)g.mask + 1, sizeof *g.s);
        if (!g.s) die_oom();
        for (u32 i = 0; h->s && i <= h->mask; i++)
            if (h->s[i].id) { u32 j = h->s[i].hash & g.mask; while (g.s[j].id) j = (j + 1) & g.mask; g.s[j] = h->s[i]; }
        g.n = h->n; free(h->s); *h = g;
    }
    u32 j = hash & h->mask;
    while (h->s[j].id) j = (j + 1) & h->mask;
    h->s[j] = (struct Slot){ hash, id + 1 }; h->n++;
}
static void hash_clear(Hash *h) { if (h->s) memset(h->s, 0, ((size_t)h->mask + 1) * sizeof *h->s); h->n = 0; }

static u32 find_template(Enc *e, const u8 *key, u32 len, u32 hash) {
    if (e->th.s) for (u32 j = hash & e->th.mask; e->th.s[j].id; j = (j + 1) & e->th.mask)
        if (e->th.s[j].hash == hash) {
            const Tmpl *t = e->ts.t + e->th.s[j].id - 1;
            if (t->keylen == len && !memcmp(e->keys.p + t->key, key, len)) return e->th.s[j].id - 1;
        }
    return RAW_LINE;
}
static u32 add_template(Enc *e, u32 hash) {
    Lex *x = &e->lx;
    e->def.n = 0;
    key_to_def(x->key, x->klen, &e->def);
    u32 id = e->ts.n;
    if (!tset_add(&e->ts, e->def.p, e->def.n)) return RAW_LINE;
    Tmpl *t = e->ts.t + id;
    t->key = (u32)e->keys.n;
    t->hash = (u32)hash_bytes(e->def.p, e->def.n);
    buf_put(&e->keys, x->key, x->klen);
    t->guide = (u32)tmpl_guidable(t, x->key);
    tmpl_quotes(&e->ts, t);
    hash_put(&e->th, hash, id);
    if (id >= e->tcap) {
        e->tcap = e->tcap * 2 + 256;
        e->succ = xrealloc(e->succ, e->tcap * sizeof(u32));
        e->cnt = xrealloc(e->cnt, e->tcap * sizeof(u32));
        e->gid = xrealloc(e->gid, e->tcap * sizeof(u32));
        e->fin = xrealloc(e->fin, e->tcap * sizeof *e->fin);
        e->mem = xrealloc(e->mem, e->tcap * sizeof *e->mem);
        e->hole_at = xrealloc(e->hole_at, e->tcap * sizeof *e->hole_at);
        e->out = xrealloc(e->out, e->tcap * sizeof(u32));
        e->rank = xrealloc(e->rank, e->tcap * sizeof(u32));
        e->used = xrealloc(e->used, e->tcap * sizeof(u32));
        e->by_place = xrealloc(e->by_place, e->tcap * sizeof(u32));
    }
    e->succ[id] = id; e->cnt[id] = 0;
    return id;
}
static u64 tmpl_cost(const Tmpl *t) { return t->deflen + 48 + 24 * (u64)t->nop; }

/* The same functions for the file dictionary. */
static u32 file_template(const File *g, const u8 *def, u32 len, u32 hash) {
    if (g->th.s) for (u32 j = hash & g->th.mask; g->th.s[j].id; j = (j + 1) & g->th.mask)
        if (g->th.s[j].hash == hash) {
            const Tmpl *t = g->ts.t + g->th.s[j].id - 1;
            if (t->deflen == len && !memcmp(g->ts.def.p + t->def, def, len)) return g->th.s[j].id - 1;
        }
    return RAW_LINE;
}
static u32 file_string(const File *g, const u8 *s, u32 len, u32 hash) {
    if (g->sh.s) for (u32 j = hash & g->sh.mask; g->sh.s[j].id; j = (j + 1) & g->sh.mask)
        if (g->sh.s[j].hash == hash) {
            u32 i = g->sh.s[j].id - 1;
            if (g->soff[i + 1] - g->soff[i] == len && !memcmp(g->sb.p + g->soff[i], s, len)) return i;
        }
    return RAW_LINE;
}
static u32 add_string(File *g, const u8 *s, u32 len, u32 hash) {
    if (g->ns + 2 > g->scap) { g->scap = g->scap * 2 + 256; g->soff = xrealloc(g->soff, g->scap * sizeof(u32)); if (!g->ns) g->soff[0] = 0; }
    buf_put(&g->sb, s, len);
    g->soff[++g->ns] = (u32)g->sb.n;
    hash_put(&g->sh, hash, g->ns - 1);
    return g->ns - 1;
}

/* Removes the entries of a block that is not in the output. */
static void rollback(File *g, u32 nt, u32 ns) {
    if (g->ts.n != nt) {
        tset_cut(&g->ts, nt);
        hash_clear(&g->th);
        for (u32 i = 0; i < nt; i++) hash_put(&g->th, g->ts.t[i].hash, i);
    }
    if (g->ns != ns) {
        g->ns = ns; g->sb.n = g->soff[ns];
        hash_clear(&g->sh);
        for (u32 i = 0; i < ns; i++) hash_put(&g->sh, (u32)hash_bytes(g->sb.p + g->soff[i], g->soff[i + 1] - g->soff[i]), i);
    }
}

/* ---- lines ---- */
/* The first line of a template in the block. The limits count only the templates of this block, so that
   the result does not change with the blocks that this thread did before. */
static u32 admit(Enc *e, u32 id) {
    u64 c = tmpl_cost(e->ts.t + id);
    if (e->cnt[id] == BANNED) return RAW_LINE;
    if ((e->full && !e->closed) || e->nused >= e->o->max_tmpl || e->cost + c > e->o->max_dict) {
        e->full = 1;                                       /* no more new templates in this block */
        e->cnt[id] = BANNED; buf_put(&e->ban, &id, 4);
        return RAW_LINE;
    }
    e->cost += c; e->used[e->nused++] = id;
    return id;
}

static void parse_start(Enc *e, const u8 *p) {
    lex_block(&e->lx, p);
    e->st[S_RLEN].n = e->st[S_RBYTES].n = 0; e->last = RAW_LINE;
    e->ntid = e->nval = 0; e->nused = 0; e->cost = 0; e->full = e->closed; e->raw_lines = e->guided = 0;
}
static void parse(Enc *e, const u8 *p, const u8 *end) {
    Lex *x = &e->lx;
    const u8 *q, *go;
    const u32 guide = 1u << x->quote;
    u32 last = e->last;
    while (p < end) {
        if (e->valcap - e->nval < LINE_VALUES) { e->valcap = e->valcap * 3 / 2 + 16 * LINE_VALUES; e->val = xrealloc(e->val, e->valcap * 8); }
        if (e->ntid == e->tidcap) { e->tidcap = e->tidcap * 3 / 2 + 4096; e->tid = xrealloc(e->tid, e->tidcap * sizeof(u32)); }
        x->val = e->val + e->nval;
        u32 g = last != RAW_LINE ? e->succ[last] : RAW_LINE, id;
        if (x->fast & FP_TEMPLATE && g < e->ts.n && e->ts.t[g].guide & guide) {
            q = lex_guided(x, &e->ts, e->keys.p, e->ts.t + g, p, end, &go);
            if (q) { id = g; e->guided++; goto known; }
            q = lex_resume(x, go);
        } else q = lex_line(x, p);
        id = RAW_LINE;
        if (likely(q != NULL)) {
            u32 h = (u32)hash_bytes(x->key, x->klen);
            id = find_template(e, x->key, x->klen, h);
            if (id == RAW_LINE && !e->full) id = add_template(e, h);
        } else q = memchr(p, '\n', (size_t)(end - p));
    known:
        if (id != RAW_LINE && unlikely(e->cnt[id] - 1 >= BANNED - 1)) id = admit(e, id);   /* 0 or BANNED */
        if (unlikely(id == RAW_LINE)) {
            buf_vint(&e->st[S_RLEN], (u64)(q - p));
            buf_put(&e->st[S_RBYTES], p, (size_t)(q - p));
            e->raw_lines++;
            e->tid[e->ntid++] = id;
            p = q + 1;
            continue;
        }
        e->cnt[id]++;
        if (e->ts.t[id].lt >= 0) x->near = (i64)x->val[e->ts.t[id].lt];
        if (last != RAW_LINE) e->succ[last] = id;
        last = id;
        e->tid[e->ntid++] = id;
        e->nval += x->nval;
        p = q + 1;
    }
    e->last = last;
}

/* ---- columns ---- */
static inline u64 next_random(Enc *e) { e->rng ^= e->rng << 13; e->rng ^= e->rng >> 7; e->rng ^= e->rng << 17; return e->rng >> 11; }

static void need_index(Enc *e, size_t m) {
    if (e->idxcap < m) { e->idxcap = m + m / 2; e->idx = xrealloc(e->idx, e->idxcap * 4); e->tmp = xrealloc(e->tmp, e->idxcap * 8); }
}
/* Sorts n numbers. The time does not depend on the data: a radix sort, without the bytes that are all the same. */
static void sort_u64(Enc *e, u64 *v, u32 n) {
    if (n <= 32) {
        for (u32 i = 1; i < n; i++) { u64 x = v[i]; u32 k = i; for (; k && v[k - 1] > x; k--) v[k] = v[k - 1]; v[k] = x; }
        return;
    }
    u32 cnt[256]; u64 diff = 0;
    if (e->sortcap < n) { e->sortcap = n + n / 2; free(e->sort); e->sort = xrealloc(NULL, e->sortcap * 8); }
    for (u32 i = 1; i < n; i++) diff |= v[i] ^ v[0];
    u64 *a = v, *b = e->sort;
    for (u32 k = 0; k < 64; k += 8) {
        if (!(diff >> k & 255)) continue;
        memset(cnt, 0, sizeof cnt);
        for (u32 i = 0; i < n; i++) cnt[a[i] >> k & 255]++;
        for (u32 i = 0, at = 0; i < 256; i++) { u32 c = cnt[i]; cnt[i] = at; at += c; }
        for (u32 i = 0; i < n; i++) b[cnt[a[i] >> k & 255]++] = a[i];
        u64 *t = a; a = b; b = t;
    }
    if (a != v) memcpy(v, a, (size_t)n * 8);
}

/* Finds the different values of v, a maximum of max. e->idx gets the item of each value.
   str: a value is a text span of the block, and base is the start of the block. Returns 0 if there are more. */
static u32 distinct(Enc *e, const u64 *v, u32 m, u32 max, const u8 *base) {
    u32 size = 16, n = 0;
    while (size < max * 2) size *= 2;
    e->psize = size;
    if (e->probecap < size) { e->probe = xrealloc(e->probe, size * sizeof(Probe)); memset(e->probe, 0, size * sizeof(Probe)); e->probecap = size; e->gen = 0; }
    if (!++e->gen) { memset(e->probe, 0, e->probecap * sizeof(Probe)); e->gen = 1; }
    if (e->itemcap < max) { e->itemcap = max + max / 2; e->item = xrealloc(e->item, e->itemcap * sizeof(Item)); }
    need_index(e, m);
    for (u32 i = 0; i < m; i++) {
        if (i && v[i] == v[i - 1]) { u32 k = e->idx[i - 1]; e->idx[i] = k; e->item[k].count++; continue; }
        u64 h = base ? hash_bytes(base + (v[i] >> 32), (u32)v[i]) : mix64(v[i]);
        u32 j = (u32)h & (size - 1), k;
        for (;; j = (j + 1) & (size - 1)) {
            Probe *p = e->probe + j;
            if (p->used != e->gen) {
                /* Early stop. The repeats in the first values show the number of different values in the column: for
                   random values from D different ones, i values have approximately i * i / (2 * D) repeats. */
                if (n == max || (i >= 4096 && i < 4200 && max < m && n > i / 2 && (u64)(i - n) * max < (u64)i * i / 4)) return 0;
                *p = (Probe){ e->gen, k = n++ };
                e->item[k] = (Item){ v[i], 0, (u32)h };
                break;
            }
            k = p->item;
            u64 w = e->item[k].key;
            if (w == v[i] || (base && (u32)w == (u32)v[i] && e->item[k].id == (u32)h && !memcmp(base + (w >> 32), base + (v[i] >> 32), (u32)w))) break;
        }
        e->item[k].count++; e->idx[i] = k;
    }
    return n;
}
/* Sorts the items, the most frequent first. e->tmp[place] = item. Returns the bytes of all places (0 if
   sorted).
   sorted: places with the same varint length are in the order of the values, so that numbers and
   networks that are near are adjacent. */
static u64 by_frequency(Enc *e, u32 n, int sorted) {
    u64 bytes = 0;
    need_index(e, n);
    if (sorted && n <= 128) {                              /* one group: the frequency has no effect */
        for (u32 i = 0; i < n; i++) e->tmp[i] = e->item[i].key;
        sort_u64(e, e->tmp, n);
        return 0;
    }
    for (u32 i = 0; i < n; i++) e->tmp[i] = (u64)(UINT32_MAX - e->item[i].count) << 32 | i;
    sort_u64(e, e->tmp, n);
    for (u32 i = 0; i < n; i++) { e->tmp[i] = (u32)e->tmp[i]; bytes += (u64)e->item[e->tmp[i]].count * vint_len(i); }
    if (sorted) for (u32 a = 0, b; a < n; a = b) {
        b = a < 128 ? 128 : a < 16384 ? 16384 : n;
        if (b > n) b = n;
        for (u32 i = a; i < b; i++) e->tmp[i] = e->item[e->tmp[i]].key;
        sort_u64(e, e->tmp + a, b - a);
    }
    return bytes;
}
static void put_places(Enc *e, Buf *r, u32 m) {              /* item.count = place */
    u8 *p = buf_room(r, (size_t)m * 5);
    for (u32 i = 0; i < m; i++) p = put_vint(p, e->item[e->idx[i]].count);
    r->n = (size_t)(p - r->p);
}
static u8 *put_value(const Enc *e, u8 *p, u8 ty, u64 v) {
    u32 w = addr_width(ty);
    if (!w) return put_vint(p, v);
    if (w == 16) { memcpy(p, e->lx.v6 + v * 16, 16); return p + 16; }
    for (u32 i = w; i--;) *p++ = (u8)(v >> i * 8);
    return p;
}

/* Writes the values of a column to b, and the places of E_TABLE to rank. For E_TABLE, distinct() comes
   immediately before this call and n is its result. */
static void put_values(Enc *e, Buf *b, Buf *rank, const u64 *v, u32 m, u8 ty, u8 enc, u32 n) {
    u8 *p;
    if (!m) return;
    switch (enc & 15) {
    case E_CONST: p = put_value(e, buf_room(b, 16), ty, v[0]); break;
    case E_PLAIN:
        p = buf_room(b, (size_t)m * 16);
        for (u32 i = 0; i < m; i++) p = put_value(e, p, ty, v[i]);
        break;
    case E_DELTA: {
        u64 l = 0;
        p = buf_room(b, (size_t)m * 10);
        for (u32 i = 0; i < m; i++) { p = put_vint(p, zigzag((i64)(v[i] - l))); l = v[i]; }
        break;
    }
    case E_TABLE:
        p = put_vint(buf_room(b, 10 + (size_t)n * 16), n);
        if (addr_width(ty) == 16) {
            by_frequency(e, n, 0);
            for (u32 i = 0; i < n; i++) { p = put_value(e, p, ty, e->item[e->tmp[i]].key); e->item[e->tmp[i]].count = i; }
        } else {
            /* e->tmp has the values in their new order. The hash table of distinct() finds their items. */
            u64 l = 0; u32 size = e->psize;
            by_frequency(e, n, 1);
            for (u32 i = 0; i < n; i++) {
                u64 w = e->tmp[i]; u32 h = (u32)mix64(w) & (size - 1);
                while (e->item[e->probe[h].item].key != w) h = (h + 1) & (size - 1);
                e->item[e->probe[h].item].count = i;
                p = put_vint(p, zigzag((i64)(w - l))); l = w;
            }
        }
        put_places(e, rank, m);
        break;
    default: {                                             /* E_SPLIT */
        u32 w = addr_width(ty);
        if (w == 16) {
            p = buf_room(b, (size_t)16 * m);
            for (u32 k = 0; k < 16; k++) for (u32 i = 0; i < m; i++) *p++ = e->lx.v6[v[i] * 16 + k];
            break;
        }
        p = buf_room(b, (size_t)8 * m + 1);
        if (!w) {
            u64 all = 1;
            for (u32 i = 0; i < m; i++) all |= v[i];
            *p++ = (u8)(w = (71 - (u32)__builtin_clzll(all)) / 8);
        }
        for (u32 k = w; k--;) { for (u32 i = 0; i < m; i++) p[i] = (u8)(v[i] >> k * 8); p += m; }
    }
    }
    b->n = (size_t)(p - b->p);
}

/* Removes the values that are the same as the value before them. Returns the number that stay. */
static u32 put_same(Buf *b, const u64 *v, u32 m, u64 *w) {
    size_t nb = ((size_t)m + 7) / 8; u32 k = 0;
    u8 *bits = buf_room(b, nb);
    memset(bits, 0, nb); b->n += nb;
    for (u32 i = 0; i < m; i++) { u32 s = i && v[i] == v[i - 1]; bits[i >> 3] |= (u8)(s << (i & 7)); w[k] = v[i]; k += !s; }
    return k;
}
static u32 all_values(Enc *e, const u64 *v, u32 m, u8 enc) { return (enc & 15) == E_TABLE && m ? distinct(e, v, m, m, NULL) : 0; }

/* Writes a column with the encoding p of pick(). d: the data, if p.made is 1. rel: the relation bits.
   w: space for m values. */
static void put_column(Enc *e, const u64 *v, u32 m, u8 ty, Pick p, const struct Data *d, u8 rel, u64 *w) {
    u8 b = p.enc | rel;
    Buf *out = &e->st[stream_of[ty]];
    buf_put(&e->st[S_ENC], &b, 1);
    if (p.made) {
        if (p.enc & E_SAME) buf_put(&e->st[S_SAME], d->same.p, d->same.n);
        buf_put(out, d->val.p, d->val.n);
        if ((p.enc & 15) == E_TABLE) buf_put(&e->st[S_RANK], d->rank.p, d->rank.n);
        return;
    }
    if (p.enc & E_SAME) { m = put_same(&e->st[S_SAME], v, m, w); v = w; }
    put_values(e, out, &e->st[S_RANK], v, m, ty, p.enc, all_values(e, v, m, p.enc));
}

/* The values of IPv6 addresses and UUIDs are places in lx.v6. Finds one place for all equal addresses of the block, so that a
   comparison of two places is sufficient, also for values of different columns. */
static void unify_ipv6(Enc *e) {
    const u32 n = e->lx.nv6;
    if (e->v6cap < n) { e->v6cap = n + n / 2; free(e->v6id); e->v6id = xrealloc(NULL, e->v6cap * 8); }
    for (u32 i = 0; i < n; i++) e->v6id[i] = (u64)i << 36 | 16;   /* offset << 32 | length, as a text span */
    if (n) distinct(e, e->v6id, n, n, e->lx.v6);
    for (u32 i = 0; i < n; i++) e->v6id[i] = e->item[e->idx[i]].key >> 36;
}

static void swap_buf(Buf *a, Buf *b) { Buf t = *a; *a = *b; *b = t; }

/* The size of n bytes after compression. */
static size_t trial(Enc *e, const u8 *p, size_t n, int level) {
    if (n < 32) return n;
    size_t cap = ZSTD_compressBound(n);
    e->tz.n = 0;
    size_t r = ZSTD_compressCCtx(e->cctx, buf_room(&e->tz, cap), cap, p, n, level);
    return ZSTD_isError(r) || r > n ? n : r;
}
static size_t trial_column(Enc *e, const u64 *v, u32 m, u8 ty, u8 enc, u32 n) {
    e->t1.n = e->t2.n = 0;
    put_values(e, &e->t1, &e->t2, v, m, ty, enc, n);
    return trial(e, e->t1.p, e->t1.n, TRIAL(e)) + trial(e, e->t2.p, e->t2.n, TRIAL(e));
}

#define TRY_MIN 128                         /* smaller columns do not get a trial */
/* Selects the encoding of a column without a relation. The cost is in bytes. w: space for m values. */
static Pick pick(Enc *e, const u64 *v, u32 m, u8 ty, u64 *w) {
    const u32 aw = addr_width(ty);
    u64 diff = 0, all = 0, plain = 0, delta = 0, last = 0; u32 same = 0;
    if (!m) return (Pick){ 0, E_PLAIN, 0 };
    for (u32 i = 0; i < m; i++) { diff |= v[i] ^ v[0]; all |= v[i]; same += i && v[i] == v[i - 1]; }
    if (!diff) return (Pick){ aw ? aw : vint_len(v[0]), E_CONST, 0 };
    if (e->rng) {
        static const u8 en[] = { E_PLAIN, E_DELTA, E_TABLE, E_SPLIT };
        u8 enc = en[next_random(e) & 3];
        if (enc == E_DELTA && aw) enc = E_PLAIN;
        return (Pick){ next_random(e) & 0xffff, (u8)(enc | (next_random(e) & 1) * E_SAME), 0 };
    }
    if (aw) plain = delta = (u64)m * aw;
    else for (u32 i = 0; i < m; i++) { plain += vint_len(v[i]); delta += vint_len(zigzag((i64)(v[i] - last))); last = v[i]; }
    u64 best = plain < delta ? plain : delta;
    Pick r = { best, plain <= delta ? E_PLAIN : E_DELTA, 0 };
    if (e->o->level < 3 || best < TRY_MIN) {
        u32 n = best > m ? distinct(e, v, m, m / 3 + 8 < m ? m / 3 + 8 : m, NULL) : 0;   /* one byte each: a table cannot help */
        if (n) {
            u64 t = 1 + by_frequency(e, n, 0);
            for (u32 i = 0; i < n; i++) t += aw ? aw : vint_len(e->item[i].key);
            if (t <= best) return (Pick){ t, E_TABLE, 0 };
        }
        if (aw || best >= 2 * (u64)m) r.enc = E_SPLIT;
        return r;
    }
    /* t1 and t2 have the data of the last trial. Keep them if they are the best. */
#define KEEP(c, en) do { if (c < r.cost) { r = (Pick){ c, en, 1 }; swap_buf(&e->pk.val, &e->t1); swap_buf(&e->pk.rank, &e->t2); } } while (0)
#define TRY(en, n) do { size_t c = trial_column(e, v, m, ty, en, n); KEEP(c, en); } while (0)
    r.cost = SIZE_MAX;
    if (all < 16384 && !aw) TRY(E_PLAIN, 0);
    if (all >= 128 || aw) TRY(E_SPLIT, 0);
    if (!aw && delta < plain + plain / 8) TRY(E_DELTA, 0);
    if (best > m) {                                        /* a table of large numbers is useful with more different values */
        u32 n = distinct(e, v, m, best / 4 > m ? m / 4 * 3 : m / 3 + 8, NULL);
        if (n) TRY(E_TABLE, n);
    }
    if (same > m / 8) {                                    /* the same tests for the values that stay */
        e->t3.n = 0;
        u32 k = put_same(&e->t3, v, m, w); u8 enc = r.enc; size_t bits = trial(e, e->t3.p, e->t3.n, TRIAL(e)), c;
        v = w; m = k;
        c = bits + trial_column(e, v, m, ty, E_SPLIT, 0); KEEP(c, E_SPLIT | E_SAME);
        if (enc != E_SPLIT) { c = bits + trial_column(e, v, m, ty, enc, all_values(e, v, m, enc)); KEEP(c, enc | E_SAME); }
        if (r.enc & E_SAME) swap_buf(&e->pk.same, &e->t3);
    }
#undef KEEP
#undef TRY
    return r;
}

/* ---- relations ---- */
static void need_residuals(Enc *e, size_t m) {
    if (e->rcap >= m) return;
    e->rcap = m + m / 2;
    free(e->r1); free(e->r2); free(e->r3); free(e->r4); free(e->code); free(e->code2);
    e->r4 = xrealloc(NULL, e->rcap * 8); e->code2 = xrealloc(NULL, e->rcap * 8);
    e->r1 = xrealloc(NULL, e->rcap * 8); e->r2 = xrealloc(NULL, e->rcap * 8); e->r3 = xrealloc(NULL, e->rcap * 8); e->code = xrealloc(NULL, e->rcap * 8);
}
static inline u32 bits_of(u64 v) { return 64 - (u32)__builtin_clzll(v | 1) + 1; }

/* The bits of the first values of v - w * f, or of the differences between them: the smaller one. */
static u64 residual_bits(const u64 *v, const u64 *w, u64 f, u32 m) {
    u64 a = 0, b = 0, last = 0;
    for (u32 i = 0; i < m; i++) { u64 r = v[i] - (w ? w[i] * f : 0); a += bits_of(w ? zigzag((i64)r) : r); if (i) b += bits_of(zigzag((i64)(r - last))); last = r; }
    return a < b ? a : b;
}

static Seen *seen_at(Enc *e, u64 key) {
    if ((e->nseen + 1) * 2 > e->seencap) {
        u32 cap = e->seencap ? e->seencap * 2 : 1 << 14;
        Seen *s = calloc(cap, sizeof *s);
        if (!s) die_oom();
        for (u32 i = 0; i < e->seencap; i++) if (e->seen[i].used == e->sgen) {
            u32 j = (u32)mix64(e->seen[i].key) & (cap - 1);
            while (s[j].used) j = (j + 1) & (cap - 1);
            s[j] = e->seen[i];
        }
        free(e->seen); e->seen = s; e->seencap = cap;
    }
    u32 j = (u32)mix64(key) & (e->seencap - 1);
    while (e->seen[j].used == e->sgen && e->seen[j].key != key) j = (j + 1) & (e->seencap - 1);
    return e->seen + j;
}
/* Values with a sample hash of 0 stand for all values of a large column. The hash has no seed, because
   it has an effect on the output. */
#define SAMPLE(x) ((x) * 0x9e3779b97f4a7c15ull >> 60)
#define LINK_ALL 4096
static inline u64 class_key(u64 v, u8 cls) { return v ^ (u64)cls << 59; }

static void remember(Enc *e, u32 c) {
    const Col *l = e->cols + c;
    const u64 *v = l->key ? l->key : l->v;
    u64 last = 0;
    for (u32 i = 0; i < l->m; i++) {
        u64 k = class_key(v[i], l->cls);
        if ((i && k == last) || (l->m > LINK_ALL && SAMPLE(k))) { last = k; continue; }
        Seen *s = seen_at(e, k);
        if (s->used != e->sgen) { *s = (Seen){ k, c, c, e->sgen, 0 }; e->nseen++; }
        s->last = c; last = k;
    }
}
/* The two earlier columns that contain the most values of column c. Returns the number of them. */
static u32 candidates(Enc *e, const Col *l, u32 ncol, u32 out[2]) {
    const u64 *v = l->key ? l->key : l->v;
    u32 hit[64], nh = 0, step = l->m / 256 + 1, probes = 0;
    if (e->votecap < (size_t)ncol + 1) {
        size_t o = e->votecap;
        e->votecap = (size_t)ncol * 2 + 1024; e->vote = xrealloc(e->vote, e->votecap * 4);
        memset(e->vote + o, 0, (e->votecap - o) * 4);
    }
    for (u32 i = 0; i < l->m; i += step) {
        u64 k = class_key(v[i], l->cls);
        probes++;
        if (!e->seencap) break;
        const Seen *s = seen_at(e, k);
        if (s->used != e->sgen) continue;
        for (int b = 0; b < 2; b++) {
            u32 c = b ? s->last : s->first;
            if (b && s->last == s->first) break;
            if (!e->vote[c]) { if (nh == 64) continue; hit[nh++] = c; }
            e->vote[c] += e->cols[c].m > LINK_ALL ? 16 : 1;
        }
    }
    u32 n = 0;
    for (int b = 0; b < 2; b++) {
        u32 best = UINT32_MAX, votes = probes / 5;
        for (u32 i = 0; i < nh; i++) if (e->vote[hit[i]] > votes) { votes = e->vote[hit[i]]; best = hit[i]; }
        if (best == UINT32_MAX) break;
        out[n++] = best; e->vote[best] = 1;
    }
    for (u32 i = 0; i < nh; i++) e->vote[hit[i]] = 0;
    return n;
}

/* Makes the links from l to s: code[i] = 0 (no link) or 1 + zigzag(distance in lines of s). It looks only
   at the lines that are near, because almost all useful links are there. The nearest earlier line has
   priority, then the nearest later one. miss gets the places in l without a link. Returns their number,
   or NO_LINKS if there are few links. base: the block, for strings. Level 9 also tries a wide search
   for numbers. It must save 1/16 or more, because the trial does not see all of its cost. */
#define NEAR_BACK 32
#define FRAC_MIN 64                         /* fewer fractions stay in the columns */
#define NEAR_AFTER 8
#define WIDE_BACK 512
#define WIDE_AFTER 32
#define FAR_COST 3                          /* bytes for each number after compression: then a far link can be smaller */
#define NO_LINKS UINT32_MAX
static u32 link_to(const Enc *e, const Col *l, const Col *s, const u8 *base, u32 wide, u64 *code, u64 *miss) {
    const u32 back = wide ? WIDE_BACK : NEAR_BACK, after = wide ? WIDE_AFTER : NEAR_AFTER;
    const u64 *v = l->key ? l->key : l->v, *w = s->key ? s->key : s->v;
    const int jump = s->m / 16 > l->m;
    u32 n = 0;
    for (u32 i = 0, cur = 0; i < l->m; i++) {
        const u64 x = v[i];
        if (jump) { u32 h = s->m; while (cur < h) { u32 g = (cur + h) / 2; if (s->row[g] <= l->row[i]) cur = g + 1; else h = g; } }
        else while (cur < s->m && s->row[cur] <= l->row[i]) cur++;
        const u32 lo = cur > back ? cur - back : 0, hi = s->m - cur > after ? cur + after : s->m;
        u32 b = cur;
        code[i] = 0;
        while (b > lo && w[b - 1] != x) b--;
        if (b > lo) b--;
        else { b = cur; while (b < hi && w[b] != x) b++; if (b == hi) b = NO_LINKS; }
        if (b != NO_LINKS && base) {                       /* compare the text also, not only its hash */
            u64 p = l->v[i], q = s->v[b];
            if ((u32)p != (u32)q || memcmp(base + (p >> 32), base + (q >> 32), (u32)p)) b = NO_LINKS;
        }
        if (b != NO_LINKS) code[i] = 1 + zigzag((i64)cur - 1 - b); else miss[n++] = i;
        if ((i == 63 || i == 511) && n > (i + 1) / 4 * 3 && !e->rng) return NO_LINKS;
    }
    return n;
}
/* The same for numbers, with links at each distance: to the last earlier line, or else to the next later one. */
static u32 link_far(Enc *e, const Col *l, const Col *s, u64 *code, u64 *miss) {
    const u64 *v = l->v, *w = s->v;
    u32 n = 0, size = 16, cur = 0;
    while (size < (u64)s->m * 2) size *= 2;
    if (e->farcap < size) { free(e->far); e->far = xrealloc(NULL, (size_t)size * 4); e->farcap = size; }
    u32 *t = e->far;                                       /* 1 + the nearest line with this value */
#define SLOT(x) u32 h = (u32)mix64(x) & (size - 1); while (t[h] && w[t[h] - 1] != (x)) h = (h + 1) & (size - 1)
#define LINK() do { SLOT(v[i]); code[i] = t[h] ? 1 + zigzag((i64)cur - t[h]) : 0; } while (0)
    memset(t, 0, (size_t)size * 4);
    for (u32 i = 0; i < l->m; i++) {
        for (; cur < s->m && s->row[cur] <= l->row[i]; cur++) { SLOT(w[cur]); t[h] = cur + 1; }
        LINK();
        n += !code[i];
    }
    if (n) {
        memset(t, 0, (size_t)size * 4);
        cur = s->m;
        for (u32 i = l->m; i--;) {
            for (; cur && s->row[cur - 1] > l->row[i]; cur--) { SLOT(w[cur - 1]); t[h] = cur; }
            if (!code[i]) LINK();
        }
    }
#undef SLOT
#undef LINK
    n = 0;
    for (u32 i = 0; i < l->m; i++) if (!code[i]) miss[n++] = i;
    return n > l->m / 4 * 3 && !e->rng ? NO_LINKS : n;
}
static void put_link(Buf *b, const u64 *code, u32 m) {
    u8 *p = buf_room(b, (size_t)m * 6);
    for (u32 i = 0; i < m; i++) p = put_vint(p, code[i]);
    b->n = (size_t)(p - b->p);
}

static void add_col(Enc *e, const Col *c) {
    u32 i = (u32)e->st[S_ENC].n;                           /* before the encoding byte of this column */
    if (e->colscap <= i) { e->colscap = e->colscap * 2 + 1024; e->cols = xrealloc(e->cols, e->colscap * sizeof *e->cols); }
    e->cols[i] = *c;
}

#define LINE_NEAR 64                        /* the columns before this one that can have a related value */
/* A column of numbers or addresses. lt: the line times, or NULL. c0: the first column of this template. */
static void int_column(Enc *e, const u64 *v, u32 m, u8 ty, const u64 *lt, const u32 *row, u32 c0) {
    const u32 me = (u32)e->st[S_ENC].n;
    const int num = stream_of[ty] == S_INT, hex = stream_of[ty] == S_HEX;
    const Col l = { v, NULL, row, m, 0, class_of(ty) };
    u32 rel = R_NONE, arg = 0, nmiss = 0;
    need_residuals(e, m);
    Pick best = pick(e, v, m, ty, e->r3);
    add_col(e, &l);
    if ((e->o->level < 3 || best.cost < 48 || m < 8 || best.enc == E_CONST) && !e->rng) { put_column(e, v, m, ty, best, &e->pk, 0, e->r3); return; }
    /* From here, col_best has the data of the best encoding, and pk that of the last pick(). */
#define KEEP_DATA() do { struct Data d = e->col_best; e->col_best = e->pk; e->pk = d; } while (0)
    KEEP_DATA();
    u32 s = m < 64 ? m : 64, f = 0;
    u64 own = residual_bits(v, NULL, 0, s), b;
    if (num && lt && (!e->rng || next_random(e) & 1)) {
        while (f < 9 && lt[0] > 1000000 && v[0] / pow10tab[f] / 3 > lt[0]) f++;
        if (residual_bits(v, lt, pow10tab[f], s) * 10 < own * 9 || e->rng) {
            for (u32 i = 0; i < m; i++) e->r1[i] = zigzag((i64)(v[i] - lt[i] * pow10tab[f]));
            Pick p = pick(e, e->r1, m, ty, e->r3);
            if (p.cost + 2 < best.cost) { best = p; rel = R_TIME; arg = f; KEEP_DATA(); }
        }
    }
    if (num || hex) {
        u32 at = UINT32_MAX;
        for (u32 c = me - c0 > LINE_NEAR ? me - LINE_NEAR : c0; c < me; c++) if (e->cols[c].cls == l.cls && (b = residual_bits(v, e->cols[c].v, 1, s)) * 10 < own * 9) { own = b * 10 / 9; at = c; }
        if (e->rng && me > c0) { at = c0 + (u32)(next_random(e) % (me - c0)); if (e->cols[at].cls != l.cls) at = UINT32_MAX; }
        if (at != UINT32_MAX) {
            const u64 *w = e->cols[at].v;
            for (u32 i = 0; i < m; i++) e->r1[i] = zigzag((i64)(v[i] - w[i]));
            Pick p = pick(e, e->r1, m, ty, e->r3);
            if (p.cost + 2 < best.cost) { best = p; rel = R_LINE; arg = me - at; KEEP_DATA(); }
        }
    }
    if (best.cost >= 48) {
        u32 cand[2], n = candidates(e, &l, me, cand);
        if (e->rng && me && !n) { cand[0] = (u32)(next_random(e) % me); n = e->cols[cand[0]].cls == l.cls; }
        /* near, wide, and far */
        for (u32 j = 0; j < n * 3 && (!j || nmiss > m / 16 || rel != R_LINK); j++) {
            const u32 i = j / 3, way = j % 3;
            if (!e->rng && ((way == 1 && e->o->level < 9) || (way == 2 && best.cost < (u64)m * FAR_COST))) continue;
            if (e->cols[cand[i]].m > (u64)best.cost * 64) continue;   /* the search costs more than it can save */
            u32 k = way == 2 ? link_far(e, &l, e->cols + cand[i], e->code, e->r2) : link_to(e, &l, e->cols + cand[i], NULL, way, e->code, e->r2);
            if (k == NO_LINKS) continue;
            e->t1.n = 0; put_link(&e->t1, e->code, m);
            size_t c = trial(e, e->t1.p, e->t1.n, TRIAL(e)) + 3;
            if (c >= best.cost) continue;
            for (u32 a = 0; a < k; a++) e->r2[a] = v[e->r2[a]];
            Pick p = pick(e, e->r2, k, ty, e->r3);
            if (p.cost + c < best.cost - (way ? best.cost / 16 : 0)) {
                KEEP_DATA();
                best = (Pick){ p.cost + c, p.enc, p.made }; rel = R_LINK; arg = me - cand[i]; nmiss = k;
                u64 *t = e->code; e->code = e->code2; e->code2 = t;
                t = e->r2; e->r2 = e->r4; e->r4 = t;
            }
        }
        remember(e, me);
    }
    if (rel) buf_vint(&e->st[S_REL], arg);
    if (rel == R_TIME && !best.made) for (u32 i = 0; i < m; i++) e->r1[i] = zigzag((i64)(v[i] - lt[i] * pow10tab[arg]));
    if (rel == R_LINE && !best.made) for (u32 i = 0; i < m; i++) e->r1[i] = zigzag((i64)(v[i] - e->cols[me - arg].v[i]));
    if (rel == R_LINK) {
        put_link(&e->st[S_LINK], e->code2, m);
        m = nmiss;
    }
    put_column(e, rel == R_LINK ? e->r4 : rel ? e->r1 : v, m, ty, best, &e->col_best, (u8)E_REL(rel), e->r3);
#undef KEEP_DATA
}

/* A column with its values in S_FRAC or S_SEQ. It can be the source of other columns. */
static void int_done(Enc *e, const u64 *v, u32 m, const u32 *row, u8 rel) {
    const u8 enc = (u8)E_REL(rel); const u32 me = (u32)e->st[S_ENC].n;
    add_col(e, &(Col){ v, NULL, row, m, 0, S_INT });
    if (e->o->level >= 3 && m >= 8) remember(e, me);
    buf_put(&e->st[S_ENC], &enc, 1);
}

static void put_ref(Enc *e, u32 at, u32 len, u32 hash) {
    if (e->nref == e->refcap) { e->refcap = e->refcap * 2 + 1024; e->ref = xrealloc(e->ref, e->refcap * sizeof *e->ref); }
    e->ref[e->nref++] = (Ref){ at, len, hash };
}
/* The different strings of a column, and the size of its forms. count_text() leaves the place of each item in
   item.count, and the items in this order in e->tmp. Only distinct() and by_frequency() change them. */
struct Text { u32 n; u64 inl, dict, fresh, once; };
static struct Text count_text(Enc *e, const u64 *v, u32 m, const u8 *base) {
    struct Text t = { .n = distinct(e, v, m, m, base) };
    t.dict = 1 + by_frequency(e, t.n, 0);
    for (u32 i = 0; i < t.n; i++) {
        u32 len = (u32)e->item[i].key, c = e->item[i].count;
        t.inl += (u64)c * (len + vint_len(len));
        t.dict += 2;                                       /* approximately: the ID is not known here */
        t.fresh += len + vint_len(len);
        t.once += c == 1 ? 1 + len * 3 / 4 : 2;
    }
    for (u32 i = 0; i < t.n; i++) e->item[e->tmp[i]].count = i;
    return t;
}
/* t: the result of count_text() for v, if there is one. */
static void str_values(Enc *e, const u64 *v, u32 m, const u8 *base, u8 rel, const struct Text *t) {
    u8 enc = E_PLAIN | rel;
    struct Text own;
    if (!m) { buf_put(&e->st[S_ENC], &enc, 1); return; }
    if (!t) { own = count_text(e, v, m, base); t = &own; }
    const u32 n = t->n;
    int use = n == 1 ? t->inl > t->fresh + 2 : t->inl > t->fresh + t->dict;
    if (e->rng) use = (int)(next_random(e) & 1);
    enc = !use || e->inline_all ? E_INLINE : n == 1 ? E_CONST : E_TABLE;
    rel |= enc;
    buf_put(&e->st[S_ENC], &rel, 1);
    if (enc == E_INLINE) {
        for (u32 i = 0; i < m; i++) { buf_vint(&e->st[S_ILEN], (u32)v[i]); buf_put(&e->st[S_IBYTES], base + (v[i] >> 32), (u32)v[i]); }
        return;
    }
    if (enc == E_TABLE) put_ref(e, n, 0, 0);
    for (u32 i = 0; i < n; i++) { const Item *it = e->item + e->tmp[i]; put_ref(e, (u32)(it->key >> 32), (u32)it->key, it->id); }
    if (enc == E_TABLE) put_places(e, &e->st[S_RANK], m);
}
static u64 text_key(const u8 *p, u32 n) {                  /* no seed: it has an effect on the output */
    u64 h = n * 0x9e3779b97f4a7c15ull;
    for (; n >= 8; p += 8, n -= 8) { h = (h ^ ne64(p)) * 0xff51afd7ed558ccdull; h ^= h >> 32; }
    if (n) { u64 v = 0; memcpy(&v, p, n); h = (h ^ v) * 0xff51afd7ed558ccdull; }
    return h ^ h >> 29;
}
static void str_column(Enc *e, const u64 *v, u32 m, const u32 *row, const u8 *base) {
    const u32 me = (u32)e->st[S_ENC].n;
    Col l = { v, NULL, row, m, 0, S_SREF };
    struct Text tx; int counted = 0;
    need_residuals(e, m);
    if (e->o->level >= 3 && (m >= 8 || e->rng)) {
        u64 *key = e->skey + e->nskey;                     /* columns() made the space */
        u32 cand[2], n, bn = 0, src = 0, nmiss = 0, changes = 0;
        size_t best;
        for (u32 i = 0; i < m; i++) { key[i] = text_key(base + (v[i] >> 32), (u32)v[i]); changes += i && key[i] != key[i - 1]; }
        l.key = key; e->nskey += m;
        add_col(e, &l);
        if (changes > 8 || e->rng) {
            n = candidates(e, &l, me, cand);
          if (n) {
            /* the cost without a link: the places, and the text of a string that occurs one time */
            tx = count_text(e, v, m, base); counted = 1;
            e->t1.n = 0; best = tx.once;
            put_places(e, &e->t1, m);
            best += trial(e, e->t1.p, e->t1.n, TRIAL(e));
            const size_t each = best / m + 1;
            for (u32 i = 0; i < n && (!bn || nmiss > m / 16); i++) {
                u32 q = link_to(e, &l, e->cols + cand[i], base, 0, e->code, e->r2);
                if (q == NO_LINKS) continue;
                if ((u64)q * each + 3 >= best && !e->rng) continue;   /* it cannot be smaller */
                e->t1.n = 0; put_link(&e->t1, e->code, m);
                size_t c = trial(e, e->t1.p, e->t1.n, TRIAL(e)) + 3 + q * each;
                if (c < best || e->rng) {
                    best = c; bn = 1; src = cand[i]; nmiss = q;
                    u64 *t = e->code; e->code = e->code2; e->code2 = t;
                    t = e->r2; e->r2 = e->r4; e->r4 = t;
                }
            }
          }
            remember(e, me);
            if (bn) {
                buf_vint(&e->st[S_REL], me - src);
                put_link(&e->st[S_LINK], e->code2, m);
                for (u32 j = 0; j < nmiss; j++) e->r1[j] = v[e->r4[j]];
                str_values(e, e->r1, nmiss, base, E_REL(R_LINK), NULL);
                return;
            }
        }
    } else add_col(e, &(Col){ v, NULL, row, m, 0, 0 });
    str_values(e, v, m, base, 0, counted ? &tx : NULL);
}

/* ---- fixed fields ---- */
#define FIX_MIN 32                          /* the lines that show that a field is fixed */
/* Writes the text of a value. Returns the end, or NULL if the type stays a field. */
static u8 *fixed_text(const Enc *e, const Op *o, u64 v, const u8 *base, Buf *b) {
    u8 *p = buf_room(b, 64 + (o->type == F_STR ? (u32)v : 0));
    switch (o->type) {
    case F_DEC: return dec_render(p, v);
    case F_DECW: return decw_render(p, v, o->a);
    case F_HEXL: return hex_render(p, v, o->a, 0);
    case F_HEXU: return hex_render(p, v, o->a, 1);
    case F_IPV4: return ipv4_render(p, (u32)v);
    case F_UUID: return uuid_render(p, e->lx.v6 + v * 16, o->a);
    case F_IPV6: return ipv6_render(p, e->lx.v6 + v * 16);
    case F_MAC: return mac_render(p, v, o->a, o->b);
    case F_STR: if ((u32)v > 256) return NULL; memcpy(p, base + (v >> 32), (u32)v); return p + (u32)v;
    default: return NULL;                                  /* times change with the line time */
    }
}
static void flush_text(Enc *e, u32 *count) {
    if (!e->lit.n) return;
    buf_vint(&e->body, (u64)e->lit.n * 2); buf_put(&e->body, e->lit.p, e->lit.n);
    e->lit.n = 0; ++*count;
}
static void add_field(Enc *e, const Op *o, u32 *count) {
    Buf *b = &e->body;
    flush_text(e, count); ++*count;
    buf_vint(b, (u64)o->type * 2 + 1);
    switch (o->type) {
    case F_DECW: case F_HEXL: case F_HEXU: case F_SIZE: case F_UUID: buf_put(b, &o->a, 1); break;
    case F_MAC: buf_put(b, &o->a, 1); buf_put(b, &o->b, 1); break;
    case F_TIME:
        buf_put(b, &o->a, 1); buf_put(b, &o->b, 1);
        if (o->b) buf_put(b, &o->c, 1);
        buf_put(b, &o->d, 1);
        if (o->d > 1) buf_vint(b, zigzag((int)o->len));
        break;
    default: break;
    }
}

/* ---- merged templates ---- */
/* If many templates are different in only one word (a user name, for example), they become one template
   with a string field in the place of that word. */
#define MERGE_MIN 16                        /* templates */
#define WORD_ROOM (1u << 20)                /* bytes after the block for the text of these words */
#define NO_WORD UINT32_MAX
typedef struct { u64 key; u32 token, pad; } Hole;

/* The length of the word, or of the text between words, at p. */
static inline u32 token_len(const u8 *p, u32 n) {
    u32 i = 1; const u8 w = cclass[*p] & C_WORD;
    while (i < n && (cclass[p[i]] & C_WORD) == w) i++;
    return i;
}
/* Finds the key of each hole of a template: a hash of all its tokens but one. */
static void find_holes(Enc *e, u32 id) {
    const Tmpl *t = e->ts.t + id;
    Buf *b = &e->holes;
    const size_t from = b->n;
    u64 all = 0, f = 1; u32 token = 0;
    for (u32 k = 0; k < t->nop; k++) {
        const Op *o = e->ts.ops + t->op + k;
        const u8 *p = e->ts.def.p + o->off;
        for (u32 i = 0, l; i < (o->type == F_LIT ? o->len : 1); i += l, token++, f *= 0x9e3779b97f4a7c15ull) {
            u64 h; int hole;
            if (o->type == F_LIT) { l = token_len(p + i, o->len - i); h = text_key(p + i, l); hole = cclass[p[i]] & C_WORD && l < 256; }
            else { l = 1; h = ((u64)o->type << 32 | (u64)o->a << 24 | (u64)o->b << 16 | (u64)o->c << 8 | o->d) * 0xff51afd7ed558ccdull + o->len; hole = o->type == F_STR; }
            all += h * f;
            if (hole) buf_put(b, &(Hole){ 0 - h * f, token, 0 }, sizeof(Hole));
        }
    }
    for (size_t i = from; i < b->n; i += sizeof(Hole)) { Hole *q = (Hole *)(void *)(b->p + i); q->key += all + q->token; }
    e->hole_at[id].from = (u32)(from / sizeof(Hole)); e->hole_at[id].n = (u32)((b->n - from) / sizeof(Hole));
}
/* Writes the definition with a string field in the place of a token to e->fdef. Gives the word and the
   number of values before it. */
static void fill_hole(Enc *e, const Tmpl *t, u32 hole, u32 *ins, const u8 **word, u32 *len) {
    static const Op str = { .type = F_STR };
    u32 token = 0, count = 0, nval = 0;
    e->body.n = e->lit.n = 0; e->fdef.n = 0;
    for (u32 k = 0; k < t->nop; k++) {
        const Op *o = e->ts.ops + t->op + k;
        const u8 *p = e->ts.def.p + o->off;
        if (o->type != F_LIT) {
            if (token++ == hole) { *ins = NO_WORD; *len = 0; }     /* it is a string field in this template */
            add_field(e, o, &count);
            nval += op_values(o);
            continue;
        }
        for (u32 i = 0, l; i < o->len; i += l, token++) {
            l = token_len(p + i, o->len - i);
            if (token != hole) { buf_put(&e->lit, p + i, l); continue; }
            *ins = nval; *word = p + i; *len = l;
            add_field(e, &str, &count);
        }
    }
    flush_text(e, &count);
    buf_vint(&e->fdef, count); buf_put(&e->fdef, e->body.p, e->body.n);
}

/* Changes e->used and e->cnt: the first template of a group stands for all of them. */
#define MERGE_BYTES (4u << 20)              /* the definitions of one block. More: no merge */
#define HOLE_CACHE (32u << 20)
static void merge(Enc *e, u8 *base) {
    const u32 min = e->rng ? 2 : MERGE_MIN;
    u8 *room = base + e->o->block + PAD; u32 nroom = 0;
    tset_cut(&e->mts, 0);
    for (u32 u = 0; u < e->nused; u++) { u32 id = e->used[u]; e->mem[id] = (struct Member){ id, NO_WORD, 0 }; e->out[id] = 0; }
    if (e->nused < min || e->o->level < 3 || e->nomerge) return;
    u64 bytes = 0;                                         /* a hostile block can have millions of short words */
    for (u32 u = 0; u < e->nused; u++) bytes += e->ts.t[e->used[u]].deflen;
    if (bytes > MERGE_BYTES) return;
    if (e->holes.n > HOLE_CACHE) { e->holes.n = 0; e->nhole = 0; }
    for (; e->nhole < e->ts.n; e->nhole++) e->hole_at[e->nhole].n = UINT32_MAX;
    for (u32 u = 0; u < e->nused; u++) if (e->hole_at[e->used[u]].n == UINT32_MAX) find_holes(e, e->used[u]);
    const Hole *h = (const Hole *)(const void *)e->holes.p;
    u32 *best = xrealloc(NULL, (size_t)e->nused * 4);      /* the hole of each template */
#define START() do { e->nseen = 0; if (!++e->sgen) { memset(e->seen, 0, (size_t)e->seencap * sizeof *e->seen); e->sgen = 1; } } while (0)
#define COUNT(k) do { Seen *s = seen_at(e, k); if (s->used != e->sgen) { *s = (Seen){ k, 0, 0, e->sgen, 0 }; e->nseen++; } s->first++; } while (0)
#define HOLES(u) (u32 i = e->hole_at[e->used[u]].from, end = i + e->hole_at[e->used[u]].n; i < end; i++)
    START();
    for (u32 u = 0; u < e->nused; u++) for HOLES(u) COUNT(h[i].key);
    for (u32 u = 0; u < e->nused; u++) {
        u32 c = min - 1;
        best[u] = UINT32_MAX;
        for HOLES(u) { u32 k = seen_at(e, h[i].key)->first; if (k > c) { best[u] = i; c = k; } }
    }
#undef HOLES
    START();
    for (u32 u = 0; u < e->nused; u++) if (best[u] != UINT32_MAX) COUNT(h[best[u]].key);
    for (u32 u = 0; u < e->nused; u++) {
        if (best[u] == UINT32_MAX) continue;
        Seen *s = seen_at(e, h[best[u]].key);
        if (s->first < min) continue;
        const u32 id = e->used[u];
        u32 ins = 0, len = 0; const u8 *word = NULL;
        fill_hole(e, e->ts.t + id, h[best[u]].token, &ins, &word, &len);
        if (len > WORD_ROOM - nroom) continue;
        if (!s->last) {                                    /* the first template of the group */
            if (!tset_add(&e->mts, e->fdef.p, e->fdef.n)) { s->first = 0; continue; }
            e->mts.t[e->mts.n - 1].hash = (u32)hash_bytes(e->fdef.p, e->fdef.n);
            s->last = id + 1; s->pad = e->out[id] = e->mts.n;
        } else {
            const Tmpl *m = e->mts.t + s->pad - 1;         /* compare the full definition, not only the hash */
            if (m->deflen != e->fdef.n || memcmp(e->mts.def.p + m->def, e->fdef.p, e->fdef.n)) continue;
            e->mem[id].lead = s->last - 1;
            e->cnt[s->last - 1] += e->cnt[id];
        }
        e->mem[id].ins = ins;
        if (len) { memcpy(room + nroom, word, len); e->mem[id].word = (u64)(room + nroom - base) << 32 | len; nroom += len; }
    }
#undef START
#undef COUNT
    free(best);
}

/* Seconds since 1970 look like other numbers of 10 digits. A column is a time if all its values are from 2001
   to 2038 and most of them are near the value before. In a template with few lines, all values must be in the
   range [lo, hi] of the times that this test found in the other templates. */
#define EPOCH_BYTES 3                       /* for each difference, as a varint */
static int is_epoch(Enc *e, const u64 *w, u32 m, int few, u64 *lo, u64 *hi) {
    u64 a = UINT64_MAX, b = 0, sum = 0;
    for (u32 i = 0; i < m; i++) {
        if (w[i] - 1000000000 > INT32_MAX - 1000000000) return 0;
        if (w[i] < a) a = w[i];
        if (w[i] > b) b = w[i];
        if (i) sum += vint_len(zigzag((i64)(w[i] - w[i - 1])));
    }
    if (e->rng) return next_random(e) & 1;
    if (few) return m < FIX_MIN && a >= *lo && b <= *hi;
    if (m < FIX_MIN || a == b || sum > (u64)m * EPOCH_BYTES) return 0;
    if (a < *lo) *lo = a;
    if (b > *hi) *hi = b;
    return 1;
}

/* Writes the fractions of the line times to S_FRAC, if this is smaller than normal columns. Each value is the
   difference from the fraction of the line before, modulo one second. n: the number of the fractions. */
struct Place { u64 *v; u32 cnt, next; int lt; u32 nval, row0, digits; size_t at; int seq; };   /* seq: value index of the sequence number, or -1 */
static int put_fractions(Enc *e, struct Place *pl, size_t n, u32 max) {
    Buf *z = &e->st[S_FRAC];
    u64 one = pow10tab[max] - 1, old = 0, new = 0;
    u32 w = 0;
    for (; one; one >>= 8) w++;
    const size_t len = 2 + w * n;
    e->fr[0].n = e->fr[1].n = 0;
    u8 *a = buf_room(&e->fr[0], len), *b = buf_room(&e->fr[1], len);
    a[0] = FR_LINES; b[0] = FR_COLUMNS; a[1] = b[1] = (u8)w;
    e->fr[0].n = e->fr[1].n = len;
    a += 2; b += 2;
    for (u32 r = 0; r < e->nused; r++) pl[r].next = 0;
    PrevFrac last = { 0, max };
    for (size_t i = 0, k = 0; i < e->ntid; i++) {
        if (e->tid[i] == RAW_LINE) continue;
        struct Place *p = pl + e->rank[e->tid[i]];
        const u32 g = p->digits;
        if (!g) continue;
        const u64 v = p->v[(size_t)p->cnt * ((u32)p->lt + 1) + p->next], q = prev_frac(&last, g);
        const u64 d = v >= q ? v - q : v + pow10tab[g] - q;
        size_t at = p->at + p->next++;
        last = (PrevFrac){ v, g };
        old += bits_of(v); new += bits_of(d);
        for (u32 j = 0, s = 8 * w; j < w; j++) { s -= 8; a[k + j * n] = b[at + j * n] = (u8)(d >> s); }
        k++;
    }
    int use = 1;
    if (e->rng) use = (int)(next_random(e) % 3) - 1;
    else if (e->o->level < 3) { if (new * 10 >= old * 9) use = -1; }
    else {
        size_t best = trial(e, e->fr[0].p, len, TRIAL(e)), c = trial(e, e->fr[1].p, len, TRIAL(e)), was = 0;
        if (best <= c) use = 0; else best = c;
        for (u32 r = 0; r < e->nused && was <= best; r++) if (pl[r].digits) {
            need_residuals(e, pl[r].cnt);
            was += pick(e, pl[r].v + (size_t)pl[r].cnt * ((u32)pl[r].lt + 1), pl[r].cnt, F_DEC, e->r3).cost;
        }
        if (was <= best) use = -1;
    }
    if (use >= 0) swap_buf(z, e->fr + use);
    return use >= 0;
}

/* A sequence number increases or decreases by a small step from line to line, in lines of all templates. If the
   block has one, S_SEQ gets the differences from the line before that has such a number. */
#define SEQ_NEAR 128                        /* the largest usual step */
#define SEQ_FIELDS 4                        /* the test looks at the first decimal fields of a template */
#define SEQ_TEST 4096                       /* lines for the first test */
typedef struct { u64 near, n, line, own; } SeqBits;

/* One pass over a maximum of max lines. bits: for each template, the bits with this method and with differences
   in the template, or NULL. to: gets the two forms, or NULL. Returns the lines, and near = usual steps. */
static SeqBits seq_pass(Enc *e, struct Place *pl, size_t max, SeqBits *bits, Buf *to, u64 *cell) {
    SeqBits all = { 0, 0, 0, 0 };
    u64 last = 0;
    u8 *a = NULL;
    if (max > e->ntid) max = e->ntid;
    if (to) { a = buf_room(to, max * 10 + 1); *a++ = FR_LINES; }
    for (u32 r = 0; r < e->nused; r++) pl[r].next = 0;
    for (size_t i = 0; i < max; i++) {
        if (e->tid[i] == RAW_LINE) continue;
        const u32 r = e->rank[e->tid[i]];
        struct Place *p = pl + r;
        const u32 k = p->next++;
        if (p->seq < 0) continue;
        const u64 *v = p->v + (size_t)p->cnt * (u32)p->seq + k, d = zigzag((i64)(*v - last));
        all.n++; all.near += d - 1 < 2 * SEQ_NEAR;
        if (bits) { bits[r].n++; bits[r].near += d - 1 < 2 * SEQ_NEAR; bits[r].line += bits_of(d); bits[r].own += bits_of(k ? zigzag((i64)(*v - v[-1])) : *v); }
        if (to) { a = put_vint(a, d); cell[p->at + k] = d; }
        last = *v;
    }
    if (to) to->n = (size_t)(a - to->p);
    return all;
}

static int put_sequence(Enc *e, struct Place *pl, const u32 *byf) {
    int *at = xrealloc(NULL, ((size_t)e->nused + 1) * SEQ_FIELDS * sizeof *at), found = 0;
    for (u32 r = 0; r < e->nused; r++) {                   /* the decimal fields of each template */
        const u32 id = byf[r];
        const Tset *s = e->out[id] ? &e->mts : &e->ts;
        const Tmpl *t = e->out[id] ? e->mts.t + e->out[id] - 1 : e->ts.t + id;
        const Op *o = t->nop ? s->ops + t->op : NULL;
        int *f = at + (size_t)r * SEQ_FIELDS; u32 n = 0;
        for (u32 k = 0, i = 0; k < t->nop && n < SEQ_FIELDS; k++) {
            if ((o[k].type == F_DEC || o[k].type == F_DECW) && (int)i != pl[r].lt) f[n++] = (int)i;
            i += op_values(o + k);
        }
        while (n < SEQ_FIELDS) f[n++] = -1;
    }
    SeqBits *bits = xrealloc(NULL, ((size_t)e->nused + 1) * sizeof *bits);
    for (u32 j = 0; j < SEQ_FIELDS && !found; j++) {
        for (u32 r = 0; r < e->nused; r++) pl[r].seq = at[(size_t)r * SEQ_FIELDS + j];
        if (e->rng) {
            if (next_random(e) & 1) continue;
            for (u32 r = 0; r < e->nused; r++) if (!(next_random(e) & 3)) pl[r].seq = -1;
        } else {
            SeqBits all = seq_pass(e, pl, SEQ_TEST, NULL, NULL, NULL);
            if (all.n < 64 || all.near * 4 < all.n) continue;
            for (int pass = 0; pass < 3; pass++) {         /* remove the templates where this is not a sequence number */
                memset(bits, 0, (size_t)e->nused * sizeof *bits);
                all = seq_pass(e, pl, e->ntid, bits, NULL, NULL);
                for (u32 r = 0; r < e->nused; r++) if (pass ? bits[r].line >= bits[r].own : bits[r].near * 4 < bits[r].n && bits[r].line * 10 >= bits[r].own * 9) pl[r].seq = -1;
            }
            memset(bits, 0, (size_t)e->nused * sizeof *bits);
            all = seq_pass(e, pl, e->ntid, bits, NULL, NULL);
            for (u32 r = 0; r < e->nused; r++) { all.line += bits[r].line; all.own += bits[r].own; }
            if (all.n < 64 || all.near * 4 < all.n * 3 || all.line * 10 > all.own * 9) continue;
        }
        size_t n = 0;
        for (u32 r = 0; r < e->nused; r++) if (pl[r].seq >= 0) { pl[r].at = n; n += pl[r].cnt; }
        if (!n) continue;
        Buf *b = e->fr;
        u64 *cell = xrealloc(NULL, n * 8);
        b[0].n = b[1].n = 0;
        seq_pass(e, pl, e->ntid, NULL, b, cell);
        u8 *q = buf_room(b + 1, n * 10 + 1);
        *q++ = FR_COLUMNS;
        for (size_t i = 0; i < n; i++) q = put_vint(q, cell[i]);
        b[1].n = (size_t)(q - b[1].p);
        free(cell);
        int use = 1;
        if (e->rng) use = (int)(next_random(e) & 1);
        else {                                             /* few logs come here, so level 1 has a trial also */
            size_t best = trial(e, b[0].p, b[0].n, TRIAL(e)), c = trial(e, b[1].p, b[1].n, TRIAL(e)), was = 0;
            if (best <= c) use = 0; else best = c;
            for (u32 r = 0; r < e->nused && was <= best; r++) if (pl[r].seq >= 0) {
                const u64 *v = pl[r].v + (size_t)pl[r].cnt * (u32)pl[r].seq, *lt = pl[r].lt >= 0 ? pl[r].v + (size_t)pl[r].cnt * (u32)pl[r].lt : NULL;
                const u32 m = pl[r].cnt;
                need_residuals(e, m);
                size_t own = e->o->level < 3 ? trial_column(e, v, m, F_DEC, E_SPLIT, 0) : pick(e, v, m, F_DEC, e->r3).cost, t;
                if (lt && m >= 8) {                        /* a time in seconds is better with the relation TIME */
                    for (u32 i = 0; i < m; i++) e->r1[i] = zigzag((i64)(v[i] - lt[i]));
                    if ((t = pick(e, e->r1, m, F_DEC, e->r3).cost) < own) own = t;
                }
                was += own;
            }
            if (was <= best) continue;
        }
        swap_buf(&e->st[S_SEQ], b + use);
        found = 1;
    }
    if (!found) for (u32 r = 0; r < e->nused; r++) pl[r].seq = -1;
    free(at); free(bits);
    return found;
}

/* A SIZE field uses the DEC field o[k]. Such a field cannot become a time. */
static int has_size(const Op *o, u32 k, u32 n) {
    while (++k < n && o[k].type != F_DEC) if (o[k].type == F_SIZE) return 1;
    return 0;
}

/* Makes the streams of the block from the parsed lines, but not the ID streams. */
static void columns(Enc *e, u8 *base) {
    i64 first = 0, now = 0; int have = 0;
    e->nref = 0;
    unify_ipv6(e);
    merge(e, base);
    const u32 nall = e->nused; u32 *all = NULL;
    if (e->mts.n) {                                        /* keep only the first template of each group */
        all = xrealloc(NULL, (size_t)nall * 4);
        memcpy(all, e->used, (size_t)nall * 4);
        e->nused = 0;
        for (u32 u = 0; u < nall; u++) if (e->mem[all[u]].lead == all[u]) e->used[e->nused++] = all[u];
    }
#define TSET(id) (e->out[id] ? &e->mts : &e->ts)
#define TMPL(id) (e->out[id] ? e->mts.t + e->out[id] - 1 : e->ts.t + (id))
    size_t ncell = e->nval;
    for (u32 r = 0; r < e->nused; r++) if (e->out[e->used[r]]) ncell += e->cnt[e->used[r]];
    need_index(e, (size_t)e->nused + 1);                   /* the most frequent template first */
    for (u32 r = 0; r < e->nused; r++) e->tmp[r] = (u64)(UINT32_MAX - e->cnt[e->used[r]]) << 32 | r;
    sort_u64(e, e->tmp, e->nused);
    u32 *byf = e->by_place;
    for (u32 r = 0; r < e->nused; r++) byf[r] = e->used[(u32)e->tmp[r]];
    if (e->colcap < ncell) { free(e->col); e->colcap = ncell + ncell / 4; e->col = xrealloc(NULL, e->colcap * 8); }
    struct Place *pl = xrealloc(NULL, ((size_t)e->nused + 1) * sizeof *pl);
    u64 *c = e->col; u32 nrow = 0, digits = 0; size_t nfrac = 0;
    if (e->rowcap < e->ntid) { free(e->row); e->rowcap = e->ntid + e->ntid / 4; e->row = xrealloc(NULL, e->rowcap * 4); }
    if (e->skeycap < ncell) { free(e->skey); e->skeycap = ncell + ncell / 4; e->skey = xrealloc(NULL, e->skeycap * 8); }
    e->nskey = 0; e->fdef.n = 0; e->nseen = 0;
    if (!++e->sgen) { memset(e->seen, 0, (size_t)e->seencap * sizeof *e->seen); e->sgen = 1; }
    for (u32 r = 0; r < e->nused; r++) {
        u32 id = byf[r]; const Tmpl *t = TMPL(id);
        e->rank[id] = r;
        pl[r] = (struct Place){ c, e->cnt[id], 0, t->lt, t->nval, nrow, line_digits(TSET(id), t), nfrac, -1 };
        if (pl[r].digits) { nfrac += e->cnt[id]; if (pl[r].digits > digits) digits = pl[r].digits; }
        nrow += e->cnt[id];
        if (t->nval) c += (size_t)e->cnt[id] * t->nval;
        e->cnt[id] = 0;
    }
    if (all) for (u32 u = 0; u < nall; u++) { e->rank[all[u]] = e->rank[e->mem[all[u]].lead]; e->cnt[all[u]] = 0; }
    free(all);
    const u64 *v = e->val;
    u8 *ti = buf_room(&e->st[S_TID], e->ntid * 5), *tm = buf_room(&e->st[S_TIME], e->ntid * 10 + 1);
    *tm++ = T_ALL;
    for (size_t i = 0; i < e->ntid; i++) {
        if (e->tid[i] == RAW_LINE) { *ti++ = 0; continue; }
        u32 r = e->rank[e->tid[i]];
        struct Place *p = pl + r;
        ti = put_vint(ti, r + 1);
        const struct Member *mb = e->mem + e->tid[i];
        if (p->lt >= 0) {
            i64 s = (i64)v[(u32)p->lt - ((u32)p->lt > mb->ins)];
            if (!have) { have = 1; first = now = s; }
            tm = put_vint(tm, zigzag(s - now)); now = s;
        }
        e->row[p->row0 + p->next] = (u32)i;
        u64 *d = p->nval ? p->v + p->next : NULL;
        p->next++;
        if (likely(mb->ins == NO_WORD)) for (u32 k = 0; k < p->nval; k++) d[(size_t)k * p->cnt] = *v++;
        else for (u32 k = 0; k < p->nval; k++) d[(size_t)k * p->cnt] = k == mb->ins ? mb->word : *v++;
    }
    u64 lo = UINT64_MAX, hi = 0; int epoch = 0;
    for (int few = 0; few < 2; few++) for (u32 r = 0; r < e->nused; r++) {
        struct Place *p = pl + r;
        if (p->lt >= 0) continue;
        const Tmpl *t = TMPL(byf[r]); const Op *o = t->nop ? TSET(byf[r])->ops + t->op : NULL;
        for (u32 k = 0, i = 0; k < t->nop && p->lt < 0; k++) {
            if (o[k].type == F_DEC && !has_size(o, k, t->nop) && is_epoch(e, p->v + (size_t)i * p->cnt, p->cnt, few, &lo, &hi)) { p->lt = (int)i; epoch = 1; }
            i += op_values(o + k);                         /* there is no TIME field, so each field has one value */
        }
    }
    if (epoch) {                                           /* there are more line times: write them again */
        tm = e->st[S_TIME].p + 1; have = 0;
        for (u32 r = 0; r < e->nused; r++) pl[r].next = 0;
        for (size_t i = 0; i < e->ntid; i++) {
            if (e->tid[i] == RAW_LINE) continue;
            struct Place *p = pl + e->rank[e->tid[i]];
            if (p->lt < 0) continue;
            i64 s = (i64)p->v[(size_t)p->cnt * (u32)p->lt + p->next++];
            if (!have) { have = 1; first = now = s; }
            tm = put_vint(tm, zigzag(s - now)); now = s;
        }
    }
    e->st[S_TID].n = (size_t)(ti - e->st[S_TID].p); e->st[S_TIME].n = have ? (size_t)(tm - e->st[S_TIME].p) : 0;
    if (have && (e->rng || (e->o->level >= 3 && e->st[S_TIME].n >= 128))) {   /* the two other forms of the line times */
        Buf *z = &e->st[S_TIME], *b[2] = { &e->t1, &e->t2 };
        const u8 *a = z->p + 1, *end = z->p + z->n;
        u32 n = 0, use = 2;
        for (u32 r = 0; r < e->nused; r++) if (pl[r].lt >= 0) n += pl[r].cnt;
        size_t nb = ((size_t)n + 7) / 8;
        b[0]->n = b[1]->n = 0;
        u8 *o = buf_room(b[0], nb + z->n + 1), *q = o + 1 + nb;
        *o = T_BITS; memset(o + 1, 0, nb);
        for (u32 i = 0; i < n; i++) {
            if (!*a) { a++; continue; }
            o[1 + (i >> 3)] |= (u8)(1 << (i & 7));
            while (a < end && *a > 127) *q++ = *a++;
            *q++ = *a++;
        }
        b[0]->n = (size_t)(q - o);
        q = buf_room(b[1], (size_t)n * 10 + 1); o = q;
        *q++ = T_COLUMNS;
        for (u32 r = 0; r < e->nused; r++) if (pl[r].lt >= 0) {
            const u64 *w = pl[r].v + (size_t)pl[r].cnt * (u32)pl[r].lt; u64 l = (u64)first;
            for (u32 i = 0; i < pl[r].cnt; i++) { q = put_vint(q, zigzag((i64)(w[i] - l))); l = w[i]; }
        }
        b[1]->n = (size_t)(q - o);
        size_t best = trial(e, z->p, z->n, TRIAL(e)), size;
        for (u32 i = 0; i < 2; i++) if ((size = trial(e, b[i]->p, b[i]->n, TRIAL(e))) < best) { best = size; use = i; }
        if (e->rng) use = (u32)(next_random(e) % 3);
        if (use < 2) { z->n = 0; buf_put(z, b[use]->p, b[use]->n); }
    }
    const int frac = nfrac && (nfrac >= FRAC_MIN || e->rng) && put_fractions(e, pl, nfrac, digits);
    if (e->ntid >= 64 || e->rng) put_sequence(e, pl, byf);

    for (u32 r = 0; r < e->nused; r++) {
        const Tmpl *t = TMPL(byf[r]); const Tset *ts = TSET(byf[r]);
        const u32 m = pl[r].cnt, c0 = (u32)e->st[S_ENC].n, *row = e->row + pl[r].row0; u64 *w = pl[r].v;
        const u64 *lt = pl[r].lt >= 0 ? w + (size_t)m * (u32)pl[r].lt : NULL;
        static const Op seconds = { .type = F_TIME, .a = T_EPOCH };
        u32 count = 0, fixed = 0; const u64 *num = NULL;   /* the last DEC column, if it became text */
        u64 room = TMPL_MAXFIX - t->maxfix;                /* for strings that become text */
        e->body.n = e->lit.n = 0;
        for (u32 k = 0; k < t->nop; k++) {
            const Op *o = ts->ops + t->op + k;
            if (o->type == F_LIT) { buf_put(&e->lit, ts->def.p + o->off, o->len); continue; }
            if (o->type == F_SIZE) {
                if (num) e->lit.n = (size_t)(size_render(buf_room(&e->lit, SIZE_LEN), *num, o->a) - e->lit.p);
                else add_field(e, o, &count);
                continue;
            }
            if (o->type == F_DEC) num = NULL;
            if (w == lt && o->type == F_DEC) o = &seconds;
            if (pl[r].seq >= 0 && w == pl[r].v + (size_t)m * (u32)pl[r].seq) {   /* it is in S_SEQ */
                add_field(e, o, &count);
                int_done(e, w, m, row, R_SEQ);
                w += m;
                continue;
            }
            if (addr_width(o->type) == 16) for (u32 i = 0; i < m; i++) w[i] = e->v6id[w[i]];
            if (m >= FIX_MIN && (o->type < F_TIME || o->type == F_UUID) && !(e->rng && next_random(e) & 1)) {   /* one value only: it becomes text */
                u32 i = 1; u8 *q = NULL;
                if (o->type == F_STR) while (i < m && (u32)w[i] == (u32)w[0] && !memcmp(base + (w[i] >> 32), base + (w[0] >> 32), (u32)w[0])) i++;
                else while (i < m && w[i] == w[0]) i++;
                if (i == m && (o->type != F_STR || (u32)w[0] <= room)) q = fixed_text(e, o, w[0], base, &e->lit);
                if (q && o->type == F_STR) room -= (u32)w[0];
                if (q && o->type == F_DEC) num = w;
                if (q) { e->lit.n = (size_t)(q - e->lit.p); fixed++; w += m; continue; }
            }
            add_field(e, o, &count);
            if (o->type >= F_TIME && o->type != F_UUID && w != lt) {            /* relative to the line time */
                for (u32 i = 0; i < m; i++) {
                    i64 b = lt ? (i64)lt[i] : first, day = b / 86400 - (b % 86400 < 0);
                    b = o->type == F_TIME ? b : o->type == F_DATE ? day : b - day * 86400;
                    w[i] = zigzag((i64)w[i] - b);
                }
            }
            if (o->type == F_STR) str_column(e, w, m, row, base);
            else if (w != lt) int_column(e, w, m, o->type, lt, row, c0);
            w += m;
            if (o->type == F_TIME && o->b && frac && w - m == lt) {   /* it is in S_FRAC */
                int_done(e, w, m, row, R_FRAC);
                w += m;
            } else if (o->type == F_TIME && o->b) { int_column(e, w, m, F_DEC, lt, row, c0); w += m; }
        }
        flush_text(e, &count);
        Final *f = e->fin + byf[r];
        *f = (Final){ (u32)e->fdef.n, t->deflen, t->hash, (u32)tmpl_cost(t) };
        if (fixed || pl[r].lt != t->lt) {
            buf_vint(&e->fdef, count); buf_put(&e->fdef, e->body.p, e->body.n);
            f->len = (u32)e->fdef.n - f->off;
            f->hash = (u32)hash_bytes(e->fdef.p + f->off, f->len);
            f->cost = f->len + 48 + 24 * count;
        } else buf_put(&e->fdef, ts->def.p + t->def, t->deflen);
    }
    free(pl);
    e->first = first; e->have = have;
#undef TSET
#undef TMPL
}

/* ---- output ---- */
static int put_out(File *g, const void *p, size_t n) {
    g->stat->out += n;
    return n && fwrite(p, 1, n, g->out) != n ? -1 : 0;
}
static size_t squeeze(Enc *e, Buf *z, const u8 *p, size_t n, int level) {
    size_t cap = ZSTD_compressBound(n);
    z->n = 0;
    size_t r = ZSTD_compressCCtx(e->cctx, buf_room(z, cap), cap, p, n, level);
    return ZSTD_isError(r) ? n : r;
}

/* Writes one block from the streams in st. */
static int put_block(Enc *e, u8 type, const Buf st[NSTREAM], const u8 *raw, u32 nraw, u32 lines, u32 no_nl, u32 ft, u32 fs, i64 time) {
    File *g = e->g;
    u32 ns = 0;
    Buf *y = &e->pay;
    y->n = 0;
    for (int i = 0; i < NSTREAM; i++) ns += st[i].n != 0;
    buf_room(y, (size_t)ns * DIR_ENT); y->n = (size_t)ns * DIR_ENT;
    for (u32 i = 0, k = 0; i < NSTREAM; i++) {
        size_t n = st[i].n, z = e->z[i].n;
        if (!n) continue;
        u8 *d = y->p + DIR_ENT * k++;
        memset(d, 0, DIR_ENT);
        d[0] = (u8)i; d[1] = z < n;
        st32(d + 4, (u32)n); st32(d + 8, (u32)(z < n ? z : n));
        buf_put(y, z < n ? e->z[i].p : st[i].p, z < n ? z : n);
        if (type != B_DICT) { g->stat->sraw[i] += n; g->stat->sz[i] += z < n ? z : n; }
    }
    u8 h[BLOCK_HDR] = "LGMB";
    h[4] = type; h[5] = (u8)no_nl;
    st16(h + 6, (u16)ns); st32(h + 8, g->nblock++); st32(h + 12, nraw); st32(h + 16, (u32)y->n); st32(h + 20, lines);
    st32(h + 24, ft); st32(h + 28, fs); st64(h + 32, (u64)time);
    st64(h + 40, type == B_DICT ? checksum(raw, 0) : e->sum); st64(h + 48, checksum(y->p, y->n)); st64(h + 56, checksum(h, 56));
    return put_out(g, h, BLOCK_HDR) || put_out(g, y->p, y->n) ? -1 : 0;
}

/* Compresses the streams in the mask into e->z. A stream that does not become smaller gets z.n = n. */
/* The zstd level of a stream. Level 19 gives almost nothing more for some streams, but it uses much time. */
static int stream_level(const Enc *e, int i) {
    if (e->zlevel == 19) switch (i) {
        case S_SBYTES: case S_TID: case S_IBYTES: return 16;
        case S_TDEF: case S_TIME: case S_LINK: case S_SEQ: return 17;
        case S_INT: case S_RANK: case S_FRAC: return 18;
        default: return 19;
    }
    return FINE_STREAMS >> i & 1 ? FINE(e) : e->zlevel;
}
static void squeeze_all(Enc *e, u32 mask) {
    for (int i = 0; i < NSTREAM; i++) if (mask >> i & 1) {
        size_t n = e->st[i].n, z = n < 24 ? n : squeeze(e, &e->z[i], e->st[i].p, n, stream_level(e, i));
        e->z[i].n = z < n ? z : n;
    }
}
/* The size of the streams in the mask. *raw is the size before compression. */
static size_t streams_size(const Enc *e, u32 mask, u64 *raw) {
    size_t sum = 0;
    *raw = 0;
    for (int i = 0; i < NSTREAM; i++) if (mask >> i & 1 && e->st[i].n) { sum += e->z[i].n + DIR_ENT; *raw += e->st[i].n; }
    return sum;
}

static int put_header(File *g) {
    u8 h[FILE_HDR] = { 0x89, 'L', 'G', 'M', '\r', '\n', 0x1a, '\n', LGM_VERSION };
    st32(h + 12, g->o->block);
    st32(h + 32, g->o->max_tmpl); st32(h + 36, g->o->max_dict);
    st64(h + 40, checksum(h, 40));
    return put_out(g, h, FILE_HDR);
}

/* For debugging (EncOpt.verify). */
static int is_lossless(Enc *e, i64 first) {
    File *g = e->g;
    Cur c[NSTREAM];
    if (g->backcap < (size_t)e->n + DEC_SLACK) { g->backcap = (size_t)e->n + DEC_SLACK; free(g->back); g->back = xrealloc(NULL, g->backcap); }
    for (int i = 0; i < NSTREAM; i++) c[i] = (Cur){ e->st[i].p, e->st[i].n ? e->st[i].p + e->st[i].n : e->st[i].p };
    if (dict_add(&g->check, c)) return 0;
    g->dec.k = g->check;
    return !dec_log(&g->dec, c, (u32)e->ntid, e->n, (int)e->no_nl, first, g->back, e->p);
}

/* The size of the full text with zstd alone, to compare it with size. */
static size_t plain_size(Enc *e, size_t size) {
    /* A high level uses much time on the full text. First use level 3: if its result is more than two times too large,
       a higher level cannot win. */
    if (e->zplain == SIZE_MAX && e->zlevel > 3 && size != SIZE_MAX) { e->zplain = squeeze(e, &e->zp, e->p, e->n, 3); e->zquick = 1; }
    if (e->zplain == SIZE_MAX || (e->zquick && e->zplain / 2 < size)) { e->zplain = squeeze(e, &e->zp, e->p, e->n, e->zlevel); e->zquick = 0; }
    return e->zplain;
}

static void unban(Enc *e) {
    for (size_t i = 0; i < e->ban.n; i += 4) { u32 id; memcpy(&id, e->ban.p + i, 4); e->cnt[id] = 0; }
    e->ban.n = 0;
}
/* Parses the block. A quoted text can have fields, or it can be one string. Strings are better if the quoted texts
   make many templates, as the addresses and program names of a web log do. The start of the block selects the
   method: it reads this part again only if it selects strings. */
#define QUOTE_SAMPLE (1u << 20)
#define QUOTE_PART 12                       /* web logs: a part of 1/6 or more. Other logs: 1/30 or less */
static void parse_block(Enc *e, const u8 *p, const u8 *end) {
    Lex *x = &e->lx;
    const u8 *from = p;
    if (e->rng && !e->chosen) { e->chosen = 1; x->quote = next_random(e) & 1; }
    parse_start(e, p);
    if (!e->chosen) {
        u64 n = 0;
        from = end;
        if ((size_t)(end - p) > QUOTE_SAMPLE) { from = p + QUOTE_SAMPLE; while (from < end && from[-1] != '\n') from++; }
        x->quote = 0; e->chosen = 1;
        parse(e, p, from);
        for (u32 u = 0; u < e->nused; u++) n += e->ts.t[e->used[u]].quotes;
        if (n * QUOTE_PART > (u64)(from - p)) {
            for (u32 u = 0; u < e->nused; u++) e->cnt[e->used[u]] = 0;
            unban(e);
            x->quote = 1; from = p;
            parse_start(e, p);
        }
    }
    parse(e, from, end);
}

/* The part without the file dictionary: all streams but the ID streams. */
static void encode(Enc *e) {
    u8 *p = e->p, keep = p[e->n];
    if (e->no_nl) p[e->n] = '\n';
    parse_block(e, p, p + e->n + e->no_nl);
    for (int i = 0; i < NSTREAM; i++) if (i != S_RLEN && i != S_RBYTES) e->st[i].n = 0;
    columns(e, p);
    p[e->n] = keep;
    squeeze_all(e, ~ID_STREAMS);
}

/* Finds the file IDs and makes the ID streams. If the dictionary has no space, the block changes:
   its new templates become raw lines, and its strings become INLINE. */
static void resolve(Enc *e) {
    File *g = e->g;
    for (;;) {
        u64 cost = dict_cost(&g->ts, g->ns, g->sb.n);
        u32 nt = g->ts.n, ban = 0;
        for (u32 r = 0; r < e->nused; r++) {
            u32 id = e->used[r]; const Final *t = e->fin + id;
            e->gid[id] = file_template(g, e->fdef.p + t->off, t->len, t->hash);
            if (e->gid[id] != RAW_LINE) continue;
            if (nt >= e->o->max_tmpl || cost + t->cost > e->o->max_dict) { ban = 1; continue; }
            nt++; cost += t->cost;
            e->gid[id] = NEW_ID;
        }
        if (!ban) {
            if (!e->nref) break;
            for (u32 i = 0; i < e->nref; i++) {
                const Ref *f = e->ref + i;
                if (f->len && file_string(g, e->p + f->at, f->len, f->hash) == RAW_LINE) cost += f->len + 4;
            }
            if (cost <= e->o->max_dict) break;
            e->inline_all = 1;
        } else if (!e->nomerge && e->mts.n) e->nomerge = 1;
        else {                                             /* permit only the templates that fit, so one repeat is sufficient */
            for (u32 r = 0; r < e->nused; r++) if (e->gid[e->used[r]] != RAW_LINE) e->cnt[e->used[r]] = 1;
            for (u32 id = 0; id < e->ts.n; id++) {
                if (e->cnt[id] == 1) e->cnt[id] = 0;
                else if (!e->cnt[id]) { e->cnt[id] = BANNED; buf_put(&e->ban, &id, 4); }
            }
            e->closed = 1;
        }
        encode(e);
    }
    buf_vint(&e->st[S_TTAB], e->nused);
    for (u32 r = 0; r < e->nused; r++) {
        u32 id = e->used[r]; const Final *t = e->fin + id;
        const u8 *def = e->fdef.p + t->off;
        if (e->gid[id] != NEW_ID) continue;
        u32 k = e->gid[id] = g->ts.n;
        if (!tset_add(&g->ts, def, t->len)) die_oom();     /* not possible: it is the definition of a parsed line */
        g->ts.t[k].hash = t->hash;
        hash_put(&g->th, t->hash, k);
        buf_put(&e->st[S_TDEF], def, t->len);
    }
    for (u32 r = 0; r < e->nused; r++) buf_vint(&e->st[S_TTAB], e->gid[e->by_place[r]]);
    for (u32 i = 0; i < e->nref; i++) {
        const Ref *f = e->ref + i;
        const u8 *s = e->p + f->at;
        if (!f->len) { buf_vint(&e->st[S_SREF], f->at); continue; }
        u32 id = file_string(g, s, f->len, f->hash);
        if (id == RAW_LINE) {
            id = add_string(g, s, f->len, f->hash);
            buf_vint(&e->st[S_SLEN], f->len); buf_put(&e->st[S_SBYTES], s, f->len);
        }
        buf_vint(&e->st[S_SREF], id);
    }
    squeeze_all(e, ID_STREAMS);
}

/* The part without a lock. */
static void work(Enc *e) {
    e->no_nl = 0; e->first = 0; e->have = 0; e->zplain = SIZE_MAX; e->zquick = 0; e->inline_all = e->closed = e->nomerge = e->chosen = 0;
    e->rng = e->o->test_seed ? (e->o->test_seed + e->seq * 0x9e3779b97f4a7c15ull) | 1 : 0;
    e->sum = checksum(e->p, e->n);
    if (e->structured) {
        u64 raw;
        /* The table of this thread can contain old templates. Start again before it becomes too large. */
        if (e->ts.n && (e->ts.n > e->o->max_tmpl || dict_cost(&e->ts, 0, 0) > e->o->max_dict)) {
            tset_cut(&e->ts, 0); e->keys.n = 0; e->holes.n = 0; e->nhole = 0; hash_clear(&e->th);
        }
        e->no_nl = e->p[e->n - 1] != '\n';
        encode(e);
        const size_t size = streams_size(e, ~ID_STREAMS, &raw);
        if (e->n < PLAIN_TEST || size > e->n / 6) plain_size(e, size);
    } else plain_size(e, SIZE_MAX);
}

/* The turn of this block: the file dictionary and the output. */
static int commit(Enc *e) {
    File *g = e->g;
    u32 nt = g->ts.n, ns = g->ns, lines = 0;
    int log = 0;
    u64 raw = 0;
    i64 first = 0;
    /* zstd alone is smaller only for small blocks and for text without a structure. */
    const int keep = e->rng && e->rng >> 20 & 7;           /* tests: small LOG blocks also */
    if (e->structured && (keep || e->zplain == SIZE_MAX || streams_size(e, ~ID_STREAMS, &raw) <= e->zplain + DIR_ENT)) {
        resolve(e);
        lines = (u32)e->ntid;
        size_t size = streams_size(e, ~0u, &raw);
        log = raw <= 4 * (u64)e->n + (1u << 20);
        if (!keep && (!log || e->n < PLAIN_TEST || size > e->n / 6)) log = log && size <= plain_size(e, size) + DIR_ENT;
    }
    if (!g->nblock && put_header(g)) return -1;
    if (log && e->have) first = e->first;
    if (log && e->o->verify && !is_lossless(e, first)) return NOT_LOSSLESS;
    unban(e);
    g->stat->blocks++; g->stat->in += e->n;
    if (log) {
        g->stat->lines += lines; g->stat->raw_lines += e->raw_lines; g->stat->guided += e->guided;
        g->dict_t = nt; g->dict_s = ns;
        return put_block(e, B_LOG, e->st, e->p, e->n, lines, e->no_nl, nt, ns, first);
    }
    rollback(g, nt, ns);
    g->stat->plain_blocks++;
    size_t z = plain_size(e, SIZE_MAX);
    Buf st[NSTREAM]; memset(st, 0, sizeof st);
    st[S_RBYTES] = (Buf){ e->p, e->n, e->n };
    Buf sw = e->z[S_RBYTES]; e->z[S_RBYTES] = e->zp;
    e->z[S_RBYTES].n = z;
    int r = put_block(e, B_PLAIN, st, e->p, e->n, 0, 0, nt, ns, 0);
    e->zp = e->z[S_RBYTES]; e->z[S_RBYTES] = sw;
    return r;
}

/* ---- threads ---- */
static void *thread(void *g);

/* Reads one block: full lines, if it can. Returns 0 at the end of the input. */
static int read_block(Enc *e) {
    File *g = e->g;
    size_t max = g->o->block, have, n;
    pthread_mutex_lock(&g->rd);
    have = g->ncarry; g->ncarry = 0;
    if (have) memcpy(e->p, g->carry, have);
    while (!g->eof && have < max) {
        size_t r = source_read(e->p + have, max - have, g->in);
        have += r;
        if (!r) { g->eof = 1; g->read_error = ferror(g->in); }
    }
    if (g->read_error) have = 0;
    if (have) {
        n = have;
        if (!g->eof) while (n && e->p[n - 1] != '\n') n--;
        e->structured = n != 0;
        e->n = (u32)(n ? n : have);
        g->ncarry = have - e->n;
        if (g->ncarry) memcpy(g->carry, e->p + e->n, g->ncarry);
        memset(e->p + e->n, 0, PAD);                       /* the tests after a line need defined bytes */
        e->seq = g->seq++;
        /* Each thread starts the next one, so that a small file does not start threads. */
        if (!g->eof && g->nthread < (u32)g->o->threads - 1 && !pthread_create(g->thread + g->nthread, NULL, thread, g)) g->nthread++;
    }
    pthread_mutex_unlock(&g->rd);
    return have != 0;
}

static void enc_init(Enc *e, File *g) {
    static const u8 zl[10] = { 3, 1, 2, 3, 5, 7, 9, 12, 16, 19 };
    memset(e, 0, sizeof *e);
    e->g = g; e->o = g->o;
    e->zlevel = zl[g->o->level < 1 || g->o->level > 9 ? 3 : g->o->level];
    e->cctx = ZSTD_createCCtx();
    if (!e->cctx) die_oom();
    lex_init(&e->lx, g->o->fast, g->o->block);
    buf_grow(&e->keys, 4096);                              /* never NULL, also for empty lines */
    e->col = xrealloc(NULL, 8);
    e->buf = xrealloc(NULL, (size_t)g->o->block + 1 + 2 * PAD + WORD_ROOM); e->p = e->buf + PAD;
    e->buf[PAD - 1] = '\n';
}
static void enc_free(Enc *e) {
    free(e->buf); lex_free(&e->lx); tset_free(&e->ts); free(e->th.s);
    buf_free(&e->keys); buf_free(&e->zp); buf_free(&e->def); buf_free(&e->pay); buf_free(&e->ban);
    for (int i = 0; i < NSTREAM; i++) { buf_free(&e->st[i]); buf_free(&e->z[i]); }
    buf_free(&e->fr[0]); buf_free(&e->fr[1]);
    free(e->succ); free(e->cnt); free(e->gid); free(e->rank); free(e->used); free(e->by_place); free(e->ref); free(e->tid);
    free(e->fin); tset_free(&e->mts); free(e->mem); free(e->out); buf_free(&e->fdef); buf_free(&e->body); buf_free(&e->lit); buf_free(&e->t1); buf_free(&e->t2); buf_free(&e->t3); buf_free(&e->tz);
    for (int i = 0; i < 2; i++) { struct Data *d = i ? &e->pk : &e->col_best; buf_free(&d->val); buf_free(&d->rank); buf_free(&d->same); }
    free(e->cols); free(e->row); free(e->seen); free(e->vote); free(e->skey); free(e->far); free(e->r1); free(e->r2); free(e->r3); free(e->r4); free(e->code); free(e->code2); free(e->sort); free(e->v6id); buf_free(&e->holes); free(e->hole_at);
    free(e->val); free(e->col); free(e->item); free(e->probe); free(e->idx); free(e->tmp);
    ZSTD_freeCCtx(e->cctx);
}

static void run(Enc *e) {
    File *g = e->g;
    int bad = 0;
    while (!bad && read_block(e)) {
        work(e);
        pthread_mutex_lock(&g->mu);
        while (g->turn != e->seq) pthread_cond_wait(&g->cv, &g->mu);
        bad = g->bad;
        pthread_mutex_unlock(&g->mu);
        if (!bad) bad = commit(e);                         /* no lock: only this block has the turn */
        pthread_mutex_lock(&g->mu);
        g->bad = bad; g->turn++;
        pthread_cond_broadcast(&g->cv);
        pthread_mutex_unlock(&g->mu);
    }
}
static void *thread(void *g) {
    Enc e;
    enc_init(&e, g); run(&e); enc_free(&e);
    return NULL;
}

/* The copy of the dictionary for damage recovery. The entries of the last LOG block are not in it:
   if that block is good, it contains them, and no other block needs them. */
static int put_dict(Enc *e) {
    File *g = e->g;
    const u32 part = 16u << 20;
    u32 t = 0, s = 0;
    while (t < g->dict_t || s < g->dict_s) {
        u32 t0 = t, s0 = s; size_t n = 0;
        for (int i = 0; i < NSTREAM; i++) e->st[i].n = 0;
        for (; t < g->dict_t && n < part; t++) { buf_put(&e->st[S_TDEF], g->ts.def.p + g->ts.t[t].def, g->ts.t[t].deflen); n += g->ts.t[t].deflen; }
        for (; s < g->dict_s && n < part; s++) {
            u32 l = g->soff[s + 1] - g->soff[s];
            buf_vint(&e->st[S_SLEN], l); buf_put(&e->st[S_SBYTES], g->sb.p + g->soff[s], l); n += l + 5;
        }
        squeeze_all(e, ~0u);
        u64 before = g->stat->out;
        if (put_block(e, B_DICT, e->st, (const u8 *)"", 0, 0, 0, t0, s0, 0)) return -1;
        g->stat->dict_copy += g->stat->out - before;
    }
    return 0;
}

static int put_end(Enc *e) {
    File *g = e->g;
    u64 at = g->dict_t || g->dict_s ? g->stat->out : 0;
    if (!g->nblock && put_header(g)) return -1;
    if (put_dict(e)) return -1;
    u8 p[END_PAYLOAD], h[BLOCK_HDR] = "LGMB";
    st64(p, g->stat->in); st64(p + 8, g->stat->lines); st64(p + 16, g->stat->blocks); st64(p + 24, at);
    h[4] = B_END; st32(h + 8, g->nblock); st32(h + 16, END_PAYLOAD);
    st64(h + 40, checksum("", 0)); st64(h + 48, checksum(p, END_PAYLOAD)); st64(h + 56, checksum(h, 56));
    return put_out(g, h, BLOCK_HDR) || put_out(g, p, END_PAYLOAD) || fflush(g->out) ? -1 : 0;
}

int lgm_compress(FILE *in, FILE *out, const EncOpt *o, Stats *st, char err[256]) {
    File *g = calloc(1, sizeof *g);
    Enc e;
    if (!g) die_oom();
    hash_init();
    memset(st, 0, sizeof *st);
    err[0] = 0;
    g->o = o; g->in = in; g->out = out; g->stat = st;
    g->carry = xrealloc(NULL, o->block);
    pthread_mutex_init(&g->rd, NULL); pthread_mutex_init(&g->mu, NULL); pthread_cond_init(&g->cv, NULL);
    if (o->verify) { dict_init(&g->check, o->max_tmpl, o->max_dict); dec_init(&g->dec); }
    enc_init(&e, g);
    run(&e);
    /* A thread can start one more thread while this loop runs, but only before its own end. */
    for (u32 i = 0;; i++) {
        pthread_mutex_lock(&g->rd);
        int more = i < g->nthread;
        pthread_mutex_unlock(&g->rd);
        if (!more) break;
        pthread_join(g->thread[i], NULL);
    }
    if (!g->bad && !g->read_error) g->bad = put_end(&e);
    if (g->read_error) snprintf(err, 256, "cannot read the source");
    if (g->bad) snprintf(err, 256, g->bad == NOT_LOSSLESS ? "the lossless check failed" : "cannot write the output");
    int bad = g->bad || g->read_error;
    st->templates = g->ts.n; st->strings = g->ns;
    enc_free(&e);
    pthread_mutex_destroy(&g->rd); pthread_mutex_destroy(&g->mu); pthread_cond_destroy(&g->cv);
    if (o->verify) { dict_free(&g->check); dec_free(&g->dec); }
    free(g->carry); free(g->back); free(g->th.s); free(g->sh.s); free(g->soff); buf_free(&g->sb); tset_free(&g->ts);
    free(g);
    return bad ? -1 : 0;
}
