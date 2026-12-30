/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The worker process, and the memory for the text that it writes. */
#include "gtk.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __FreeBSD__
#include <sys/sysctl.h>
#endif

extern char **environ;

/* This program. On Linux, the name in /proc is correct also after an update of the program file. */
static const char *own_file(void) {
#ifdef __FreeBSD__
    static char b[4096]; const int q[] = { CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1 }; size_t n = sizeof b;
    return sysctl(q, 4, b, &n, NULL, 0) ? "logami-gui" : b;
#else
    return "/proc/self/exe";
#endif
}
static void shut(int *fd) { if (*fd >= 0) close(*fd); *fd = -1; }
int child_start(Child *c, const JobArgs *a, int to) {
    int out[2] = { -1, -1 }, err[2] = { -1, -1 }, e = 0, k = 0; char *v[G_N_ELEMENTS(a->v) + 3];
    posix_spawn_file_actions_t f; posix_spawnattr_t s; sigset_t none, pipe_signal;
    *c = (Child){ .out = -1, .err = -1 };
    if (pipe2(err, O_CLOEXEC) || (to < 0 && pipe2(out, O_CLOEXEC))) { e = errno; shut(err); shut(err + 1); return e; }
#ifdef F_SETPIPE_SZ
    if (to < 0) (void)fcntl(out[0], F_SETPIPE_SZ, 1 << 20);  /* only for the speed */
#endif
    v[k++] = (char *)"logami-gui"; v[k++] = (char *)"--worker";
    for (int i = 0; i < a->n; i++) v[k++] = (char *)(uintptr_t)a->v[i];
    v[k] = NULL;
    sigemptyset(&none); sigemptyset(&pipe_signal); sigaddset(&pipe_signal, SIGPIPE);
    if ((e = posix_spawn_file_actions_init(&f))) goto end;
    if ((e = posix_spawnattr_init(&s))) { posix_spawn_file_actions_destroy(&f); goto end; }
    /* The worker stops at a closed pipe, although a library can ignore this signal here. */
    if (!(e = posix_spawn_file_actions_addopen(&f, 0, "/dev/null", O_RDONLY, 0)) && !(e = posix_spawn_file_actions_adddup2(&f, to < 0 ? out[1] : to, 1)) &&
        !(e = posix_spawn_file_actions_adddup2(&f, err[1], 2)) && !(e = posix_spawnattr_setsigmask(&s, &none)) && !(e = posix_spawnattr_setsigdefault(&s, &pipe_signal)) &&
        !(e = posix_spawnattr_setflags(&s, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF)))
        e = posix_spawnp(&c->pid, own_file(), &f, &s, v, environ);
    posix_spawn_file_actions_destroy(&f); posix_spawnattr_destroy(&s);
end:
    shut(out + 1); shut(err + 1);
    if (e) { shut(out); shut(err); *c = (Child){ .out = -1, .err = -1 }; return e; }
    c->out = out[0]; c->err = err[0];
    return 0;
}
void child_stop(Child *c) { if (c->pid > 0) kill(c->pid, SIGKILL); }
void child_pause(Child *c, int on) { if (c->pid > 0 && c->paused != on && !kill(c->pid, on ? SIGSTOP : SIGCONT)) c->paused = on; }
void child_wait(const Child *c) { siginfo_t s; while (waitid(P_PID, (id_t)c->pid, &s, WEXITED | WNOWAIT) && errno == EINTR) { } }
int child_end(Child *c) {
    int s = 0; pid_t got;
    shut(&c->out); shut(&c->err);
    while ((got = waitpid(c->pid, &s, 0)) < 0 && errno == EINTR) { }
    *c = (Child){ .out = -1, .err = -1 };
    return got < 0 ? 256 : WIFEXITED(s) ? WEXITSTATUS(s) : 256 + WTERMSIG(s);
}
void child_messages(Child *c, void (*line)(void *to, char *text), void *to) {
    char b[4096], s[4096]; size_t n = 0; ssize_t k;
    while ((k = read(c->err, b + n, sizeof b - 1 - n)) > 0 || (k < 0 && errno == EINTR)) {
        if (k < 0) continue;
        n += (size_t)k;
        for (const char *e; (e = memchr(b, '\n', n)) || n == sizeof b - 1;) {
            const size_t used = e ? (size_t)(e - b) + 1 : n;
            memcpy(s, b, used); s[used] = 0;
            line(to, s);
            n -= used; memmove(b, b + used, n);
        }
    }
    if (n) { b[n] = 0; line(to, b); }
}

/* The address space is for the largest text. The system gives memory only for the used part, and the data does not move. */
static int commit(void *p, size_t was, size_t now, size_t max) {
    const size_t step = 1 << 20, a = (was + step - 1) / step * step; size_t b = (now + step - 1) / step * step;
    if (b > max) b = max;
    return b <= a || !mprotect((char *)p + a, b - a, PROT_READ | PROT_WRITE);
}
#define LINES_SIZE (JOB_LINES_MAX * sizeof(uint32_t))
int job_text_room(JobText *t, size_t bytes, size_t lines) {
    if (!t->p) {
        void *p = mmap(NULL, JOB_TEXT_MAX, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0), *l = mmap(NULL, LINES_SIZE, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (p == MAP_FAILED || l == MAP_FAILED) { if (p != MAP_FAILED) munmap(p, JOB_TEXT_MAX); if (l != MAP_FAILED) munmap(l, LINES_SIZE); return 0; }
        t->p = p; t->line = l;
    }
    return commit(t->p, t->size, bytes, JOB_TEXT_MAX) && commit(t->line, t->n * sizeof *t->line, lines * sizeof *t->line, LINES_SIZE);
}
void job_text_free(JobText *t) { if (t->p) { munmap(t->p, JOB_TEXT_MAX); munmap(t->line, LINES_SIZE); } *t = (JobText){ 0 }; }
