/* Helper of system_bench.sh. It needs only a POSIX system or Windows, so all systems measure in the same way.
 *   bench_tool gen MB            writes a synthetic log. Each system makes the same bytes.
 *   bench_tool run N OUT FILE CMD..  runs CMD one time to warm up, then N times or more (until the runs
 *                                take 1 second, 99 at most), with FILE as stdin and OUT as stdout.
 *                                N = 0: one run, without the warm-up. Output, on one line: CPU seconds
 *                                (median, first quartile, third quartile), elapsed seconds (the same), memory in KB
 *   bench_tool system            Windows only: the system data, as lines of NAME=VALUE
 *   bench_tool load              Windows only: the average number of busy CPUs in one second
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define PSAPI_VERSION 2
#include <io.h>
#include <windows.h>
#include <psapi.h>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#include <cpuid.h>
#define HAVE_TSC 1
#endif
#else
#include <sys/types.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

/* ---- synthetic log: integers only, thus no difference between systems ---- */
static uint64_t seed = 88172645463325252u;
static unsigned rnd(unsigned n) {
    seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
    return (unsigned)((seed >> 32) % n);
}
/* Small values are frequent, as in real logs. */
static unsigned few(unsigned n) { unsigned a = rnd(n), b = rnd(n), c = rnd(n); a = a < b ? a : b; return a < c ? a : c; }

static int gen(long mb) {
    static const char *user[] = { "root", "admin", "alice", "bob", "carol", "backup", "oracle", "test", "deploy", "guest" };
    static const char *page[] = { "/", "/index.html", "/login", "/api/v1/items", "/static/site.css", "/static/app.js", "/images/logo.png", "/search" };
    static const char *status[] = { "sent", "sent", "sent", "deferred", "bounced" };
    static const char *unit[] = { "logrotate", "apt-daily", "fstrim", "man-db", "backup", "metrics" };
    uint64_t left = (uint64_t)mb * 1000000, t = 0;
    char b[512];
    while (left) {
        unsigned s, k = rnd(100), h = few(12), pid = 400 + few(3000) * 7, a = few(200), p = 1024 + rnd(64000);
        int n;
        if (rnd(4) == 0) t += 1 + few(4);
        s = (unsigned)(t % 86400);
        n = snprintf(b, sizeof b, "2026-01-%02uT%02u:%02u:%02u+00:00 host%02u ", 1 + (unsigned)(t / 86400 % 28), s / 3600, s / 60 % 60, s % 60, h);
/* C does not specify the sequence of calls in an argument list: GCC and clang are different. Thus each random
   value has its own statement. The sequence is that of GCC, which made the first reports. */
#define P(...) n += snprintf(b + n, sizeof b - (size_t)n, __VA_ARGS__)
        if (k < 35) {
            unsigned len = 40 + few(1460), dpt = few(3) ? 443u : 22u + few(8000), tcp = rnd(4), id = rnd(65536), ttl = 40 + few(80);
            unsigned d = 1 + few(250), c = few(8), eth = few(3), drop = rnd(5);
            P("kernel: FW %s IN=eth%u OUT= SRC=198.51.100.%u DST=10.0.%u.%u LEN=%u TTL=%u ID=%u PROTO=%s SPT=%u DPT=%u\n",
              drop ? "DROP" : "ACCEPT", eth, a, c, d, len, ttl, id, tcp ? "TCP" : "UDP", p, dpt);
        } else if (k < 55) {
            const char *u = user[few(10)];
            if (rnd(3)) P("sshd[%u]: Failed password for %s from 203.0.113.%u port %u ssh2\n", pid, u, a, p);
            else {
                unsigned d = 1 + few(250), c = few(8);
                P("sshd[%u]: Accepted publickey for %s from 10.0.%u.%u port %u ssh2\n", pid, u, c, d, p);
            }
        } else if (k < 75) {
            unsigned ms = rnd(1000), sec = few(3), size = few(90000), good = few(12), path = few(8);
            P("httpd[%u]: 192.0.2.%u \"GET %s HTTP/1.1\" %u %u %u.%03u\n", pid, a, page[path], good ? 200u : 404u, size, sec, ms);
        } else if (k < 87) {
            unsigned st = few(5), tenth = rnd(10), sec = few(30), ip = 1 + few(20), mx = 1 + few(4), to = few(500), q1 = rnd(256), q0 = rnd(0xffffffffu);
            P("postfix/smtp[%u]: %08X%02X: to=<user%u@example.com>, relay=mx%u.example.com[192.0.2.%u]:25, delay=%u.%u, status=%s\n",
              pid, q0, q1, to, mx, ip, sec, tenth, status[st]);
        } else if (k < 95) {
            unsigned eth = few(3), m1 = few(256), m0 = few(4), c = few(8);
            P("dhcpd[%u]: DHCPACK on 10.0.%u.%u to 02:00:5e:%02x:%02x:%02x via eth%u\n", 700 + h, c, 1 + a, m0, m1, a, eth);
        } else {
            unsigned ms = rnd(1000), sec = few(20), name = few(6);
            P("systemd[1]: %s.service: Deactivated successfully, consumed %u.%03us CPU time\n", unit[name], sec, ms);
        }
        if ((uint64_t)n > left) n = (int)left;              /* the last line can be cut */
        if (fwrite(b, 1, (size_t)n, stdout) != (size_t)n) { perror("bench_tool: write"); return 1; }
        left -= (uint64_t)n;
    }
    if (fflush(stdout)) { perror("bench_tool: write"); return 1; }
    return 0;
}

