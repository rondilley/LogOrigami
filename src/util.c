/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Memory, checksum, character classes, and conversion of numbers and addresses to text. */
#include "lgm.h"
#include <stdlib.h>
#ifdef _WIN32
#include "win.h"
#else
#include <sys/mman.h>
#ifdef __GLIBC__
#include <limits.h>
#include <malloc.h>
#endif
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <sys/random.h>
#endif

void die_oom(void) { fputs("logami: not enough memory\n", stderr); exit(1); }

/* Large blocks: ask for large pages. Without them, the first use of each 4 KB page costs more time
   than the work on it. This is only advice, so an error is not important. */
/* The progress thread must not ask the system for the position in the file: on Windows, _telli64() can move it back while
   this thread reads, and then the same data comes two times. */
u64 source_at;
size_t source_read(void *p, size_t n, FILE *in) {
    const size_t r = fread(p, 1, n, in);
    __atomic_add_fetch(&source_at, r, __ATOMIC_RELAXED);
    return r;
}
void *xrealloc(void *p, size_t n) {
    p = realloc(p, n ? n : 1);
    if (!p) die_oom();
#ifdef MADV_HUGEPAGE
    const uintptr_t huge = (uintptr_t)2 << 20;
    if (n >= 2 * huge) {
        uintptr_t a = ((uintptr_t)p + huge - 1) & ~(huge - 1), b = ((uintptr_t)p + n) & ~(huge - 1);
        if (b > a) (void)madvise((void *)a, b - a, MADV_HUGEPAGE);
    }
#endif
    return p;
}

/* Makes the heap one time, with large pages, and keeps its memory. Otherwise the C library returns the large
   blocks to the system and gets them again, and each new 4 KB page costs a fault. The size is only address
   space: a page uses memory after the first write to it. Call it before the first thread starts. */
void mem_init(int threads, u32 block) {
#if defined __GLIBC__ && defined MADV_HUGEPAGE
    const size_t huge = (size_t)2 << 20, n = (size_t)((threads < 32 ? threads : 32) + 1) * 4 * block;
    if (!mallopt(M_MMAP_MAX, 0) || !mallopt(M_TRIM_THRESHOLD, INT_MAX) || !mallopt(M_ARENA_MAX, 1)) return;
    void *p = malloc(n);
    if (!p) return;                                        /* a limit of the system: use the usual way */
    uintptr_t a = ((uintptr_t)p + huge - 1) & ~(huge - 1), b = ((uintptr_t)p + n) & ~(huge - 1);
    if (b > a) (void)madvise((void *)a, b - a, MADV_HUGEPAGE);
    free(p);
#else
    (void)threads; (void)block;
#endif
}

/* The capacity is a multiple of 1/8 to 1/4 of its power of two. Thus a buffer from an earlier block is never smaller than a
   new one for the same request, and a block that does not fit alone also does not fit with old buffers. */
