/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The index of a compressed file, in a second file: FILE.lgm.lgi.
 *
 * It tells the search which blocks it can ignore. It has a list of blocks for each template, each string, and each
 * address. The search examines all other blocks as usual, so the index can change only the speed.
 *
 * All numbers are little-endian. The header has IX_HDR bytes:
 *    0  magic                       8  u32 version, u32 blocks (LOG and PLAIN)
 *   16  u64 size of the .lgm file  24  u64 checksum of all its block headers
 *   32  u32 templates, u32 strings of the dictionary, u32 other strings, u32 pages
 *   48  for each of the 4 sections: u64 size, u64 compressed size, u64 checksum of the compressed bytes
 *  144  u64 checksum of the bytes before it
 * Then come the sections and the pages, each one compressed with zstd:
 *   IX_TMPL    the number of all block headers and the size of each payload, as varints. Then one byte of flags for each
 *              LOG and PLAIN block, then a list for each template
 *   IX_STR     a list for each string of the dictionary
 *   IX_INLINE  the strings that are only in the blocks: all lengths, all bytes, then all lists
 *   IX_PAGES   for each page: u8 type, u64 and u64 first address, u64 position, u32 size, u32 compressed size, u64 checksum
 *   page       addresses of one type in sequence: the difference to the one before (IPv4, MAC) or 16 bytes, then a list
 * A list is the number of blocks, the first block, and the differences to the subsequent blocks, as varints.
 *
 * The input can be hostile: each length and block number is compared with its limit before use. */
#include "lgm.h"
#include <stdlib.h>
#include <zstd.h>

#define IX_VERSION 1u
#define IX_HDR 152
#define PAGE_ENT 41
#define PAGE_SIZE 16384                                    /* bytes of a page, not compressed: usually 4,000 addresses */
const u8 lgi_magic[8] = { 0x89, 'L', 'G', 'I', '\r', '\n', 0x1a, '\n' };
static const char damaged[] = "the index has damage", no_read[] = "cannot read the index", no_write[] = "cannot write the output";

static inline size_t left(const Cur *c) { return (size_t)(c->e - c->p); }
static inline int vint(Cur *c, u64 *v) {
    u64 r = 0;
    for (unsigned k = 0; k < 70 && c->p < c->e; k += 7) { const u8 b = *c->p++; r |= (u64)(b & 127) << k; if (b < 128) { *v = r; return 1; } }
    return 0;
}

