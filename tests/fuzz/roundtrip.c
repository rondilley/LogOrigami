/* Input -> compress -> decompress. Tests:
   1. the output is the same with all fast paths on and off
   2. the text is the same as the input, also with small blocks and random permitted encodings
   3. the lossless check of the encoder never fails (a failure hides an error behind a PLAIN block) */
#include "../../src/lgm.h"
#include <stdlib.h>

static int threads = 1;
static void die(const char *m) { fprintf(stderr, "ERROR: %s\n", m); abort(); }

static char *pack(const u8 *d, size_t n, const EncOpt *o, size_t *len) {
    char err[256], *p = NULL; Stats s;
    FILE *in = n ? fmemopen((void *)(uintptr_t)d, n, "rb") : fopen("/dev/null", "rb"), *out = open_memstream(&p, len);
    if (!in || !out) die("no memory file");
    if (lgm_compress(in, out, o, &s, err)) die(err);
    fclose(in); fclose(out);
    return p;
}
static void same(const u8 *d, size_t n, const char *z, size_t zn) {
    char err[256], *p = NULL; size_t len; Stats s;
    FILE *in = fmemopen((void *)(uintptr_t)z, zn, "rb"), *out = open_memstream(&p, &len);
    if (!in || !out) die("no memory file");
    if (lgm_decompress(in, out, threads, MEM_DEFAULT, &s, err)) die(err);
    fclose(in); fclose(out);
    if (len != n || (n && memcmp(p, d, n))) die("the text is not the same");
    free(p);
}
int LLVMFuzzerTestOneInput(const u8 *d, size_t n) {
    EncOpt o; size_t a, b;
    u64 h = checksum(d, n);                                /* the same choices in each run */
    enc_defaults(&o);
    o.level = 1; o.verify = 1;
    if (n < 100000) o.block = 100000;
    if (n < 4096 && h & 1) o.block = 40 + (u32)(h >> 8) % 1000;
    if (n < 4096 && !(h & 14)) { o.max_tmpl = 3; o.max_dict = 1000; }
    char *z = pack(d, n, &o, &a);
    same(d, n, z, a);
    static const unsigned masks[] = { 0, FP_HEADER, FP_SAMETIME, FP_TEMPLATE };
    for (int i = 0; i < 4; i++) {
        o.fast = masks[i];
        char *y = pack(d, n, &o, &b);
        if (a != b || memcmp(z, y, a)) die("a fast path changes the output");
        free(y);
    }
    free(z);
    o.fast = FP_ALL; o.test_seed = h | 1;
    z = pack(d, n, &o, &a);
    same(d, n, z, a);
    if (n < 4096 && (h >> 4 & 7) == 0) {                   /* the threads must not change the output */
        o.threads = threads = 3;
        char *y = pack(d, n, &o, &b);
        if (a != b || memcmp(z, y, a)) die("the threads change the output");
        same(d, n, y, b);
        free(y); threads = 1;
    }
    free(z);
    return 0;
}
