/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The tokenizer: one state machine, one read of each byte, and small loops for the frequent states.
 *
 * Key: the text of the line with each field replaced by 0, type, parameters. A NUL byte in the text
 * becomes 0, 0. Two lines have the same template if they have the same key.
 *
 * Permitted second reads: a composite field (time, address) starts at a short number or hex word
 * that has a separator after it. The test looks at a maximum of 64 bytes from there. */
#include "lgm.h"
#include <stdlib.h>

#define NEAR_DEFAULT 1704067200                                /* 2024-01-01 */

/* The key limit applies after each word, so one word can go above it. Only the used pages use memory. */
void lex_init(Lex *x, unsigned fast, u32 block) {
    memset(x, 0, sizeof *x);
    x->key = xrealloc(NULL, 2 * (size_t)TMPL_BYTES + block + 256);
    x->pos = xrealloc(NULL, (2 * TMPL_FIELDS + 16) * sizeof *x->pos);
    x->fast = fast;
}
void lex_free(Lex *x) { free(x->key); free(x->pos); free(x->v6); memset(x, 0, sizeof *x); }
void lex_block(Lex *x, const u8 *block) { x->block = block; x->nv6 = 0; x->lt_text = NULL; x->near = NEAR_DEFAULT; }

/* ---- output of fields ---- */
static inline u8 *field(Lex *x, u8 *k, u8 type, u64 v) {
    k[0] = 0; k[1] = type;
    x->val[x->nval++] = v; x->nfield++;
    return k + 2;
}
static inline u8 *field1(Lex *x, u8 *k, u8 type, u8 a, u64 v) {
    k[2] = a;
    return field(x, k, type, v) + 1;
}
static u8 *put_time(Lex *x, u8 *k, const TimeVal *t) {
    k[2] = t->f.layout; k[3] = t->f.digits; k[4] = t->f.fsep; k[5] = t->f.zone;
    st16(k + 6, (u16)t->f.zmin);
    k = field(x, k, F_TIME, (u64)t->secs) + 6;
    if (t->f.digits) x->val[x->nval++] = t->frac;
    return k;
}
static u8 *put_ipv6(Lex *x, u8 *k, const u8 a[16]) {
    if (x->nv6 == x->v6cap) { x->v6cap = x->v6cap * 2 + 256; x->v6 = xrealloc(x->v6, (size_t)x->v6cap * 16); }
    memcpy(x->v6 + (size_t)x->nv6 * 16, a, 16);
    return field(x, k, F_IPV6, x->nv6++);
}

/* ---- composite fields. Each returns the end of the text, or NULL ---- */

/* s: 1 to 3 digits with value v, then '.' at q. */
static inline const u8 *ipv4(const u8 *s, const u8 *q, u64 v, u32 *ip) {
    if (v > 255 || (*s == '0' && q - s > 1)) return NULL;
    u32 a = (u32)v;
    for (int i = 0; i < 3; i++) {
        if (*q != '.') return NULL;
        unsigned d = cclass[*++q], n;
        if (!(d & C_DIGIT)) return NULL;
        n = d & 15;
        d = cclass[*++q];
        if (d & C_DIGIT) {
            if (!n) return NULL;
            n = n * 10 + (d & 15);
            d = cclass[*++q];
            if (d & C_DIGIT) { n = n * 10 + (d & 15); d = cclass[*++q]; }
        }
        if (n > 255 || d & C_WORD) return NULL;
        a = a << 8 | n;
    }
    *ip = a;
    return q;
}

static const u8 *mac(const u8 *s, u8 sep, u64 *v, u8 *upper) {
    if (s[5] != sep || s[8] != sep || s[11] != sep || s[14] != sep || cclass[s[17]] & C_WORD || s[17] == sep) return NULL;
    u8 an = 0xff; u64 m = 0;
    for (int i = 0; i < 18; i += 3) {
        u8 a = cclass[s[i]], b = cclass[s[i + 1]];
        an &= a & b; m = m << 8 | (a & 15) << 4 | (b & 15);
    }
    if (!(an & (C_HEXL | C_HEXU))) return NULL;
    *v = m; *upper = !(an & C_HEXL);
    return s + 17;
}