/* ---- make ---- */
struct IndexMaker {
    Buf flags, tmpl, str, inl, addr;                       /* tmpl, str, inl: pairs of an ID and a block, u32 */
    Buf ioff, ibytes; u32 ninl;                            /* the strings that are not in the dictionary, one time each */
    u32 *slot, slots;
};
IndexMaker *index_new(void) { IndexMaker *m = calloc(1, sizeof *m); if (!m) die_oom(); return m; }
void index_free(IndexMaker *m) {
    if (!m) return;
    buf_free(&m->flags); buf_free(&m->tmpl); buf_free(&m->str); buf_free(&m->inl); buf_free(&m->addr); buf_free(&m->ioff); buf_free(&m->ibytes);
    free(m->slot); free(m);
}
static void put_pair(Buf *b, u32 id, u32 block) { const u32 v[2] = { id, block }; buf_put(b, v, sizeof v); }
static u32 string_id(IndexMaker *m, const u8 *s, u32 n) {
    const u64 zero = 0;
    if (!m->ioff.n) buf_put(&m->ioff, &zero, 8);
    if (2 * m->ninl >= m->slots) {
        m->slots = m->slots ? 2 * m->slots : 1024;
        m->slot = xrealloc(m->slot, (size_t)m->slots * 4); memset(m->slot, 0, (size_t)m->slots * 4);
        const u64 *off = (u64 *)m->ioff.p;
        for (u32 i = 0; i < m->ninl; i++) {
            u32 h = (u32)hash_bytes(m->ibytes.p + off[i], off[i + 1] - off[i]) & (m->slots - 1);
            while (m->slot[h]) h = (h + 1) & (m->slots - 1);
            m->slot[h] = i + 1;
        }
    }
    const u64 *off = (u64 *)m->ioff.p;
    u32 h = (u32)hash_bytes(s, n) & (m->slots - 1), i;
    for (; (i = m->slot[h]); h = (h + 1) & (m->slots - 1)) if (off[i] - off[i - 1] == n && (!n || !memcmp(m->ibytes.p + off[i - 1], s, n))) return i - 1;
    m->slot[h] = ++m->ninl;
    buf_put(&m->ibytes, s, n);
    const u64 end = m->ibytes.n;
    buf_put(&m->ioff, &end, 8);
    return m->ninl - 1;
}
void index_add(IndexMaker *m, const Gather *a) {
    const u32 block = (u32)m->flags.n; const u32 *v;
    buf_put(&m->flags, &a->flags, 1);
    if (a->flags & IX_EXAMINE) return;
    v = (u32 *)a->tmpl.p; for (size_t i = 0; i < a->tmpl.n / 4; i++) put_pair(&m->tmpl, v[i], block);
    v = (u32 *)a->str.p; for (size_t i = 0; i < a->str.n / 4; i++) put_pair(&m->str, v[i], block);
    v = (u32 *)a->slen.p;
    const u8 *s = a->sbytes.p;
    for (size_t i = 0; i < a->slen.n / 4; s += v[i++]) put_pair(&m->inl, string_id(m, s, v[i]), block);
    if (a->flags & IX_NO_ADDR || !a->addr.n) return;
    const size_t at = m->addr.n;
    buf_put(&m->addr, a->addr.p, a->addr.n);
    for (Addr *x = (Addr *)(m->addr.p + at), *e = x + a->addr.n / sizeof *x; x < e; x++) x->block = block;
}
/* The pairs are in the sequence of the blocks. Writes a list for each ID. */
static void put_lists(Buf *o, const Buf *pairs, u32 ids) {
    const u32 *p = (u32 *)pairs->p; const size_t n = pairs->n / 8;
    size_t *at = calloc((size_t)ids + 2, sizeof *at); u32 *to = xrealloc(NULL, n * 4 + 4);
    if (!at) die_oom();
    for (size_t i = 0; i < n; i++) at[p[2 * i] + 2]++;
    for (u32 i = 0; i < ids; i++) at[i + 2] += at[i + 1];
    for (size_t i = 0; i < n; i++) to[at[p[2 * i] + 1]++] = p[2 * i + 1];
    for (u32 i = 0; i < ids; i++) {
        u32 last = 0;
        buf_vint(o, at[i + 1] - at[i]);
        for (size_t k = at[i]; k < at[i + 1]; last = to[k++]) buf_vint(o, to[k] - last);
    }
    free(at); free(to);
}
static int by_address(const void *x, const void *y) {
    const Addr *a = x, *b = y;
    return a->type != b->type ? (a->type < b->type ? -1 : 1) : a->hi != b->hi ? (a->hi < b->hi ? -1 : 1) : a->lo != b->lo ? (a->lo < b->lo ? -1 : 1) : a->block < b->block ? -1 : a->block > b->block;
}
static inline int same_address(const Addr *a, const Addr *b) { return a->type == b->type && a->hi == b->hi && a->lo == b->lo; }
/* Compresses in and adds it to o. Returns the compressed size, or 0. */
static size_t pack(Buf *o, const Buf *in) {
    const size_t room = ZSTD_compressBound(in->n), n = ZSTD_compress(buf_room(o, room), room, in->n ? (const void *)in->p : "", in->n, 9);
    if (ZSTD_isError(n)) return 0;
    o->n += n;
    return n;
}
static const char *put_pages(Buf *dir, Buf *pages, Addr *a, size_t n, u32 *count) {
    Buf page = { 0 };
    if (n) qsort(a, n, sizeof *a, by_address);
    for (size_t i = 0, first = 0; i < n;) {
        if (!page.n) first = i;
        if (addr_width((u8)a[i].type) < 16) buf_vint(&page, a[i].lo - (page.n ? a[i - 1].lo : 0));
        else { u8 b[16]; st64(b, a[i].hi); st64(b + 8, a[i].lo); buf_put(&page, b, 16); }
        size_t k = i; u32 last = 0;
        while (k < n && same_address(a + i, a + k)) k++;
        buf_vint(&page, k - i);
        for (; i < k; last = a[i++].block) buf_vint(&page, a[i].block - last);
        if (i < n && page.n < PAGE_SIZE && a[i].type == a[i - 1].type) continue;
        u8 e[PAGE_ENT]; const u64 at = pages->n; const size_t z = pack(pages, &page);
        if (!z || page.n > UINT32_MAX || z > UINT32_MAX) { buf_free(&page); return "the index is too large"; }
        e[0] = (u8)a[first].type; st64(e + 1, a[first].hi); st64(e + 9, a[first].lo); st64(e + 17, at);
        st32(e + 25, (u32)page.n); st32(e + 29, (u32)z); st64(e + 33, checksum(pages->p + at, z));
        buf_put(dir, e, sizeof e); ++*count; page.n = 0;
    }
    buf_free(&page);
    return NULL;
}
/* sizes: the start of IX_TMPL. */
const char *index_write(IndexMaker *m, FILE *out, const Buf *sizes, u64 size, u64 heads, u32 ntmpl, u32 nstr, u64 *bytes) {
    u8 h[IX_HDR]; Buf s = { 0 }, all = { 0 }, pages = { 0 }; u32 np = 0; const char *why = NULL;
    memset(h, 0, sizeof h);
    for (int i = 0; i < IX_SECTIONS && !why; i++) {
        s.n = 0;
        if (i == IX_TMPL) { buf_put(&s, sizes->p, sizes->n); buf_put(&s, m->flags.p, m->flags.n); put_lists(&s, &m->tmpl, ntmpl); }
        else if (i == IX_STR) put_lists(&s, &m->str, nstr);
        else if (i == IX_INLINE) {
            const u64 *off = (u64 *)m->ioff.p;
            for (u32 k = 0; k < m->ninl; k++) buf_vint(&s, off[k + 1] - off[k]);
            buf_put(&s, m->ibytes.p, m->ibytes.n);
            put_lists(&s, &m->inl, m->ninl);
        } else why = put_pages(&s, &pages, (Addr *)m->addr.p, m->addr.n / sizeof(Addr), &np);
        const size_t at = all.n, z = why ? 0 : pack(&all, &s);
        if (!z && !why) why = "the index is too large";
        st64(h + 48 + 24 * i, s.n); st64(h + 56 + 24 * i, z);
        if (z) st64(h + 64 + 24 * i, checksum(all.p + at, z));
    }
    memcpy(h, lgi_magic, 8);
    st32(h + 8, IX_VERSION); st32(h + 12, (u32)m->flags.n); st64(h + 16, size); st64(h + 24, heads);
    st32(h + 32, ntmpl); st32(h + 36, nstr); st32(h + 40, m->ninl); st32(h + 44, np);
    st64(h + IX_HDR - 8, checksum(h, IX_HDR - 8));
    if (!why && out && (fwrite(h, 1, IX_HDR, out) != IX_HDR || fwrite(all.p, 1, all.n, out) != all.n || (pages.n && fwrite(pages.p, 1, pages.n, out) != pages.n) || fflush(out))) why = no_write;
    *bytes = IX_HDR + all.n + pages.n;
    buf_free(&s); buf_free(&all); buf_free(&pages);
    return why;
}