int mem_grow(Quota *q, Mem *m, size_t n) {
    size_t step = 64;
    while (step < n / 8) step *= 2;
    if (n > SIZE_MAX / 2) die_oom();
    n = (n + step - 1) & ~(step - 1);
    mem_drop(q, m);
    if (q->pool) {
        const u64 u = __atomic_add_fetch(&q->pool->used, n, __ATOMIC_RELAXED);
        if (u > q->pool->max) { __atomic_sub_fetch(&q->pool->used, n, __ATOMIC_RELAXED); q->full = 1; return 0; }
        q->held += n;
    }
    m->p = xrealloc(NULL, n); m->cap = n;
    return 1;
}
void mem_drop(Quota *q, Mem *m) {
    free(m->p);
    if (q->pool) { __atomic_sub_fetch(&q->pool->used, m->cap, __ATOMIC_RELAXED); q->held -= m->cap; }
    m->p = NULL; m->cap = 0;
}
void mem_trim(void) {
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

void buf_grow(Buf *b, size_t add) {
    if (add > SIZE_MAX / 2 - b->n) die_oom();
    size_t c = b->n + add;
    c += c / 2 + 64;
    b->p = xrealloc(b->p, c);
    b->cap = c;
}

void buf_free(Buf *b) { free(b->p); memset(b, 0, sizeof *b); }

u64 hash_seed, hash_mul = 0x9fb21c651e98df25u;
void hash_init(void) {
    u64 r[2];
    if (hash_seed) return;
    if (getentropy(r, sizeof r)) { hash_seed = (u64)(uintptr_t)&hash_seed; return; }
    hash_seed = r[0]; hash_mul = r[1] | (u64)1 << 63 | 1;  /* odd and large: each input bit goes to the high half */
}

/* XXH64 with seed 0. The zstd library of a system does not give this function to other programs. */
#define P1 0x9E3779B185EBCA87u
#define P2 0xC2B2AE3D27D4EB4Fu
#define P3 0x165667B19E3779F9u
#define P4 0x85EBCA77C2B2AE63u
#define P5 0x27D4EB2F165667C5u
static inline u64 rol(u64 v, int k) { return v << k | v >> (64 - k); }
static inline u64 xround(u64 h, u64 v) { return rol(h + v * P2, 31) * P1; }
static inline u64 xmerge(u64 h, u64 v) { return (h ^ xround(0, v)) * P1 + P4; }
u64 checksum(const void *data, size_t n) {
    const u8 *p = data;
    u64 h = P5;
    size_t k = n;
    if (n >= 32) {
        u64 a = P1 + P2, b = P2, c = 0, d = 0 - P1;
        for (; k >= 32; k -= 32, p += 32) {
            a = xround(a, ld64(p)); b = xround(b, ld64(p + 8)); c = xround(c, ld64(p + 16)); d = xround(d, ld64(p + 24));
        }
        h = rol(a, 1) + rol(b, 7) + rol(c, 12) + rol(d, 18);
        h = xmerge(xmerge(xmerge(xmerge(h, a), b), c), d);
    }
    h += n;
    for (; k >= 8; k -= 8, p += 8) h = rol(h ^ xround(0, ld64(p)), 27) * P1 + P4;
    if (k >= 4) { h = rol(h ^ ld32(p) * P1, 23) * P2 + P3; k -= 4; p += 4; }
    for (; k; k--, p++) h = rol(h ^ *p * P5, 11) * P1;
    h = (h ^ h >> 33) * P2;
    h = (h ^ h >> 29) * P3;
    return h ^ h >> 32;
}
#undef P1
#undef P2
#undef P3
#undef P4
#undef P5

#define DG(v) (C_DIGIT | C_WORD | C_HEXL | C_HEXU | (v))
#define HL(v) (C_WORD | C_HEXL | (v))
#define HU(v) (C_WORD | C_HEXU | (v))
#define W4 C_WORD, C_WORD, C_WORD, C_WORD
#define W16 W4, W4, W4, W4
const u8 cclass[256] = {
    ['0'] = DG(0), DG(1), DG(2), DG(3), DG(4), DG(5), DG(6), DG(7), DG(8), DG(9),
    ['A'] = HU(10), HU(11), HU(12), HU(13), HU(14), HU(15), W4, W4, W4, W4, W4,
    ['a'] = HL(10), HL(11), HL(12), HL(13), HL(14), HL(15), W4, W4, W4, W4, W4,
    [128] = W16, W16, W16, W16, W16, W16, W16, W16,
};

const u64 pow10tab[20] = { 1ull, 10ull, 100ull, 1000ull, 10000ull, 100000ull, 1000000ull, 10000000ull,
    100000000ull, 1000000000ull, 10000000000ull, 100000000000ull, 1000000000000ull, 10000000000000ull,
    100000000000000ull, 1000000000000000ull, 10000000000000000ull, 100000000000000000ull,
    1000000000000000000ull, 10000000000000000000ull };

static const char d100[201] =
    "0001020304050607080910111213141516171819202122232425262728293031323334353637383940414243444546474849"
    "5051525354555657585960616263646566676869707172737475767778798081828384858687888990919293949596979899";

/* Writes exactly w digits. v must be less than 10^w. */
u8 *decw_render(u8 *o, u64 v, unsigned w) {
    u8 *e = o + w, *p = e;
    if (w == 2) { memcpy(o, d100 + v * 2, 2); return e; }
    for (; v > UINT32_MAX; v /= 100) { p -= 2; memcpy(p, d100 + v % 100 * 2, 2); }
    u32 s = (u32)v;                                        /* a 32-bit division is faster */
    while (p - o >= 2) { u32 q = s / 100; p -= 2; memcpy(p, d100 + (s - q * 100) * 2, 2); s = q; }
    v = s;
    if (p != o) *o = (u8)('0' + v % 10);
    return e;
}

static inline unsigned dec_len(u64 v) {
    unsigned t = (unsigned)(64 - __builtin_clzll(v | 1)) * 1233 >> 12;
    return t + (v >= pow10tab[t]) + (v == 0);
}

u8 *dec_render(u8 *o, u64 v) {
    if (v < 10) { *o = (u8)('0' + v); return o + 1; }
    if (v < 100) { memcpy(o, d100 + v * 2, 2); return o + 2; }
    if (v < 10000) {
        const u32 a = (u32)v / 100, b = (u32)v % 100;
        if (a < 10) { *o = (u8)('0' + a); memcpy(o + 1, d100 + b * 2, 2); return o + 3; }
        memcpy(o, d100 + a * 2, 2); memcpy(o + 2, d100 + b * 2, 2); return o + 4;
    }
    return decw_render(o, v, dec_len(v));
}

/* Writes n as a size: "1.19 KB", or "512 B" if it is less than one unit. A maximum of SIZE_LEN bytes. */
void size_text(SizeText *t, u64 n, unsigned form) {
    static const u16 ten[] = { 1, 10, 100, 1000 };
    const u64 k = form & SIZE_1000 ? 1000 : 1024;
    u64 unit = k; unsigned u = 0;
    if (n < k) { *t = (SizeText){ n, 0, 0, 0, 0 }; return; }
    while (u < 4 && n / unit >= k) { unit *= k; u++; }
    if (!(form & SIZE_ROUND)) { for (unsigned i = u; i; i--) n /= k; unit = k; }   /* cut one time for each unit */
    u64 i = n / unit, r = n % unit;
    const unsigned d = (form & 7) < 4 ? form & 7 : i < 10 ? 2 : i < 100 ? 1 : 0;
    u64 f = (r * ten[d] + (form & SIZE_ROUND ? unit / 2 : 0)) / unit;              /* the sum is less than 2^61 */
    if (f == ten[d]) { f = 0; i++; }
    *t = (SizeText){ i, (u32)f, d, u + 1, !!(form & SIZE_I) };
}
u8 *size_render(u8 *o, u64 n, unsigned form) {
    SizeText t;
    size_text(&t, n, form);
    o = dec_render(o, t.whole);
    if (t.digits) { *o++ = '.'; o = decw_render(o, t.frac, t.digits); }
    *o++ = ' ';
    if (t.unit) *o++ = (u8)"KMGTP"[t.unit - 1];
    if (t.i) *o++ = 'i';
    *o++ = 'B';
    return o;
}

u8 *uuid_render(u8 *o, const u8 a[16], int upper) {
    const char *dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    for (u32 i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10) *o++ = '-';
        *o++ = (u8)dg[a[i] >> 4]; *o++ = (u8)dg[a[i] & 15];
    }
    return o;
}

