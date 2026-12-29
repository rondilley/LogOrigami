/* A small fuzz engine with coverage feedback, for systems without libFuzzer, for example macOS and Windows.
   It starts LLVMFuzzerTestOneInput of a file in tests/fuzz. Compile the project files with -fsanitize-coverage=trace-pc,
   but not this file. arguments: seed, seconds, largest input, OUT, input files. OUT is a directory that must exist: it gets
   each input that found new code. With 0 seconds it only runs the input files.
   -DSANITIZER: the program has the address sanitizer. -DGUARD: the allocator counts the allocations with guard_live(). */
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);
#ifdef GUARD
long guard_live(void);                                     /* allocations that are not free */
#else
static long guard_live(void) { return 0; }
#endif
#ifdef SANITIZER
void __sanitizer_set_death_callback(void (*f)(void));
#endif
enum { MAP = 1 << 16, KEEP = 20000 };
static uint8_t map[MAP], seen[MAP];
static uint8_t *item[KEEP], *cur; static size_t size[KEEP], cur_n; static int items;
static const char *dir, *seed_name; static volatile time_t started;
static uint64_t s;
static uint64_t R(void) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s >> 11; }
void __sanitizer_cov_trace_pc(void) {
    const uintptr_t pc = (uintptr_t)__builtin_return_address(0);
    uint8_t *m = map + ((pc * 0x9e3779b97f4a7c15ull) >> 48);
    if (*m < 255) ++*m;                                    /* a lost count of a thread is not important */
}
static void save(const char *kind, unsigned k) {
    char name[600]; snprintf(name, sizeof name, "%s/%s-%s-%u", dir, kind, seed_name, k);
    FILE *f = fopen(name, "wb");
    if (f) { fwrite(cur, 1, cur_n, f); fclose(f); }
}
static void stop(const char *why) { save("crash", 0); printf("ERROR: seed %s: %s. The input is in %s/crash-%s-0\n", seed_name, why, dir, seed_name); fflush(stdout); _Exit(1); }
#ifdef SANITIZER
static void on_death(void) { save("crash", 0); }
#endif
static void on_signal(int n) { stop(n == SIGABRT ? "abort" : n == SIGILL ? "undefined behavior" : "bad memory access"); }
#ifdef _WIN32
static LONG WINAPI on_fault(EXCEPTION_POINTERS *e) {
    char t[80]; snprintf(t, sizeof t, "exception %lx at %p", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    stop(t); return 0;
}
#endif
static void *watch(void *x) {
    for (struct timespec t = { 1, 0 };; nanosleep(&t, NULL)) if (started && time(0) - started > 25) stop("too slow");
    return x;
}
static int run(void) {                                     /* returns 1 if there is new code or a new number of times */
    int found = 0;
    memset(map, 0, MAP);
    const long live = guard_live(); static int warm;
    started = time(0); LLVMFuzzerTestOneInput(cur, cur_n); started = 0;
    if (warm++ && guard_live() != live) stop("memory that is not free");
    for (int i = 0; i < MAP; i++) if (map[i]) {
        const uint8_t v = map[i] < 4 ? (uint8_t)(1 << (map[i] - 1)) : map[i] < 8 ? 8 : map[i] < 16 ? 16 : map[i] < 32 ? 32 : map[i] < 128 ? 64 : 128;
        if (v & ~seen[i]) { seen[i] |= v; found = 1; }
    }
    return found;
}
static void keep(void) { if (items < KEEP) { item[items] = malloc(cur_n + 1); memcpy(item[items], cur, cur_n); size[items++] = cur_n; } }
int main(int c, char **v) {
    if (c < 5) return 2;
    seed_name = v[1]; s = strtoull(v[1], 0, 10) * 0x9e3779b97f4a7c15ull | 1; dir = v[4];
    const time_t end = time(0) + atoi(v[2]); const size_t most = strtoull(v[3], 0, 10); uint64_t runs = 0; int blocks = 0; pthread_t t;
    signal(SIGABRT, on_signal);
#ifdef SANITIZER
    __sanitizer_set_death_callback(on_death);              /* it shows its own report */
#elif !defined _WIN32
    signal(SIGSEGV, on_signal); signal(SIGILL, on_signal);
#endif
#ifdef _WIN32
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS); SetUnhandledExceptionFilter(on_fault);   /* it gives the address */
#endif
    cur = malloc(most + 1); pthread_create(&t, NULL, watch, NULL);
    for (int i = 5; i < c; i++) {
        FILE *f = fopen(v[i], "rb");
        if (!f) { perror(v[i]); return 2; }
        cur_n = fread(cur, 1, most, f); fclose(f);
        run(); runs++; keep();
    }
    if (!items) { cur_n = 1; cur[0] = 0; run(); keep(); }
    const int first = items;
    while (time(0) < end) {
        const int from = R() % 2 && items > 50 ? items - 1 - (int)(R() % 50) : (int)(R() % (uint64_t)items);
        cur_n = size[from]; memcpy(cur, item[from], cur_n);
        for (int k = 1 << R() % 5; k--;) {
            const size_t at = cur_n ? R() % cur_n : 0, l = 1 + R() % (R() % 4 ? 8 : 64);
            static const uint8_t odd[] = { 0, 1, 127, 128, 255, 254, 32, 10, '0', '9', '.', ':' };
            switch (cur_n ? R() % 9 : 4) {
            case 0: cur[at] ^= (uint8_t)(1 << R() % 8); break;
            case 1: cur[at] = (uint8_t)R(); break;
            case 2: cur[at] = (uint8_t)(cur[at] + (int)(R() % 17) - 8); break;
            case 3: cur[at] = odd[R() % sizeof odd]; break;
            case 4: if (cur_n + l <= most) { memmove(cur + at + l, cur + at, cur_n - at); for (size_t i = 0; i < l; i++) cur[at + i] = (uint8_t)R(); cur_n += l; } break;
            case 5: if (at + l <= cur_n) { memmove(cur + at, cur + at + l, cur_n - at - l); cur_n -= l; } break;
            case 6: { const size_t to = R() % cur_n; const size_t m = l < cur_n - (at > to ? at : to) ? l : cur_n - (at > to ? at : to); memmove(cur + to, cur + at, m); break; }
            case 7: { const int o = (int)(R() % (uint64_t)items); if (size[o]) { const size_t a = R() % size[o]; size_t m = 1 + R() % (size[o] - a); if (at + m > most) m = most - at; memcpy(cur + at, item[o] + a, m); if (at + m > cur_n) cur_n = at + m; } break; }
            default: if (at + 4 <= cur_n) { uint32_t x; memcpy(&x, cur + at, 4); x += (uint32_t)(R() % 65) - 32; memcpy(cur + at, &x, 4); } }
        }
        runs++;
        if (run()) { keep(); save("new", (unsigned)items); }
    }
    for (int i = 0; i < MAP; i++) blocks += seen[i] != 0;
    printf("seed %s: %llu runs, %d places in the code, %d inputs at the start and %d new, no error\n", v[1], (unsigned long long)runs, blocks, first, items - first);
    fflush(stdout); _Exit(0);
}
