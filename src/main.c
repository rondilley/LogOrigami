/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* logami: command line. */
#include "lgm.h"
#include <errno.h>
#include <stdlib.h>
#include <fcntl.h>
#include <getopt.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "unknown"
#endif

static const char usage[] =
    "usage: logami [OPTION ...] [FILE ...]\n"
    "Compresses each FILE to FILE.lgm, or stdin to stdout. It keeps the source files.\n\n"
    "  -d, --decompress    decompress\n"
    "  -t, --test          do a test of compressed files\n"
    "  -c, --stdout        write to stdout\n"
    "  -o, --output FILE   write to FILE\n"
    "  -f, --force         write over files that exist\n"
    "      --recover       decompress a file with damage: write all good blocks\n"
    "  -k, --keep          keep the source files (this is always so)\n"
    "  -1 .. -9            1 (--fast) is the fastest, 9 (--best) is the smallest. The default is 3.\n"
    "  -T, --threads N     number of threads (0 = all CPUs). The default is half of the CPUs, 8 at most.\n"
    "                      The output does not change with N. Each thread uses about 50 MB.\n"
    "  -v, --verbose       show the ratio, the speed, and the memory. -v -v shows each stream.\n"
    "      --verify        for debugging: decode each block and compare it with the source\n"
    "  -h, --help          show this text\n"
    "  -V, --version       show the version\n";
static const char version[] =
    "logami " PACKAGE_VERSION "\n"
    "Copyright (c) 2026, Ron Dilley\n"
    "License GPLv3+: GNU GPL version 3 or later. There is NO WARRANTY.\n"
    "This program contains zstd, Copyright (c) Meta Platforms, Inc. and affiliates (BSD license).\n";
static const struct option longopt[] = {
    { "decompress", 0, NULL, 'd' }, { "test", 0, NULL, 't' }, { "stdout", 0, NULL, 'c' }, { "output", 1, NULL, 'o' },
    { "force", 0, NULL, 'f' }, { "keep", 0, NULL, 'k' }, { "fast", 0, NULL, '1' }, { "best", 0, NULL, '9' },
    { "threads", 1, NULL, 'T' }, { "verbose", 0, NULL, 'v' }, { "help", 0, NULL, 'h' }, { "version", 0, NULL, 'V' },
    { "verify", 0, NULL, 'y' }, { "recover", 0, NULL, 'r' },
    { NULL, 0, NULL, 0 } };

