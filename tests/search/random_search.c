/* Random logs with addresses, random permitted encodings, and damage with correct checksums, for src/search.c.
   Without damage, the number of lines must be the same as with a test of each line.
   arguments: seed, seconds. Refer to README.md. */
#include <pthread.h>
#include <sched.h>
/* Random delays, so that the blocks end in a random sequence. */
static int unlock(pthread_mutex_t *m) {
    static __thread unsigned r; static unsigned next;
    const int k = pthread_mutex_unlock(m);
    if (!r) r = __atomic_add_fetch(&next, 1, __ATOMIC_RELAXED) * 2654435761u | 1;
    r = r * 1103515245u + 12345;
    if (r >> 30 == 0) for (unsigned i = r >> 16 & 63; i; i--) sched_yield();
    return k;
}
#define pthread_mutex_unlock unlock
#include "../../src/search.c"
#include <time.h>
static FILE *index_file; static char *old_index; static size_t old_size;
int LLVMFuzzerTestOneInput(const u8 *d, size_t n);
/* The state machine for each term, also for a text. It is a second method for has_text. */
static int by_states(Term *t, const u8 *p, size_t n) { const u32 id = steps(t, &t->text, START, p, n); return !id || !step(t, &t->text, id, '\n'); }
static u64 s;
static u64 R(void) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s >> 11; }
static const char *const term[] = { "10.1.2.3", "1.1.1.1", "2001:db8::1", "::", "00:1a:2b:3c:4d:5e", "00000000-0000-0000-0000-000000000000", "::1", "0.0.0.0",
    "word", "GET 10", "10", "x-10.1", "1", "0", "Dec 12", "h a: ", "a: 10.1.2", "a", "-", "\"GET 10.1.2.4 HTTP\"", "1a", "05", "::2", "w7" };