/* ---- measurement ---- */
static int cmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }

#ifdef _WIN32
static double ticks(FILETIME t) { return (double)((uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime) / 1e7; }
static double now(void) { LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); return (double)t.QuadPart / (double)f.QuadPart; }
static int winerr(const char *what) { fprintf(stderr, "bench_tool: %s: Windows error %lu\n", what, GetLastError()); return 1; }

static int once(const char *out, const char *file, char **cmd, double *cpu, double *wall, long *kb) {
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    STARTUPINFOA si = { .cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES };
    PROCESS_INFORMATION p;
    PROCESS_MEMORY_COUNTERS m = { .cb = sizeof m };
    FILETIME t0, t1, k, u;
    DWORD st;
    char line[8192];
    size_t n = 0;
    /* The arguments have no quotation marks, but the path of the program can have spaces. */
    for (int i = 0; cmd[i]; i++) {
        int w = snprintf(line + n, sizeof line - n, "%s\"%s\"", i ? " " : "", cmd[i]);
        if (w < 0 || (size_t)w >= sizeof line - n) { fputs("bench_tool: the command is too long\n", stderr); return 1; }
        n += (size_t)w;
    }
    si.hStdInput = CreateFileA(file, GENERIC_READ, FILE_SHARE_READ, &sa, OPEN_EXISTING, 0, NULL);
    if (si.hStdInput == INVALID_HANDLE_VALUE) return winerr(file);
    si.hStdOutput = CreateFileA(out, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, 0, NULL);
    if (si.hStdOutput == INVALID_HANDLE_VALUE) { winerr(out); CloseHandle(si.hStdInput); return 1; }
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    double a = now();
#ifdef HAVE_TSC
    uint64_t c0 = __rdtsc();
#endif
    int ok = CreateProcessA(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &p);
    if (!ok) winerr(cmd[0]);
    CloseHandle(si.hStdInput); CloseHandle(si.hStdOutput);
    if (!ok) return 1;
    WaitForSingleObject(p.hProcess, INFINITE);
    *wall = now() - a;
#ifdef HAVE_TSC
    uint64_t c1 = __rdtsc();
#endif
    ok = GetExitCodeProcess(p.hProcess, &st) && GetProcessTimes(p.hProcess, &t0, &t1, &k, &u) && GetProcessMemoryInfo(p.hProcess, &m, sizeof m);
    if (!ok) winerr("measurement");
    else if (st) { fprintf(stderr, "bench_tool: %s failed (status %lu)\n", cmd[0], st); ok = 0; }
    else {
        *cpu = ticks(k) + ticks(u);
#ifdef HAVE_TSC
        /* The CPU times of Windows have steps of 15.6 ms. The cycles are exact, and have the frequency of the TSC. */
        ULONG64 c;
        if (QueryProcessCycleTime(p.hProcess, &c) && c && c1 > c0) {
            double exact = (double)c / (double)(c1 - c0) * *wall;
            if (getenv("BENCH_TOOL_DEBUG")) fprintf(stderr, "cycles %.4f s, times %.4f s\n", exact, *cpu);
            *cpu = exact;
        }
#endif
        *kb = (long)(m.PeakWorkingSetSize / 1024);
    }
    CloseHandle(p.hThread); CloseHandle(p.hProcess);
    return !ok;
}

