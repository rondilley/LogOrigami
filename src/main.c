/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* logami: command line. */
#include "lgm.h"
#include <errno.h>
#include <stdlib.h>
#include <fcntl.h>
#include <getopt.h>
#include <pthread.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef _WIN32
#include <io.h>
#include "win.h"
#else
#include <sys/resource.h>
#endif
#ifndef O_BINARY
#define O_BINARY 0
#endif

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
    "      --search TERM   write the lines that contain a word, text, number, or address\n"
    "                      more than one --search: the lines that contain all terms\n"
    "      --count         with --search: show the number of lines\n"
    "      --summary       with --search: show the number of lines and the times for each template\n"
    "      --index         make the index FILE.lgm.lgi: with it, --search reads only some blocks of FILE.lgm\n"
    "      --no-index      with --search: do not use the index\n"
    "  -k, --keep          keep the source files (this is always so)\n"
    "  -1 .. -9            1 (--fast) is the fastest, 9 (--best) is the smallest. The default is 3.\n"
    "  -T, --threads N     number of threads (0 = all CPUs). The default is half of the CPUs, 8 at most.\n"
    "                      The output does not change with N. Each thread uses about 60 MB,\n"
    "                      or 200 MB and more with -9.\n"
    "  -M, --memory MB     limit for the memory of the decompression (0 = no limit). The default is 2048,\n"
    "                      or 256 for each thread if this is more."
    " It uses fewer threads if necessary.\n"
    "                      One block can use 7/16 of the limit.\n"
    "  -v, --verbose       show the ratio, the speed, and the memory. -v -v shows each stream.\n"
    "      --progress      for other programs: write \"progress BYTES TOTAL\" to stderr, ten times each second\n"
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
    { "threads", 1, NULL, 'T' }, { "memory", 1, NULL, 'M' }, { "verbose", 0, NULL, 'v' }, { "help", 0, NULL, 'h' }, { "version", 0, NULL, 'V' },
    { "verify", 0, NULL, 'y' }, { "progress", 0, NULL, 'p' }, { "recover", 0, NULL, 'r' }, { "search", 1, NULL, 's' }, { "count", 0, NULL, 'n' }, { "index", 0, NULL, 'i' }, { "no-index", 0, NULL, 'I' }, { "summary", 0, NULL, 'u' },
    { NULL, 0, NULL, 0 } };

