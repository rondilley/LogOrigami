/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The tokenizer: one state machine, one read of each byte, and small loops for the frequent states.
 *
 * Key: the text of the line with each field replaced by 0, type, parameters. A NUL byte in the text
 * becomes 0, 0. Two lines have the same template if they have the same key.
 *
 * Permitted second reads: a composite field (time, address) starts at a short number or hex word
 * that has a separator after it. The test looks at a maximum of 64 bytes from there. A test for a new
 * field must look at the separators first, and must use the value that the state machine has already,
 * not read the digits again. Refer to uuid(), size(), and time_short(). */
#include "lgm.h"
#include <stdlib.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif

#define NEAR_DEFAULT 1704067200                                /* 2024-01-01 */

/* The key limit applies after each word, so one word can go above it. Only the used pages use memory. */
void lex_init(Lex *x, unsigned fast, u32 block) {
    memset(x, 0, sizeof *x);
    x->key = xrealloc(NULL, 2 * (size_t)TMPL_BYTES + block + 256);
    x->pos = xrealloc(NULL, (2 * TMPL_FIELDS + 16) * sizeof *x->pos);
    x->fast = fast;
}
void lex_free(Lex *x) { free(x->key); free(x->pos); free(x->v6); memset(x, 0, sizeof *x); }
void lex_block(Lex *x, const u8 *block) { x->block = block; x->nv6 = 0; x->lt_text = NULL; x->near = NEAR_DEFAULT; x->form = 4; }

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
static u8 *put_16(Lex *x, u8 *k, u8 type, const u8 a[16]) {
    if (x->nv6 == x->v6cap) { x->v6cap = x->v6cap * 2 + 256; x->v6 = xrealloc(x->v6, (size_t)x->v6cap * 16); }
    memcpy(x->v6 + (size_t)x->nv6 * 16, a, 16);
    return field(x, k, type, x->nv6++);
}
static inline u8 *put_ipv6(Lex *x, u8 *k, const u8 a[16]) { return put_16(x, k, F_IPV6, a); }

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

/* q: the '-' after a word of 8 hex digits, with their value and classes. A UUID has 8, 4, 4, 4, and 12 hex digits,
   all in the same case. The other separators come first, so most other texts stop at the first test. */