static void reg(const char *key, const char *name, char *b, DWORD n) {
    if (RegGetValueA(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, NULL, b, &n)) *b = 0;
}

static int sysdata(void) {
    static const char nt[] = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", c0[] = "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
    char s[256], v[256], b[256];
    DWORD mhz = 0, n = sizeof mhz;
    SYSTEM_INFO si;
    MEMORYSTATUSEX ms = { .dwLength = sizeof ms };
    SYSTEM_POWER_STATUS ps;
    reg(nt, "ProductName", s, sizeof s); reg(nt, "DisplayVersion", v, sizeof v); reg(nt, "CurrentBuildNumber", b, sizeof b);
    /* The registry of Windows 11 contains the name Windows 10. */
    if (!strncmp(s, "Windows 10", 10) && atoi(b) >= 22000) s[9] = '1';
    printf("os=%s %s\nbuild=%s\n", s, v, b);
    reg(c0, "ProcessorNameString", s, sizeof s); printf("cpu=%s\n", s);
    if (!RegGetValueA(HKEY_LOCAL_MACHINE, c0, "~MHz", RRF_RT_REG_DWORD, NULL, &mhz, &n)) printf("mhz=%lu\n", mhz);
    reg("HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemProductName", s, sizeof s); printf("model=%s\n", s);
    GetSystemInfo(&si); printf("page=%lu\nlogical=%lu\n", si.dwPageSize, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    if (GlobalMemoryStatusEx(&ms)) printf("ram=%llu\n", (unsigned long long)ms.ullTotalPhys);
    if (GetSystemPowerStatus(&ps) && ps.ACLineStatus < 2) printf("power=%s\n", ps.ACLineStatus ? "mains" : "battery");
    n = 0;
    GetLogicalProcessorInformationEx(RelationAll, NULL, &n);
    char *p = malloc(n);
    if (p && GetLogicalProcessorInformationEx(RelationAll, (void *)p, &n)) {
        int cores = 0, seen[4] = { 0 };
        for (DWORD i = 0; i < n;) {
            SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *x = (void *)(p + i);
            if (x->Relationship == RelationProcessorCore) cores++;
            if (x->Relationship == RelationCache && x->Cache.Level < 4 && x->Cache.Type != CacheInstruction && !seen[x->Cache.Level]++)
                printf("l%d=%lu\n", x->Cache.Level, x->Cache.CacheSize);
            i += x->Size;
        }
        printf("cores=%d\n", cores);
    }
    free(p);
#ifdef HAVE_TSC
    unsigned r[4];
    if (__get_cpuid(1, r, r + 1, r + 2, r + 3) && r[2] >> 31) puts("hypervisor=1");
    printf("feat=");
#define FEAT(f) if (__builtin_cpu_supports(#f)) printf("%s ", #f)
    __builtin_cpu_init();
    if (__builtin_cpu_supports("sse4.2")) printf("sse4_2 ");
    FEAT(avx2); FEAT(bmi2); FEAT(avx512f); FEAT(avx512bw);
    puts("");
#endif
    return 0;
}

static int load(void) {
    FILETIME i0, k0, u0, i1, k1, u1;
    if (!GetSystemTimes(&i0, &k0, &u0)) return winerr("load");
    Sleep(1000);
    if (!GetSystemTimes(&i1, &k1, &u1)) return winerr("load");
    double all = ticks(k1) - ticks(k0) + ticks(u1) - ticks(u0), idle = ticks(i1) - ticks(i0);     /* the kernel time includes the idle time */
    printf("%.2f\n", all > 0 ? (all - idle) / all * (double)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS) : 0);
    return 0;
}
#else
static double sec(struct timeval t) { return (double)t.tv_sec + (double)t.tv_usec / 1e6; }