/* s: a hex word of 1 to 4 characters with ':' or '-' (c) at s + n. */
static __attribute__((noinline)) const u8 *colon(Lex *x, u8 **k, const u8 *s, size_t n, u8 c) {
    if (s[-1] == c) return NULL;
    if (n == 2) {
        u32 t; u64 m; u8 up; const u8 *e;
        if (c == ':' && s[5] == ':' && time_clock(s, &t)) { *k = field(x, *k, F_CLOCK, t); return s + 8; }
        if ((e = mac(s, c, &m, &up))) {
            u8 *o = *k; o[3] = up;
            *k = field1(x, o, F_MAC, c, m) + 1;
            return e;
        }
    }
    if (c == ':' && (s[n + 1] == ':' || cclass[s[n + 1]] & C_HEXL)) {
        u8 a[16]; unsigned l = ipv6_parse(s, a);
        if (l) { *k = put_ipv6(x, *k, a); return s + l; }
    }
    return NULL;
}

/* A word of three letters with a space after it can start a date. */
static __attribute__((noinline)) const u8 *month_word(Lex *x, u8 **k, const u8 *s) {
    TimeVal t;
    if (!time_weekday(s, &t) && !time_month(s, x->near, &t)) return NULL;
    *k = put_time(x, *k, &t);
    return s + t.len;
}
static inline int is_month_start(const u8 *s) {   /* the separators of the two forms */
    return (s[9] == ':' && s[12] == ':') || (s[13] == ':' && s[16] == ':');
}

static __attribute__((noinline)) const u8 *iso(Lex *x, u8 **k, const u8 *s) {
    TimeVal t; int d;
    if (!time_iso(s, &t, &d)) return NULL;
    *k = d ? field(x, *k, F_DATE, (u64)t.secs) : put_time(x, *k, &t);
    return s + t.len;
}