u8 *hex_render(u8 *o, u64 v, unsigned w, int upper) {
    const char *dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (!w) w = (unsigned)(67 - __builtin_clzll(v | 1)) / 4;
    for (unsigned i = w; i--; v >>= 4) o[i] = (u8)dg[v & 15];
    return o + w;
}

/* The text of each octet with a '.' after it. */
#define O1(a) { '0' + (a), '.' }
#define O2(a, b) { '0' + (a), '0' + (b), '.' }
#define O3(h, a, b) { '0' + (h), '0' + (a), '0' + (b), '.' }
#define T2(a) O2(a, 0), O2(a, 1), O2(a, 2), O2(a, 3), O2(a, 4), O2(a, 5), O2(a, 6), O2(a, 7), O2(a, 8), O2(a, 9)
#define T3(h, a) O3(h, a, 0), O3(h, a, 1), O3(h, a, 2), O3(h, a, 3), O3(h, a, 4), O3(h, a, 5), O3(h, a, 6), O3(h, a, 7), O3(h, a, 8), O3(h, a, 9)
static const char octet[256][4] = {
    O1(0), O1(1), O1(2), O1(3), O1(4), O1(5), O1(6), O1(7), O1(8), O1(9),
    T2(1), T2(2), T2(3), T2(4), T2(5), T2(6), T2(7), T2(8), T2(9),
    T3(1, 0), T3(1, 1), T3(1, 2), T3(1, 3), T3(1, 4), T3(1, 5), T3(1, 6), T3(1, 7), T3(1, 8), T3(1, 9),
    T3(2, 0), T3(2, 1), T3(2, 2), T3(2, 3), T3(2, 4), O3(2, 5, 0), O3(2, 5, 1), O3(2, 5, 2), O3(2, 5, 3), O3(2, 5, 4), O3(2, 5, 5)
};
/* Writes a maximum of one byte after the address. */
u8 *ipv4_render(u8 *o, u32 v) {
    for (int i = 24; i >= 0; i -= 8) { u32 b = v >> i & 255; memcpy(o, octet[b], 4); o += 2 + (b > 9) + (b > 99); }
    return o - 1;
}