static double now(clockid_t c) { struct timespec t; clock_gettime(c, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }

/* The largest resident memory in MB. On Linux, ru_maxrss can include the program that started this one. */
static double peak_mb(void) {
#ifdef _WIN32
    return win_peak_mb();
#else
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
#endif
}

static void report(const char *name, const Stats *s, int decoded, int verbose, double el, double cpu) {
    static const char *const sn[NSTREAM] = { "template text", "string lengths", "string text", "template table", "line templates",
        "line times", "encodings", "same bits", "integers", "addresses", "hex", "table positions", "string IDs",
        "inline lengths", "inline text", "raw lengths", "raw or plain text", "relations", "links", "fractions", "sequence numbers" };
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

typedef struct { int dec, test, recover, index, no_index, to_stdout, force, verbose, progress; const char *output; u64 mem; EncOpt enc; } Opt;

static int fail(const char *name, const char *why) { fprintf(stderr, "logami: %s: %s\n", name, why); return 1; }

#ifdef _WIN32
#define sys_cores() win_cores()
#define is_terminal(fd) win_is_console(fd)
#else
#define sys_cores() sysconf(_SC_NPROCESSORS_ONLN)
#define is_terminal(fd) isatty(fd)
#endif
static int cores(void) { long n = sys_cores(); return n < 1 ? 1 : n > THREADS_MAX ? THREADS_MAX : (int)n; }
/* Half of the CPUs, because two of them are frequently one core. 8 at most, because of the memory. */
static int default_threads(void) { int n = cores() / 2; return n < 1 ? 1 : n > 8 ? 8 : n; }

/* --progress: a thread shows the position in the source file. The search reads by position on most systems, so it shows
   only the start and the end. */
typedef struct { FILE *in; u64 size; int on, stop; pthread_t id; pthread_mutex_t mu; pthread_cond_t cv; } Progress;
static void show_progress(const Progress *p, int end) {
#ifdef _WIN32
    const long long at = _telli64(_fileno(p->in));
#else
    const long long at = (long long)lseek(fileno(p->in), 0, SEEK_CUR);
#endif
    fprintf(stderr, "progress %llu %llu\n", end ? (unsigned long long)p->size : at < 0 ? 0ull : (unsigned long long)at, (unsigned long long)p->size);
    fflush(stderr);
}
static void *progress_thread(void *v) {
    Progress *p = v;
    pthread_mutex_lock(&p->mu);
    while (!p->stop) {
        struct timespec t;
        show_progress(p, 0);
        clock_gettime(CLOCK_REALTIME, &t);
        if ((t.tv_nsec += 100000000) >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
        pthread_cond_timedwait(&p->cv, &p->mu, &t);
    }
    pthread_mutex_unlock(&p->mu);
    return NULL;
}
static void progress_start(Progress *p, int want, FILE *in, u64 size) {
    memset(p, 0, sizeof *p);
    if (!want) return;
    p->in = in; p->size = size;
    pthread_mutex_init(&p->mu, NULL); pthread_cond_init(&p->cv, NULL);
    p->on = !pthread_create(&p->id, NULL, progress_thread, p);
}
static void progress_end(Progress *p, int good) {
    if (!p->on) return;
    pthread_mutex_lock(&p->mu); p->stop = 1; pthread_cond_signal(&p->cv); pthread_mutex_unlock(&p->mu);
    pthread_join(p->id, NULL);
    pthread_mutex_destroy(&p->mu); pthread_cond_destroy(&p->cv);
    if (good) show_progress(p, 1);
}

/* a is the status of the open source file in. */
static int is_source(FILE *in, const struct stat *a, const char *dst) {
#ifdef _WIN32
    (void)a;
    return win_same_file(fileno(in), dst);
#else
    struct stat b;
    (void)in;
    return !stat(dst, &b) && a->st_dev == b.st_dev && a->st_ino == b.st_ino;
#endif
}

/* If the user did not give the name (own is 1), do not write through a symbolic link. */
static int create(const char *dst, int own, int force, int mode) {
    int fl = O_WRONLY | O_CREAT | O_BINARY | (force ? O_TRUNC : O_EXCL);
#ifdef _WIN32
    if (own && win_is_link(dst)) { errno = force ? ELOOP : EEXIST; return -1; }
#else
    if (own) fl |= O_NOFOLLOW;
#endif
    return open(dst, fl, mode);
}

/* An old index can go away without -f. */
static int is_index(const char *name) {
    u8 b[8]; FILE *f = fopen(name, "rb");
    if (!f) return 0;
    const int is = fread(b, 1, 8, f) == 8 && !memcmp(b, lgi_magic, 8);
    fclose(f);
    return is;
}

static int one(const char *name, const Opt *o) {
    int std = !strcmp(name, "-"), bad;
    char path[4096] = "", err[256];
    const char *shown = std ? "stdin" : name, *dst = o->output;
    struct stat a, b;
    FILE *in = std ? stdin : fopen(name, "rb"), *out = NULL;
    Stats st; FindStats f; Progress pr;
    if (!in) {
        int e = errno;                                     /* Windows cannot open a directory */
        return fail(shown, !stat(name, &a) && S_ISDIR(a.st_mode) ? "is a directory" : strerror(e));
    }
#ifdef _WIN32
    if (std) _setmode(STDIN_FILENO, _O_BINARY);
    if (!o->test && !dst && (o->to_stdout || std)) _setmode(STDOUT_FILENO, _O_BINARY);
#endif
    if (fstat(fileno(in), &a)) { bad = fail(shown, strerror(errno)); goto close_in; }
    if (S_ISDIR(a.st_mode)) { bad = fail(shown, "is a directory"); goto close_in; }
    if (!o->test && !dst && !o->to_stdout && !std) {
        size_t n = strlen(name);
        if (n + 5 > sizeof path) { bad = fail(shown, "the name is too long"); goto close_in; }
        memcpy(path, name, n + 1);
        if (!o->dec) memcpy(path + n, o->index ? ".lgi" : ".lgm", 5);
        else if (n > 4 && !strcmp(name + n - 4, ".lgm")) path[n - 4] = 0;
        else { bad = fail(shown, "the name does not end with .lgm. Use -c or -o."); goto close_in; }
        dst = path;
    }
    if (dst) {
        if (is_source(in, &a, dst)) { bad = fail(dst, "is the source file"); goto close_in; }
        int fd = create(dst, dst == path, o->force || (o->index && is_index(dst)), std ? 0666 : a.st_mode & 0666);
        if (fd < 0 || !(out = fdopen(fd, "wb"))) { bad = fail(dst, errno == EEXIST ? "exists. Use -f to write over it." : strerror(errno)); if (fd >= 0) close(fd); goto close_in; }
    } else if (!o->test) {
        out = stdout;
        if (!o->dec && is_terminal(STDOUT_FILENO)) { bad = fail(shown, "does not write compressed data to a terminal"); goto close_in; }
    }
    setvbuf(in, NULL, _IONBF, 0);                          /* the reads and writes are large */
    if (out) setvbuf(out, NULL, _IOFBF, 1 << 16);
    double t = o->verbose ? now(CLOCK_MONOTONIC) : 0, c = o->verbose ? now(CLOCK_PROCESS_CPUTIME_ID) : 0;
    progress_start(&pr, o->progress, in, (u64)a.st_size);
    bad = o->index ? lgm_index(in, out, o->enc.threads, o->mem, INDEX_SHARE, &f, err) : o->recover ? lgm_recover(in, out, shown, o->mem, &st, err) : o->dec || o->test ? lgm_decompress(in, out, o->enc.threads, o->mem, &st, err) : lgm_compress(in, out, &o->enc, &st, err);
    progress_end(&pr, !bad);
    if (bad) fail(shown, err);
    if (dst) {
        const int file = !fstat(fileno(out), &b) && S_ISREG(b.st_mode);   /* not a device */
        if (fclose(out) && !bad) bad = fail(dst, strerror(errno));
        /* Good blocks are useful: keep an incomplete text, but not an incomplete .lgm file. */
        if (bad && !o->dec && file) {
#ifdef _WIN32
            chmod(dst, 0666);                              /* unlink refuses a read-only file */
#endif
            unlink(dst);
        }
    }
    if (!bad && o->verbose && o->index) {
        const double el = now(CLOCK_MONOTONIC) - t;
        fprintf(stderr, "%s: index of %llu bytes, %.2f%% of the file\n", shown, (unsigned long long)f.found, 100.0 * (double)f.found / (double)f.out);
        fprintf(stderr, "  time %.3f s (%.0f MB/s of source text), memory %.0f MB\n", el, (double)f.in / 1e6 / (el > 1e-6 ? el : 1e-6), peak_mb());
    } else if (!bad && o->verbose) report(shown, &st, o->dec || o->test, o->verbose, now(CLOCK_MONOTONIC) - t, now(CLOCK_PROCESS_CPUTIME_ID) - c);
    bad = bad != 0;
close_in:
    if (!std) fclose(in);
    return bad;
}

/* Returns 0 for a result, 1 for no result, and 2 for an error, as grep does. */
static int search(const char *name, const Opt *o, Term *const *term, int terms, int show, int many) {
    const int std = !strcmp(name, "-");
    const char *shown = std ? "stdin" : name;
    char err[256]; struct stat a; FindStats f; Progress pr;
    FILE *in = std ? stdin : fopen(name, "rb");
    if (!in) {
        int e = errno;
        fail(shown, !stat(name, &a) && S_ISDIR(a.st_mode) ? "is a directory" : strerror(e));
        return 2;
    }
#ifdef _WIN32
    if (std) _setmode(STDIN_FILENO, _O_BINARY);
    _setmode(STDOUT_FILENO, _O_BINARY);
#endif
    memset(&a, 0, sizeof a);
    if (!fstat(fileno(in), &a) && S_ISDIR(a.st_mode)) { fail(shown, "is a directory"); if (!std) fclose(in); return 2; }
    setvbuf(in, NULL, _IONBF, 0);
    char path[4096]; FILE *index = NULL;
    if (!std && !o->no_index && strlen(name) + 5 <= sizeof path) {
        strcpy(path, name); strcat(path, ".lgi");
        if ((index = fopen(path, "rb"))) setvbuf(index, NULL, _IONBF, 0);
    }
    if (show == SHOW_SUMMARY && many) { printf("%s:\n", shown); }
    const double t = o->verbose ? now(CLOCK_MONOTONIC) : 0;
    progress_start(&pr, o->progress, in, (u64)a.st_size);
    const int bad = lgm_search(in, show == SHOW_COUNT ? NULL : stdout, term, terms, show, o->enc.threads, o->mem, index, &f, err);
    progress_end(&pr, !bad);
    if (index) { fclose(index); if (f.note) fprintf(stderr, "logami: %s: %s. The search did not use it.\n", path, f.note); }
    if (bad) fail(shown, err);
    else if (show == SHOW_COUNT) { if (many) printf("%s:", shown); printf("%llu\n", (unsigned long long)f.found); }
    if (!bad && o->verbose) {
        const double el = now(CLOCK_MONOTONIC) - t, mb = (double)f.in / 1e6;
        fprintf(stderr, "%s: %llu of %llu lines agree\n", shown, (unsigned long long)f.found, (unsigned long long)f.lines);
        fprintf(stderr, "  time %.4f s (%.0f MB/s of source text), memory %.0f MB\n", el, mb / (el > 1e-6 ? el : 1e-6), peak_mb());
        fprintf(stderr, "  %llu of %llu blocks have a result\n", (unsigned long long)f.hits, (unsigned long long)f.blocks);
        if (index && !f.note) fprintf(stderr, "  the index rejected %llu blocks\n", (unsigned long long)f.skipped);
    }
    if (!std) fclose(in);
    return bad ? 2 : !f.found;
}

int main(int argc, char **argv) {
    Opt o = { 0 };
    int c, bad = 0;
    const char *term[TERMS]; int terms = 0, show = SHOW_LINES;
    enc_defaults(&o.enc);
    o.enc.threads = default_threads();
    o.mem = UINT64_MAX;
    while ((c = getopt_long(argc, argv, "123456789cdfhktvVT:M:o:x:", longopt, NULL)) != -1) switch (c) {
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
    case 'M': {
        char *e; long n = strtol(optarg, &e, 10);
        if (*e || e == optarg || n < 0 || n > 1 << 24) { fputs("logami: -M must be 0 to 16777216\n", stderr); return 2; }
        o.mem = (u64)n << 20;
        break;
    }
    case 'y': o.enc.verify = 1; break;
    case 'p': o.progress = 1; break;
    case 'r': o.recover = o.dec = 1; break;
    case 's':
        if (terms == TERMS) { fprintf(stderr, "logami: a maximum of %d --search is possible\n", TERMS); return 2; }
        term[terms++] = optarg;
        break;
    case 'i': o.index = 1; break;
    case 'I': o.no_index = 1; break;
    case 'n': case 'u':
        if (show != SHOW_LINES && show != (c == 'n' ? SHOW_COUNT : SHOW_SUMMARY)) { fputs("logami: use --count or --summary, not both\n", stderr); return 2; }
        show = c == 'n' ? SHOW_COUNT : SHOW_SUMMARY;
        break;
    case 'x': o.enc.fast = (unsigned)strtoul(optarg, NULL, 0) & FP_ALL; break;   /* tests: fast paths, bit mask */
    case 'h': fputs(usage, stdout); return 0;
    case '?': fputs(usage, stderr); return 2;
    default: o.enc.level = c - '0';
    }
#ifdef _WIN32
    if (optind < argc) {
        int n = argc - optind;
        if (!(argv = win_names(argv + optind, &n))) die_oom();
        optind = 0; argc = n;
    }
#endif
    if (o.output && argc - optind > 1) { fputs("logami: -o permits one source file only\n", stderr); return 2; }
    if (o.output && o.test) { fputs("logami: -t does not write a file: do not use -o\n", stderr); return 2; }
    if (o.enc.level == 9) o.enc.block = BLOCK_LIMIT;       /* smaller output, more memory */
    if (o.mem == UINT64_MAX) { o.mem = (u64)o.enc.threads * MEM_THREAD; if (o.mem < MEM_DEFAULT) o.mem = MEM_DEFAULT; }
    if (o.index && (terms || o.dec || o.test || o.recover)) { fputs("logami: --index makes an index: do not use --search, -d, -t, or --recover\n", stderr); return 2; }
    if (o.index && !o.to_stdout && !o.output) for (int i = optind; i <= argc; i++) if (i == argc ? optind == argc : !strcmp(argv[i], "-")) { fputs("logami: --index needs the name of a file\n", stderr); return 2; }
    if (show != SHOW_LINES && !terms) { fputs("logami: --count and --summary need --search\n", stderr); return 2; }
    if (terms) {
        if (o.dec || o.test || o.output) { fputs("logami: --search writes to stdout: do not use -d, -t, -o, or --recover\n", stderr); return 2; }
        Term *t[TERMS]; int found = 0, error = 0;
        for (int i = 0; i < terms; i++) if (!(t[i] = term_new(term[i]))) { fprintf(stderr, "logami: --search needs a text of 1 to %d bytes in one line\n", TERM_LEN); return 2; }
        char *std[] = { (char *)"-" };
        if (optind == argc) { argv = std; optind = 0; argc = 1; }
        for (const int many = argc - optind > 1; optind < argc; optind++) { const int r = search(argv[optind], &o, t, terms, show, many); found |= !r; error |= r == 2; }
        for (int i = 0; i < terms; i++) term_free(t[i]);
        return error ? 2 : !found;
    }
    mem_init(o.enc.threads, o.enc.block);
    if (optind == argc) return one("-", &o);
    for (; optind < argc; optind++) bad |= one(argv[optind], &o);
    return bad;
}