/* Parses the word at s. Returns the end of the word or of the composite field. */
static inline __attribute__((always_inline)) const u8 *word(Lex *x, u8 **kp, const u8 *s) {
    u8 *k = *kp, e = cclass[*s], an = 0xff;
    const u8 *q = s, *r;
    u64 dec = 0, hex = 0;
    size_t n;

    if (!(e & C_DIGIT)) {
        do { *k++ = *q; e = cclass[*++q]; } while ((e & (C_WORD | C_DIGIT)) == C_WORD);
        n = (size_t)(q - s);
        if (likely(!(e & C_WORD))) {                       /* a word without a digit: constant text */
            if (n <= 4) {
                u8 c = *q;
                if (c == ' ' ? n == 3 && is_month_start(s) : c == ':' || (c == '-' && n == 2)) {
                    if (c == ' ') r = month_word(x, kp, s);
                    else {
                        for (size_t i = 0; i < n; i++) an &= cclass[s[i]];
                        r = an & (C_HEXL | C_HEXU) ? colon(x, kp, s, n, c) : NULL;
                    }
                    if (r) return r;
                }
            }
            *kp = k;
            return q;
        }
        k = *kp;
        if (n < 16) for (size_t i = 0; i < n; i++) { u8 h = cclass[s[i]]; an &= h; hex = hex << 4 | (h & 15); }
        else an = 0;
    } else {
        do { dec = dec * 10 + (e & 15); hex = hex << 4 | (e & 15); e = cclass[*++q]; } while (e & C_DIGIT);
        n = (size_t)(q - s);
        if (likely(!(e & C_WORD))) {                       /* a decimal number */
            u8 c = *q;
            if (c == '.') {
                u32 ip;
                if (n <= 3 && s[-1] != '.' && (r = ipv4(s, q, dec, &ip))) { *kp = field(x, k, F_IPV4, ip); return r; }
                if (n == 2 && s[5] == ' ' && s[-1] != '.') {
                    TimeVal t;
                    if (time_dot(s, x->near, &t)) { *kp = put_time(x, k, &t); return s + t.len; }
                }
            } else if (c == ':') {
                if (n <= 4 && (r = colon(x, kp, s, n, c))) return r;
            } else if (c == '-') {
                if (n == 4 ? (r = iso(x, kp, s)) != NULL : n == 2 && (r = colon(x, kp, s, n, c)) != NULL) return r;
            } else if (c == '/' && n == 2) {
                TimeVal t;
                if (time_clf(s, &t)) { *kp = put_time(x, k, &t); return s + t.len; }
            }
            if (s[-1] == '.' && x->num_end == s - 1 && n <= 19) *kp = field1(x, k, F_DECW, (u8)n, dec);
            else if (*s != '0' || n == 1) {
                if (n > 19) {                              /* 20 digits can be more than 64 bits */
                    dec = 0;
                    for (r = s; r < q; r++)
                        if (__builtin_mul_overflow(dec, 10, &dec) || __builtin_add_overflow(dec, *r - '0', &dec)) goto str;
                }
                *kp = field(x, k, F_DEC, dec);
            } else if (n <= 19) *kp = field1(x, k, F_DECW, (u8)n, dec);
            else goto str;
            x->num_end = q;
            return q;
        }
        if (*q == 'x' && n == 1 && *s == '0') {            /* 0x and hex digits */
            hex = 0;
            const u8 *h = ++q;
            while ((e = cclass[*q]) & C_WORD) { an &= e; hex = hex << 4 | (e & 15); q++; }
            n = (size_t)(q - h);
            if (n - 1 > 15 || !(an & (C_HEXL | C_HEXU))) goto str;
            k[0] = '0'; k[1] = 'x';
            *kp = field1(x, k + 2, an & C_HEXL ? F_HEXL : F_HEXU, *h == '0' && n > 1 ? (u8)n : 0, hex);
            return q;
        }
        an = C_HEXL | C_HEXU;
    }
    /* letters and digits */
    while (e & C_WORD && an & (C_HEXL | C_HEXU)) { an &= e; hex = hex << 4 | (e & 15); e = cclass[*++q]; }
    if (an & (C_HEXL | C_HEXU)) {
        n = (size_t)(q - s);
        if (n <= 4 && (*q == ':' || (*q == '-' && n == 2)) && (r = colon(x, kp, s, n, *q))) return r;
        if (n >= 4 && n <= 16) { *kp = field1(x, k, an & C_HEXL ? F_HEXL : F_HEXU, (u8)n, hex); return q; }
    } else while (cclass[*q] & C_WORD) q++;
str:
    *kp = field(x, k, F_STR, (u64)(s - x->block) << 32 | (u32)(q - s));
    return q;
}

const u8 *lex_resume(Lex *x, const u8 *q) {
    u8 *k = x->key + x->klen;
    for (;;) {
        u8 c = *q;
        if (cclass[c] & C_WORD) {
            q = word(x, &k, q);
            if (unlikely((size_t)(k - x->key) > TMPL_BYTES || x->nfield > TMPL_FIELDS)) return NULL;
            c = *q;
            if (cclass[c] & C_WORD) continue;
        }
        if (unlikely(c <= '\n')) {
            if (c == '\n') break;
            if (!c) *k++ = 0;
        } else if (c == ':' && q[1] == ':' && cclass[q[2]] & C_HEXL && !(cclass[q[-1]] & C_WORD) && q[-1] != ':') {
            u8 a[16]; unsigned l = ipv6_parse(q, a);
            if (l) { k = put_ipv6(x, k, a); q += l; continue; }
        }
        *k++ = c; q++;
    }
    x->klen = (u32)(k - x->key);
    return x->klen <= TMPL_BYTES ? q : NULL;
}

/* A timestamp at the start of the line. The state machine finds the same field with the same tests. */
static inline const u8 *header_time(Lex *x, const u8 *p) {
    TimeVal *t = &x->lt; int d = 0;
    if (x->fast & FP_SAMETIME && x->lt_text && !memcmp(p, x->lt_text, t->len + 1) && (t->f.layout != 1 || x->near == t->secs))
        return p + t->len;
    x->lt_text = NULL;
    if (cclass[*p] & C_DIGIT ? p[4] != '-' || !time_iso(p, t, &d) || d
                             : p[3] != ' ' || (!time_weekday(p, t) && !time_month(p, x->near, t))) return NULL;
    /* After a space, no later byte can change the result. */
    if (p[t->len] == ' ' && t->f.layout <= 3) x->lt_text = p;
    return p + t->len;
}