static int once(const char *out, const char *file, char **cmd, double *cpu, double *wall, long *kb) {
    struct timespec a, b;
    struct rusage u;
    int st;
    pid_t p, r;
    clock_gettime(CLOCK_MONOTONIC, &a);
    p = fork();
    if (p < 0) { perror("bench_tool: fork"); return 1; }
    if (p == 0) {
        int i = open(file, O_RDONLY), o = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (i < 0 || o < 0 || dup2(i, 0) < 0 || dup2(o, 1) < 0) { perror(file); _exit(126); }
        close(i); close(o);
        execvp(cmd[0], cmd);
        perror(cmd[0]);
        _exit(127);
    }
    do r = wait4(p, &st, 0, &u); while (r < 0 && errno == EINTR);
    clock_gettime(CLOCK_MONOTONIC, &b);
    if (r < 0) { perror("bench_tool: wait4"); return 1; }
    if (!WIFEXITED(st) || WEXITSTATUS(st)) { fprintf(stderr, "bench_tool: %s failed (status %d)\n", cmd[0], st); return 1; }
    *cpu = sec(u.ru_utime) + sec(u.ru_stime);
    *wall = (double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9;
#ifdef __APPLE__
    *kb = u.ru_maxrss / 1024;                               /* macOS gives bytes */
#else
    *kb = u.ru_maxrss;
#endif
    return 0;
}
#endif

int main(int argc, char **argv) {
#ifdef _WIN32
    _setmode(1, _O_BINARY);
    if (argc == 2 && !strcmp(argv[1], "system")) return sysdata();
    if (argc == 2 && !strcmp(argv[1], "load")) return load();
#endif
    if (argc == 3 && !strcmp(argv[1], "gen") && atol(argv[2]) > 0) return gen(atol(argv[2]));
    if (argc >= 6 && !strcmp(argv[1], "run")) {
        double c[99], w[99], sum = 0;
        long kb, top = 0;
        int n = atoi(argv[2]);
        if (n < 0 || n > 99) { fputs("bench_tool: N must be 0 to 99\n", stderr); return 2; }
        int fast = n > 0, i = 0;
        if (fast && once(argv[3], argv[4], argv + 5, c, w, &kb)) return 1;
        do {
            if (once(argv[3], argv[4], argv + 5, c + i, w + i, &kb)) return 1;
            if (kb > top) top = kb;
            sum += w[i++];
        } while (i < n || (fast && sum < 1 && i < 99));
        n = i;
        qsort(c, (size_t)n, sizeof *c, cmp);
        qsort(w, (size_t)n, sizeof *w, cmp);
        printf("%.6f %.6f %.6f %.6f %.6f %.6f %ld\n", c[n / 2], c[n / 4], c[n - 1 - n / 4], w[n / 2], w[n / 4], w[n - 1 - n / 4], top);
        return 0;
    }
    fputs("usage: bench_tool gen MB | bench_tool run N OUT FILE COMMAND [ARGUMENT ...]\n", stderr);
    return 2;
}
