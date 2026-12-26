/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The template table, for the encoder and the decoder. */
#include "lgm.h"
#include <stdlib.h>

static int get_vint(const u8 **pp, const u8 *e, u64 *v) {
    const u8 *p = *pp; u64 r = 0;
    for (unsigned k = 0; k < 70 && p < e; k += 7) {
        u8 c = *p++;
        if (k == 63 && c > 1) return 0;
        r |= (u64)(c & 127) << k;
        if (c < 128) { if (!c && k) return 0; *v = r; *pp = p; return 1; }
    }
    return 0;
}

static Op *new_op(Tset *s) {
    if (s->nop == s->opcap) { s->opcap = s->opcap * 2 + 256; s->ops = xrealloc(s->ops, s->opcap * sizeof *s->ops); }
    Op *o = s->ops + s->nop++;
    memset(o, 0, sizeof *o);
    return o;
}

/* Length limits of the text of each type, and the parameter bytes in the definition. */
static const u8 minl[F_MAX] = { 0, 1, 0, 0, 0, 7, 2, 17, 1, 0, 10, 8, 3, 36 };
static const u8 maxl[F_MAX] = { 0, 20, 0, 0, 0, 15, 39, 17, 0, 0, 10, 8, SIZE_LEN, 36 };

size_t tset_add(Tset *s, const u8 *p, size_t len) {
    const u8 *q = p, *e = p + len;
    size_t op0 = s->nop;
    u64 cnt, x, minlen = 0, maxfix = 0;
    u32 nval = 0, nfield = 0, key = 0;
    int lt = -1, dec = 0;
    if (len > UINT32_MAX || s->def.n + len > UINT32_MAX || !get_vint(&q, e, &cnt) || cnt > 2 * TMPL_FIELDS + 1) return 0;
    u32 base = (u32)s->def.n;
    for (; cnt; cnt--) {
        if (!get_vint(&q, e, &x)) goto bad;
        Op *o = new_op(s);
        o->key = key;
        if (!(x & 1)) {
            x >>= 1;
            if (!x || x > (u64)(e - q) || (s->nop - 1 > op0 && o[-1].type == F_LIT)) goto bad;
            o->type = F_LIT; o->len = (u32)x; o->off = base + (u32)(q - p);
            for (u64 i = 0; i < x; i++) { if (q[i] == '\n') goto bad; key += 1 + !q[i]; }
            q += x; minlen += x; maxfix += x;
            continue;
        }
        x >>= 1;
        if (!x || x >= F_MAX || ++nfield > TMPL_FIELDS) goto bad;
        o->type = (u8)x;
        unsigned mn = minl[x], mx = maxl[x];
        key += 2; nval += x != F_SIZE;
        switch (x) {
        case F_DEC: dec = 1; break;
        case F_SIZE:
            if (!dec || q == e || !SIZE_OK(*q)) goto bad;
            o->a = *q++; key++;
            break;
        case F_DECW: case F_HEXL: case F_HEXU:
            if (q == e || *q > (x == F_DECW ? 19 : 16) || (x == F_DECW && !*q)) goto bad;
            o->a = *q++; key++;
            mn = o->a ? o->a : 1; mx = o->a ? o->a : 16;
            if (x != F_DECW && s->nop - 1 > op0 && o[-1].type == F_LIT && o[-1].len >= 2) {
                const u8 *l = p + (o[-1].off - base) + o[-1].len;
                /* "0x" as a full word before the field */
                o->is_0x = l[-1] == 'x' && l[-2] == '0' && (o[-1].len == 2 || !(cclass[l[-3]] & C_WORD));
            }
            break;
        case F_UUID:
            if (q == e || *q > 1) goto bad;
            o->a = *q++; key++;
            break;
        case F_MAC:
            if (e - q < 2 || (*q != ':' && *q != '-') || q[1] > 1) goto bad;
            o->a = *q++; o->b = *q++; key += 2;
            break;
        case F_TIME: {
            static const u8 tl[T_SHORT + 1] = { 0, 15, 19, 19, 24, 20, 14, 10, 19, 0 }, zl[5] = { 0, 1, 6, 5, 6 };
            if (e - q < 3) goto bad;
            o->a = *q++; o->b = *q++;
            if (!o->a || o->a > T_SHORT || o->b > 9) goto bad;
            if (o->b) { o->c = *q++; if (o->c != '.' && o->c != ',' && (o->c != ':' || o->a != T_SHORT)) goto bad; }
            if (q == e) goto bad;
            o->d = *q++;
            if (o->d > 4 || ((o->a == 4 || o->a == T_EPOCH) && (o->b || o->d))) goto bad;
            if (o->a >= 8 && (o->d || (o->a == T_SHORT) != (o->c == ':') || (o->a == T_SHORT && o->b != 3))) goto bad;
            if (o->d > 1) {
                u64 z;
                if (!get_vint(&q, e, &z)) goto bad;
                i64 m = unzigzag(z);
                if (m < -1439 || m > 1439) goto bad;
                o->len = (u32)(int)m;
            }
            key += 6;
            if (lt < 0) lt = (int)nval - 1;
            mn = mx = tl[o->a] + (o->b ? o->b + 1u : 0) + zl[o->d];
            if (o->a == T_SHORT) { mn = 14; mx = 21; }
            nval += o->b != 0;
            break;
        }
        default: break;
        }
        minlen += mn; maxfix += mx;
    }
    if (minlen > BLOCK_LIMIT || (size_t)(q - p) > 2 * (size_t)TMPL_BYTES || maxfix > TMPL_BYTES + TMPL_FIELDS * 48u) goto bad;
    if (s->n == s->cap) { s->cap = s->cap * 2 + 64; s->t = xrealloc(s->t, s->cap * sizeof *s->t); }
    s->t[s->n++] = (Tmpl){ .op = (u32)op0, .nop = (u32)(s->nop - op0), .nval = nval, .minlen = (u32)minlen, .maxfix = (u32)maxfix,
                           .lt = lt, .def = base, .deflen = (u32)(q - p), .keylen = key };
    buf_put(&s->def, p, (size_t)(q - p));
    return (size_t)(q - p);
bad:
    s->nop = op0;
    return 0;
}

