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
        if (in) { const u64 mem = n & 32 ? 0 : (u64)(n & 15) << 17; lgm_decompress(in, NULL, n & 16 ? 2 : 1, mem, &s, err); lgm_recover(in, NULL, NULL, mem, &s, err); fclose(in); }
    }
    free(p);
    return 0;
}