static inline int is_uuid_start(const u8 *q) { return q[5] == '-' && q[10] == '-' && q[15] == '-'; }
static __attribute__((noinline)) const u8 *uuid(Lex *x, u8 **kp, const u8 *q, u32 first, u8 an) {
    u8 a[16], *k = *kp;
    for (u32 i = 0; i < 4; i++) a[i] = (u8)(first >> (24 - 8 * i));
    for (u32 i = 4; i < 16; i++, q += 2) {
        if (i == 4 || i == 6 || i == 8 || i == 10) q++;
        u8 h = cclass[q[0]];
        if (!((an &= h) & (C_HEXL | C_HEXU))) return NULL;
        u8 l = cclass[q[1]];
        if (!((an &= l) & (C_HEXL | C_HEXU))) return NULL;
        a[i] = (u8)((h & 15) << 4 | (l & 15));
    }
    if (cclass[*q] & C_WORD) return NULL;
    k[2] = !(an & C_HEXL);
    *kp = put_16(x, k, F_UUID, a) + 1;
    return q;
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

/* A number v of n digits after '(', with its end at q, can be the size that the number before it gives:
   "1228 bytes (1.19 KB)". It is a field only if size_render writes the same text. The test compares the values,
   thus it does not read the digits again. The form of the size before has priority, so that most lines of a
   block have the same form. */
static inline int is_size_unit(u8 c) { return c == 'B' || c == 'K' || c == 'M' || c == 'G' || c == 'T' || c == 'P'; }
static __attribute__((noinline)) const u8 *size(Lex *x, u8 **kp, const u8 *q, size_t n, u64 v) {
    static const u16 least[] = { 0, 0, 10, 100, 1000, 10000 };
    if (!x->dec_at || n > 5 || v < least[n]) return NULL;
    const u64 num = x->val[x->dec_at - 1];
    SizeText t = { v, 0, 0, 0, 0 }, w;
    u32 f = x->form;
    if (*q == '.') {
        for (u8 e = cclass[*++q]; e & C_DIGIT; e = cclass[*++q]) {
            if (++t.digits > 3) return NULL;
            t.frac = t.frac * 10 + (e & 15);
        }
        if (!t.digits) return NULL;
    }
    if (*q++ != ' ') return NULL;
    for (u32 u = 0; u < 5; u++) if (*q == "KMGTP"[u]) { t.unit = u + 1; if (*++q == 'i') { t.i = 1; q++; } break; }
    if (q[0] != 'B' || q[1] != ')') return NULL;
    q++;
    for (u32 i = 0; i <= SIZE_FORMS; f = i++) {
        if (!SIZE_OK(f)) continue;
        size_text(&w, num, f);
        if (w.whole != t.whole || w.frac != t.frac || w.digits != t.digits || w.unit != t.unit || w.i != t.i) continue;
        u8 *k = *kp;
        k[0] = 0; k[1] = F_SIZE; k[2] = x->form = (u8)f;
        x->nfield++; *kp = k + 3;
        return q;
    }
    return NULL;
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
            if (n == 8 && *q == '-' && is_uuid_start(q)) {   /* the digits are in the key already */
                for (size_t i = 0; i < 8; i++) { u8 h = cclass[(*kp)[i]]; an &= h; hex = hex << 4 | (h & 15); }
                if (an & (C_HEXL | C_HEXU) && (r = uuid(x, kp, q, (u32)hex, an))) return r;
            }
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
            if (s[-1] == '(' && (c == '.' || (c == ' ' && is_size_unit(q[1]))) && (r = size(x, kp, q, n, dec))) return r;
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
                if (n == 8 && is_uuid_start(q) && (r = uuid(x, kp, q, (u32)hex, C_HEXL | C_HEXU))) return r;
                if (n == 4 ? (r = iso(x, kp, s)) != NULL : n == 2 ? (r = colon(x, kp, s, n, c)) != NULL : n - 6 <= 2 && (q[2] == ':' || q[3] == ':')) {
                    TimeVal t;
                    if (n < 6) return r;
                    if (time_short(q, (u32)n, (u32)dec, x->near, &t)) { *kp = put_time(x, k, &t); return s + t.len; }
                }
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
                *kp = field(x, k, F_DEC, dec); x->dec_at = x->nval;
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
        if (n == 8 && *q == '-' && is_uuid_start(q) && (r = uuid(x, kp, q, (u32)hex, an))) return r;
        if (n >= 4 && n <= 16) { *kp = field1(x, k, an & C_HEXL ? F_HEXL : F_HEXU, (u8)n, hex); return q; }
    } else while (cclass[*q] & C_WORD) q++;
str:
    *kp = field(x, k, F_STR, (u64)(s - x->block) << 32 | (u32)(q - s));
    return q;
}

/* The end of a quoted text, from q: a quote or a newline. A backslash hides the byte after it. Quoted texts of web logs are
   long, so 16 bytes at a time are faster. Each block ends with a newline, and the load stays in its padding. */
#ifdef __SSE2__
static inline const u8 *quote_end(const u8 *q) {
    const __m128i a = _mm_set1_epi8('"'), b = _mm_set1_epi8('\\'), c = _mm_set1_epi8('\n');
    for (;;) {
        const __m128i v = _mm_loadu_si128((const __m128i *)(const void *)q);
        const unsigned m = (unsigned)_mm_movemask_epi8(_mm_or_si128(_mm_or_si128(_mm_cmpeq_epi8(v, a), _mm_cmpeq_epi8(v, b)), _mm_cmpeq_epi8(v, c)));
        if (!m) { q += 16; continue; }
        q += __builtin_ctz(m);
        if (*q != '\\') return q;
        q += q[1] != '\n' ? 2 : 1;
    }
}
#else
static inline const u8 *quote_end(const u8 *q) {
    while (*q != '"' && *q != '\n') q += *q == '\\' && q[1] != '\n' ? 2 : 1;
    return q;
}
#endif
/* The text after an opening quote, to the closing quote or to the end of the line. q: its first byte. */
static inline const u8 *quoted(Lex *x, u8 **k, const u8 *q) {
    const u8 *s = q;
    q = quote_end(q);
    *k = field(x, *k, F_STR, (u64)(s - x->block) << 32 | (u32)(q - s));
    return q;
}
static inline int is_quoted_start(u8 c) { return c != '"' && c != '\n' && !(cclass[c] & C_DIGIT); }