/* ---- read ---- */
/* Reads and decompresses n bytes at a position. The caller frees *o. */
static const char *unpack(const Index *x, u64 at, u64 raw, u64 z, u64 sum, u8 **o) {
    if (z > x->most || raw > x->most) return "the index needs too much memory. Refer to --memory";
    if (raw / 40000 > z || at > INT64_MAX) return damaged;     /* zstd cannot do this */
    u8 *in = malloc((size_t)z + 1), *p = NULL; const char *why = NULL;
    if (!in) return "the index needs too much memory. Refer to --memory";
    if (fseeko(x->f, (off_t)at, SEEK_SET) || fread(in, 1, (size_t)z, x->f) != z) why = ferror(x->f) ? no_read : damaged;
    else if (checksum(in, (size_t)z) != sum) why = damaged;
    else if (!(p = calloc(1, (size_t)raw + PAD))) why = "the index needs too much memory. Refer to --memory";
    else if (ZSTD_decompress(p, (size_t)raw, in, (size_t)z) != raw) why = damaged;
    free(in);
    if (why) { free(p); p = NULL; }
    *o = p;
    return why;
}
const char *index_open(Index *x, FILE *f, u64 most) {
    u8 h[IX_HDR];
    memset(x, 0, sizeof *x);
    x->f = f; x->most = most;
    if (fseeko(f, 0, SEEK_END)) return no_read;
    const off_t size = ftello(f);
    if (fseeko(f, 0, SEEK_SET) || fread(h, 1, IX_HDR, f) != IX_HDR) return ferror(f) ? no_read : damaged;
    if (memcmp(h, lgi_magic, 8)) return "not an index";
    if (ld32(h + 8) != IX_VERSION) return "the index has an unknown version";
    if (ld64(h + IX_HDR - 8) != checksum(h, IX_HDR - 8)) return damaged;
    x->blocks = ld32(h + 12); x->size = ld64(h + 16); x->heads = ld64(h + 24);
    x->ntmpl = ld32(h + 32); x->nstr = ld32(h + 36); x->ninl = ld32(h + 40); x->pages = ld32(h + 44);
    u64 at = IX_HDR;
    for (int i = 0; i < IX_SECTIONS; i++) {
        const u8 *s = h + 48 + 24 * i;
        x->raw[i] = ld64(s); x->z[i] = ld64(s + 8); x->sum[i] = ld64(s + 16); x->at[i] = at;
        if (x->z[i] > (u64)size - at) return damaged;
        at += x->z[i];
    }
    x->end = at;
    return NULL;
}
void index_close(Index *x) { for (int i = 0; i < IX_SECTIONS; i++) { free(x->sec[i]); x->sec[i] = NULL; } }
const char *index_section(Index *x, int i, Cur *c) {
    const char *why = x->sec[i] ? NULL : unpack(x, x->at[i], x->raw[i], x->z[i], x->sum[i], &x->sec[i]);
    if (!why) *c = (Cur){ x->sec[i], x->sec[i] + x->raw[i] };
    return why;
}
int index_list(Cur *c, u32 blocks, u8 *mark, u8 bits) {
    u64 n, v, at = 0;
    if (!vint(c, &n) || n > blocks || n > left(c)) return 0;
    for (u64 i = 0; i < n; i++) {
        if (!vint(c, &v) || v >= blocks || (at += v) >= blocks) return 0;
        if (mark) mark[at] |= bits;
    }
    return 1;
}
static int before(const Addr *a, const u8 *e) {            /* is a before the first address of this page? */
    const u64 hi = ld64(e + 1), lo = ld64(e + 9);
    return a->type != e[0] ? a->type < e[0] : a->hi != hi ? a->hi < hi : a->lo < lo;
}
const char *index_find(Index *x, const Addr *a, u8 *mark, u8 bits) {
    Cur c; const char *why = index_section(x, IX_PAGES, &c); u8 *page;
    if (why) return why;
    if (left(&c) != (u64)x->pages * PAGE_ENT) return damaged;
    u32 lo = 0, hi = x->pages;                             /* the last page that starts at the address or before it */
    while (lo < hi) { const u32 m = lo + (hi - lo) / 2; if (before(a, c.p + (size_t)m * PAGE_ENT)) hi = m; else lo = m + 1; }
    if (!lo) return NULL;
    const u8 *e = c.p + (size_t)(lo - 1) * PAGE_ENT;
    if (e[0] != a->type) return NULL;
    if (ld64(e + 17) > INT64_MAX - x->end) return damaged;
    if ((why = unpack(x, x->end + ld64(e + 17), ld32(e + 25), ld32(e + 29), ld64(e + 33), &page))) return why;
    Cur p = { page, page + ld32(e + 25) }; u64 v, at = 0; const int wide = addr_width((u8)a->type) == 16;
    while (p.p < p.e) {
        int more, same;
        if (wide) {
            if (left(&p) < 16) { why = damaged; break; }
            const u64 h = ld64(p.p), l = ld64(p.p + 8); p.p += 16;
            same = h == a->hi && l == a->lo; more = h < a->hi || (h == a->hi && l < a->lo);
        } else { if (!vint(&p, &v)) { why = damaged; break; } at += v; same = at == a->lo; more = at < a->lo; }
        if (!same && !more) break;
        if (!index_list(&p, x->blocks, same ? mark : NULL, bits)) { why = damaged; break; }
        if (same) break;
    }
    free(page);
    return why;
}