static double now(clockid_t c) { struct timespec t; clock_gettime(c, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }

/* The largest resident memory in MB. On Linux, ru_maxrss can include the program that started this one. */
static double peak_mb(void) {
    FILE *f = fopen("/proc/self/status", "r");
    long kb = 0; char l[256];
    if (f) { while (fgets(l, sizeof l, f)) if (sscanf(l, "VmHWM: %ld", &kb) == 1) break; fclose(f); }
    if (!kb) {
        struct rusage u;
        getrusage(RUSAGE_SELF, &u);
        kb = u.ru_maxrss;
#ifdef __APPLE__
        kb /= 1024;
#endif
    }
    return (double)kb / 1024;
}

static void report(const char *name, const Stats *s, int decoded, int verbose, double el, double cpu) {
    static const char *const sn[NSTREAM] = { "template text", "string lengths", "string text", "template table", "line templates",
        "line times", "encodings", "same bits", "integers", "addresses", "hex", "table positions", "string IDs",
        "inline lengths", "inline text", "raw lengths", "raw or plain text", "relations", "links" };
    double mb = (double)s->in / 1e6;
    fprintf(stderr, "%s: %llu -> %llu bytes, %.2f times smaller\n", name, (unsigned long long)s->in, (unsigned long long)s->out, s->out ? (double)s->in / (double)s->out : 0);
    fprintf(stderr, "  time %.3f s (%.0f MB/s), CPU %.3f s (%.0f MB/s), memory %.0f MB\n", el, mb / (el > 1e-6 ? el : 1e-6), cpu, mb / (cpu > 1e-6 ? cpu : 1e-6), peak_mb());
    fprintf(stderr, "  blocks %llu (plain %llu), lines %llu, templates %llu, strings %llu\n", (unsigned long long)s->blocks,
            (unsigned long long)s->plain_blocks, (unsigned long long)s->lines, (unsigned long long)s->templates, (unsigned long long)s->strings);
    if (decoded || verbose < 2) return;
    fprintf(stderr, "  raw lines %llu, expected template correct %.1f%%, dictionary copy %llu bytes\n", (unsigned long long)s->raw_lines,
            s->lines ? 100.0 * (double)s->guided / (double)s->lines : 0, (unsigned long long)s->dict_copy);
    fprintf(stderr, "  %-18s %12s %12s %7s\n", "stream", "bytes", "in the file", "part");
    for (int i = 0; i < NSTREAM; i++)
        if (s->sraw[i]) fprintf(stderr, "  %-18s %12llu %12llu %6.1f%%\n", sn[i], (unsigned long long)s->sraw[i], (unsigned long long)s->sz[i], 100.0 * (double)s->sz[i] / (double)s->out);
}

typedef struct { int dec, test, recover, to_stdout, force, verbose; const char *output; EncOpt enc; } Opt;

static int fail(const char *name, const char *why) { fprintf(stderr, "logami: %s: %s\n", name, why); return 1; }

static int cores(void) { long n = sysconf(_SC_NPROCESSORS_ONLN); return n < 1 ? 1 : n > THREADS_MAX ? THREADS_MAX : (int)n; }
/* Half of the CPUs, because two of them are frequently one core. 8 at most, because of the memory. */
static int default_threads(void) { int n = cores() / 2; return n < 1 ? 1 : n > 8 ? 8 : n; }

static int one(const char *name, const Opt *o) {
    int std = !strcmp(name, "-"), bad;
    char path[4096] = "", err[256];
    const char *shown = std ? "stdin" : name, *dst = o->output;
    struct stat a, b;
    FILE *in = std ? stdin : fopen(name, "rb"), *out = NULL;
    Stats st;
    if (!in) return fail(shown, strerror(errno));
    if (fstat(fileno(in), &a)) { bad = fail(shown, strerror(errno)); goto close_in; }
    if (S_ISDIR(a.st_mode)) { bad = fail(shown, "is a directory"); goto close_in; }
    if (!o->test && !dst && !o->to_stdout && !std) {
        size_t n = strlen(name);
        if (n + 5 > sizeof path) { bad = fail(shown, "the name is too long"); goto close_in; }
        memcpy(path, name, n + 1);
        if (!o->dec) memcpy(path + n, ".lgm", 5);
        else if (n > 4 && !strcmp(name + n - 4, ".lgm")) path[n - 4] = 0;
        else { bad = fail(shown, "the name does not end with .lgm. Use -c or -o."); goto close_in; }
        dst = path;
    }
    if (dst) {
        if (!stat(dst, &b) && a.st_dev == b.st_dev && a.st_ino == b.st_ino) { bad = fail(dst, "is the source file"); goto close_in; }
        /* If the user did not give the name, do not write through a symbolic link. */
        int fd = open(dst, O_WRONLY | O_CREAT | (dst == path ? O_NOFOLLOW : 0) | (o->force ? O_TRUNC : O_EXCL), std ? 0666 : a.st_mode & 0666);
        if (fd < 0 || !(out = fdopen(fd, "wb"))) { bad = fail(dst, errno == EEXIST ? "exists. Use -f to write over it." : strerror(errno)); if (fd >= 0) close(fd); goto close_in; }
    } else if (!o->test) {
        out = stdout;
        if (!o->dec && isatty(STDOUT_FILENO)) { bad = fail(shown, "does not write compressed data to a terminal"); goto close_in; }
    }
    setvbuf(in, NULL, _IONBF, 0);                          /* the reads and writes are large */
    if (out) setvbuf(out, NULL, _IOFBF, 1 << 16);
    double t = o->verbose ? now(CLOCK_MONOTONIC) : 0, c = o->verbose ? now(CLOCK_PROCESS_CPUTIME_ID) : 0;
    bad = o->recover ? lgm_recover(in, out, shown, &st, err) : o->dec || o->test ? lgm_decompress(in, out, o->enc.threads, &st, err) : lgm_compress(in, out, &o->enc, &st, err);
    if (bad) fail(shown, err);
    if (dst) {
        if (fclose(out) && !bad) bad = fail(dst, strerror(errno));
        /* Good blocks are useful: keep an incomplete text, but not an incomplete .lgm file. */
        if (bad && !o->dec) unlink(dst);
    }
    if (!bad && o->verbose) report(shown, &st, o->dec || o->test, o->verbose, now(CLOCK_MONOTONIC) - t, now(CLOCK_PROCESS_CPUTIME_ID) - c);
    bad = bad != 0;
close_in:
    if (!std) fclose(in);
    return bad;
}

int main(int argc, char **argv) {
    Opt o = { 0 };
    int c, bad = 0;
    enc_defaults(&o.enc);
    o.enc.threads = default_threads();
    while ((c = getopt_long(argc, argv, "123456789cdfhktvVT:o:x:", longopt, NULL)) != -1) switch (c) {
    case 'c': o.to_stdout = 1; break;
    case 'd': o.dec = 1; break;
    case 'f': o.force = 1; break;
    case 'k': break;
    case 't': o.test = 1; break;
    case 'V': fputs(version, stdout); return 0;
    case 'v': o.verbose++; break;
    case 'o': o.output = optarg; break;
    case 'T': {
        char *e; long n = strtol(optarg, &e, 10);
        if (*e || e == optarg || n < 0 || n > THREADS_MAX) { fprintf(stderr, "logami: -T must be 0 to %d\n", THREADS_MAX); return 2; }
        o.enc.threads = n ? (int)n : cores();
        break;
    }
    case 'y': o.enc.verify = 1; break;
    case 'r': o.recover = o.dec = 1; break;
    case 'x': o.enc.fast = (unsigned)strtoul(optarg, NULL, 0) & FP_ALL; break;   /* tests: fast paths, bit mask */
    case 'h': fputs(usage, stdout); return 0;
    case '?': fputs(usage, stderr); return 2;
    default: o.enc.level = c - '0';
    }
    if (o.output && argc - optind > 1) { fputs("logami: -o permits one source file only\n", stderr); return 2; }
    if (o.output && o.test) { fputs("logami: -t does not write a file: do not use -o\n", stderr); return 2; }
    if (optind == argc) return one("-", &o);
    for (; optind < argc; optind++) bad |= one(argv[optind], &o);
    return bad;
}