static inline void line_start(Lex *x) { x->klen = x->nval = x->nfield = 0; x->num_end = NULL; }

const u8 *lex_line(Lex *x, const u8 *p) {
    line_start(x);
    if (x->fast & (FP_HEADER | FP_SAMETIME)) {
        const u8 *q = header_time(x, p);
        if (q) { x->klen = (u32)(put_time(x, x->key, &x->lt) - x->key); p = q; }
    }
    return lex_resume(x, p);
}

static inline unsigned op_values(const Op *o) { return o->type == F_LIT ? 0 : 1 + (o->type == F_TIME && o->b); }
static inline int is_join(u8 c) { return cclass[c] & C_WORD || c == '.' || c == ':' || c == '-' || c == '/'; }

const u8 *lex_guided(Lex *x, const Tset *s, const u8 *keys, const Tmpl *t, const u8 *p, const u8 *end, const u8 **resume) {
    const Op *ops = t->nop ? s->ops + t->op : NULL;
    const u8 *q = p, *r, *tk = keys + t->key;
    u32 i;
    line_start(x);
    for (i = 0; i < t->nop; i++) {
        const Op *o = ops + i;
        x->pos[i] = (u32)(q - p);
        if (o->type == F_LIT) {
            const u8 *l = s->def.p + o->off;
            u32 n = o->len;
            if (likely((size_t)(end - q) >= n && !memcmp(q, l, n))) { q += n; continue; }
            while (*q == *l && *q != '\n') { q++; l++; }
            goto miss;
        }
        if (o->type == F_DEC && cclass[*q] & C_DIGIT) {    /* the most frequent field */
            u64 v = 0; u8 e = cclass[*q];
            r = q;
            do { v = v * 10 + (e & 15); e = cclass[*++r]; } while (e & C_DIGIT);
            u8 c = *r;
            if (likely(!(e & C_WORD) && r - q <= 19 && (*q != '0' || r - q == 1) && c != '.' && c != ':' && c != '-' &&
                       c != '/' && q[-1] != '.')) {
                x->val[x->nval++] = v; x->nfield++; x->num_end = q = r;
                continue;
            }
        } else if (o->type == F_TIME && !i && o->a <= 5 && x->fast & (FP_HEADER | FP_SAMETIME)) {
            const TimeFmt *f = &x->lt.f;
            r = header_time(x, p);
            if (!r || f->layout != o->a || f->digits != o->b || f->fsep != o->c || f->zone != o->d || f->zmin != (int)o->len) goto miss;
            x->val[x->nval++] = (u64)x->lt.secs; x->nfield++;
            if (o->b) x->val[x->nval++] = x->lt.frac;
            q = r;
            continue;
        }
        /* All other fields: the state machine reads the word, then the two keys must be the same. */
        u32 at = o->key - (o->is_0x ? 2 : 0), stop = i + 1 < t->nop ? o[1].key : t->keylen;
        u8 *k = x->key + at;
        const u8 *w = q - (o->is_0x ? 2 : 0);
        if (cclass[*w] & C_WORD) r = word(x, &k, w);
        else {
            u8 a[16]; unsigned l = o->type == F_IPV6 && *w == ':' ? ipv6_parse(w, a) : 0;
            if (!l) goto miss;
            k = put_ipv6(x, k, a); r = w + l;
        }
        if ((u32)(k - x->key) != stop || memcmp(x->key + at, tk + at, stop - at)) goto miss;
        q = r;
    }
    if (*q == '\n') return q;
    x->pos[i] = (u32)(q - p);
miss:
    /* Go back to the start of the word, and before it if the parts can make one composite field. */
    for (;;) {
        const u8 *was = q;
        while (q > p && is_join(q[-1])) q--;
        if (q - p >= 4 && q[-1] == ' ') {                  /* "Mmm " or "Mmm  " or "Www Mmm " */
            const u8 *w = q - 1;
            if (w[-1] == ' ') w--;
            if (w - p >= 3 && cclass[w[-1]] & cclass[w[-2]] & cclass[w[-3]] & C_WORD &&
                (w - p == 3 || !(cclass[w[-4]] & C_WORD))) q = w - 3;
        }
        while (i && x->pos[i] > (u32)(q - p)) i--;
        if (i < t->nop && ops[i].type != F_LIT) q = p + x->pos[i];
        if (q == was) break;
    }
    x->nval = x->nfield = 0;
    for (u32 j = 0; j < i; j++) { x->nval += op_values(ops + j); x->nfield += ops[j].type != F_LIT; }
    x->klen = i < t->nop ? ops[i].key + (ops[i].type == F_LIT ? (u32)(q - p) - x->pos[i] : 0) : t->keylen;
    memcpy(x->key, tk, x->klen);
    x->num_end = NULL;
    *resume = q;
    return NULL;
}