const u8 *lex_resume(Lex *x, const u8 *q) {
    u8 *k = x->key + x->klen, st = x->qstate;
    for (;;) {
        u8 c = *q;
        if (unlikely(st == Q_START) && c != '"') {
            st = Q_IN;
            if (is_quoted_start(c)) {
                q = quoted(x, &k, q);
                if (unlikely((size_t)(k - x->key) > TMPL_BYTES || x->nfield > TMPL_FIELDS)) return NULL;
                continue;
            }
        }
        if (cclass[c] & C_WORD) {
            q = word(x, &k, q);
            if (unlikely((size_t)(k - x->key) > TMPL_BYTES || x->nfield > TMPL_FIELDS)) return NULL;
            c = *q;
            if (cclass[c] & C_WORD) continue;
        }
        if (unlikely(c <= '\n')) {
            if (c == '\n') break;
            if (!c) {                                      /* two bytes in the key: the block size is not a limit for it */
                *k++ = 0;
                if (unlikely((size_t)(k - x->key) > TMPL_BYTES)) return NULL;
            }
        } else if (c == ':' && q[1] == ':' && cclass[q[2]] & C_HEXL && !(cclass[q[-1]] & C_WORD) && q[-1] != ':') {
            u8 a[16]; unsigned l = ipv6_parse(q, a);
            if (l) {
                k = put_ipv6(x, k, a); q += l;
                if (unlikely((size_t)(k - x->key) > TMPL_BYTES || x->nfield > TMPL_FIELDS)) return NULL;
                continue;
            }
        }
        if (c == '"' && x->quote) st = quote_step(st, c);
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

static inline void line_start(Lex *x) { x->klen = x->nval = x->nfield = x->dec_at = 0; x->num_end = NULL; x->qstate = Q_OUT; }

const u8 *lex_line(Lex *x, const u8 *p) {
    line_start(x);
    if (x->fast & (FP_HEADER | FP_SAMETIME)) {
        const u8 *q = header_time(x, p);
        if (q) { x->klen = (u32)(put_time(x, x->key, &x->lt) - x->key); p = q; }
    }
    return lex_resume(x, p);
}

static inline int is_join(u8 c) { return cclass[c] & C_WORD || c == '.' || c == ':' || c == '-' || c == '/'; }

/* The state after i elements and the first n bytes of the next one. This reads the template, not the log. */
static u8 quote_state(const Tset *s, const Op *o, u32 i, u32 n) {
    u8 st = Q_OUT;
    for (u32 j = 0; j < i || (j == i && n); j++) {
        if (o[j].type != F_LIT) { st = quote_step(st, 0); continue; }
        const u8 *l = s->def.p + o[j].off;
        for (u32 k = 0; k < (j < i ? o[j].len : n); k++) st = quote_step(st, l[k]);
    }
    return st;
}
void tmpl_quotes(Tset *s, Tmpl *t) {
    u8 st = Q_OUT; int ok = 1;
    t->quotes = 0;
    if (t->nop) for (Op *o = s->ops + t->op, *e = o + t->nop; o < e; o++) {
        if (o->type != F_LIT) {
            o->quoted = st == Q_START;
            st = quote_step(st, 0);
            t->quotes += st == Q_IN ? 2 : 0;
            continue;
        }
        const u8 *l = s->def.p + o->off;
        for (u32 k = 0; k < o->len; k++) {
            if (st == Q_START && is_quoted_start(l[k])) ok = 0;      /* only a block without Lex.quote has this */
            st = quote_step(st, l[k]);
            t->quotes += st == Q_IN;
        }
    }
    if (t->guide && ok) t->guide |= 2;
}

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
                       c != '/' && q[-1] != '.' && (c != ' ' || q[-1] != '(' || !is_size_unit(r[1])))) {
                x->val[x->nval++] = v; x->nfield++; x->dec_at = x->nval; x->num_end = q = r;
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
        if (o->quoted && x->quote && !(cclass[*q] & C_DIGIT)) {
            u8 *k = x->key + o->key;
            if (o->type != F_STR || !is_quoted_start(*q)) goto miss;
            q = quoted(x, &k, q);
            continue;
        }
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
    x->nval = x->nfield = x->dec_at = 0;
    for (u32 j = 0; j < i; j++) {
        x->nval += op_values(ops + j); x->nfield += ops[j].type != F_LIT;
        if (ops[j].type == F_DEC) x->dec_at = x->nval;
    }
    x->klen = i < t->nop ? ops[i].key + (ops[i].type == F_LIT ? (u32)(q - p) - x->pos[i] : 0) : t->keylen;
    memcpy(x->key, tk, x->klen);
    x->num_end = NULL;
    x->qstate = x->quote ? quote_state(s, ops, i, i < t->nop && ops[i].type == F_LIT ? (u32)(q - p) - x->pos[i] : 0) : Q_OUT;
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
            static const u8 plen[F_MAX] = { 0, 0, 1, 1, 1, 0, 0, 2, 0, 6, 0, 0, 1, 1 };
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
            if (l == 8 && an & (C_HEXL | C_HEXU) && k < e && *k == '-') return 0;   /* the start of a UUID */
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
