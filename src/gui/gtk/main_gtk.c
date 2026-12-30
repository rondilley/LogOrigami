/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The start of the GTK program. The command line is the same as that of the Windows program.
     logami-gui [FOLDER | FILE.lgm ...]              the main window, or the search window with the files
     logami-gui --add | --add-here | --extract | --extract-here | --recover | --test | --index | --search | --open PATH...
     logami-gui --worker ...                         the command line program, without a window */
#include "gtk.h"
#include <fcntl.h>
#include <locale.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#elif defined __FreeBSD__
#include <sys/procctl.h>
#endif

int logami_main(int argc, char **argv);

static const char *const verb[] = { "--add", "--add-here", "--extract", "--extract-here", "--recover", "--test", "--index", "--search", "--open" };
static int what = -1; static Paths *given;

static void start(GtkApplication *a, gpointer x) {
    int lgm = given->len != 0;
    (void)a; (void)x;
    gtk_window_set_default_icon_name(APP_ID);
    if (!given->len) what = -1;
    for (guint i = 0; i < given->len; i++) lgm &= is_lgm(path_at(given, i)) && !is_folder(path_at(given, i));
    switch (what) {
    case 0: compress_dialog(NULL, given); break;
    case 1: work_now(NULL, given, OP_COMPRESS); break;
    case 2: extract_dialog(NULL, given, 0); break;
    case 3: work_now(NULL, given, OP_DECOMPRESS); break;
    case 4: extract_dialog(NULL, given, 1); break;
    case 5: work_now(NULL, given, OP_TEST); break;
    case 6: work_now(NULL, given, OP_INDEX); break;
    case 7: search_window(given, 0); break;
    case 8: main_window(path_at(given, 0)); break;
    default: if (lgm) search_window(given, given->len == 1); else main_window(given->len ? path_at(given, 0) : g_get_home_dir());
    }
}
int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--worker")) {
        /* The worker stops if the windows stop, also when it is in a pause. */
#ifdef __linux__
        prctl(PR_SET_PDEATHSIG, SIGKILL);
#elif defined __FreeBSD__
        int s = SIGKILL; procctl(P_PID, 0, PROC_PDEATHSIG_CTL, &s);
#endif
        argv[1] = (char *)"logami";
        return logami_main(argc - 1, argv + 1);
    }
    for (int fd; (fd = open("/dev/null", O_RDWR)) >= 0;) if (fd > 2) { close(fd); break; }   /* the pipes must not be 0, 1, or 2 */
    setlocale(LC_ALL, ""); setlocale(LC_NUMERIC, "C");       /* the numbers of job.c have "," for thousands */
    gtk_disable_setlocale(); g_set_application_name("logami");
    given = paths_new();
    for (int i = 1; i < argc; i++) {
        if (i == 1) for (int k = 0; k < (int)G_N_ELEMENTS(verb); k++) if (!strcmp(argv[1], verb[k])) what = k;
        if (i == 1 && what >= 0) continue;
        g_ptr_array_add(given, g_canonicalize_filename(argv[i], NULL));   /* the work must not depend on the current folder */
    }
    settings_load();
    app = gtk_application_new(APP_ID, G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(start), NULL);
    const int r = g_application_run(G_APPLICATION(app), 1, argv);
    g_object_unref(app); g_ptr_array_unref(given);
    return r;
}