/* The expected-template path is safe only if other values in the same template cannot make a
   composite field. If this is possible, the state machine must read these lines. */
int tmpl_guidable(const Tmpl *t, const u8 *key) {
    u8 st[256]; u32 n = 0;                                 /* the last tokens, one letter for each */
    const u8 *k = key, *e = key + t->keylen;
    int ok = 1;
#define AT(i) st[(n - 1 - (i)) & 255]
#define HX(c) ((c) == 'N' || (c) == 'S' || (c) == 'h' || (c) == 'M')
    memset(st, 0, sizeof st);
    while (k < e && ok) {
        u8 c = *k;
        if (!c) {
            static const u8 plen[F_MAX] = { 0, 0, 1, 1, 1, 0, 0, 2, 0, 6, 0, 0 };
            u8 ty = k[1];
            if (ty == F_LIT) return 0;
            c = ty == F_DEC || ty == F_DECW ? 'N' : ty == F_STR || ty == F_HEXL || ty == F_HEXU ? 'S'
                : ty == F_TIME && k[2] == 1 ? 't' : 'C';
            k += 2 + plen[ty];
        } else if (cclass[c] & C_WORD) {
            const u8 *w = k; u8 an = 0xff;
            while (k < e && cclass[*k] & C_WORD) an &= cclass[*k++];
            size_t l = (size_t)(k - w);
            c = 'w';
            if (l <= 4 && an & (C_HEXL | C_HEXU)) c = 'h';
            static const char names[] = "JanFebMarAprMayJunJulAugSepOctNovDecSunMonTueWedThuFriSat";
            if (l == 3) for (size_t i = 0; i < sizeof names - 1; i += 3) if (!memcmp(w, names + i, 3)) c = 'M';
            if (k < e && !*k) continue;                    /* the 0x before a hex field */
        } else k++;
        st[n++ & 255] = c;
        u8 a = AT(0), b = AT(1), c2 = AT(2), d = AT(3), f = AT(4);
        if (a == 'N' && ((b == ' ' && c2 == 'M') || (b == ' ' && c2 == ' ' && d == 'M'))) ok = 0;
        if ((a == 'M' || a == 't') && b == ' ' && c2 == 'M') ok = 0;
        if (a == 'N' && b == '.' && c2 == 'N' && d == '.' && f == 'N' && AT(5) == '.' && AT(6) == 'N') ok = 0;
        if (HX(a) && b == ':' && HX(c2) && d == ':' && HX(f)) ok = 0;
        if (HX(a) && b == ':' && c2 == ':') ok = 0;
        if (a == ':' && b == ':' && HX(c2)) ok = 0;
        if (a == 'N' && b == '-' && c2 == 'N' && d == '-' && f == 'N') ok = 0;
        if (a == 'C' && b == ' ' && c2 == 'N' && d == '.' && f == 'N') ok = 0;
        if (a == '/' && b == 'M' && c2 == '/' && d == 'N') ok = 0;
        if (HX(a) && b == '-') {
            int g = 1;
            while (g < 6 && AT(g * 2 - 1) == '-' && HX(AT(g * 2))) g++;
            if (g == 6) ok = 0;
        }
    }
#undef AT
#undef HX
    return ok;
}
