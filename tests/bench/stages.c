/* Time of each stage of the encoder and decoder, in MB/s of source. usage: stages RUNS FILE ...
   It includes enc.c to reach the static functions. Best of RUNS, first block only. */
#include "../../src/enc.c"
#include <time.h>
static double sec(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
int main(int argc, char **argv) {
    int runs = argc > 2 ? atoi(argv[1]) : 0;
    if (runs < 1) { fputs("usage: stages RUNS FILE ...\n", stderr); return 2; }
    printf("%-14s %8s %8s %8s %8s %8s\n", "MB/s", "fsm", "parse", "columns", "zstd -3", "checksum");
    for (int a = 2; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        u8 *b = calloc(1, BLOCK_DEFAULT + 2 * PAD + WORD_ROOM), *p = b + PAD;
        if (!f || !b) { perror(argv[a]); return 1; }
        size_t n = fread(p, 1, BLOCK_DEFAULT, f);
        fclose(f);
        while (n && p[n - 1] != '\n') p[--n] = 0;
        p[-1] = '\n';
        double best[5] = { 1e9, 1e9, 1e9, 1e9, 1e9 };
        for (int r = 0; r < runs; r++) for (int mode = 0; mode < 2; mode++) {
            EncOpt o; Stats st; memset(&st, 0, sizeof st);
            enc_defaults(&o);
            o.fast = mode ? FP_ALL : 0;
            File g; Enc es, *e = &es;
            memset(&g, 0, sizeof g);
            g.o = &o; g.stat = &st;
            enc_init(e, &g);
            for (int w = 0; w < 2; w++) {                  /* the second pass has warm memory and tables */
                double t[5];
                for (int i = 0; i < NSTREAM; i++) e->st[i].n = 0;
                t[0] = sec(); parse(e, p, p + n);
                t[1] = sec(); columns(e, p);
                t[2] = sec(); squeeze_all(e, ~ID_STREAMS);
                t[3] = sec(); checksum(p, n);
                t[4] = sec();
                if (!mode) { if (t[1] - t[0] < best[0]) best[0] = t[1] - t[0]; continue; }
                for (int i = 0; i < 4; i++) if (t[i + 1] - t[i] < best[i + 1]) best[i + 1] = t[i + 1] - t[i];
            }
            enc_free(e);
        }
        const char *s = strrchr(argv[a], '/');
        printf("%-14.14s", s ? s + 1 : argv[a]);
        for (int i = 0; i < 5; i++) printf(" %8.0f", (double)n / 1e6 / best[i]);
        puts("");
        free(b);
    }
    return 0;
}
