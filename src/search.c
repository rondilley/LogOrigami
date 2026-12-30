/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Search in compressed files.
 *
 * The search does not make the text again. It compares the term one time with each template, and then only the
 * encoded values of each block. Only the lines that agree become text.
 *
 * The term is a small state machine (an NFA) that reads the text of a line. Each field of a template is a set of
 * texts, for example "all numbers". The machine reads a template with these sets, and keeps each state that is
 * possible. If the final state is not possible, no line of the template can agree. The machine can only have too many
 * states, not too few, so this result is always correct. The other results are:
 *   YES   each line agrees.
 *   ADDR  a line can agree only if a field has the value: the address, or the longest number in a text. With EXACT,
 *         such a line always agrees.
 *   STR   a line can agree only if it has a special string: one that contains a part of the term.
 *   TEXT  not known. Make the text of each line, and compare it.
 *
 * With more than one term, each one has its own results, and a line must agree with all of them.
 *
 * The match rule is in tests/search/reference.py. That program must give the same lines. */
#include "lgm.h"
#include <stdlib.h>
#include <zstd.h>
#include <pthread.h>
#ifdef _WIN32
#include "win.h"
#else
#include <errno.h>
#include <unistd.h>
#endif

/* ---- the state machine of a term ---- */
#define WORDS 4
typedef struct { u64 w[WORDS]; } Set;                      /* 256 states, or 256 classes of characters */
static inline void set_add(Set *s, unsigned i) { s->w[i >> 6] |= (u64)1 << (i & 63); }
static inline int set_has(const Set *s, unsigned i) { return s->w[i >> 6] >> (i & 63) & 1; }
static inline Set set_or(Set a, Set b) { for (int i = 0; i < WORDS; i++) a.w[i] |= b.w[i]; return a; }
static inline Set set_and(Set a, Set b) { for (int i = 0; i < WORDS; i++) a.w[i] &= b.w[i]; return a; }
static inline Set set_minus(Set a, Set b) { for (int i = 0; i < WORDS; i++) a.w[i] &= ~b.w[i]; return a; }
static inline int set_any(Set a) { u64 r = 0; for (int i = 0; i < WORDS; i++) r |= a.w[i]; return r != 0; }
static inline int set_count(Set a) { int n = 0; for (int i = 0; i < WORDS; i++) n += __builtin_popcountll(a.w[i]); return n; }
#define EACH(i, s) for (int w_ = 0; w_ < WORDS; w_++) for (u64 b_ = (s).w[w_]; b_; b_ &= b_ - 1) for (int i = w_ * 64 + __builtin_ctzll(b_), o_ = 1; o_; o_ = 0)

/* The states have three kinds. Final: state 0, the machine stays there. Context: they show if an address can start at
   the next character. There is one group of these for each form of the address, and each group always has exactly one
   active state. All others: a part of the address is there. */
#define FINAL 0
#define GROUPS 3
typedef struct { Set *next; u32 *to, n, cap; u32 *slot, slots; } Sets;   /* the sets of states that occurred, with an ID for each */
typedef struct { u32 at, end; u64 num; } Key;             /* a number in a text, from at to end. end 0: there is none */
struct Term {
    u8 type;                                               /* F_IPV4, F_IPV6, F_MAC, F_UUID, or F_STR for a text */
    u8 val[16]; u64 num;                                   /* the value: num for IPv4 and MAC */
    u8 word[TERM_LEN]; u32 len, chain;                     /* a text. After n characters, the state is chain + n - 1. */
    u8 jump[256];                                          /* for has_text */
    Key key[3];                                            /* for F_DEC and F_DECW, F_HEXL, F_HEXU */
    u32 nstate, ncls, ngroup;
    u8 cls[256];                                           /* characters with the same effect have the same class */
    Set *step;                                             /* step[state * ncls + class] */
    Set context, group[GROUPS], complete;                  /* complete: the full address and no more is there */
    Set start;
    Sets text, tmpl;                                       /* for concrete text, and for templates */
    u64 *memo; u32 *memo_to; size_t nmemo, memos;          /* the results for a field: key, result */
};