void tset_cut(Tset *s, u32 n) {
    if (n >= s->n) return;
    s->def.n = s->t[n].def; s->nop = s->t[n].op; s->n = n;
}
void tset_free(Tset *s) { free(s->t); free(s->ops); buf_free(&s->def); memset(s, 0, sizeof *s); }

void key_to_def(const u8 *k, u32 n, Buf *d) {
    const u8 *e = k + n;
    u32 cnt = 0;
    for (int pass = 0; pass < 2; pass++) {                 /* count, then write */
        if (pass) buf_vint(d, cnt);
        for (const u8 *q = k; q < e;) {
            if (*q || q[1] == F_LIT) {
                const u8 *a = q; u32 l = 0;
                while (q < e && (*q || q[1] == F_LIT)) { q += *q ? 1 : 2; l++; }
                if (!pass) { cnt++; continue; }
                buf_vint(d, (u64)l * 2);
                u8 *o = buf_room(d, l);
                for (u32 i = 0; i < l; i++) { *o++ = *a; a += *a ? 1 : 2; }
                d->n += l;
                continue;
            }
            u8 t = q[1]; const int one = t == F_DECW || t == F_HEXL || t == F_HEXU || t == F_SIZE || t == F_UUID;
            q += 2;
            if (!pass) { cnt++; q += t == F_TIME ? 6 : t == F_MAC ? 2 : one; continue; }
            buf_vint(d, (u64)t * 2 + 1);
            if (t == F_TIME) {
                buf_put(d, q, 2);
                if (q[1]) buf_put(d, q + 2, 1);
                buf_put(d, q + 3, 1);
                if (q[3] > 1) buf_vint(d, zigzag((int16_t)ld16(q + 4)));
                q += 6;
            } else {
                u32 l = t == F_MAC ? 2 : (u32)one;
                buf_put(d, q, l); q += l;
            }
        }
    }
}
