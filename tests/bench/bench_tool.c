/* Helper of system_bench.sh. It needs only a POSIX system, so all systems measure in the same way.
 *   bench_tool gen MB            writes a synthetic log. Each system makes the same bytes.
 *   bench_tool run N OUT FILE CMD..  runs CMD one time to warm up, then N times or more (until the runs
 *                                take 1 second, 99 at most), with FILE as stdin and OUT as stdout.
 *                                N = 0: one run, without the warm-up. Output, on one line: CPU seconds
 *                                (median, first quartile, third quartile), elapsed seconds (the same), memory in KB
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
#include <sys/types.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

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
#define P(...) n += snprintf(b + n, sizeof b - (size_t)n, __VA_ARGS__)
        if (k < 35) {
            unsigned len = 40 + few(1460);
            P("kernel: FW %s IN=eth%u OUT= SRC=198.51.100.%u DST=10.0.%u.%u LEN=%u TTL=%u ID=%u PROTO=%s SPT=%u DPT=%u\n",
              rnd(5) ? "DROP" : "ACCEPT", few(3), a, few(8), 1 + few(250), len, 40 + few(80), rnd(65536), rnd(4) ? "TCP" : "UDP", p, few(3) ? 443u : 22u + few(8000));
        } else if (k < 55) {
            const char *u = user[few(10)];
            if (rnd(3)) P("sshd[%u]: Failed password for %s from 203.0.113.%u port %u ssh2\n", pid, u, a, p);
            else P("sshd[%u]: Accepted publickey for %s from 10.0.%u.%u port %u ssh2\n", pid, u, few(8), 1 + few(250), p);
        } else if (k < 75) {
            P("httpd[%u]: 192.0.2.%u \"GET %s HTTP/1.1\" %u %u %u.%03u\n", pid, a, page[few(8)], few(12) ? 200u : 404u, few(90000), few(3), rnd(1000));
        } else if (k < 87) {
            P("postfix/smtp[%u]: %08X%02X: to=<user%u@example.com>, relay=mx%u.example.com[192.0.2.%u]:25, delay=%u.%u, status=%s\n",
              pid, rnd(0xffffffffu), rnd(256), few(500), 1 + few(4), 1 + few(20), few(30), rnd(10), status[few(5)]);
        } else if (k < 95) {
            P("dhcpd[%u]: DHCPACK on 10.0.%u.%u to 02:00:5e:%02x:%02x:%02x via eth%u\n", 700 + h, few(8), 1 + a, few(4), few(256), a, few(3));
        } else {
            P("systemd[1]: %s.service: Deactivated successfully, consumed %u.%03us CPU time\n", unit[few(6)], few(20), rnd(1000));
        }
        if ((uint64_t)n > left) n = (int)left;              /* the last line can be cut */
        if (fwrite(b, 1, (size_t)n, stdout) != (size_t)n) { perror("bench_tool: write"); return 1; }
        left -= (uint64_t)n;
    }
    if (fflush(stdout)) { perror("bench_tool: write"); return 1; }
    return 0;
}

/* ---- measurement ---- */
static double sec(struct timeval t) { return (double)t.tv_sec + (double)t.tv_usec / 1e6; }
static int cmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }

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

int main(int argc, char **argv) {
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