/* While the machine is not complete: a table for all characters. */
typedef struct { Term *t; Set (*to)[256]; Set can; } Build;   /* to[character][state]. can: the states before a possible start */
static u32 state(Build *b) { if (b->t->nstate > 255) abort(); return b->t->nstate++; }
static void edge(Build *b, u32 from, unsigned c, u32 to) { set_add(&b->to[c][from], to); }
static int is_alnum(unsigned c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int is_digit(unsigned c) { return c >= '0' && c <= '9'; }
static int is_hex(unsigned c) { return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static void hex_edge(Build *b, u32 from, unsigned v, u32 to) {
    edge(b, from, (u8)"0123456789abcdef"[v], to);
    if (v > 9) edge(b, from, (u8)"0123456789ABCDEF"[v], to);
}
/* The group g of context states: from n states, with the next state for each character. */
static void context(Build *b, const u32 *st, u32 n, u32 can, unsigned (*next)(unsigned, unsigned)) {
    Set *g = b->t->group + b->t->ngroup++;
    for (u32 i = 0; i < n; i++) {
        set_add(g, st[i]); set_add(&b->t->context, st[i]);
        if (can >> i & 1) set_add(&b->can, st[i]);
        for (unsigned c = 0; c < 256; c++) edge(b, st[i], c, st[next(i, c)]);
    }
    set_add(&b->t->start, st[0]);
}
static unsigned next_word(unsigned s, unsigned c) { (void)s; return is_alnum(c) != 0; }
/* 1: after a digit. 2: after a letter. 3: after a digit and '.' */
static unsigned next_ipv4(unsigned s, unsigned c) { return is_digit(c) ? 1 : is_alnum(c) ? 2 : c == '.' && s == 1 ? 3 : 0; }
/* 1 to 4: a hex word of this length. 5: a different word. 6: after ':'. 7: after a hex word and ':', or after "::" */
static unsigned next_ipv6(unsigned s, unsigned c) {
    if (is_alnum(c)) return s == 5 || s == 4 || !is_hex(c) ? 5 : s >= 1 && s <= 3 ? s + 1 : 1;
    return c != ':' ? 0 : (s >= 1 && s <= 4) || s >= 6 ? 7 : 6;
}

/* The digits of an octet, with zeros at the start or not. from: the state before it. to: 3 states for the digits. */
static void enter_octet(Build *b, u32 from, unsigned v, const u32 to[3]) {
    const unsigned d[3] = { v / 100, v / 10 % 10, v % 10 };
    for (int i = 0; i < 3; i++) { edge(b, from, '0' + d[i], to[i]); if (d[i]) break; }
}
static void ipv4_states(Build *b, const u8 a[4], u32 o[4][3]) {
    for (int i = 0; i < 4; i++) for (int k = 0; k < 3; k++) o[i][k] = state(b);
    for (int i = 0; i < 4; i++) {
        const unsigned d[3] = { a[i] / 100u, a[i] / 10u % 10, a[i] % 10u };
        edge(b, o[i][0], '0' + d[1], o[i][1]); edge(b, o[i][1], '0' + d[2], o[i][2]);
        if (i < 3) { u32 dot = state(b); edge(b, o[i][2], '.', dot); enter_octet(b, dot, a[i + 1], o[i + 1]); }
    }
    const u32 end = o[3][2];
    set_add(&b->t->complete, end);
    for (unsigned c = 0; c < 256; c++) if (!is_alnum(c)) edge(b, end, c, FINAL);
}

typedef struct { u32 dig[8][2][4], v4[4][3]; const u8 *a; } V6;
static unsigned v6_group(const u8 *a, int i) { return (unsigned)a[i * 2] << 8 | a[i * 2 + 1]; }
/* The group i can start after the state from. gap: "::" was there. */
static void enter_group(Build *b, const V6 *v, u32 from, int i, int gap) {
    const unsigned g = v6_group(v->a, i);
    for (int k = 0; k < 4; k++) { const unsigned d = g >> (12 - 4 * k) & 15; hex_edge(b, from, d, v->dig[i][gap][k]); if (d) break; }
    if (i == 6) enter_octet(b, from, v->a[12], v->v4[0]);
}
static void end_ipv6(Build *b, u32 end, u32 colon) {
    set_add(&b->t->complete, end);
    for (unsigned c = 0; c < 256; c++) if (!is_alnum(c)) edge(b, end, c, c == ':' ? colon : FINAL);
}
static void ipv6_states(Build *b, const u8 a[16]) {
    V6 v = { .a = a };
    u32 gap[8], colon = state(b);
    for (unsigned c = 0; c < 256; c++) if (c != ':' && !is_hex(c)) edge(b, colon, c, FINAL);
    for (int i = 0; i < 8; i++) {
        gap[i] = state(b);                                 /* after "::" in the place of the groups from i */
        for (int g = 0; g < 2; g++) for (int k = 0; k < 4; k++) v.dig[i][g][k] = state(b);
    }
    ipv4_states(b, a + 12, v.v4);
    for (int i = 0; i < 8; i++) {
        int j = i;
        while (j < 8 && !v6_group(a, j)) if (++j < 8) enter_group(b, &v, gap[i], j, 1);
        if (j == 8) end_ipv6(b, gap[i], colon);
        for (int g = 0; g < 2; g++) {
            const u32 *d = v.dig[i][g];
            for (int k = 0; k < 3; k++) hex_edge(b, d[k], v6_group(a, i) >> (8 - 4 * k) & 15, d[k + 1]);
            if (i == 7) { end_ipv6(b, d[3], colon); continue; }
            const u32 one = state(b);
            edge(b, d[3], ':', one); enter_group(b, &v, one, i + 1, g);
            if (!g) edge(b, one, ':', gap[i + 1]);
        }
    }
    const u32 one = state(b);
    edge(b, one, ':', gap[0]);
    EACH(s, b->can) { enter_group(b, &v, (u32)s, 0, 0); edge(b, (u32)s, ':', one); }
}
/* Two hex digits for each byte. A separator comes before each byte with a bit in mask. */
static void hex_states(Build *b, const u8 *a, u32 n, u32 mask, u8 sep, Set can) {
    u32 at = 0;
    for (u32 i = 0; i < 2 * n; i++) {
        const unsigned d = a[i / 2] >> (i & 1 ? 0 : 4) & 15;
        if (i && !(i & 1) && mask >> i / 2 & 1) { const u32 s = state(b); edge(b, at, sep, s); at = s; }
        const u32 to = state(b);
        if (!i) { EACH(s, can) hex_edge(b, (u32)s, d, to); } else hex_edge(b, at, d, to);
        at = to;
    }
    set_add(&b->t->complete, at);
    for (unsigned c = 0; c < 256; c++) if (!is_alnum(c)) edge(b, at, c, FINAL);
}

/* A text: no letter or digit before it if it starts with one, and none after it if it ends with one. */
static void text_states(Build *b) {
    Term *t = b->t; const u32 n = t->len;
    t->chain = t->nstate;
    for (u32 i = 0; i < n; i++) {
        const u32 to = i + 1 == n && !is_alnum(t->word[i]) ? FINAL : state(b);
        if (i) edge(b, t->chain + i - 1, t->word[i], to); else EACH(s, b->can) edge(b, (u32)s, t->word[0], to);
    }
    if (!is_alnum(t->word[n - 1])) return;
    set_add(&t->complete, t->chain + n - 1);
    for (unsigned c = 0; c < 256; c++) if (!is_alnum(c)) edge(b, t->chain + n - 1, c, FINAL);
}
/* The longest number of a text, as it is in a field of this type: no zeros at the start without a width, and 64 bits. */
static Key find_key(const Term *t, u8 type) {
    Key k = { 0, 0, 0 }; const u32 most = type == F_DEC ? 19 : 16;
    for (u32 i = 0, e; i < t->len; i = e + 1) {
        for (e = i; e < t->len && (is_digit(t->word[e]) || (type != F_DEC && is_hex(t->word[e]) && (t->word[e] >= 'a') == (type == F_HEXL))); e++) {}
        if (e - i > k.end - k.at && e - i <= most) { k.at = i; k.end = e; }
    }
    for (u32 i = k.at; i < k.end; i++) { const u8 c = t->word[i]; k.num = k.num * (type == F_DEC ? 10 : 16) + (u64)(is_digit(c) ? c - '0' : (c | 32) - 'a' + 10); }
    return k;
}
static inline const Key *key_of(const Term *t, const Op *o) { return t->key + (o->type <= F_DECW ? 0 : o->type - F_HEXL + 1); }
/* Can the field have the value of the term? For a text, the field is then the full key. */
static int has_value(const Term *t, const Op *o) {
    if (t->type != F_STR) return o->type == t->type;
    if (o->type < F_DEC || o->type > F_HEXU) return 0;
    const Key *k = key_of(t, o); const u32 n = k->end - k->at;
    return n && (o->type != F_DEC && o->a ? o->a == n : n == 1 || t->word[k->at] != '0');
}

static void build(Term *t) {
    Build b = { .t = t, .to = calloc(256, sizeof *b.to) };
    u32 st[8];
    if (!b.to) die_oom();
    if (state(&b) != FINAL) abort();
    for (unsigned c = 0; c < 256; c++) edge(&b, FINAL, c, FINAL);
    const u32 n = t->type == F_IPV4 ? 4 : t->type == F_IPV6 ? 8 : 2;
    for (u32 i = 0; i < n; i++) st[i] = state(&b);
    if (t->type == F_IPV4) {
        u32 o[4][3];
        context(&b, st, n, 1, next_ipv4);
        ipv4_states(&b, t->val, o);
        EACH(s, b.can) enter_octet(&b, (u32)s, t->val[0], o[0]);
    } else if (t->type == F_IPV6) {
        context(&b, st, n, 1 | 1 << 6, next_ipv6);
        ipv6_states(&b, t->val);
    } else if (t->type == F_STR) {
        context(&b, st, n, is_alnum(t->word[0]) ? 1 : 3, next_word);
        text_states(&b);
    } else {
        context(&b, st, n, 1, next_word);
        if (t->type == F_UUID) hex_states(&b, t->val, 16, 1 << 4 | 1 << 6 | 1 << 8 | 1 << 10, '-', b.can);
        else { hex_states(&b, t->val, 6, 0x3e, ':', b.can); hex_states(&b, t->val, 6, 0x3e, '-', b.can); hex_states(&b, t->val, 6, 0x14, '.', b.can); }
    }
    /* Characters with the same column get the same class. */
    unsigned rep[256];
    for (unsigned c = 0; c < 256; c++) {
        u32 k = 0;
        while (k < t->ncls && memcmp(b.to[rep[k]], b.to[c], t->nstate * sizeof(Set))) k++;
        if (k == t->ncls) rep[t->ncls++] = c;
        t->cls[c] = (u8)k;
    }
    t->step = xrealloc(NULL, (size_t)t->nstate * t->ncls * sizeof(Set));
    for (u32 s = 0; s < t->nstate; s++) for (u32 k = 0; k < t->ncls; k++) t->step[s * t->ncls + k] = b.to[rep[k]][s];
    free(b.to);
}

/* ---- sets of states. The final state replaces the full set, so its ID is always 0. ---- */
#define NEW UINT32_MAX
static u32 set_id(const Term *t, Sets *k, Set s) {
    if (set_has(&s, FINAL)) { s = (Set){ { 0 } }; set_add(&s, FINAL); }
    if (2 * k->n >= k->slots) {
        k->slots = k->slots ? k->slots * 2 : 256;
        k->slot = xrealloc(k->slot, k->slots * sizeof *k->slot);
        memset(k->slot, 0xff, k->slots * sizeof *k->slot);
        for (u32 i = 0; i < k->n; i++) {
            u32 h = (u32)hash_bytes((const u8 *)(k->next + i), sizeof s) & (k->slots - 1);
            while (k->slot[h] != NEW) h = (h + 1) & (k->slots - 1);
            k->slot[h] = i;
        }
    }
    u32 h = (u32)hash_bytes((const u8 *)&s, sizeof s) & (k->slots - 1);
    for (; k->slot[h] != NEW; h = (h + 1) & (k->slots - 1)) if (!memcmp(k->next + k->slot[h], &s, sizeof s)) return k->slot[h];
    if (k->n == k->cap) {
        k->cap = k->cap ? k->cap * 2 : 64;
        k->next = xrealloc(k->next, k->cap * sizeof *k->next);
        k->to = xrealloc(k->to, (size_t)k->cap * t->ncls * sizeof *k->to);
    }
    k->next[k->n] = s;
    memset(k->to + (size_t)k->n * t->ncls, 0xff, t->ncls * sizeof *k->to);
    k->slot[h] = k->n;
    return k->n++;
}
static __attribute__((noinline)) u32 set_step(const Term *t, Sets *k, u32 id, u32 c) {
    Set r = { { 0 } };
    EACH(s, k->next[id]) r = set_or(r, t->step[(u32)s * t->ncls + c]);
    const u32 to = set_id(t, k, r);
    k->to[(size_t)id * t->ncls + c] = to;
    return to;
}
static inline u32 step(const Term *t, Sets *k, u32 id, u8 c) {
    const u32 to = k->to[(size_t)id * t->ncls + t->cls[c]];
    return likely(to != NEW) ? to : set_step(t, k, id, t->cls[c]);
}
static u32 steps(const Term *t, Sets *k, u32 id, const u8 *p, size_t n) {
    for (; n && id; n--) id = step(t, k, id, *p++);
    return id;
}
static void sets_init(const Term *t, Sets *k) { Set f = { { 0 } }; set_add(&f, FINAL); set_id(t, k, f); set_id(t, k, t->start); }
#define START 1                                            /* the ID of the start of a line */

/* Does the line contain the text? After each test, it goes forward to the next place where the last character of the
   window is in the text (Horspool). Thus it does not read most of the bytes. */
static int has_text(const Term *t, const u8 *p, size_t n) {
    const u32 len = t->len, last = len - 1; const u8 end = t->word[last]; const int a = is_alnum(t->word[0]), b = is_alnum(end);
    for (size_t i = last; i < n; i += t->jump[p[i]])
        if (p[i] == end && !memcmp(p + i - last, t->word, last) && !(a && i > last && is_alnum(p[i - len])) && !(b && i + 1 < n && is_alnum(p[i + 1]))) return 1;
    return 0;
}
/* Does the line contain the term? */
static int agrees(Term *t, const u8 *p, size_t n) {
    if (t->type == F_STR) return has_text(t, p, n);
    const u32 id = steps(t, &t->text, START, p, n);
    return !id || !step(t, &t->text, id, '\n');
}

/* ---- the text of the term ---- */
static int read_ipv4(const char **pp, u8 a[4]) {
    const char *p = *pp;
    for (int i = 0; i < 4; i++) {
        unsigned v = 0, n = 0;
        if (i && *p++ != '.') return 0;
        for (; is_digit((u8)*p) && n < 4; n++) v = v * 10 + (unsigned)(*p++ - '0');
        if (!n || n > 3 || v > 255) return 0;
        a[i] = (u8)v;
    }
    *pp = p;
    return 1;
}
static int read_ipv6(const char *p, u8 a[16]) {
    u8 g[16]; int n = 0, gap = -1;                         /* n: bytes */
    if (p[0] == ':') { if (p[1] != ':') return 0; gap = 0; p += 2; }
    while (*p) {
        unsigned v = 0; int k = 0; const char *q = p;
        if (n <= 12 && read_ipv4(&q, g + n)) { n += 4; p = q; if (*p) return 0; break; }
        for (; is_hex((u8)*p) && k < 5; k++, p++) v = v << 4 | (unsigned)(is_digit((u8)*p) ? *p - '0' : (*p | 32) - 'a' + 10);
        if (!k || k > 4 || n == 16) return 0;
        g[n++] = (u8)(v >> 8); g[n++] = (u8)v;
        if (!*p) break;
        if (*p++ != ':' || !*p) return 0;
        if (*p == ':') { if (gap >= 0) return 0; gap = n; p++; }
    }
    if (gap < 0 ? n != 16 : n > 14) return 0;
    memset(a, 0, 16);
    if (gap < 0) gap = 16;
    memcpy(a, g, (size_t)gap);
    if (n > gap) memcpy(a + 16 - (n - gap), g + gap, (size_t)(n - gap));
    return 1;
}
static int read_hex(const char *p, u8 *a, u32 n, u32 mask, char sep) {
    for (u32 i = 0; i < n; i++) {
        if (mask >> i & 1 && *p++ != sep) return 0;
        for (int k = 0; k < 2; k++, p++) { if (!is_hex((u8)*p)) return 0; a[i] = (u8)(a[i] << 4 | (is_digit((u8)*p) ? *p - '0' : (*p | 32) - 'a' + 10)); }
    }
    return !*p;
}
Term *term_new(const char *s) {
    Term *t = calloc(1, sizeof *t);
    const char *p = s;
    if (!t) die_oom();
    if (read_ipv4(&p, t->val) && !*p) { t->type = F_IPV4; for (int i = 0; i < 4; i++) t->num = t->num << 8 | t->val[i]; }
    else if (read_hex(s, t->val, 6, 0x3e, ':') || read_hex(s, t->val, 6, 0x3e, '-') || read_hex(s, t->val, 6, 0x14, '.')) { t->type = F_MAC; for (int i = 0; i < 6; i++) t->num = t->num << 8 | t->val[i]; }
    else if (read_hex(s, t->val, 16, 1 << 4 | 1 << 6 | 1 << 8 | 1 << 10, '-')) t->type = F_UUID;
    else if (read_ipv6(s, t->val)) t->type = F_IPV6;
    else {
        const size_t n = strlen(s);
        if (!n || n > TERM_LEN || strchr(s, '\n')) { free(t); return NULL; }
        t->type = F_STR; t->len = (u32)n; memcpy(t->word, s, n);
        memset(t->jump, (int)n, sizeof t->jump);
        for (size_t i = 0; i + 1 < n; i++) t->jump[t->word[i]] = (u8)(n - 1 - i);
        for (int i = 0; i < 3; i++) t->key[i] = find_key(t, i ? (u8)(F_HEXL + i - 1) : F_DEC);
    }
    hash_init();
    build(t);
    sets_init(t, &t->text);
    return t;
}
static void sets_free(Sets *k) { free(k->next); free(k->to); free(k->slot); memset(k, 0, sizeof *k); }
static void sets_copy(const Term *t, Sets *k, const Sets *a) {
    *k = (Sets){ .n = a->n, .cap = a->n, .slots = a->slots };
    k->next = xrealloc(NULL, k->n * sizeof *k->next); memcpy(k->next, a->next, k->n * sizeof *k->next);
    k->to = xrealloc(NULL, (size_t)k->n * t->ncls * sizeof *k->to); memcpy(k->to, a->to, (size_t)k->n * t->ncls * sizeof *k->to);
    k->slot = xrealloc(NULL, k->slots * sizeof *k->slot); memcpy(k->slot, a->slot, k->slots * sizeof *k->slot);
}
/* A copy for one thread, because the sets and the results for the fields grow during the search. */
static Term *term_copy(const Term *a) {
    Term *t = xrealloc(NULL, sizeof *t);
    *t = *a;
    const size_t n = (size_t)t->nstate * t->ncls * sizeof *t->step, m = t->memos;
    t->step = xrealloc(NULL, n); memcpy(t->step, a->step, n);
    sets_copy(t, &t->text, &a->text); sets_copy(t, &t->tmpl, &a->tmpl);
    t->memo = xrealloc(NULL, m * sizeof *t->memo); t->memo_to = xrealloc(NULL, m * sizeof *t->memo_to);
    if (m) { memcpy(t->memo, a->memo, m * sizeof *t->memo); memcpy(t->memo_to, a->memo_to, m * sizeof *t->memo_to); }
    return t;
}
void term_free(Term *t) {
    if (!t) return;
    sets_free(&t->text); sets_free(&t->tmpl); free(t->step); free(t->memo); free(t->memo_to); free(t);
}

/* ---- fields as sets of texts ----
 * A field type is a small graph of characters. It can permit more texts than the field can have, but never fewer. For
 * the address types it must not permit a different text for the same value: refer to image(). */
typedef struct { Set c[64]; u64 follow[64], first, last; u32 n; } Graph;   /* c: the characters of each place */
/* Adds a place after the places in from. If start is 1, it can also be the first. set: pairs of characters, "09af". */
static u64 place(Graph *g, u64 from, int start, const char *set) {
    const u32 i = g->n++;
    if (i > 63) abort();
    for (; *set; set += 2) for (unsigned c = (u8)set[0]; c <= (u8)set[1]; c++) set_add(g->c + i, c);
    for (u64 b = from; b; b &= b - 1) g->follow[__builtin_ctzll(b)] |= (u64)1 << i;
    if (start) g->first |= (u64)1 << i;
    return (u64)1 << i;
}
static u64 number(Graph *g, u64 from, int start, unsigned max) {   /* no zeros at the start. max 0: no limit */
    const u64 zero = place(g, from, start, "00"), a = place(g, from, start, "19");
    u64 last = a, all = zero | a;
    if (!max) { const u64 b = place(g, a, 0, "09"); g->follow[__builtin_ctzll(b)] |= b; return all | b; }
    for (; max > 1; max--) all |= last = place(g, last, 0, "09");
    return all;
}
static void any_of(Graph *g, const char *set) { g->last = place(g, 0, 1, set); g->follow[0] = 1; }

static void field_graph(Graph *g, const Op *o) {
    memset(g, 0, sizeof *g);
    const char *hex = o->type == F_HEXU || (o->type == F_UUID && o->a) || (o->type == F_MAC && o->b) ? "09AF" : "09af";
    u64 at = 0;
    switch (o->type) {
    case F_DEC: g->last = number(g, 0, 1, 0); break;
    case F_DECW: for (u32 i = 0; i < o->a; i++) at = place(g, at, !i, "09"); g->last = at; break;
    case F_HEXL: case F_HEXU:
        if (!o->a) { any_of(g, hex); break; }
        for (u32 i = 0; i < o->a; i++) at = place(g, at, !i, hex);
        g->last = at;
        break;
    case F_IPV4:
        for (int i = 0; i < 4; i++) { if (i) at = place(g, at, 0, ".."); at = number(g, at, !i, 3); }
        g->last = at;
        break;
    case F_MAC: case F_UUID: {
        const char sep[3] = { o->type == F_MAC ? (char)o->a : '-', o->type == F_MAC ? (char)o->a : '-', 0 };
        const u32 n = o->type == F_MAC ? 6 : 16, mask = o->type == F_MAC ? 0x3e : 1 << 4 | 1 << 6 | 1 << 8 | 1 << 10;
        for (u32 i = 0; i < n; i++) {
            if (mask >> i & 1) at = place(g, at, 0, sep);
            at = place(g, at, !i, hex); at = place(g, at, 0, hex);
        }
        g->last = at;
        break;
    }
    case F_IPV6: {
        const u64 c1 = place(g, 0, 1, "::"), c2 = place(g, c1, 0, "::");
        u64 d = place(g, c1 | c2, 1, "09af"), all = d;
        for (int i = 0; i < 3; i++) all |= d = place(g, d, 0, "09af");
        for (u64 b = all; b; b &= b - 1) g->follow[__builtin_ctzll(b)] |= c1;
        g->last = all | c2;
        break;
    }
    case F_TIME: case F_DATE: case F_CLOCK: {
        if (o->type == F_TIME && (o->a == T_SHORT || o->a == T_EPOCH)) { any_of(g, "09::--"); break; }
        /* All other times have a fixed length: each place is a digit, a letter, or a separator. */
        static const i64 when[2] = { 978310861, 1672271999 };   /* 2001-01-01 01:01:01, 2022-12-28 23:59:59 */
        u8 t[2][64], *e = NULL;
        for (int k = 0; k < 2; k++) {
            const TimeFmt f = { o->a, o->b, o->c, o->d, 0 }; DayCache day = { .day = INT64_MIN };
            e = o->type == F_TIME ? time_render(t[k], &f, when[k], 0, &day) : o->type == F_DATE ? date_render(t[k], when[k] / 86400, &day) : clock_render(t[k], (u32)(when[k] % 86400));
        }
        for (u32 i = 0; i < (u32)(e - t[1]); i++) {
            char s[8] = ""; u32 n = 0;
            for (int k = 0; k < 2; k++) {
                const u8 c = t[k][i];
                if (is_digit(c)) { s[n++] = '0'; s[n++] = '9'; }
                else if (is_alnum(c)) { memcpy(s, "AZaz", 4); n = 4; break; }
                else { s[n++] = (char)c; s[n++] = (char)c; }
            }
            if (s[0] == '+') memcpy(s, "++--", 5);         /* the zone */
            at = place(g, at, !i, s);
        }
        g->last = at;
        break;
    }
    default: any_of(g, "09..  AZaz"); break;               /* F_SIZE */
    }
}

/* The states that are possible after all texts of the graph. If other is 1: only the texts of the other values, not
   that of the term. The machine can be complete at the end of the field, after a start at its first character, only
   if the field has the value of the term. */
static Set image(const Term *t, const Graph *g, Set from, int other) {
    Set at[2][64], cls[64], out[2]; u64 work[2] = { 0, 0 };
    memset(at, 0, sizeof at); memset(cls, 0, g->n * sizeof *cls); memset(out, 0, sizeof out);
    for (u32 i = 0; i < g->n; i++) for (unsigned c = 0; c < 256; c++) if (set_has(g->c + i, c)) set_add(cls + i, t->cls[c]);
    /* at[1]: the parts of an address that start at the first character of the field. at[0]: all others. */
    for (u64 b = g->first; b; b &= b - 1) {
        const int i = __builtin_ctzll(b);
        EACH(s, from) for (u32 c = 0; c < t->ncls; c++) if (set_has(cls + i, c)) {
            const Set to = t->step[(u32)s * t->ncls + c];
            if (!set_has(&t->context, (u32)s)) { at[0][i] = set_or(at[0][i], to); continue; }
            at[0][i] = set_or(at[0][i], set_and(to, t->context));
            at[1][i] = set_or(at[1][i], set_minus(to, t->context));
        }
        for (int k = 0; k < 2; k++) if (set_any(at[k][i])) work[k] |= (u64)1 << i;
    }
    for (int k = 0; k < 2; k++) {
        while (work[k]) {
            const int i = __builtin_ctzll(work[k]);
            work[k] &= work[k] - 1;
            for (u64 b = g->follow[i]; b; b &= b - 1) {
                const int j = __builtin_ctzll(b);
                Set to = { { 0 } };
                EACH(s, at[k][i]) for (u32 c = 0; c < t->ncls; c++) if (set_has(cls + j, c)) to = set_or(to, t->step[(u32)s * t->ncls + c]);
                if (!set_any(set_minus(to, at[k][j]))) continue;
                at[k][j] = set_or(at[k][j], to);
                work[k] |= (u64)1 << j;
            }
        }
        for (u64 b = g->last; b; b &= b - 1) out[k] = set_or(out[k], at[k][__builtin_ctzll(b)]);
    }
    return set_or(out[0], other ? set_minus(out[1], t->complete) : out[1]);
}

/* The same for a text: without the way from the start of its key to the end, if the field has the full key. */
static Set text_image(const Term *t, const Graph *g, const Op *o, Set from, int other) {
    const Set all = image(t, g, from, 0);
    if (!other || !has_value(t, o)) return all;
    const Key *k = key_of(t, o); Set first = { { 0 } }, last = first;
    if (k->at) set_add(&first, t->chain + k->at - 1); else first = t->context;
    set_add(&last, t->chain + k->end - 1);
    return set_or(set_minus(all, last), image(t, g, set_minus(from, first), 0));
}

/* The same, for the ID of a set. It keeps the results, because most templates have the same fields. */
static u32 field_image(Term *t, const Op *o, u32 from, int other) {
    const u64 form = (u64)o->type | (u64)o->a << 4 | (u64)o->b << 12 | (u64)o->c << 20 | (u64)o->d << 28;
    const u64 key = form << 33 | (u64)from << 1 | (u64)other;   /* 31 bits, 32 bits, and 1 bit. The type is not 0. */
    if (2 * t->nmemo >= t->memos) {
        u64 *k0 = t->memo; u32 *v0 = t->memo_to; const size_t n0 = t->memos;
        t->memos = n0 ? n0 * 2 : 1024;
        t->memo = xrealloc(NULL, t->memos * sizeof *t->memo); t->memo_to = xrealloc(NULL, t->memos * sizeof *t->memo_to);
        memset(t->memo, 0, t->memos * sizeof *t->memo);
        for (size_t i = 0; i < n0; i++) if (k0[i]) {
            size_t h = mix64(k0[i]) & (t->memos - 1);
            while (t->memo[h]) h = (h + 1) & (t->memos - 1);
            t->memo[h] = k0[i]; t->memo_to[h] = v0[i];
        }
        free(k0); free(v0);
    }
    size_t h = mix64(key) & (t->memos - 1);
    for (; t->memo[h]; h = (h + 1) & (t->memos - 1)) if (t->memo[h] == key) return t->memo_to[h];
    Graph g;
    field_graph(&g, o);
    t->memo[h] = key; t->nmemo++;
    return t->memo_to[h] = set_id(t, &t->tmpl, t->type == F_STR ? text_image(t, &g, o, t->tmpl.next[from], other) : image(t, &g, t->tmpl.next[from], other));
}

/* ---- the search in one file ---- */
static const char damaged[] = "a block has columns that are not correct";
static inline size_t left(const Cur *c) { return (size_t)(c->e - c->p); }
static inline int vint(Cur *c, u64 *v) {
    u64 r = 0;
    for (unsigned k = 0; k < 70 && c->p < c->e; k += 7) { const u8 b = *c->p++; r |= (u64)(b & 127) << k; if (b < 128) { *v = r; return 1; } }
    return 0;
}
enum { YES = 1, TEXT = 2, ADDR = 4, STR = 8, EXACT = 16, TESTED = 32 };   /* TESTED: EXACT is known */
#define DONE 1024                                          /* blocks without a result that can be ahead of the turn */
typedef struct Search Search;
#define HEAD (BLOCK_HDR + DIR_ENT)                         /* the header of a block, and the first part of its payload */
/* The threads: each one does one full block. It holds rd to read the block header, and then reads the block by its
   position in the file. It makes the lines without a lock, and writes them when it has the turn. */
typedef struct {
    pthread_mutex_t rd;                                    /* for these: */
    FILE *in; u64 start, at, dict_at, size, lines, blocks; /* start: the position of the file header. at: the next block */
    u32 num, seq, maxb; int end, cont, added;              /* cont: the block can start in the middle of a line. added: refer to next_block */
    int threads; u32 nthread; pthread_t thread[THREADS_MAX];
    pthread_mutex_t io;                                    /* for in, if it has no reads by position */
    const Search *base;                                    /* the results for the full dictionary. It does not change. */
    Pool own, ahead;                                       /* refer to file.c */

    pthread_mutex_t mu; pthread_cond_t cv; u32 turn; u8 done[DONE];   /* the block that can use these: */
    FILE *out; FindStats *f; const char *why;
    Buf part;                                              /* the start of a line that continues in the next block */
    u64 mem, most;                                         /* most: the limit for one block or line */
    u32 ntmpl, nstr;                                       /* the sizes of the dictionary copy */
    int nlook, show;                                       /* the number of terms */
    Index *index; u8 *skip;                                /* skip: for each LOG and PLAIN block, 1 if no line can agree */
    u8 *hdr; u32 nhdr;                                     /* with an index: all headers, HEAD bytes each */
    IndexMaker *maker; Buf heads; u32 share;               /* for SHOW_INDEX: heads is the same as hdr */
    struct Sum *sum; u32 nsum, csum, sum0;                 /* for each template of all files. sum0: the first of this file */
} Shared;
typedef struct {                                           /* one term, for one thread */
    Term *t;
    u8 *res; u32 nres, cres;                               /* the result for each template */
    u8 *special; u32 nstr, cstr, nspecial;                 /* for each string: 1 if it has a part of the term. cstr 0: it is that of base */
    Set before, after;                                     /* the states before a string, and after all strings up to now */
    u32 from;                                              /* the ID of before, in Term.text */
    int inline_special;                                    /* the block has a special string that is not in the dictionary */
} Look;
struct Search {                                            /* one thread */
    Shared *h; Look look[TERMS]; void *file;               /* file: for win_read_at */
    Job j; Part p; Mem dmem, flags, marks; Quota dq; Dict d;
    int adds, own_dict;                                    /* adds: the block has new entries. own_dict: d has them. 2: d is a copy */
    /* The result of a block: the end of the line before it, its lines, and the start of a line. */
    int cont, turn, has_head, has_tail, head_ends; u64 found, at;   /* turn: this block has the turn. at: its position */
    u32 tallied;                                           /* the number of values in tally */
    Mem head, text, tail; size_t nhead, ntext, ntail;
    Gather got; u32 *seen; u32 nseen; u64 room; u8 full;   /* for SHOW_INDEX: seen is a hash table. room: bytes for the addresses */
    Mem tally, keep;                                       /* for each template of the block. keep: the lines that agree with the terms before */
};

/* Reads a template with all possible values. Returns 0 if the final state is possible. addr and str: all values of the
   address fields and the strings. If not, only those that are not the term, and that are not special. */
static u32 read_tmpl(const Dict *d, Look *g, const Tmpl *m, int addr, int str) {
    Term *t = g->t; Sets *k = &t->tmpl;
    u32 id = START;
    for (const Op *o = d->ts.ops + m->op, *e = o + m->nop; o < e && id; o++) {
        if (o->type == F_LIT) id = steps(t, k, id, d->ts.def.p + o->off, o->len);
        else if (o->type == F_STR) {
            g->before = set_or(g->before, k->next[id]);
            id = set_id(t, k, str ? set_or(g->after, t->context) : t->context);
        } else id = field_image(t, o, id, !addr && has_value(t, o));
    }
    return id ? step(t, k, id, '\n') : 0;
}
/* Returns 1 if each line of the template agrees. value: NULL, or the field that has the value of the term. This uses the
   opposite of read_tmpl: sure has only the states that are always there. */
static int is_sure(const Dict *d, Look *g, const Tmpl *m, const Op *value) {
    Term *t = g->t; Sets *k = &t->tmpl;
    u32 id = START, sure = START; u8 text[48];
#define ONE_CONTEXT() do { Set s_ = k->next[sure]; for (u32 i_ = 0; i_ < t->ngroup; i_++) { const Set c_ = set_and(k->next[id], t->group[i_]); if (set_count(c_) == 1) s_ = set_or(s_, c_); } sure = set_id(t, k, s_); } while (0)
    for (const Op *o = d->ts.ops + m->op, *e = o + m->nop; o < e && sure; o++) {
        const u8 *p = text; size_t n;
        if (o->type == F_LIT) { p = d->ts.def.p + o->off; n = o->len; }
        else if (o == value && t->type == F_STR) { const Key *v = key_of(t, o); p = t->word + v->at; n = v->end - v->at; }
        else if (o == value) {
            n = (size_t)((o->type == F_IPV4 ? ipv4_render(text, (u32)t->num) : o->type == F_MAC ? mac_render(text, t->num, o->a, o->b) :
                          o->type == F_UUID ? uuid_render(text, t->val, o->a) : ipv6_render(text, t->val)) - text);
        } else {
            id = o->type == F_STR ? set_id(t, k, t->context) : field_image(t, o, id, has_value(t, o));
            sure = set_id(t, k, (Set){ { 0 } });
            ONE_CONTEXT();
            continue;
        }
        for (size_t i = 0; i < n && sure; i++) {
            sure = step(t, k, sure, p[i]);
            if (!sure) break;
            id = step(t, k, id, p[i]);
            ONE_CONTEXT();
        }
    }
#undef ONE_CONTEXT
    return !sure || !step(t, k, sure, '\n');
}

static u8 compile(const Dict *d, Look *g, const Tmpl *m) {
    if (read_tmpl(d, g, m, 1, 1)) return 0;
    if (!read_tmpl(d, g, m, 0, 0)) return is_sure(d, g, m, NULL) ? YES : TEXT;
    if (!set_any(set_minus(g->after, g->t->context))) return ADDR;   /* no special strings */
    u8 r = 0;
    if (!read_tmpl(d, g, m, 1, 0)) r |= ADDR;
    if (!read_tmpl(d, g, m, 0, 1)) r |= STR;
    if (!r) r = ADDR | STR;                                /* only both together, so each one is a sufficient test */
    return r;
}
/* For ADDR: does each line with the value agree? This is necessary only for a block with a result. */
static u8 exact(const Dict *d, Look *g, const Tmpl *m) {
    for (const Op *o = d->ts.ops + m->op, *e = o + m->nop; o < e; o++) if (has_value(g->t, o) && !is_sure(d, g, m, o)) return TESTED;
    return TESTED | EXACT;
}

/* A string is special if a part of the term can be at its end, or if it contains the term. */
static inline u32 after_string(Look *g, const u8 *p, size_t n, int *is_special) {
    const u32 id = steps(g->t, &g->t->text, g->from, p, n);
    *is_special = !id || set_any(set_minus(g->t->text.next[id], g->t->context));
    return id;
}

/* Adds the states after a string. Returns 1 if it is special. */
static int add_string(Look *g, const u8 *p, size_t n, u32 *last) {
    int s;
    const u32 id = after_string(g, p, n, &s);
    if (id != *last) { g->after = set_or(g->after, g->t->text.next[id]); *last = id; }
    return s;
}

/* Gets the results for the new templates and strings. ilen, ibytes: the strings of the block that are not in the
   dictionary. The states before a string are not known at the start. If they grow, the work starts again. The states
   after the strings change the results of all templates. Both can grow only as many times as there are states. */
static const char *compile_term(const Dict *d, Look *g, Cur ilen, Cur ibytes) {
    Term *t = g->t;
    g->inline_special = 0;
    if (g->nres == d->ts.n && g->nstr == d->ns && ilen.p == ilen.e) return NULL;
    if (d->ts.n > g->cres) { g->cres = d->ts.n + d->ts.n / 2; g->res = xrealloc(g->res, g->cres); }
    if (t->tmpl.n > 1u << 16) {                            /* a file with very many different templates: free the memory */
        sets_free(&t->tmpl); sets_init(t, &t->tmpl);
        free(t->memo); free(t->memo_to); t->memo = NULL; t->memo_to = NULL; t->nmemo = t->memos = 0;
    }
    for (;;) {
        const Set after = g->after, before = g->before;
        u32 last = NEW;
        g->from = set_id(t, &t->text, before);
        if (g->nstr < d->ns && d->ns > g->cstr) {
            const u8 *old = g->special; const u32 cap = d->ns + d->ns / 2;
            g->special = xrealloc(g->cstr ? g->special : NULL, cap);
            if (!g->cstr && g->nstr) memcpy(g->special, old, g->nstr);
            g->cstr = cap;
        }
        for (; g->nstr < d->ns; g->nstr++) {
            const int s = add_string(g, d->sbytes.p + d->soff[g->nstr], d->soff[g->nstr + 1] - d->soff[g->nstr], &last);
            g->special[g->nstr] = (u8)s; g->nspecial += (u32)s;
        }
        for (Cur l = ilen, b = ibytes; l.p < l.e;) {
            u64 n;
            if (!vint(&l, &n) || n > left(&b)) return damaged;
            g->inline_special |= add_string(g, b.p, n, &last); b.p += n;
        }
        if (memcmp(&after, &g->after, sizeof after)) g->nres = 0;
        for (; g->nres < d->ts.n; g->nres++) g->res[g->nres] = compile(d, g, d->ts.t + g->nres);
        if (!memcmp(&before, &g->before, sizeof before)) return NULL;
        g->nstr = 0; g->nspecial = 0;
    }
}

static const char *compile_new(Search *g, Cur ilen, Cur ibytes) {
    const char *why = NULL;
    for (int i = 0; i < g->h->nlook && !why; i++) why = compile_term(&g->d, g->look + i, ilen, ibytes);
    return why;
}
static int agrees_all(Search *g, const u8 *p, size_t n) {
    for (int i = 0; i < g->h->nlook; i++) if (!agrees(g->look[i].t, p, n)) return 0;
    return 1;
}

static const char no_write[] = "cannot write the output", no_memory[] = "a block needs too much memory. Refer to --memory";

/* ---- the summary ---- */
typedef struct { u64 lines; i64 first, last; } Tally;      /* the times are not in sequence in each log: these are the lowest and the highest */
struct Sum { Tally n; TimeFmt f; Buf text; u32 id; };      /* f.layout 0: no line time */
static void tally_add(Tally *a, const Tally *b) {
    if (!b->lines) return;
    if (!a->lines || b->first < a->first) a->first = b->first;
    if (!a->lines || b->last > a->last) a->last = b->last;
    a->lines += b->lines;
}
/* The template as text, with <TYPE> for each field. m NULL: lines without a template. */
static void sum_text(struct Sum *r, const Dict *d, const Tmpl *m) {
    static const char *const name[F_MAX] = { "", "<DEC>", "<DEC>", "<HEX>", "<HEX>", "<IPV4>", "<IPV6>", "<MAC>", "<STR>", "<TIME>", "<DATE>", "<CLOCK>", "<SIZE>", "<UUID>" };
    if (!m) { buf_put(&r->text, "(no template)", 13); return; }
    for (const Op *o = d->ts.ops + m->op, *e = o + m->nop; o < e; o++) {
        if (o->type == F_LIT) buf_put(&r->text, d->ts.def.p + o->off, o->len); else buf_put(&r->text, name[o->type], strlen(name[o->type]));
        if (o->type != F_TIME || m->lt < 0 || r->f.layout) continue;
        r->f = (TimeFmt){ o->a, 0, o->c, o->d, (int)o->len };   /* without the fraction */
        if (o->a == T_EPOCH || o->a == T_SHORT) r->f = (TimeFmt){ 3, 0, 0, 0, 0 };
    }
}
/* id: 0 for lines without a template, or 1 plus the template number. The caller has the turn. */
static void sum_add(Shared *h, const Dict *d, u32 id, const Tally *n) {
    const u32 at = h->sum0 + id;
    if (at >= h->csum) {
        const u32 cap = at + at / 2 + 64;
        h->sum = xrealloc(h->sum, cap * sizeof *h->sum);
        memset(h->sum + h->csum, 0, (cap - h->csum) * sizeof *h->sum); h->csum = cap;
    }
    if (at >= h->nsum) h->nsum = at + 1;
    struct Sum *r = h->sum + at;
    if (!r->n.lines) sum_text(r, d, id ? d->ts.t + id - 1 : NULL);
    tally_add(&r->n, n);
}
static int by_text(const void *x, const void *y) {
    const struct Sum *a = x, *b = y; const size_t n = a->text.n < b->text.n ? a->text.n : b->text.n;
    const int c = n ? memcmp(a->text.p, b->text.p, n) : 0;
    return c ? c : a->text.n != b->text.n ? (a->text.n < b->text.n ? -1 : 1) : a->f.layout != b->f.layout ? (a->f.layout < b->f.layout ? -1 : 1) : a->id < b->id ? -1 : 1;
}
static int by_lines(const void *x, const void *y) {
    const struct Sum *a = x, *b = y;
    return a->n.lines != b->n.lines ? (a->n.lines > b->n.lines ? -1 : 1) : a->id < b->id ? -1 : 1;
}
static u32 sum_time(char o[64], const struct Sum *r, i64 t) {
    DayCache day = { .day = INT64_MIN };
    if (!r->f.layout) { memcpy(o, "-", 2); return 1; }
    const u32 n = (u32)(time_render((u8 *)o, &r->f, t, 0, &day) - (u8 *)o);
    o[n] = 0;
    return n;
}
static const char *sum_write(Shared *h) {
    u32 n = 0, w = 5; char a[64], b[64];
    for (u32 i = 0; i < h->nsum; i++) if (h->sum[i].n.lines) { h->sum[n] = h->sum[i]; h->sum[n].id = n; n++; } else buf_free(&h->sum[i].text);
    h->nsum = n;
    if (!n) return NULL;
    /* Two templates can have the same text, for example with a different width of a number. */
    qsort(h->sum, n, sizeof *h->sum, by_text);
    u32 k = 0;
    for (u32 i = 1; i < n; i++) {
        struct Sum *p = h->sum + k, *q = h->sum + i;
        if (p->f.layout == q->f.layout && p->text.n == q->text.n && (!p->text.n || !memcmp(p->text.p, q->text.p, p->text.n))) { tally_add(&p->n, &q->n); buf_free(&q->text); }
        else h->sum[++k] = *q;
    }
    h->nsum = n = k + 1;
    qsort(h->sum, n, sizeof *h->sum, by_lines);
    for (u32 i = 0; i < n; i++) { u32 x = sum_time(a, h->sum + i, h->sum[i].n.first); if (x > w) w = x; x = sum_time(a, h->sum + i, h->sum[i].n.last); if (x > w) w = x; }
    if (!h->out) return NULL;
    Buf o = { 0 }; char line[256];                         /* one write, because the output can have no buffer */
    buf_put(&o, line, (size_t)snprintf(line, sizeof line, "%10s  %-*s  %-*s  template\n", "lines", (int)w, "first", (int)w, "last"));
    for (u32 i = 0; i < n; i++) {
        const struct Sum *r = h->sum + i;
        sum_time(a, r, r->n.first); sum_time(b, r, r->n.last);
        buf_put(&o, line, (size_t)snprintf(line, sizeof line, "%10llu  %-*s  %-*s  ", (unsigned long long)r->n.lines, (int)w, a, (int)w, b));
        buf_put(&o, r->text.p, r->text.n); buf_put(&o, "\n", 1);
    }
    const int bad = fwrite(o.p, 1, o.n, h->out) != o.n;
    buf_free(&o);
    return bad ? no_write : NULL;
}

/* ---- the lines of a block ---- */
#define OUT_PART 65536
static void write_line(Shared *h, const u8 *p, size_t n) {
    if (h->why) return;
    h->f->found++;
    if (h->show == SHOW_SUMMARY) { const Tally one = { 1, 0, 0 }; sum_add(h, NULL, 0, &one); }
    if (h->show == SHOW_LINES && h->out && ((n && fwrite(p, 1, n, h->out) != n) || putc('\n', h->out) == EOF)) h->why = no_write;
}
/* A part of a line, for a line in more than one block. ends: this is the last part. */
static void add_part(Search *g, const u8 *p, size_t n, int ends) {
    Shared *h = g->h;
    if (h->why) return;
    if (h->part.n + n > h->most) { h->why = "a line needs too much memory. Refer to --memory"; return; }
    if (n) buf_put(&h->part, p, n);
    if (!ends) return;
    if (h->part.n && agrees_all(g, h->part.p, h->part.n)) write_line(h, h->part.p, h->part.n);
    h->part.n = 0;
}
static void wait_turn(Search *g) {
    Shared *h = g->h;
    if (g->turn) return;
    pthread_mutex_lock(&h->mu);
    while (h->turn != g->j.seq) pthread_cond_wait(&h->cv, &h->mu);
    pthread_mutex_unlock(&h->mu);
    g->turn = 1;
}
static void flush(Search *g) {
    Shared *h = g->h;
    wait_turn(g);
    if (g->has_head) { add_part(g, g->head.p, g->nhead, g->head_ends); g->has_head = 0; }
    if (g->ntext && !h->why && fwrite(g->text.p, 1, g->ntext, h->out) != g->ntext) h->why = no_write;
    g->ntext = 0;
}
/* The memory for n more bytes of text. Returns 0 if the text must go to the output first. */
static int text_room(Search *g, size_t n) {
    Quota *q = &g->j.dec.q; Mem m = { 0 };
    if (g->ntext + n <= g->text.cap) return 1;
    if (g->turn && g->ntext) return 0;
    if (!mem_room(q, &m, 2 * g->ntext + n + OUT_PART)) { q->full = 0; return 0; }
    if (g->ntext) memcpy(m.p, g->text.p, g->ntext);
    mem_drop(q, &g->text); g->text = m;
    return 1;
}
static void put_line(Search *g, const u8 *p, size_t n) {
    g->found++;
    if (!g->h->out || g->h->show != SHOW_LINES) return;
    if (!text_room(g, n + 1)) {
        flush(g);
        if (n + 1 > g->text.cap) { write_line(g->h, p, n); g->found--; return; }   /* it counts the line */
    }
    u8 *o = (u8 *)g->text.p + g->ntext;
    if (n) memcpy(o, p, n);
    o[n] = '\n'; g->ntext += n + 1;
}
/* The first line of the block, if it can be the end of a line, and a last line that does not end here. */
static void put_head(Search *g, const u8 *p, size_t n, int ends) {
    if (!g->turn && mem_room(&g->j.dec.q, &g->head, n + 1)) { memcpy(g->head.p, p, n); g->nhead = n; g->head_ends = ends; g->has_head = 1; return; }
    g->j.dec.q.full = 0;
    wait_turn(g); add_part(g, p, n, ends);
}
static void put_tail(Search *g, const u8 *p, size_t n) {
    if (!g->turn && mem_room(&g->j.dec.q, &g->tail, n + 1)) { memcpy(g->tail.p, p, n); g->ntail = n; g->has_tail = 1; return; }
    g->j.dec.q.full = 0;
    flush(g); add_part(g, p, n, 0);
}
/* Frees the memory of the block. */
static void drop(Search *g) {
    Job *j = &g->j; Part *p = &g->p; Quota *q = &j->dec.q;
    Mem *m[] = { &g->flags, &g->marks, &g->tally, &g->keep, &g->head, &g->text, &g->tail, &p->cols, &p->first, &p->hits, &p->need, &p->sel, &p->eq, &p->counts, &j->pay, &j->arena, &j->text };
    for (size_t i = 0; i < sizeof m / sizeof *m; i++) mem_drop(q, m[i]);
    for (size_t i = 0; i < sizeof p->arena / sizeof *p->arena; i++) mem_drop(q, p->arena + i);
    dec_drop(&j->dec); mem_trim();
}
static void clear_gather(Gather *a);
static void start_block(Search *g) { clear_gather(&g->got); g->has_head = g->has_tail = g->tallied = 0; g->ntext = 0; g->found = 0; }
/* Writes the result of the block, and gives the turn to the next one. */
static void end_block(Search *g, const char *why) {
    Shared *h = g->h;
    if (why || g->turn || g->has_head || g->has_tail || g->found || h->maker) {
        flush(g);
        if (h->maker && !why && !h->why) index_add(h->maker, &g->got);
        if (g->has_tail) add_part(g, g->tail.p, g->ntail, 0);
        if (!h->why) for (u32 i = 0; i < g->tallied; i++) { const Tally *n = (Tally *)g->tally.p + i; if (n->lines) sum_add(h, &g->d, i ? (u32)(((Local *)g->j.dec.loc.p)[i].t - g->j.dec.k.ts.t) + 1 : 0, n); }
        if (g->j.dec.q.pool == &h->own && h->base) { drop(g); g->j.dec.q = (Quota){ .pool = &h->ahead }; }   /* for the next block */
        if (!h->why) { h->f->found += g->found; h->f->hits += g->found != 0; h->why = why; }   /* the lines before the error are good */
        if (h->why) { pthread_mutex_lock(&h->rd); h->end = 1; pthread_mutex_unlock(&h->rd); }
    }
    pthread_mutex_lock(&h->mu);
    while (!g->turn && g->j.seq - h->turn >= DONE) pthread_cond_wait(&h->cv, &h->mu);
    h->done[g->j.seq % DONE] = 1;
    if (h->turn == g->j.seq) {
        for (; h->done[h->turn % DONE]; h->turn++) h->done[h->turn % DONE] = 0;
        pthread_cond_broadcast(&h->cv);
    }
    pthread_mutex_unlock(&h->mu);
    g->turn = 0;
}

/* The lines of the summary: a selected row, or all of them. */
static void count_row(Search *g, u32 t, u64 row) {
    const Local *l = t ? (Local *)g->j.dec.loc.p + t : NULL; Tally one = { 1, 0, 0 };
    if (t && l->t->lt >= 0) one.first = one.last = (i64)l->v[(size_t)l->cnt * (u32)l->t->lt + row];
    tally_add((Tally *)g->tally.p + t, &one);
}
/* For a count or a summary, a line that needs no test needs no text. */
static const char *count_sure(Search *g, const u8 *sure) {
    Part *p = &g->p; Local *loc = g->j.dec.loc.p; u64 *sel = p->sel.p; const char *why; const int sum = g->h->show == SHOW_SUMMARY;
    if (sum && (why = part_times(p))) return why;
    for (u32 t = 0; t <= p->nt; t++) if (sure[t]) {
        const u64 a = loc[t].row0, end = a + loc[t].cnt;
        for (u64 r = a; (r = next_bit(sel, r, end)) < end; r++) { g->found++; if (sum) count_row(g, t, r - a); sel[r >> 6] &= ~((u64)1 << (r & 63)); }
    }
    return NULL;
}

/* Makes the text of the selected lines, in the sequence of the file. sure: the templates that need no test of the text. */
static const char *write_lines(Search *g, const u8 *sure) {
    Part *p = &g->p; Job *j = &g->j; Dec *d = &j->dec; Local *loc = d->loc.p; const char *why = NULL;
    const u32 lines = j->lines; const u32 *line; u64 n;
    if (!mem_room(&d->q, &j->text, (size_t)j->raw + DEC_SLACK) || !mem_room(&d->q, &g->flags, ((size_t)lines / 64 + 1) * 8 + p->nt + 1)) return "a block needs too much memory";
    u64 *in = g->flags.p;                                  /* one bit for each line */
    memset(in, 0, ((size_t)lines / 64 + 1) * 8);
    for (u32 t = 0; t <= p->nt; t++) {
        const u64 a = loc[t].row0, end = a + loc[t].cnt;
        u64 r = next_bit(p->sel.p, a, end);
        if (r == end) continue;
        if (!mem_room(&d->q, &p->eq, (size_t)loc[t].cnt * 4)) return "a block needs too much memory";
        u32 *rows = p->eq.p, k = 0;
        for (; r < end; r = next_bit(p->sel.p, r + 1, end)) rows[k++] = (u32)(r - a);
        if ((why = part_lines(p, t, rows, k, &line))) return why;
        for (u32 i = 0; i < k; i++) set_bit(in, line[rows[i]]);
    }
    const u8 *t1 = p->x.s[S_TID].p; const u32 *t4 = p->wide ? d->tid.p : NULL;
    Cur len = p->x.s[S_RLEN], raw = p->x.s[S_RBYTES]; u32 at = 0;   /* at: the number of the next raw line */
    for (u64 i = 0; (i = next_bit(in, i, lines)) < lines; i++) {
        const u32 t = t4 ? t4[i] : t1[i]; Local *l = loc + t;
        const u64 row = next_bit(p->sel.p, (u64)l->row0 + l->next, (u64)l->row0 + l->cnt) - l->row0;
        const u8 *q; size_t size;
        l->next = (u32)row + 1;
        if (!t) {
            for (n = 0; at <= row; at++) { raw.p += n; if (!vint(&len, &n) || n > left(&raw)) return damaged; }
            q = raw.p; size = n; raw.p += n;
        } else {
            u8 *o = dec_line(d, &p->x, l, (u32)row, j->text.p, (u8 *)j->text.p + j->raw, &why);
            if (!o) return why;
            q = j->text.p; size = (size_t)(o - q);
            if (size > j->raw) return "the block has too much text";
        }
        const int end = i + 1 < lines || !j->no_nl;        /* the line has an end in this block */
        if (!i && g->cont) put_head(g, q, size, end);
        else if (!end) put_tail(g, q, size);
        else if (sure[t] || agrees_all(g, q, size)) { put_line(g, q, size); if (g->tallied) count_row(g, t, row); }
    }
    return NULL;
}

/* A PLAIN block has text without columns. It can start and stop in the middle of a line. */
static const char *plain_block(Search *g) {
    const Cur *c = &g->j.s[S_RBYTES]; int first = g->cont;
    if (g->h->show == SHOW_SUMMARY) { if (!mem_room(&g->j.dec.q, &g->tally, sizeof(Tally))) return "a block needs too much memory"; memset(g->tally.p, 0, sizeof(Tally)); g->tallied = 1; }
    for (const u8 *p = c->p, *e; p < c->e; p = e + 1, first = 0) {
        e = memchr(p, '\n', (size_t)(c->e - p));
        const size_t n = (size_t)((e ? e : c->e) - p);
        if (first) put_head(g, p, n, e != NULL); else if (!e) put_tail(g, p, n); else if (agrees_all(g, p, n)) { put_line(g, p, n); if (g->tallied) count_row(g, 0, 0); }
        if (!e) break;
    }
    return NULL;
}

/* Adds the lines of the templates that can agree with one term to sel. what: for each template, the columns to compare.
   sure[t] becomes 0 if the text of its lines needs a test. */
static const char *select_lines(Search *g, Look *q, int hit, int strings, u8 *what, u8 *sure) {
    Part *p = &g->p; Dec *d = &g->j.dec; const Local *loc = d->loc.p; const Term *t = q->t; u64 *sel = p->sel.p; const char *why; u8 all = 0;
    memset(what, 0, (size_t)p->nt + 1);
    for (u32 i = 1; i <= p->nt; i++) {
        const u32 m = (u32)(loc[i].t - d->k.ts.t); u8 res = q->res[m];
        if (res & (YES | TEXT)) { for (u32 r = 0; r < loc[i].cnt; r++) set_bit(sel, (u64)loc[i].row0 + r); sure[i] &= res & YES; continue; }
        if (strings && res & STR) what[i] = P_STRINGS;
        if (res & ADDR && (t->type == F_STR || (hit && part_hits(p, i)))) {
            if (t->type == F_STR) what[i] |= P_NUMBERS;
            if (!(res & TESTED)) res = q->res[m] |= exact(&g->d, q, loc[i].t);
            sure[i] &= res & EXACT && !(what[i] & P_STRINGS);
        } else sure[i] = 0;
        all |= what[i];
    }
    if (!all) return NULL;
    if ((why = part_fields(p, what))) return why;
    const Column *k = p->cols.p; const Op *ops = d->k.ts.ops;
    if (p->ncol) for (const Column *e = k + p->ncol; k < e; k++) if (part_wants(p, k, what[k->tmpl])) {
        const u64 *x = (u64 *)d->val.p + k->at, row0 = loc[k->tmpl].row0;
        if (k->ty != F_STR) {
            if (!has_value(t, ops + k->op)) continue;
            const u64 v = key_of(t, ops + k->op)->num;
            for (u32 r = 0; r < k->rows; r++) if (x[r] == v) set_bit(sel, row0 + r);
            continue;
        }
        for (u32 r = 0; r < k->rows; r++) {
            int is;
            if (x[r] & STR_INLINE) after_string(q, p->x.ibase + (x[r] >> 32 & 0x7fffffff), (u32)x[r], &is); else is = q->special[x[r]];
            if (is) set_bit(sel, row0 + r);
        }
    }
    return NULL;
}

static const char *search_block(Search *g) {
    Job *j = &g->j; Part *p = &g->p; Dec *d = &j->dec; const char *why; u64 nt, v, n; const int nlook = g->h->nlook, show = g->h->show;
    static const char full[] = "a block needs too much memory";
    const int forced = g->cont || j->no_nl;              /* the first or last line is only a part of a line */
    d->k = g->d;
    p->j = j; p->d = d; p->z = j->z; p->loaded = p->narena = p->ncol = 0;
    if ((why = part_streams(p, 1u << S_TTAB | 1u << S_RLEN | 1u << S_RBYTES | 1u << S_ILEN | 1u << S_IBYTES)) ||
        (why = compile_new(g, p->x.s[S_ILEN], p->x.s[S_IBYTES]))) return why;
    /* The tests, from the fastest to the slowest: raw lines and templates, then the values. */
    int raw = 0, strings[TERMS]; u8 need[TERMS] = { 0 };
    for (Cur r = p->x.s[S_RLEN], q = p->x.s[S_RBYTES]; !raw && r.p < r.e; q.p += v) { if (!vint(&r, &v) || v > left(&q)) return damaged; raw = agrees_all(g, q.p, v); }
    Cur c = p->x.s[S_TTAB];
    if (!vint(&c, &nt) || nt > left(&c)) return damaged;
    for (n = nt; n; n--) {
        if (!vint(&c, &v) || v >= g->d.ts.n) return damaged;
        int k = 0;
        while (k < nlook && g->look[k].res[v]) k++;
        if (k == nlook) for (k = 0; k < nlook; k++) need[k] |= g->look[k].res[v];   /* if not, no line has all terms */
    }
    int possible = 1;
    for (int k = 0; k < nlook; k++) {
        const Look *q = g->look + k;
        strings[k] = need[k] & STR && q->inline_special;
        if (possible && need[k] & STR && q->nspecial && !strings[k]) {
            /* This stream has the string IDs, and also the sizes of the value tables. An error here is only some more work. */
            if ((why = part_streams(p, 1u << S_SREF))) return why;
            for (c = p->x.s[S_SREF]; c.p < c.e && !strings[k];) { if (!vint(&c, &v)) return damaged; strings[k] = v < q->nstr && q->special[v]; }
        }
        possible &= strings[k] || need[k] & (YES | TEXT | ADDR);
    }
    if (!forced && !raw && !possible) return NULL;
    if ((why = part_open(p))) return why;
    /* Select the lines, for one term after the other. */
    u8 *sure = NULL; u64 *sel = NULL, *keep = NULL; const size_t words = (size_t)p->nrow / 64 + 1;
    for (int k = 0; k < nlook && possible; k++) {
        Look *q = g->look + k; const Term *t = q->t; int hit = 0;
        if (need[k] & ADDR && t->type != F_STR && (why = part_match(p, t->type, t->val, t->num, &hit))) return why;
        if (!strings[k] && !hit && !(need[k] & (YES | TEXT)) && !(need[k] & ADDR && t->type == F_STR)) {
            if (!forced && !raw) return NULL;
            possible = 0;
            break;
        }
        if (!k) {
            if ((why = part_select(p))) return why;
            if (!mem_room(&d->q, &g->marks, 2 * (nt + 1)) || (nlook > 1 && !mem_room(&d->q, &g->keep, words * 8))) return full;
            sure = g->marks.p; memset(sure, 1, nt + 1);
            sel = p->sel.p; keep = g->keep.p;
        } else { memcpy(keep, sel, words * 8); memset(sel, 0, words * 8); }
        if ((why = select_lines(g, q, hit, strings[k], sure + nt + 1, sure))) return why;
        if (k) for (size_t i = 0; i < words; i++) sel[i] &= keep[i];
        if (!forced && !raw && next_bit(sel, 0, p->nrow) == p->nrow) return NULL;
    }
    if (!possible || !sure) {                              /* only raw lines, or parts of lines */
        if ((why = part_select(p))) return why;
        if (!mem_room(&d->q, &g->marks, 2 * (nt + 1))) return full;
        sure = g->marks.p; sel = p->sel.p; memset(sure, 0, nt + 1);
    }
    Local *loc = d->loc.p;
    sure[0] = 1;                                           /* agrees_all was the test */
    c = p->x.s[S_RLEN]; Cur q = p->x.s[S_RBYTES];
    for (u32 r = 0; raw && r < loc[0].cnt; r++, q.p += v) { if (!vint(&c, &v) || v > left(&q)) return damaged; if (agrees_all(g, q.p, v)) set_bit(sel, r); }
    if (forced) {                                          /* part of a line: write_lines compares the full line */
        const u8 *t1 = p->x.s[S_TID].p; const u32 *t4 = p->wide ? d->tid.p : NULL, last = j->lines - 1;
        if (g->cont) set_bit(sel, loc[t4 ? t4[0] : t1[0]].row0);
        if (j->no_nl) { const Local *l = loc + (t4 ? t4[last] : t1[last]); set_bit(sel, (u64)l->row0 + l->cnt - 1); }
        memset(sure, 0, nt + 1);
    }
    if (next_bit(sel, 0, p->nrow) == p->nrow) return NULL;
    if (show == SHOW_SUMMARY) {
        if (!mem_room(&d->q, &g->tally, (nt + 1) * sizeof(Tally))) return full;
        memset(g->tally.p, 0, (nt + 1) * sizeof(Tally)); g->tallied = (u32)nt + 1;
    }
    if (show != SHOW_LINES && !forced) {
        if ((why = count_sure(g, sure))) return why;
        if (next_bit(sel, 0, p->nrow) == p->nrow) return NULL;
    }
    if ((why = part_values(p))) return why;
    return write_lines(g, sure);
}
/* ---- the contents of a block, for the index ---- */
/* The place of a value in the hash table. It contains 0, or 1 plus its number. */
static u32 *seen_at(Search *g, u64 hash, const void *v, size_t n, size_t (*get)(const Search *, u32, const u8 **)) {
    u32 h = (u32)hash & (g->nseen - 1);
    for (const u8 *p; g->seen[h]; h = (h + 1) & (g->nseen - 1)) if (get(g, g->seen[h] - 1, &p) == n && (!n || !memcmp(p, v, n))) break;
    return g->seen + h;
}
static size_t get_addr(const Search *g, u32 i, const u8 **p) { *p = (u8 *)((Addr *)g->got.addr.p + i); return offsetof(Addr, block); }
static size_t get_string(const Search *g, u32 i, const u8 **p) { const u32 *v = (u32 *)g->got.slen.p + 2 * (size_t)i; *p = g->got.sbytes.p + v[1]; return v[0]; }
/* Makes room for one more than n values. 0 also makes the table empty. */
static void seen_room(Search *g, u32 n, size_t (*get)(const Search *, u32, const u8 **)) {
    if (n && 2 * n + 2 < g->nseen) return;
    if (n || !g->nseen) { g->nseen = g->nseen ? 2 * g->nseen : 1024; g->seen = xrealloc(g->seen, g->nseen * sizeof *g->seen); }
    memset(g->seen, 0, g->nseen * sizeof *g->seen);
    for (u32 i = 0; i < n; i++) { const u8 *p; const size_t k = get(g, i, &p); *seen_at(g, hash_bytes(p, k), p, k, get) = i + 1; }
}
static void gather_addr(void *to, u8 ty, u64 hi, u64 lo) {
    Search *g = to; Buf *b = &g->got.addr; const Addr a = { hi, lo, ty, 0 }; const u32 n = (u32)(b->n / sizeof a); const size_t k = offsetof(Addr, block);
    if (g->full || (n && !memcmp(b->p + b->n - sizeof a, &a, k))) return;
    if (n) seen_room(g, n, get_addr);
    u32 *at = seen_at(g, hash_bytes((const u8 *)&a, k), &a, k, get_addr);
    if (*at) return;
    const u32 cost = addr_width(ty) == 16 ? 16 : 4;
    if (cost > g->room) { g->full = 1; return; }
    g->room -= cost; *at = n + 1;
    buf_put(b, &a, sizeof a);
}
static void clear_gather(Gather *a) { a->flags = 0; a->tmpl.n = a->str.n = a->addr.n = a->slen.n = a->sbytes.n = 0; }
static const char *gather_block(Search *g) {
    Job *j = &g->j; Part *p = &g->p; Dec *d = &j->dec; Gather *a = &g->got; const char *why; u64 n, v; const u32 share = g->h->share;
    d->k = g->d;
    p->j = j; p->d = d; p->z = j->z; p->loaded = p->narena = p->ncol = 0;
    if ((why = part_streams(p, 1u << S_TTAB | 1u << S_RLEN | 1u << S_ILEN | 1u << S_IBYTES | 1u << S_SREF))) return why;
    /* New entries are not in the dictionary copy, and the other two have text that can be a part of a line. */
    if (g->cont || j->no_nl || g->adds || left(&p->x.s[S_RLEN])) { a->flags = IX_EXAMINE; return NULL; }
    Cur c = p->x.s[S_TTAB], b;
    if (!vint(&c, &n) || n > left(&c)) return damaged;
    while (n--) { if (!vint(&c, &v) || v >= g->d.ts.n) return damaged; const u32 id = (u32)v; buf_put(&a->tmpl, &id, 4); }
    if (!mem_room(&d->q, &g->flags, ((size_t)g->d.ns / 64 + 1) * 8)) return no_memory;
    memset(g->flags.p, 0, ((size_t)g->d.ns / 64 + 1) * 8);
    for (c = p->x.s[S_SREF]; c.p < c.e;) {                 /* with the sizes of the tables, as in search_block */
        if (!vint(&c, &v)) return damaged;
        if (v < g->d.ns && !bit(g->flags.p, v)) { const u32 id = (u32)v; set_bit(g->flags.p, v); buf_put(&a->str, &id, 4); }
    }
    /* The inline strings, one time each. slen: pairs of a length and a place at this time. */
    seen_room(g, 0, get_string);
    u32 ns = 0;
    for (c = p->x.s[S_ILEN], b = p->x.s[S_IBYTES]; c.p < c.e; b.p += n) {
        if (!vint(&c, &n) || n > left(&b)) return damaged;
        if (ns) seen_room(g, ns, get_string);
        u32 *at = seen_at(g, hash_bytes(b.p, n), b.p, n, get_string);
        if (*at) continue;
        const u32 pair[2] = { (u32)n, (u32)a->sbytes.n };
        *at = ++ns;
        buf_put(&a->slen, pair, 8); buf_put(&a->sbytes, b.p, n);
        if (share && a->sbytes.n + ns > j->len / share) { clear_gather(a); a->flags = IX_EXAMINE; return NULL; }
    }
    u32 *len = (u32 *)a->slen.p;
    for (u32 i = 0; i < ns; i++) len[i] = len[2 * (size_t)i];
    a->slen.n = (size_t)ns * 4;
    if ((why = part_open(p))) return why;
    seen_room(g, 0, get_addr);
    g->full = 0; g->room = share ? j->len / share : UINT64_MAX;
    part_addresses(p, gather_addr, g);
    if (g->full) { a->flags |= IX_NO_ADDR; a->addr.n = 0; }
    return NULL;
}
static const char *log_block(Search *g) {
    const char *why = g->h->show == SHOW_INDEX ? gather_block(g) : search_block(g);
    return why && g->j.dec.q.full ? "a block needs too much memory. Refer to --memory" : why;
}

/* ---- the blocks of a file ---- */
static const char not_complete[] = "the file is not complete", no_read[] = "cannot read the source", bad_header[] = "bad block header";
static const char *add_entries(Search *g, u32 maxd) {
    Job *j = &g->j; Dict *d = &g->d;
    const char *why = streams(j->z, j->pay.p, j->len, j->ns, j->limit, DICT_STREAMS, d->max_dict, &g->dq, &g->dmem, j->s);
    if (!why) { dict_room(d, j->s, 1); why = dict_add(d, j->s); }
    return why == dict_large && maxd > d->max_dict ? "the dictionary needs too much memory. Refer to --memory" : why;
}
/* The totals in the END block. */
static int totals_ok(const Shared *h, const Job *j) {
    const u8 *p = j->pay.p;
    return !j->ns && j->len == END_PAYLOAD && ld64(p) == h->size && ld64(p + 8) == h->lines && ld64(p + 16) == h->blocks && ld64(p + 24) == h->dict_at;
}
/* Examines the header of a LOG or PLAIN block, and goes after it. */
static const char *count_block(Shared *h, Job *j) {
    if (h->dict_at) return "bad block sequence";
    h->size += j->raw; h->lines += j->lines; h->blocks++;
    h->cont = j->type == B_PLAIN || j->no_nl;              /* the end of a PLAIN block is not known here */
    return NULL;
}
static const char *do_block(Search *g) {
    Job *j = &g->j; const char *why;
    if (j->type == B_LOG) return log_block(g);
    if (g->h->show == SHOW_INDEX) { g->got.flags = IX_EXAMINE; return NULL; }
    for (u32 i = 0; i < j->ns; i++) if (((const u8 *)j->pay.p)[i * DIR_ENT] != S_RBYTES) return "bad PLAIN block";
    if ((why = streams(j->z, j->pay.p, j->len, j->ns, j->limit, 1u << S_RBYTES, UINT64_MAX, &j->dec.q, &j->arena, j->s))) return why;
    if (left(&j->s[S_RBYTES]) != j->raw) return "bad PLAIN block";
    return plain_block(g);
}

/* ---- all blocks, with threads ---- */
/* Reads by position. Returns NULL if it got n bytes. */
static const char *read_from(Shared *h, void *file, void *p, size_t n, u64 at) {
#ifdef _WIN32
    if (file) { const long long r = win_read_at(file, p, n, at); return r < 0 ? no_read : (size_t)r == n ? NULL : not_complete; }
#else
    (void)file;
    const int fd = fileno(h->in);
    if (fd >= 0) {
        for (size_t r = 0; r < n;) { const ssize_t k = pread(fd, (u8 *)p + r, n - r, (off_t)(at + r)); if (k < 0 && errno == EINTR) continue; if (k <= 0) return k ? no_read : not_complete; r += (size_t)k; }
        return NULL;
    }
#endif
    pthread_mutex_lock(&h->io);
    const char *why = fseeko(h->in, (off_t)at, SEEK_SET) ? no_read : fread(p, 1, n, h->in) == n ? NULL : ferror(h->in) ? no_read : not_complete;
    pthread_mutex_unlock(&h->io);
    return why;
}
static const char *read_at(Search *g, void *p, size_t n, u64 at) { return read_from(g->h, g->file, p, n, at); }
/* The next LOG or PLAIN block, without its payload. The caller holds rd. Sets h->end if there is none.
   The dictionary copy does not have the entries that the last LOG block adds. Thus only one block can have such entries. */
static const char *next_block(Search *g) {
    Shared *h = g->h; Job *j = &g->j; const Dict *d = &h->base->d; u8 b[HEAD]; const char *why;
    for (;; h->num++) {
        if (h->hdr) { if (h->num >= h->nhdr) return not_complete; memcpy(b, h->hdr + (size_t)h->num * HEAD, HEAD); }
        else if ((why = read_at(g, b, sizeof b, h->start + h->at))) return why;
        if (h->maker) buf_put(&h->heads, b, HEAD);
        if ((why = block_header(b, h->maxb, j))) return why;
        if (j->num != h->num) return bad_header;
        const u64 at = h->at;
        g->at = h->start + at + BLOCK_HDR; h->at += BLOCK_HDR + (u64)j->len;
        if (j->type == B_DICT) { if (!h->dict_at) h->dict_at = at; continue; }   /* read_dict examined it */
        if (j->type == B_END) {
            if (!mem_room(&g->dq, &g->dmem, j->len + 1)) return no_memory;
            if ((why = read_at(g, g->dmem.p, j->len, g->at))) return why;
            const Mem pay = j->pay;
            j->pay = g->dmem;
            const int good = j->paysum == checksum(j->pay.p, j->len) && totals_ok(h, j);
            j->pay = pay; h->end = 1;
            return good ? NULL : "the totals at the end are not correct";
        }
        g->adds = j->type == B_LOG && j->t0 == d->ts.n && j->s0 == d->ns && j->ns && 1u << (b[BLOCK_HDR] & 31) & DICT_STREAMS;
        /* An incorrect index can hide lines, but it must not join parts of different lines, or hide new entries. */
        if (h->skip && h->skip[h->blocks] && j->type == B_LOG && !j->no_nl && !h->cont && !g->adds) {
            h->f->skipped++;
            if ((why = count_block(h, j))) return why;
            continue;
        }
        g->cont = h->cont;
        h->num++;
        /* A PLAIN block after the new entries counts them in its header, but does not use them. */
        if (h->added ? j->type == B_LOG : j->t0 > d->ts.n || j->s0 > d->ns) return "a block is missing";
        h->added |= g->adds;
        return count_block(h, j);
    }
}
/* The state of a thread before a block that has all its entries in the dictionary copy. */
static void copy_base(Search *g) {
    const Search *b = g->h->base;
    if (g->own_dict == 2) dict_free(&g->d);
    g->d = b->d; g->own_dict = 0;
    for (int i = 0; i < g->h->nlook; i++) {
        Look *q = g->look + i; const Look *a = b->look + i;
        if (q->cstr) free(q->special);
        if (!q->t) q->t = term_copy(a->t);
        q->nres = q->cres = a->nres; q->res = xrealloc(q->res, q->cres); if (q->cres) memcpy(q->res, a->res, q->cres);
        q->special = a->special; q->nstr = a->nstr; q->cstr = 0; q->nspecial = a->nspecial;
        q->before = a->before; q->after = a->after; q->from = set_id(q->t, &q->t->text, q->before);
    }
}
static void *copy(const void *p, size_t n) { void *q = xrealloc(NULL, n); if (n) memcpy(q, p, n); return q; }
/* Adds the entries of the block. Usually there is space for them after those of base. No other thread reads there, and no
   other block adds entries. If not, this thread gets a copy. */
static const char *add_own(Search *g) {
    Job *j = &g->j; Dict *d = &g->d;
    const char *why = streams(j->z, j->pay.p, j->len, j->ns, j->limit, DICT_STREAMS, d->max_dict, &g->dq, &g->dmem, j->s);
    if (why) return why;
    g->own_dict = 1;
    if (!dict_room(d, j->s, 0)) {
        d->ts.cap = d->ts.n; d->ts.opcap = d->ts.nop; d->ts.def.cap = d->ts.def.n; d->sbytes.cap = d->sbytes.n; d->scap = d->ns + 1;
        d->ts.t = copy(d->ts.t, d->ts.cap * sizeof *d->ts.t); d->ts.ops = copy(d->ts.ops, d->ts.opcap * sizeof *d->ts.ops);
        d->ts.def.p = copy(d->ts.def.p, d->ts.def.n); d->sbytes.p = copy(d->sbytes.p, d->sbytes.n); d->soff = copy(d->soff, d->scap * sizeof *d->soff);
        g->own_dict = 2;
        dict_room(d, j->s, 1);
    }
    return dict_add(d, j->s);
}
static const char *work(Search *g) {
    Job *j = &g->j; const char *why;
    start_block(g);
    if (!mem_room(&j->dec.q, &j->pay, (size_t)j->len + 1)) return no_memory;
    if ((why = read_at(g, j->pay.p, j->len, g->at))) return why;
    if (j->paysum != checksum(j->pay.p, j->len)) return "a block has damage";
    if (g->own_dict) copy_base(g);
    if (g->adds && (why = add_own(g))) return why;
    return do_block(g);
}
static void *thread(void *p) {
    Shared *h = p;
    Search *g = calloc(1, sizeof *g);
    if (!g || !(g->j.z = ZSTD_createDCtx())) die_oom();
    dec_init(&g->j.dec); g->j.dec.q.pool = &h->ahead;
    g->h = h;
#ifdef _WIN32
    g->file = win_reader(_fileno(h->in));
#endif
    for (;;) {
        pthread_mutex_lock(&h->rd);
        const char *why = h->end ? NULL : next_block(g);
        if (why) h->end = 1;                               /* the blocks before the error are good */
        else if (h->end) { pthread_mutex_unlock(&h->rd); break; }
        g->j.seq = h->seq++;
        /* Each thread starts two more, but the first one starts only one, so that a small file does not start many. */
        for (int i = h->seq > 1 ? 2 : 1; i && !h->end && h->nthread < (u32)h->threads - 1 && !pthread_create(h->thread + h->nthread, NULL, thread, h); i--) h->nthread++;
        pthread_mutex_unlock(&h->rd);
        if (!g->look[0].t) copy_base(g);
        Quota *q = &g->j.dec.q;
        if (why) start_block(g); else why = work(g);
        if (why && q->full) {                              /* start again, with the memory for the block that has the turn */
            wait_turn(g);
            drop(g); *q = (Quota){ .pool = &h->own };
            why = work(g);
            if (why && q->full) why = no_memory;
        }
        end_block(g, why);
    }
    drop(g); dec_free(&g->j.dec); ZSTD_freeDCtx(g->j.z);
#ifdef _WIN32
    if (g->file) win_reader_end(g->file);
#endif
    free(g->dmem.p);
    for (int i = 0; i < h->nlook; i++) { Look *q = g->look + i; term_free(q->t); free(q->res); if (q->cstr) free(q->special); }
    if (g->own_dict == 2) dict_free(&g->d);
    buf_free(&g->got.tmpl); buf_free(&g->got.str); buf_free(&g->got.addr); buf_free(&g->got.slen); buf_free(&g->got.sbytes); free(g->seen);
    free(g);
    return NULL;
}
static void all_blocks(Search *g) {
    Shared *h = g->h;
    h->base = g;
    thread(h);
    for (u32 i = 0;; i++) {                                /* a thread can start one more before its end */
        pthread_mutex_lock(&h->rd);
        const int more = i < h->nthread;
        pthread_mutex_unlock(&h->rd);
        if (!more) break;
        pthread_join(h->thread[i], NULL);
    }
}

/* ---- one block after the other ---- */
static const char *read_block(Search *g, u32 maxb) {
    u8 b[BLOCK_HDR]; Job *j = &g->j; FILE *in = g->h->in; const char *why;
    if (source_read(b, BLOCK_HDR, in) != BLOCK_HDR) return ferror(in) ? no_read : not_complete;
    if ((why = block_header(b, maxb, j))) return why;
    if (!mem_room(&j->dec.q, &j->pay, (size_t)j->len + 1)) return no_memory;
    if (source_read(j->pay.p, j->len, in) != j->len) return ferror(in) ? no_read : not_complete;
    return j->paysum == checksum(j->pay.p, j->len) ? NULL : "a block has damage";
}

/* Reads the dictionary copy at the end of the file, so that the templates are known before the first block. If this is
   not possible, for example in a pipe or with two files end to end, the entries come from each block, and only one
   thread does the search. at: after the header. */
static int read_dict(Search *g, off_t at, u32 maxb, u32 maxd) {
    u8 e[BLOCK_HDR + END_PAYLOAD]; Job *j = &g->j; FILE *in = g->h->in; int good = 0;
    if (at < 0 || fseeko(in, 0, SEEK_END)) { clearerr(in); return 0; }
    const off_t end = ftello(in) - (off_t)sizeof e;
    if (end >= at && !fseeko(in, end, SEEK_SET) && fread(e, 1, sizeof e, in) == sizeof e && !block_header(e, maxb, j) &&
        j->type == B_END && j->paysum == checksum(e + BLOCK_HDR, END_PAYLOAD)) {
        const u64 d = ld64(e + BLOCK_HDR + 24);
        if (!d) {                                          /* no copy: no block uses entries of an earlier block */
            u64 b = (u64)at;                               /* the END block can be that of a second file: go to it from header to header */
            while (b < (u64)end && !fseeko(in, (off_t)b, SEEK_SET) && fread(e, 1, BLOCK_HDR, in) == BLOCK_HDR && !block_header(e, maxb, j) && j->type < B_DICT) b += BLOCK_HDR + (u64)j->len;
            good = b == (u64)end;
        }
        if (d >= FILE_HDR && d < (u64)end && !fseeko(in, (off_t)d + at - FILE_HDR, SEEK_SET)) {
            while (!read_block(g, maxb) && j->type == B_DICT && j->t0 == g->d.ts.n && j->s0 == g->d.ns && !add_entries(g, maxd)) {}
            good = j->type == B_END && ftello(in) == end + (off_t)sizeof e;
        }
    }
    clearerr(in);
    return fseeko(in, at, SEEK_SET) ? -1 : good;
}

/* Reads all block headers, and compares them with those of the index. Without this, the index of a different file could
   hide lines: two small files can have the same size and the same totals.
   The index has the size of each block, so that many threads can read. On a disk, the time is that of the small reads. */
typedef struct { Shared *h; const u64 *at; u8 *to; u32 n; const char *why; } Heads;
static void *some_heads(void *p) {
    Heads *t = p; void *file = NULL;
#ifdef _WIN32
    file = win_reader(_fileno(t->h->in));
#endif
    for (u32 i = 0; i < t->n && !t->why; i++) t->why = read_from(t->h, file, t->to + (size_t)i * HEAD, HEAD, t->h->start + t->at[i]);
#ifdef _WIN32
    if (file) win_reader_end(file);
#endif
    return NULL;
}
enum { READERS = 32, HEADS_EACH = 64 };                    /* the limit for the threads, and the fewest headers for one */
static const char *read_heads(Search *g, Cur *t) {
    Shared *h = g->h; Job *j = &g->j; const Index *x = h->index; const char *why = NULL; u64 n, v, at = FILE_HDR; u32 blocks = 0;
    static const char other[] = "the index is not from this file", bad[] = "the index has damage";
    if (fseeko(h->in, 0, SEEK_END)) return no_read;
    if ((u64)ftello(h->in) - h->start != x->size) return other;
    if (!vint(t, &n) || !n || n > left(t) || n > x->size / BLOCK_HDR) return bad;
    if (n > h->most / HEAD) return "the index needs too much memory. Refer to --memory";
    u64 *pos = malloc((size_t)n * sizeof *pos); u8 *b = malloc((size_t)n * HEAD);
    if (!pos || !b) die_oom();
    for (u32 i = 0; i < n && !why; i++) { pos[i] = at; if (!vint(t, &v) || v > UINT32_MAX) why = bad; else at += BLOCK_HDR + v; }
    if (!why && at != x->size) why = other;
    if (!why) {
        Heads part[READERS]; pthread_t id[READERS]; int on[READERS] = { 0 };
        u32 k = h->threads > 1 ? 4 * (u32)h->threads : 1;  /* these threads only wait for the disk */
        if (k > READERS) k = READERS;
        if (k > n / HEADS_EACH + 1) k = (u32)n / HEADS_EACH + 1;
        for (u32 i = 0; i < k; i++) {
            const u32 a = (u32)(n * i / k);
            part[i] = (Heads){ h, pos + a, b + (size_t)a * HEAD, (u32)(n * (i + 1) / k) - a, NULL };
            if (i) on[i] = !pthread_create(id + i, NULL, some_heads, part + i);
        }
        for (u32 i = 0; i < k; i++) if (!on[i]) some_heads(part + i);
        for (u32 i = 0; i < k; i++) { if (on[i]) pthread_join(id[i], NULL); if (!why) why = part[i].why; }
    }
    for (u32 i = 0; i < n && !why; i++) {
        if ((why = block_header(b + (size_t)i * HEAD, h->maxb, j))) break;
        if (pos[i] + BLOCK_HDR + j->len != (i + 1 < n ? pos[i + 1] : x->size) || (j->type == B_END) != (i + 1 == n)) why = other;
        blocks += j->type == B_LOG || j->type == B_PLAIN;
    }
    if (!why && (blocks != x->blocks || checksum(b, (size_t)n * HEAD) != x->heads)) why = other;
    free(pos);
    if (why) { free(b); return why; }
    h->hdr = b; h->nhdr = (u32)n;
    return NULL;
}
/* Finds the blocks that can have a result, with the tests that search_block does first. For the blocks that it does not
   reject, the search does all tests again, so an address or string in the wrong list costs only time. */
static const char *use_index(Search *g) {
    Shared *h = g->h; Index *x = h->index; const u32 nb = x->blocks; const char *why; const int n = h->nlook; Cur t, s, i, none = { NULL, NULL }, len; u64 v;
    static const char bad[] = "the index has damage";
    if (x->ntmpl != g->d.ts.n || x->nstr != g->d.ns) return "the index is not from this file";
    if ((why = index_section(x, IX_TMPL, &t)) || (why = read_heads(g, &t)) || (why = index_section(x, IX_INLINE, &i))) return why;
    if (left(&t) < nb || x->ninl > x->size) return bad;    /* each string uses more than one byte of the .lgm file */
    /* The strings of the blocks can also change the results of the templates. */
    len.p = i.p;
    u64 size = 0;
    for (u32 k = 0; k < x->ninl; k++) { if (!vint(&i, &v) || v > x->raw[IX_INLINE]) return bad; size += v; }
    len.e = i.p;
    if (size > left(&i)) return bad;
    const Cur bytes = { i.p, i.p + size }; i.p += size;
    if ((why = compile_new(g, len.p < len.e ? len : none, bytes))) return why;
    /* need: the results of the templates of each block. there: ADDR and STR, if the block has the address or a string. */
    u8 *need = calloc((size_t)nb + 1, (size_t)n * 2), *there = need + ((size_t)nb + 1) * (size_t)n, *mark = calloc((size_t)nb + 1, 1);
    if (!need || !mark) die_oom();
    const u8 *flags = t.p; t.p += nb;
    int strings = 0;
    for (u32 k = 0; k < x->ntmpl && !why; k++) {
        int a = 0;
        while (a < n && g->look[a].res[k]) a++;
        const Cur list = t;
        if (!index_list(&t, nb, NULL, 0)) { why = bad; break; }
        if (a == n) for (a = 0; a < n; a++) { Cur c = list; index_list(&c, nb, need + ((size_t)nb + 1) * (size_t)a, g->look[a].res[k]); strings |= g->look[a].res[k] & STR; }
    }
    if (strings && !why && !(why = index_section(x, IX_STR, &s))) {
        for (u32 k = 0; k < x->nstr && !why; k++) {
            const Cur list = s;
            if (!index_list(&s, nb, NULL, 0)) { why = bad; break; }
            for (int a = 0; a < n; a++) if (g->look[a].special[k]) { Cur c = list; index_list(&c, nb, there + ((size_t)nb + 1) * (size_t)a, STR); }
        }
        const u8 *p = bytes.p;
        for (u32 k = 0; k < x->ninl && !why; k++, p += v) {
            const Cur list = i;
            if (!vint(&len, &v) || !index_list(&i, nb, NULL, 0)) { why = bad; break; }
            for (int a = 0; a < n; a++) { int is; after_string(g->look + a, p, v, &is); if (is) { Cur c = list; index_list(&c, nb, there + ((size_t)nb + 1) * (size_t)a, STR); } }
        }
    }
    for (int a = 0; a < n && !why; a++) {
        const Term *q = g->look[a].t; const u8 *w = need + ((size_t)nb + 1) * (size_t)a; u8 *o = there + ((size_t)nb + 1) * (size_t)a; u8 any = 0;
        for (u32 b = 0; b < nb; b++) { any |= w[b]; if (q->type == F_STR || flags[b] & IX_NO_ADDR) o[b] |= ADDR; }   /* a number is not in the index */
        if (q->type == F_STR || !(any & ADDR)) continue;
        Addr f = { 0, q->num, q->type, 0 };
        if (addr_width(q->type) == 16) { f.hi = f.lo = 0; for (int k = 0; k < 8; k++) { f.hi = f.hi << 8 | q->val[k]; f.lo = f.lo << 8 | q->val[8 + k]; } }
        why = index_find(x, &f, o, ADDR);
    }
    for (u32 b = 0; b < nb && !why; b++) {
        int all = 1;
        for (int a = 0; a < n; a++) { const u8 w = need[((size_t)nb + 1) * (size_t)a + b]; all &= w & (YES | TEXT) || w & there[((size_t)nb + 1) * (size_t)a + b]; }
        mark[b] = !all && !(flags[b] & IX_EXAMINE);
    }
    free(need);
    if (why) { free(mark); return why; }
    h->skip = mark;
    return NULL;
}

/* One logami file. *more: another one can follow. */
static const char *one_file(Search *g, int first, int *more) {
    u8 b[FILE_HDR]; u32 maxt, maxd; const char *why;
    Shared *h = g->h; Job *j = &g->j;
    const size_t r = source_read(b, FILE_HDR, h->in);
    if (!r && !first && !ferror(h->in)) { *more = 0; return NULL; }
    if (r != FILE_HDR || memcmp(b, lgm_magic, 8)) return first ? "not a logami file" : "unknown data after the end of the file";
    if ((why = file_header(b, &h->maxb, &maxt, &maxd))) return why;
    const u32 room = dict_part(h->mem);
    h->at = FILE_HDR; h->dict_at = h->size = h->lines = h->blocks = 0; h->num = 0;
    dict_init(&g->d, maxt, maxd < room ? maxd : room);
    const off_t at = first ? ftello(h->in) : -1;
    const int k = first ? read_dict(g, at, h->maxb, maxd) : 0;
    if (k < 0) return no_read;
    if (!k) { dict_free(&g->d); dict_init(&g->d, maxt, maxd < room ? maxd : room); }
    /* The results are for one dictionary. */
    for (int i = 0; i < h->nlook; i++) {
        Look *q = g->look + i; Term *t = q->t;
        sets_free(&t->tmpl); sets_init(t, &t->tmpl);
        free(t->memo); free(t->memo_to); t->memo = NULL; t->memo_to = NULL; t->nmemo = t->memos = 0;
        q->nres = q->nstr = q->nspecial = 0; q->after = (Set){ { 0 } }; q->before = t->context; q->from = set_id(t, &t->text, q->before);
    }
    h->sum0 = h->nsum;
    if (k) {
        const Cur none = { NULL, NULL };
        h->start = (u64)at - FILE_HDR; *more = 0;
        if (h->index && !h->f->note) h->f->note = use_index(g);
        if (!h->skip) { free(h->hdr); h->hdr = NULL; }
        if ((why = compile_new(g, none, none))) return why;
        drop(g);
        h->ntmpl = g->d.ts.n; h->nstr = g->d.ns;
        all_blocks(g);
    } else if (h->maker) return "an index needs one complete file. A pipe, or files end to end, cannot have an index";
    else for (;; h->num++) {
        if (h->index && !h->f->note) h->f->note = "the index is not from this file";
        if ((why = read_block(g, h->maxb))) return why;
        if (j->num != h->num) return bad_header;
        const u64 block = h->at;
        h->at += BLOCK_HDR + (u64)j->len;
        if (j->type == B_END) { if (!totals_ok(h, j)) return "the totals at the end are not correct"; break; }
        if (j->type == B_DICT) { if (!h->dict_at) h->dict_at = block; continue; }
        if (j->t0 != g->d.ts.n || j->s0 != g->d.ns) return "a block is missing";
        g->cont = h->cont;
        if ((why = count_block(h, j)) || (j->type == B_LOG && (why = add_entries(g, maxd)))) return why;
        j->seq = h->seq++;
        start_block(g);
        end_block(g, do_block(g));
        if (h->why) break;
    }
    h->f->in += h->size; h->f->lines += h->lines; h->f->blocks += h->blocks; h->f->out += h->at;
    return h->why;
}

static int search_all(FILE *in, FILE *out, Term *const *t, int n, int show, int threads, u64 mem, FILE *index, u32 share, FindStats *f, char err[256]) {
    Shared *h = calloc(1, sizeof *h); Search *g = calloc(1, sizeof *g);
    const char *why = NULL; int more = 1; Index x;
    if (!h || !g || !(g->j.z = ZSTD_createDCtx())) die_oom();
    memset(f, 0, sizeof *f);
    h->in = in; h->out = out; h->f = f; h->threads = threads; h->mem = mem;
    h->own.max = h->ahead.max = h->most = block_part(mem);
    pthread_mutex_init(&h->rd, NULL); pthread_mutex_init(&h->io, NULL); pthread_mutex_init(&h->mu, NULL); pthread_cond_init(&h->cv, NULL);
    h->nlook = n; h->show = show;
    g->h = h;
    /* The addresses first, because their test is the fastest. */
    for (int k = 0, at = 0; k < 2; k++) for (int i = 0; i < n; i++) if ((t[i]->type == F_STR) == k) g->look[at++].t = t[i];
    dec_init(&g->j.dec); g->j.dec.q.pool = &h->own;
    if (index) { h->index = &x; f->note = index_open(&x, index, h->most); }
    if (show == SHOW_INDEX) { h->maker = index_new(); h->share = share; }
    for (int first = 1; more && !why; first = 0) { why = one_file(g, first, &more); dict_free(&g->d); }
    if (!why) { add_part(g, NULL, 0, 1); why = h->why; }
    if (!why && show == SHOW_SUMMARY) why = sum_write(h);
    if (!why && h->maker) {
        Buf z = { 0 };
        buf_vint(&z, h->heads.n / HEAD);
        for (size_t i = 0; i < h->heads.n; i += HEAD) buf_vint(&z, ld32(h->heads.p + i + 16));      /* Job.len */
        why = index_write(h->maker, out, &z, h->at, checksum(h->heads.p, h->heads.n), h->ntmpl, h->nstr, &f->found);
        buf_free(&z);
    }
    index_free(h->maker); buf_free(&h->heads); free(h->hdr); free(h->skip);
    if (index) index_close(&x);
    for (u32 i = 0; i < h->nsum; i++) buf_free(&h->sum[i].text);
    free(h->sum);
    if (out && fflush(out) && !why) why = no_write;        /* the lines before an error are good */
    if (why) snprintf(err, 256, "%s", why);
    drop(g); dec_free(&g->j.dec); ZSTD_freeDCtx(g->j.z);
    pthread_mutex_destroy(&h->rd); pthread_mutex_destroy(&h->io); pthread_mutex_destroy(&h->mu); pthread_cond_destroy(&h->cv);
    free(g->dmem.p); buf_free(&h->part); for (int i = 0; i < n; i++) { free(g->look[i].res); free(g->look[i].special); }
    free(g); free(h);
    return why ? -1 : 0;
}
int lgm_search(FILE *in, FILE *out, Term *const *t, int n, int show, int threads, u64 mem, FILE *index, FindStats *f, char err[256]) {
    if (n < 1 || n > TERMS || show == SHOW_INDEX) abort();
    return search_all(in, out, t, n, show, threads, mem, index, 0, f, err);
}
int lgm_index(FILE *in, FILE *out, int threads, u64 mem, u32 share, FindStats *f, char err[256]) {
    hash_init();
    return search_all(in, out, NULL, 0, SHOW_INDEX, threads, mem, NULL, share, f, err);
}
