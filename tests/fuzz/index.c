/* A hostile index with correct checksums. The input is a list of changes to a good index: 4 bytes for each change.
   The search must not stop, and it must not write a line that is not a correct result. It can only write fewer lines. */
#include "../../src/lgm.h"
#include <stdlib.h>
#include <zstd.h>

enum { HDR = 152, ENT = 41, TERMS_USED = 12 };             /* the sizes in src/index.c */
static const char *const term[TERMS_USED] = { "10.1.2.3", "2001:db8::2", "00:1a:2b:3c:4d:5e", "00000000-0000-0000-0000-000000000001", "alpha", "10", "user-3", "port 22", "x", "1.1.1.1", "w17", "open" };
static char *lgm; static size_t lgm_size;
static u8 head[HDR]; static Buf sec[IX_SECTIONS], page[8]; static u32 npage;
static char *good[TERMS_USED + 1]; static size_t good_size[TERMS_USED + 1];
static void die(const char *m) { fprintf(stderr, "ERROR: %s\n", m); abort(); }

static size_t text(char *b, size_t max) {
    size_t n = 0; u32 r = 1;
    for (u32 i = 0; n + 20000 < max; i++) {
        const u32 k = i / 90;                              /* other values in other blocks */
#define R(m) ((r = r * 1103515245u + 12345u) >> 16) % (m)
        const u32 a = R(4), c = R(40), d = R(3), e = R(9);
        if (i % 400 == 399) {                              /* a line that is longer than a block */
            for (u32 j = 0; j < 700; j++) n += (size_t)sprintf(b + n, "part%u 10.1.2.%u ", j, e);
            n += (size_t)sprintf(b + n, "alpha 10.1.2.3 port 22 user-3\n");
        }
        switch (R(5)) {
        case 0: n += (size_t)sprintf(b + n, "Dec 12 10:%02u:%02u gw app[%u]: open 10.1.%u.%u port 22 user-%u\n", i / 60 % 60, i % 60, c, k, a, k); break;
        case 1: n += (size_t)sprintf(b + n, "Dec 12 10:%02u:%02u gw close 2001:db8::%x mac 00:1a:2b:3c:4d:%02x\n", i / 60 % 60, i % 60, k, 0x5c + d + k); break;
        case 2: n += (size_t)sprintf(b + n, "id 00000000-0000-0000-0000-%012x %s w%u\n", k % 5, k % 3 ? "alpha" : "beta", c); break;
        case 3: n += (size_t)sprintf(b + n, "x-%u.1 \"GET 10.1.2.%u HTTP\" %u\n", k, e, c); break;
        default: n += (size_t)sprintf(b + n, "1.1.1.%u w%u%u\n", a, k, c); }
#undef R
    }
    return n;
}
static void search(char *index, size_t n, int k, int threads, u64 mem, char **o, size_t *on, FindStats *f) {
    char err[256]; FILE *in = fmemopen(lgm, lgm_size, "rb"), *x = index ? fmemopen(index, n, "rb") : NULL, *out = open_memstream(o, on);
    Term *t[2] = { term_new(term[k % TERMS_USED]), k == TERMS_USED ? term_new("port 22") : NULL };
    if (!in || !out || (index && !x)) die("no memory file");
    if (lgm_search(in, out, t, t[1] ? 2 : 1, SHOW_LINES, threads, mem, x, f, err)) die(err);
    fclose(in); fclose(out); if (x) fclose(x);
    term_free(t[0]); term_free(t[1]);
}
static void prepare(void) {
    static char b[90000]; char err[256], *p = NULL; size_t n = text(b, sizeof b), at = HDR; EncOpt o; Stats s; FindStats f;
    enc_defaults(&o); o.block = 6000; o.test_seed = 77;    /* the test seed keeps small LOG blocks */
    FILE *in = fmemopen(b, n, "rb"), *out = open_memstream(&lgm, &lgm_size);
    if (lgm_compress(in, out, &o, &s, err)) die(err);
    fclose(in); fclose(out);
    in = fmemopen(lgm, lgm_size, "rb"); out = open_memstream(&p, &n);
    if (lgm_index(in, out, 1, 0, 0, &f, err)) die(err);
    fclose(in); fclose(out);
    memcpy(head, p, HDR);
    for (int i = 0; i < IX_SECTIONS; i++) {
        const size_t raw = (size_t)ld64(head + 48 + 24 * i), z = (size_t)ld64(head + 56 + 24 * i);
        if (ZSTD_decompress(buf_room(&sec[i], raw + 1), raw, p + at, z) != raw) die("section");
        sec[i].n = raw; at += z;
    }
    npage = (u32)(sec[IX_PAGES].n / ENT);
    if (!npage || npage > 8) die("pages");
    for (u32 i = 0; i < npage; i++) {
        const u8 *e = sec[IX_PAGES].p + i * ENT; const u32 raw = ld32(e + 25);
        if (ZSTD_decompress(buf_room(&page[i], raw + 1), raw, p + at + ld64(e + 17), ld32(e + 29)) != raw) die("page");
        page[i].n = raw;
    }
    free(p);
    for (int k = 0; k <= TERMS_USED; k++) search(NULL, 0, k, 1, 0, &good[k], &good_size[k], &f);
}
/* The change of one buffer: a new value, a difference, one more byte, or one byte less. */
static void change(Buf *b, int how, size_t at, u8 v) {
    if (how == 2) { buf_put(b, &v, 1); at %= b->n; memmove(b->p + at + 1, b->p + at, b->n - at - 1); b->p[at] = v; return; }
    if (!b->n) return;
    at %= b->n;
    if (how == 0) b->p[at] = v;
    else if (how == 1) b->p[at] = (u8)(b->p[at] + (int8_t)v);
    else { memmove(b->p + at, b->p + at + 1, b->n - at - 1); b->n--; }
}
static void copy(Buf *to, const Buf *from) { *to = (Buf){ 0 }; buf_put(to, from->p, from->n); }
static size_t pack(Buf *o, const Buf *b) {
    const size_t room = ZSTD_compressBound(b->n), z = ZSTD_compress(buf_room(o, room), room, b->n ? (const void *)b->p : "", b->n, 1);
    o->n += z;
    return z;
}
int LLVMFuzzerTestOneInput(const u8 *d, size_t n) {
    if (!lgm) prepare();
    if (n < 1) return 0;
    const int k = d[0] % (TERMS_USED + 1), threads = d[0] >> 7 ? 3 : 1; const u64 mem = d[0] >> 5 & 3 ? 0 : (u64)1 << 22;
    Buf s[IX_SECTIONS], q[8], all = { 0 }, pages = { 0 }, o = { 0 }; u8 h[HDR]; int only = 1;             /* only damage, no correct checksums */
    const size_t ops = (n - 1) / 4 < 64 ? (n - 1) / 4 : 64;
    memcpy(h, head, HDR);
    for (int i = 0; i < IX_SECTIONS; i++) copy(&s[i], &sec[i]);
    for (u32 i = 0; i < npage; i++) copy(&q[i], &page[i]);
    for (size_t i = 0; i < ops; i++) {                     /* the pages first: their sizes are in the table of pages */
        const u8 *c = d + 1 + 4 * i;
        if ((c[0] & 7) == 4) change(&q[(c[0] >> 5) % npage], c[0] >> 3 & 3, ld16(c + 1), c[3]);
    }
    for (u32 i = 0; i < npage; i++) {
        u8 *e = s[IX_PAGES].p + i * ENT; const size_t at = pages.n, z = pack(&pages, &q[i]);
        st64(e + 17, at); st32(e + 25, (u32)q[i].n); st32(e + 29, (u32)z); st64(e + 33, checksum(pages.p + at, z));
    }
    for (size_t i = 0; i < ops; i++) { const u8 *c = d + 1 + 4 * i; if ((c[0] & 7) < 4) change(&s[c[0] & 7], c[0] >> 3 & 3, ld16(c + 1), c[3]); }
    for (int i = 0; i < IX_SECTIONS; i++) {
        const size_t at = all.n, z = pack(&all, &s[i]);
        st64(h + 48 + 24 * i, s[i].n); st64(h + 56 + 24 * i, z); st64(h + 64 + 24 * i, checksum(all.p + at, z));
    }
    for (size_t i = 0; i < ops; i++) { const u8 *c = d + 1 + 4 * i; if ((c[0] & 7) == 5) h[8 + ld16(c + 1) % (HDR - 16)] = c[3]; }
    st64(h + HDR - 8, checksum(h, HDR - 8));
    buf_put(&o, h, HDR); buf_put(&o, all.p, all.n); buf_put(&o, pages.p, pages.n);
    for (size_t i = 0; i < ops; i++) {                     /* changes without correct checksums, and a short file */
        const u8 *c = d + 1 + 4 * i;
        if ((c[0] & 7) == 6) o.p[ld16(c + 1) % o.n] = c[3];
        if ((c[0] & 7) == 7 && ld16(c + 1) < o.n) o.n = ld16(c + 1) + 1u;
        only &= (c[0] & 7) > 5;
    }
    char *r; size_t rn; FindStats f;
    search((char *)o.p, o.n, k, threads, mem, &r, &rn, &f);
    if (!ops && (f.note || rn != good_size[k] || (k == 0 && !f.skipped))) die("the good index is not used");
    if (only && rn != good_size[k]) die("an index with damage changes the result");
    const char *g = good[k], *ge = g + good_size[k];
    for (const char *p = r, *e = r + rn; p < e;) {         /* each line must be a correct line, in the same sequence */
        const char *nl = memchr(p, '\n', (size_t)(e - p)); const size_t l = nl ? (size_t)(nl - p) + 1 : (size_t)(e - p);
        for (;;) {
            if (g >= ge) die("a line that is not a correct result");
            const char *m = memchr(g, '\n', (size_t)(ge - g)); const size_t w = m ? (size_t)(m - g) + 1 : (size_t)(ge - g); const char *x = g;
            g += w;
            if (w == l && !memcmp(x, p, l)) break;
        }
        p += l;
    }
    free(r); buf_free(&all); buf_free(&pages); buf_free(&o);
    for (int i = 0; i < IX_SECTIONS; i++) buf_free(&s[i]);
    for (u32 i = 0; i < npage; i++) buf_free(&q[i]);
    return 0;
}
