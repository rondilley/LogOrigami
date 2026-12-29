/* Hostile input for the decoder. The fuzzer cannot make correct checksums, so this program makes
   them for it. The input is a logami file with changes. A second mode gives the streams directly. */
#include "../../src/lgm.h"
#include <stdlib.h>

int LLVMFuzzerTestOneInput(const u8 *d, size_t n) {
    char err[256]; Stats s;
    if (n > 8 && d[0] == 'S') {                            /* streams: 2 bytes length each, then the data */
        Cur c[NSTREAM]; Dec x; Dict k;
        u32 lines = d[1], raw = ld16(d + 2); int no_nl = d[4] & 1;
        i64 first = (i64)(int8_t)d[5] * 40000000 + (i64)(int8_t)d[6] * 500000000;
        size_t at = 8 + 2 * NSTREAM;
        if (n < at) return 0;
        for (int i = 0; i < NSTREAM; i++) {
            size_t l = ld16(d + 8 + 2 * i);
            if (l > n - at) l = n - at;
            c[i] = (Cur){ d + at, d + at + l }; at += l;
        }
        dec_init(&x); dict_init(&k, 1000, 100000);
        u8 *out = xrealloc(NULL, raw + (size_t)DEC_SLACK);
        for (int i = 0; i < 2; i++) if (dict_room(&k, c, 1) && !dict_add(&k, c)) { x.k = k; dec_log(&x, c, lines, raw, no_nl, first, out, NULL); }
        free(out); dec_free(&x); dict_free(&k);
        return 0;
    }
    u8 *p = xrealloc(NULL, n + 1);
    if (n) memcpy(p, d, n);
    if (n >= FILE_HDR) {
        if (ld32(p + 12) > 1u << 20) st32(p + 12, 1u << 20);
        st64(p + 40, checksum(p, 40));
        /* In some runs, one block keeps its incorrect checksums: this is damage for lgm_recover. */
        size_t skip = n & 32 ? d[n - 1] & 7 : SIZE_MAX;
        for (size_t at = FILE_HDR; at + BLOCK_HDR <= n;) {
            u8 *h = p + at; size_t len = ld32(h + 16), room = n - at - BLOCK_HDR;
            if (len > room) { len = room; st32(h + 16, (u32)len); }
            st32(h + 24, ld32(h + 24) % 5000); st32(h + 28, ld32(h + 28) % 5000);   /* large numbers are slow */
            if (skip--) st64(h + 48, checksum(h + BLOCK_HDR, len));
            else if (d[n - 1] & 8) { at += BLOCK_HDR + len; continue; }
            st64(h + 56, checksum(h, 56));
            at += BLOCK_HDR + len;
        }
        FILE *in = fmemopen(p, n, "rb");
        if (in) { const u64 mem = n & 32 ? 0 : (u64)(n & 15) << 17; lgm_decompress(in, NULL, n & 16 ? 2 : 1, mem, &s, err); lgm_recover(in, NULL, NULL, mem, &s, err);
            static const char *const text[] = { "10.1.2.3", "1.1.1.1", "2001:db8::1", "::", "00:1a:2b:3c:4d:5e", "00000000-0000-0000-0000-000000000000", "a", "10", "x-1", "port 22" };
            Term *t[2] = { term_new(text[d[n - 1] % 10]), term_new(text[d[n - 2] % 10]) }; const int nt = 1 + (d[n - 1] >> 6 == 0), show = d[n - 2] >> 4 & 3 ? SHOW_SUMMARY : SHOW_LINES; FindStats f, f3; char e3[256];
            rewind(in); const int r = lgm_search(in, NULL, t, nt, show, 1, mem, NULL, &f, err);
            rewind(in); const int r3 = lgm_search(in, NULL, t, nt, show, 3, mem, NULL, &f3, e3);
            if (r != r3 || f.found != f3.found || (r && strcmp(err, e3))) {
                fprintf(stderr, "limit %llu: 1 thread: %d, %llu lines, %s. 3 threads: %d, %llu lines, %s\n", (unsigned long long)mem, r, (unsigned long long)f.found, r ? err : "", r3, (unsigned long long)f3.found, r3 ? e3 : "");
                abort();
            }                                              /* the result is the same for each number of threads */
            /* The index: the same for each number of threads, and the search finds the same lines with it. */
            char *x1 = NULL, *x3 = NULL; size_t n1, n3; FindStats g; FILE *o1 = open_memstream(&x1, &n1), *o3 = open_memstream(&x3, &n3);
            rewind(in); const int i1 = lgm_index(in, o1, 1, mem, d[n - 1] & 3, &g, err);
            rewind(in); const int i3 = lgm_index(in, o3, 3, mem, d[n - 1] & 3, &g, e3);
            fclose(o1); fclose(o3);
            if (i1 != i3 || (i1 && strcmp(err, e3)) || (!i1 && (n1 != n3 || memcmp(x1, x3, n1)))) { fprintf(stderr, "index: %d %s, %d %s\n", i1, i1 ? err : "", i3, i3 ? e3 : ""); abort(); }
            if (!i1 && !r) {
                FILE *x = fmemopen(x1, n1, "rb");
                rewind(in); const int rx = lgm_search(in, NULL, t, nt, show, 1 + 2 * (d[n - 1] & 1), mem, x, &g, e3);
                fclose(x);
                if (rx || g.found != f.found) { fprintf(stderr, "with the index: %d, %llu lines, not %llu. %s\n", rx, (unsigned long long)g.found, (unsigned long long)f.found, rx ? e3 : ""); abort(); }
            }
            free(x1); free(x3);
            term_free(t[0]); term_free(t[1]); fclose(in); }
    }
    free(p);
    return 0;
}