static size_t text(char *b) {
    char *p = b; int kind[8][6], sep[8][6]; const int kinds = 1 + (int)(R() % 8), lines = 1 + (int)(R() % (R() % 2 ? 300 : 3000));
    for (int i = 0; i < 8; i++) for (int k = 0; k < 6; k++) { kind[i][k] = (int)(R() % 17); sep[i][k] = (int)(R() % 12); }
    for (int i = 0; i < lines; i++) {
        const int f = (int)(R() % (u64)kinds);
        if (R() % 2) p += sprintf(p, "Dec 12 10:%02d:%02d h a: ", i / 60, i % 60);
        for (int k = 0; k <= f % 6; k++) {
            switch (kind[f][k]) {
            case 0: case 1: case 2: p += sprintf(p, "10.1.%d.%d", (int)(R() % 3) + 1, (int)(R() % 4)); break;
            case 3: p += sprintf(p, "%d.1.1.1", (int)(R() % 3)); break;
            case 4: case 5: p += sprintf(p, "2001:db8::%x", (int)(R() % 4)); break;
            case 6: p += sprintf(p, "%s", R() % 2 ? "::1" : "::"); break;
            case 7: case 8: p += sprintf(p, "00:1a:2b:3c:4d:%02x", (int)(R() % 4) + 0x5c); break;
            case 9: p += sprintf(p, "00000000-0000-0000-0000-%012x", (int)(R() % 3)); break;
            case 10: p += sprintf(p, "%s", R() % 3 ? "word" : "x-10.1"); break;
            case 11: p += sprintf(p, "\"GET 10.1.2.%d HTTP\"", (int)(R() % 9)); break;
            case 12: p += sprintf(p, "w%d", (int)(R() % 100000)); break;
            case 13: p += sprintf(p, "%d", (int)(R() % 12)); break;
            case 14: p += sprintf(p, "%x", (int)(R() % 100000)); break;
            case 15: p += sprintf(p, "0%d.1.2.3", (int)(R() % 12)); break;
            default: p += sprintf(p, "2001:DB8:0::%x", (int)(R() % 3)); }
            *p++ = " .:-, =/ \"  "[sep[f][k]];
        }
        *p++ = '\n';
    }
    if (R() % 8 == 0) p--;
    return (size_t)(p - b);
}
/* One search. The caller frees *o. */
static int run(const char *z, size_t zn, Term *const *t, int nt, int show, int threads, u64 mem, FindStats *f, char err[256], char **o, size_t *on) {
    FILE *in = fmemopen((void *)z, zn, "rb"), *out = open_memstream(o, on);
    err[0] = 0;
    const int r = lgm_search(in, out, t, nt, show, threads, mem, index_file, f, err);
    fclose(in); fclose(out);
    return r;
}
static int make_index(const char *z, size_t zn, int threads, u32 share, char **o, size_t *on, char err[256]) {
    FILE *in = fmemopen((void *)z, zn, "rb"), *out = open_memstream(o, on); FindStats f;
    const int r = lgm_index(in, out, threads, 0, share, &f, err);
    fclose(in); fclose(out);
    return r;
}
/* An index with changes in the sections and correct checksums. The caller frees the result. */
static char *hostile_index(const char *p, size_t n, size_t *on) {
    enum { HDR = 152 }; Index x; FILE *f = fmemopen((void *)p, n, "rb"); u8 h[HDR]; Buf o = { 0 };
    if (index_open(&x, f, UINT64_MAX)) abort();
    memcpy(h, p, HDR); buf_put(&o, h, HDR);
    const int one = (int)(R() % 5);
    for (int i = 0; i < IX_SECTIONS; i++) {
        Cur c;
        if (index_section(&x, i, &c)) abort();
        const size_t l = (size_t)(c.e - c.p), room = ZSTD_compressBound(l); u8 *q = malloc(l + 1);
        memcpy(q, c.p, l);
        if (l && (i == one || one == 4)) for (int k = 1 + (int)(R() % 4); k--;) { u8 *a = q + R() % (R() % 2 && l > 50 ? 50 : l); *a = R() % 2 ? (u8)R() : (u8)(*a + (R() % 2 ? 1 : -1)); }
        const size_t z = ZSTD_compress(buf_room(&o, room), room, q, l, 1);
        st64(h + 56 + 24 * i, z); st64(h + 64 + 24 * i, checksum(o.p + o.n, z)); o.n += z; free(q);
    }
    buf_put(&o, p + x.end, n - x.end);
    if (R() % 4 == 0) h[32 + R() % 16] ^= (u8)(1 + R() % 7);
    st64(h + HDR - 8, checksum(h, HDR - 8)); memcpy(o.p, h, HDR);
    if (R() % 8 == 0) o.p[R() % o.n] ^= 1;
    index_close(&x); fclose(f);
    *on = o.n;
    return (char *)o.p;
}
int main(int c, char **v) {
    static char b[1 << 20]; char err[256]; u64 runs = 0, tests = 0, found = 0, limits = 0, all = 0, skipped = 0, larger = 0;
    if (c < 3) return 2;
    s = strtoull(v[1], 0, 10) * 0x9e3779b97f4a7c15ull | 1;
    const time_t e = time(0) + atoi(v[2]);
    while (time(0) < e) {
        const size_t l = text(b); EncOpt o; Stats st; char *z = 0; size_t zn;
        enc_defaults(&o); o.test_seed = R() % 4 ? R() | 1 : 0;
        if (R() % 4) o.block = 64u << R() % 14;            /* many blocks, and lines in more than one block */
        FILE *in = fmemopen(b, l, "rb"), *out = open_memstream(&z, &zn);
        if (lgm_compress(in, out, &o, &st, err)) abort();
        fclose(in); fclose(out);
        char *ix, *ix2; size_t xn, xn2; const u32 share = R() % 3 ? 0 : 1 + (u32)(R() % 16);
        if (make_index(z, zn, 1, share, &ix, &xn, err) || make_index(z, zn, 1 + (int)(R() % 8), share, &ix2, &xn2, err) || xn != xn2 || memcmp(ix, ix2, xn)) { printf("ERROR: seed %s: index. %s\n", v[1], err); return 1; }
        free(ix2);
        for (int i = 0; i < 14; i++) {
            const int nt = R() % 3 ? 1 : 2 + (int)(R() % 2);
            Term *t[3] = { 0 }; const char *name[3] = { "", "", "" };
            char part[3][16];
            for (int k = 0; k < nt; k++) {
                name[k] = term[R() % (sizeof term / sizeof *term)];
                const size_t at = R() % l, n = 2 + R() % 13;   /* or a part of the log, which can go across fields */
                if (R() % 2 && at + n < l && !memchr(b + at, '\n', n)) { memcpy(part[k], b + at, n); part[k][n] = 0; name[k] = part[k]; }
                t[k] = term_new(name[k]);
            }
            FindStats f; Buf want = { 0 }; char *o1, *o2, e2[256]; size_t n1, n2; u64 lines = 0;
            for (char *p = b, *end = b + l; p < end;) {
                char *q = memchr(p, '\n', (size_t)(end - p));
                if (!q) q = end;
                int all = 1;
                for (int k = 0; k < nt; k++) all &= by_states(t[k], (u8 *)p, (size_t)(q - p));
                if (all) { buf_put(&want, p, (size_t)(q - p)); buf_put(&want, "\n", 1); lines++; }
                p = q + 1;
            }
            const int n = 1 + (int)(R() % 8);
            if (run(z, zn, t, nt, SHOW_LINES, n, 0, &f, err, &o1, &n1) || f.found != lines || n1 != want.n || (n1 && memcmp(o1, want.p, n1))) {
                printf("ERROR: seed %s, term %s %s %s, %d threads: %llu lines, not %llu. %s\n", v[1], name[0], name[1], name[2], n, (unsigned long long)f.found, (unsigned long long)lines, err);
                FILE *w = fopen("bad.log", "wb"); fwrite(b, 1, l, w); fclose(w); w = fopen("bad.lgm", "wb"); fwrite(z, 1, zn, w); fclose(w); return 1;
            }
            free(o1);
            /* The same with the index, with the index of a different file, and with a hostile index. */
            for (int k = 0; k < 3; k++) {
                char *h = k == 2 ? hostile_index(ix, xn, &n2) : NULL;
                if (k == 1 && !old_index) continue;
                index_file = k == 0 ? fmemopen(ix, xn, "rb") : k == 1 ? fmemopen(old_index, old_size, "rb") : fmemopen(h, n2, "rb");
                const int r = run(z, zn, t, nt, SHOW_LINES, n, 0, &f, err, &o1, &n1);
                fclose(index_file); index_file = NULL;
                if (k == 0) { all += f.blocks; skipped += f.skipped; larger += f.note != NULL; }
                if (r || (k == 1 && !f.note) || (k == 2 ? f.found > lines : f.found != lines || n1 != want.n || (n1 && memcmp(o1, want.p, n1)))) {
                    printf("ERROR: seed %s, term %s %s %s, index %d: %llu lines, not %llu. %s %s\n", v[1], name[0], name[1], name[2], k, (unsigned long long)f.found, (unsigned long long)lines, err, f.note ? f.note : ""); return 1;
                }
                free(o1); free(h);
            }
            /* The count, and the same summary for each number of threads. */
            if (run(z, zn, t, nt, SHOW_COUNT, n, 0, &f, err, &o1, &n1) || f.found != lines || n1) { printf("ERROR: seed %s, %s %s %s: count %llu, not %llu\n", v[1], name[0], name[1], name[2], (unsigned long long)f.found, (unsigned long long)lines); return 1; }
            free(o1);
            if (run(z, zn, t, nt, SHOW_SUMMARY, 1, 0, &f, err, &o1, &n1) || f.found != lines || run(z, zn, t, nt, SHOW_SUMMARY, n, 0, &f, err, &o2, &n2) || n1 != n2 || (n1 && memcmp(o1, o2, n1))) { printf("ERROR: seed %s, %s %s %s: summary\n%s\n%s\n", v[1], name[0], name[1], name[2], o1, o2); return 1; }
            u64 sum = 0;
            for (char *p = strchr(o1, '\n'); p && p[1]; p = strchr(p + 1, '\n')) sum += strtoull(p + 1, NULL, 10);
            if (sum != lines) { printf("ERROR: seed %s, %s: the summary has %llu lines, not %llu\n%s", v[1], name[0], (unsigned long long)sum, (unsigned long long)lines, o1); return 1; }
            free(o1); free(o2);
            /* A small memory limit: the same lines or the same error for each number of threads. */
            const u64 mem = (u64)1 << (12 + R() % 12);
            const int r1 = run(z, zn, t, nt, SHOW_LINES, 1, mem, &f, err, &o1, &n1), r2 = run(z, zn, t, nt, SHOW_LINES, n, mem, &f, e2, &o2, &n2);
            if (r1 != r2 || strcmp(err, e2) || n1 != n2 || (n1 && memcmp(o1, o2, n1))) { printf("ERROR: seed %s, %d threads, limit %llu: %d %s, %d %s, %zu %zu bytes\n", v[1], n, (unsigned long long)mem, r1, err, r2, e2, n1, n2); return 1; }
            limits += r1 != 0;
            free(o1); free(o2); buf_free(&want); for (int k = 0; k < nt; k++) term_free(t[k]);
             tests++; found += lines;
        }
        for (int k = 0; k < 12; k++, runs++) {
            u8 *q = malloc(zn + 1); int m = 1 + (int)(R() % 4);
            memcpy(q, z, zn);
            while (m--) { const size_t at = R() % 4 ? 48 + R() % (zn - 48) : R() % zn; q[at] = R() % 2 ? (u8)R() : (u8)(q[at] + (R() % 2 ? 1 : -1)); }
            LLVMFuzzerTestOneInput(q, zn); free(q);
        }
        free(z); free(old_index); old_index = ix; old_size = xn;
    }
    printf("seed %s: %llu searches with %llu lines found, %llu refused for the memory limit, %llu files with damage, no error. The index rejected %llu of %llu blocks, not used %llu times\n", v[1], (unsigned long long)tests, (unsigned long long)found, (unsigned long long)limits, (unsigned long long)runs, (unsigned long long)skipped, (unsigned long long)all, (unsigned long long)larger);
    return 0;
}