/* RFC 5952: low case, no zeros at the start, "::" for the first longest run of two or more zero groups. */
u8 *ipv6_render(u8 *o, const u8 a[16]) {
    int best = -1, blen = 1;
    for (int i = 0; i < 8;) {
        int j = i;
        while (j < 8 && !(a[j * 2] | a[j * 2 + 1])) j++;
        if (j - i > blen) { best = i; blen = j - i; }
        i = j + 1;
    }
    for (int i = 0; i < 8; i++) {
        if (i == best) { *o++ = ':'; if (i + blen == 8) *o++ = ':'; i += blen - 1; continue; }
        if (i) *o++ = ':';
        o = hex_render(o, (u64)a[i * 2] << 8 | a[i * 2 + 1], 0, 0);
    }
    return o;
}

/* Accepts only the text that ipv6_render writes, with one group or more. The text must end at a
   character that cannot be part of an address. */
unsigned ipv6_parse(const u8 *s, u8 a[16]) {
    u16 g[8]; int n = 0, gap = -1;
    const u8 *q = s;
    if (q[0] == ':') { if (q[1] != ':') return 0; gap = 0; q += 2; }
    for (;;) {
        unsigned v = 0, l = 0;
        while (cclass[*q] & C_HEXL && l < 5) { v = v << 4 | (cclass[*q] & 15); q++; l++; }
        if (l > 4) return 0;
        if (!l) { if (gap == n && n) break; return 0; }   /* the text ends with "::" */
        if (n == 8) return 0;
        g[n++] = (u16)v;
        if (*q != ':') break;
        q++;
        if (*q == ':') { if (gap >= 0) return 0; gap = n; q++; }
    }
    if (cclass[*q] & C_WORD || *q == ':' || (*q == '.' && cclass[q[1]] & C_DIGIT)) return 0;
    if (gap < 0 ? n != 8 : n > 6) return 0;
    memset(a, 0, 16);
    for (int i = 0; i < n; i++) {
        int k = gap >= 0 && i >= gap ? 8 - n + i : i;
        a[k * 2] = (u8)(g[i] >> 8); a[k * 2 + 1] = (u8)g[i];
    }
    u8 t[48];
    size_t l = (size_t)(q - s);
    return (size_t)(ipv6_render(t, a) - t) == l && !memcmp(t, s, l) ? (unsigned)l : 0;
}

u8 *mac_render(u8 *o, u64 v, u8 sep, int upper) {
    for (int i = 40; i >= 0; i -= 8) { o = hex_render(o, v >> i & 255, 2, upper); if (i) *o++ = sep; }
    return o;
}
