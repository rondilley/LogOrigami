/* Start files for the fuzz programs. Without them, fuzz-decode almost only sees PLAIN blocks, because the encoder
   uses LOG blocks for larger logs. These files are small, and test_seed keeps the LOG blocks.
   argument: a directory that exists. It gets 0.log, 0.lgm, 1.log, ... */
#include "../../src/lgm.h"
#include <stdlib.h>

static u32 r = 1;
static u32 R(u32 m) { r = r * 1103515245u + 12345u; return (r >> 16) % m; }
static size_t line(char *b, int kind, u32 i) {
    const u32 h = 10 + i / 3600 % 10, m = i / 60 % 60, s = i % 60;
    switch (kind) {
    case 0: return (size_t)sprintf(b, "Dec 12 %02u:%02u:%02u gw app[%u]: open 10.1.%u.%u port %u\n", h, m, s, R(9999), R(3), R(5), R(2) ? 22 : 1024 + R(60000));
    case 1: return (size_t)sprintf(b, "2026-12-29T%02u:%02u:%02u.%03uZ a 2001:db8::%x mac 00:1a:2b:3c:4d:%02x\n", h, m, s, R(1000), R(5), 0x5c + R(5));
    case 2: return (size_t)sprintf(b, "id 00000000-0000-0000-0000-%012x x-1 \"GET /a%u HTTP\" %u.%02u\n", R(4), R(9), R(9), R(100));
    case 3: return (size_t)sprintf(b, "%u %x size=%uKB user%u seq %u\n", R(65536) * R(9999), R(65536) * 77, R(9999), R(9), 1000 + i);
    case 4: return (size_t)sprintf(b, "17%08u.%06u WARN w%u -> w%u (%d)\n", 60000000 + i, R(65536) * 15, R(12), R(12), (int)R(200) - 100);
    default: return (size_t)sprintf(b, "word %s text %u\n", R(2) ? "a b" : "x", R(3)); }
}
int main(int c, char **v) {
    static char b[8000]; char name[1000], err[256];
    if (c != 2) return 2;
    for (u32 k = 0; k < 64; k++) {
        const u32 kinds = 1 + R(63), lines = 1 + R(k % 2 ? 60 : 12); size_t n = 0; EncOpt o; Stats s;
        for (u32 i = 0; i < lines; i++) for (int j = 0; j < 6; j++) if (kinds >> j & 1 && R(2) && n < 5000) n += line(b + n, j, i);
        if (!n) n = line(b, 0, 0);
        if (k % 8 == 7) n--;                               /* no newline at the end */
        enc_defaults(&o); o.test_seed = k + 1; if (k % 3) o.block = 128u << k % 5;
        snprintf(name, sizeof name, "%s/%u.log", v[1], k);
        FILE *f = fopen(name, "wb"), *in;
        if (!f || fwrite(b, 1, n, f) != n || fclose(f)) { perror(name); return 1; }
        in = fopen(name, "rb"); snprintf(name, sizeof name, "%s/%u.lgm", v[1], k); f = fopen(name, "wb");
        if (!in || !f) { perror(name); return 1; }
        if (lgm_compress(in, f, &o, &s, err)) { fprintf(stderr, "%s\n", err); return 1; }
        fclose(in); fclose(f);
        printf("%s: %llu blocks, %llu plain\n", name, (unsigned long long)s.blocks, (unsigned long long)s.plain_blocks);
    }
    return 0;
}
