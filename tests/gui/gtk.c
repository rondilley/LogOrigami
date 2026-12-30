/* Test of the GTK program. It operates the windows from the inside, and compares each result with that of logami.
   usage: gtk-test logami NEW_FOLDER [compress | folder | exists | damage | cancel | search | main]
   NEW_FOLDER must not exist. The test writes only there, and does not use the settings of the user.
   It is linked with all files of the program but main_gtk.c. tests/gui/gtk.sh starts it and does a test of main_gtk.c. */
#include "../../src/gui/gtk/gtk.h"
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int logami_main(int argc, char **argv);
static const char *cli, *root; static int count, bad;

static void ok(int good, const char *f, ...) G_GNUC_PRINTF(2, 3);
static void ok(int good, const char *f, ...) {
    va_list a; va_start(a, f); char *s = g_strdup_vprintf(f, a); va_end(a);
    count++; bad += !good; printf("%s %s\n", good ? "ok  " : "BAD ", s); fflush(stdout); g_free(s);
}
/* ---- the event loop: until X is true, 40 seconds at most ---- */
static gint64 limit;
static void turn(const char *what) {
    if (g_get_monotonic_time() > limit) { printf("BAD  TIMEOUT: %s\n", what); exit(1); }
    if (!g_main_context_iteration(NULL, FALSE)) g_usleep(2000);
}
#define UNTIL(x) for (limit = g_get_monotonic_time() + 40 * G_USEC_PER_SEC; !(x);) turn(#x)
static void run_for(double s) { const gint64 e = g_get_monotonic_time() + (gint64)(s * 1e6); while (g_get_monotonic_time() < e) if (!g_main_context_iteration(NULL, FALSE)) g_usleep(2000); }

/* ---- windows and controls ---- */
static GtkWidget *window(const char *title) {
    GListModel *l = gtk_window_get_toplevels();
    for (guint i = 0; i < g_list_model_get_n_items(l); i++) { GtkWidget *w = g_list_model_get_item(l, i); g_object_unref(w); const char *t = gtk_window_get_title(GTK_WINDOW(w)); if (gtk_widget_get_visible(w) && t && strstr(t, title)) return w; }
    return NULL;
}
static GtkWidget *wait_window(const char *title) { GtkWidget *w; UNTIL((w = window(title))); return w; }
static int windows(void) { return (int)g_list_model_get_n_items(gtk_window_get_toplevels()); }
static const char *label(GtkWidget *w) { return GTK_IS_BUTTON(w) ? gtk_button_get_label(GTK_BUTTON(w)) : GTK_IS_CHECK_BUTTON(w) ? gtk_check_button_get_label(GTK_CHECK_BUTTON(w)) : GTK_IS_LABEL(w) ? gtk_label_get_text(GTK_LABEL(w)) : NULL; }
/* The nth control of a type. text: the start of its label, without "_" */
static GtkWidget *find(GtkWidget *w, GType type, const char *text, int *n) {
    if (g_type_is_a(G_OBJECT_TYPE(w), type)) {
        char **p = g_strsplit(label(w) ? label(w) : "", "_", -1), *s = g_strjoinv("", p); const int is = !text || g_str_has_prefix(s, text);
        g_strfreev(p); g_free(s);
        if (is && !(*n)--) return w;
    }
    for (GtkWidget *c = gtk_widget_get_first_child(w), *r; c; c = gtk_widget_get_next_sibling(c)) if ((r = find(c, type, text, n))) return r;
    return NULL;
}
static GtkWidget *get(GtkWidget *w, GType type, const char *text, int n) {
    GtkWidget *r = find(w, type, text, &n);
    if (!r) { printf("BAD  no control: %s %s\n", g_type_name(type), text ? text : ""); exit(1); }
    return r;
}
static void click(GtkWidget *w, const char *text) {
    GtkWidget *b = get(w, GTK_TYPE_BUTTON, text, 0);
    if (!gtk_widget_is_sensitive(b)) { printf("BAD  the button is off: %s\n", text); exit(1); }
    g_signal_emit_by_name(b, "clicked");
}
static void check(GtkWidget *w, const char *text, int on) { gtk_check_button_set_active(GTK_CHECK_BUTTON(get(w, GTK_TYPE_CHECK_BUTTON, text, 0)), on); }
static void choose(GtkWidget *w, int n, int k) { gtk_drop_down_set_selected(GTK_DROP_DOWN(get(w, GTK_TYPE_DROP_DOWN, NULL, n)), (guint)k); }
static void write_to(GtkWidget *w, const char *s) { gtk_editable_set_text(GTK_EDITABLE(get(w, GTK_TYPE_ENTRY, NULL, 0)), s); }
static int has(GtkWidget *w, const char *s) { GtkWidget *l; int k; for (int n = 0; k = n, (l = find(w, GTK_TYPE_LABEL, NULL, &k)); n++) if (strstr(label(l), s)) return 1; return 0; }
static GtkWidget *window_with(const char *s) {
    GListModel *l = gtk_window_get_toplevels();
    for (guint i = 0; i < g_list_model_get_n_items(l); i++) { GtkWidget *w = g_list_model_get_item(l, i); g_object_unref(w); if (has(w, s)) return w; }
    return NULL;
}
static char *view_text(GtkWidget *w) { GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(get(w, GTK_TYPE_TEXT_VIEW, NULL, 0))); GtkTextIter a, e; gtk_text_buffer_get_bounds(b, &a, &e); return gtk_text_buffer_get_text(b, &a, &e, FALSE); }
/* Waits for the end of the work, does a test of the status, and closes the window. Returns the messages. */
static char *finish(const char *state, const char *want, const char *what) {
    GtkWidget *w = wait_window(state); char *s = view_text(w);
    if (want) ok(has(w, want), "%s: %s", what, want);
    click(w, "Close"); UNTIL(!window(state));
    return s;
}

/* ---- files ---- */
static char *path(const char *a, const char *b) { return g_build_filename(root, a, b, NULL); }
static GBytes *slurp(const char *p) { char *s; gsize n; return g_file_get_contents(p, &s, &n, NULL) ? g_bytes_new_take(s, n) : NULL; }
static int holds(const char *p, GBytes *b) { GBytes *x = slurp(p); const int r = x && b && g_bytes_equal(x, b); if (x) g_bytes_unref(x); return r; }
static int is_text(const char *p, const char *s) { GBytes *b = g_bytes_new_static(s, strlen(s)); const int r = holds(p, b); g_bytes_unref(b); return r; }
static GBytes *make(const char *p, GBytes *b) {
    char *d = g_path_get_dirname(p); gsize n; const void *s = g_bytes_get_data(b, &n);
    if (g_mkdir_with_parents(d, 0755) || !g_file_set_contents(p, s ? s : "", (gssize)n, NULL)) { printf("BAD  cannot write %s\n", p); exit(1); }
    g_free(d);
    return b;
}
static GBytes *make_text(const char *p, const char *s) { return make(p, g_bytes_new(s, strlen(s))); }
static GBytes *run(int *code, ...) G_GNUC_NULL_TERMINATED;
static GBytes *run(int *code, ...) {
    const char *v[24] = { cli }; int n = 1; va_list a; va_start(a, code); while ((v[n] = va_arg(a, const char *)) && n < 23) n++; va_end(a);
    GSubprocess *p = g_subprocess_newv(v, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL); GBytes *o = NULL;
    if (!p || !g_subprocess_communicate(p, NULL, NULL, &o, NULL, NULL)) { printf("BAD  cannot start %s\n", cli); exit(1); }
    if (code) *code = g_subprocess_get_exit_status(p);
    g_object_unref(p);
    return o;
}
static GBytes *web(int n, unsigned seed) {
    GRand *r = g_rand_new_with_seed(seed); GString *s = g_string_new(NULL); static const int st[] = { 200, 200, 404, 500 };
    for (int i = 0; i < n; i++) g_string_append_printf(s, "10.1.%d.%d - - [29/Dec/2026:12:%02d:%02d +0000] \"GET /page/%d HTTP/1.1\" %d %d\n", g_rand_int_range(r, 0, 4), g_rand_int_range(r, 0, 250), i / 60 % 60, i % 60, g_rand_int_range(r, 0, 900), st[g_rand_int_range(r, 0, 4)], g_rand_int_range(r, 0, 9000));
    g_rand_free(r);
    return g_string_free_to_bytes(s);
}
static GBytes *uni(void) { GString *s = g_string_new(NULL); for (int i = 0; i < 3000; i++) g_string_append_printf(s, "Dec 29 10:00:%02d host app[%d]: user m\303\274ller%d opened\tfile %d\r\n", i % 60, i, i % 7, i * 3); return g_string_free_to_bytes(s); }
static int temporary(const char *d) {
    GDir *g = g_dir_open(d, 0, NULL); const char *n; int k = 0;
    while (g && (n = g_dir_read_name(g))) { char *p = g_build_filename(d, n, NULL); k += g_str_has_suffix(n, ".tmp"); if (is_folder(p)) k += temporary(p); g_free(p); }
    if (g) g_dir_close(g);
    return k;
}
static Paths *list_of(const char *a, const char *b) { Paths *l = paths_new(); paths_add(l, a); if (b) paths_add(l, b); return l; }

/* ---- tests ---- */
static void t_compress(void) {
    static const char *const name[] = { "gr\303\266\303\237e \346\227\245\346\234\254 & (1) $HOME 'x'.log", "not UTF-8 \377\376.log", "two\nlines -v.log" };
    for (int i = 0; i < 3; i++) {
        const int level = (const int[]){ 1, 3, 9 }[i]; char o[4]; g_snprintf(o, sizeof o, "-%d", level);
        char *src = path("compress", name[i]), *lgm = g_strconcat(src, ".lgm", NULL), *lgi = g_strconcat(lgm, ".lgi", NULL); make(src, web(20000, (unsigned)level));
        Paths *l = list_of(src, NULL); compress_dialog(NULL, l); GtkWidget *d = wait_window("Compress");
        choose(d, 0, level - 1); check(d, "Verify", level == 3); check(d, "Make an index", level == 9); click(d, "Compress"); finish("Done - ", NULL, NULL);
        ok(holds(lgm, run(NULL, o, "-c", src, NULL)), "compression, level %d: the same bytes as logami", level);
        ok(file_exists(lgi) == (level == 9), "compression, level %d: index only if selected", level);
        if (level == 9) ok(holds(lgi, run(NULL, "--index", "-c", lgm, NULL)), "index after compression: the same bytes as logami");
        make_text(src, "x"); g_ptr_array_unref(l); l = list_of(lgm, NULL); extract_dialog(NULL, l, 0); d = wait_window("Extract"); choose(d, 1, 1); click(d, "Extract"); finish("Done - ", NULL, NULL);
        ok(holds(src, web(20000, (unsigned)level)), "extraction, name %d: the same bytes as the source", i + 1);
    }
    char *d = path("compress", NULL); ok(!temporary(d), "compression: no temporary files");
}
static void t_folder(void) {
    char *in = path("folder", "in"), *out = path("folder", "out"), *back = path("folder", "back"), *p; GBytes *a = web(500, 1), *b = uni(), *none = g_bytes_new(NULL, 0);
    make(path("folder/in", "a.log"), a); make(path("folder/in/x/y", "b.log"), b); make(path("folder/in", "empty.log"), none);
    p = path("folder/in", "pipe"); ok(!mkfifo(p, 0600) && !symlink("..", path("folder/in", "circle")), "folder: made a pipe and a link");
    compress_dialog(NULL, list_of(in, NULL)); GtkWidget *d = wait_window("Compress"); write_to(d, out); click(d, "Compress"); finish("Done - ", "3 OK, 0 with", "folder with a pipe and a circle of links");
    extract_dialog(NULL, list_of(out, NULL), 0); d = wait_window("Extract"); write_to(d, back); click(d, "Extract"); finish("Done - ", NULL, NULL);
    ok(holds(path("folder/back/out/in", "a.log"), a) && holds(path("folder/back/out/in/x/y", "b.log"), b) && holds(path("folder/back/out/in", "empty.log"), none), "folder: compression and extraction give the same files");
}
static void t_exists(void) {
    char *src = path("exists", "a.log"), *old = path("exists", "a.log.lgm"), *two = path("exists", "a.log (2).lgm"), *s; GBytes *w = web(300, 2); GtkWidget *d, *q;
    make(src, w); make_text(old, "old file"); GBytes *want = run(NULL, "-c", src, NULL); Paths *l = list_of(src, NULL);
    static const struct { int choice; const char *button, *state; } t[] = { { 2, NULL, "Done - " }, { 3, NULL, "Done - " }, { 1, NULL, "Done - " }, { 0, "Skip", "Done - " }, { 0, "Keep both", "Done - " }, { 0, "Cancel", "Cancelled - " }, { 0, "Replace", "Done - " } };
    for (guint i = 0; i < G_N_ELEMENTS(t); i++) {
        const int keep = t[i].choice == 3 || !g_strcmp0(t[i].button, "Keep both"), replace = t[i].choice == 1 || !g_strcmp0(t[i].button, "Replace");
        make_text(old, "old file"); unlink(two);
        compress_dialog(NULL, l); d = wait_window("Compress"); choose(d, 2, t[i].choice); click(d, "Compress");
        if (t[i].button) { UNTIL((q = window_with("A file with this name"))); click(q, t[i].button); }
        finish(t[i].state, NULL, NULL);
        ok(is_text(old, "old file") == !replace && (!replace || holds(old, want)) && (keep ? holds(two, want) : !file_exists(two)), "the file exists: %s %s", t[i].button ? "question," : "choice", t[i].button ? t[i].button : t[i].choice == 1 ? "replace" : t[i].choice == 2 ? "skip" : "keep both");
    }
    compress_dialog(NULL, l); d = wait_window("Compress"); write_to(d, src); choose(d, 2, 1); click(d, "Compress"); s = finish("Errors - ", NULL, NULL);
    ok(holds(src, w) && strstr(s, "same name"), "the result has the name of the source: refused");
    /* A link: the program replaces the link, not the file that it shows */
    char *target = path("exists", "target"), *c = path("exists", "c.log"), *link = path("exists", "c.log.lgm"); make_text(target, "keep"); make(c, w); ok(!symlink("target", link), "made a link");
    compress_dialog(NULL, list_of(c, NULL)); d = wait_window("Compress"); choose(d, 2, 1); click(d, "Compress"); finish("Done - ", NULL, NULL);
    ok(is_text(target, "keep") && holds(link, want) && !g_file_test(link, G_FILE_TEST_IS_SYMLINK), "replace a link: the file behind it is the same");
    char *x = path("exists", "x"), *y = path("exists", "y"); make_text(x, "new"); make_text(y, "other"); ok(put_file(x, y, 0) && is_text(y, "other") && is_text(x, "new"), "a file that a different program makes at the last moment stays");
    ok(!temporary(path("exists", NULL)), "the file exists: no temporary files");
}
static void t_damage(void) {
    char *src = path("damage", "a.log"), *file = path("damage", "bad.lgm"), *part = path("damage", "part.txt"), *want = path("damage", "cli.txt"), *s; gsize n; int code; GtkWidget *d;
    make(src, web(300000, 3)); GBytes *b = run(NULL, "-c", src, NULL); char *x = g_memdup2(g_bytes_get_data(b, &n), g_bytes_get_size(b)); n = g_bytes_get_size(b); x[n / 2] ^= (char)0xFF; make(file, g_bytes_new_take(x, n));
    run(&code, "--recover", "-o", want, file, NULL);
    work_now(NULL, list_of(file, NULL), OP_TEST); s = finish("Errors - ", "1 with an error", "test of a damaged file"); ok(strlen(s) > 5, "test of a damaged file: a message");
    work_now(NULL, list_of(file, NULL), OP_DECOMPRESS); s = finish("Errors - ", NULL, NULL); ok(!file_exists(path("damage", "bad")) && !temporary(path("damage", NULL)) && strstr(s, "Recover"), "extraction of a damaged file: no file");
    extract_dialog(NULL, list_of(file, NULL), 1); d = wait_window("Recover"); write_to(d, "part.txt"); click(d, "Recover"); finish("Errors - ", NULL, NULL);
    ok(code == 1 && file_size(part) > 0 && holds(part, slurp(want)), "recovery: the same bytes as logami");
    char *good = path("damage", "good.lgm"); make(good, b); work_now(NULL, list_of(good, NULL), OP_TEST); finish("Done - ", "1 OK", "test of a good file");
    search_window(list_of(good, NULL), 1); d = wait_window("Search"); UNTIL(has(d, "from the start of the file")); ok(has(d, "10,000 lines from the start"), "the first 10,000 lines of a file");
    gtk_window_close(GTK_WINDOW(d)); UNTIL(!window("Search"));
}
static void t_cancel(void) {
    char *src = path("cancel", "big.log"), *old = path("cancel", "big.log.lgm"), *a; gsize n; GBytes *b = web(100000, 4); const char *p = g_bytes_get_data(b, &n); GString *s = g_string_new(NULL); GtkWidget *d, *w;
    for (int i = 0; i < 60; i++) g_string_append_len(s, p, (gssize)n);
    make(src, g_string_free_to_bytes(s)); make_text(old, "old file");
    compress_dialog(NULL, list_of(src, NULL)); d = wait_window("Compress"); choose(d, 0, 7); choose(d, 1, 2); choose(d, 2, 1); click(d, "Compress"); w = wait_window("% - logami");
    UNTIL(*gtk_window_get_title(GTK_WINDOW(w)) != '0'); click(w, "Pause"); UNTIL(has(w, "Paused")); run_for(.4); a = g_strdup(gtk_window_get_title(GTK_WINDOW(w))); run_for(1);
    ok(!strcmp(a, gtk_window_get_title(GTK_WINDOW(w))), "Pause stops the work: %s", a);
    click(w, "Continue"); UNTIL(strcmp(a, gtk_window_get_title(GTK_WINDOW(w)))); ok(1, "Continue");
    click(w, "Pause"); UNTIL(has(w, "Paused")); click(w, "Cancel"); finish("Cancelled - ", "1 cancelled", "Cancel in a pause");
    ok(is_text(old, "old file") && !temporary(path("cancel", NULL)), "Cancel: the old file is the same, no temporary file");
}
static GBytes *join(GBytes *a, GBytes *b) { GString *s = g_string_new_len(g_bytes_get_data(a, NULL), (gssize)g_bytes_get_size(a)); g_string_append_len(s, g_bytes_get_data(b, NULL), (gssize)g_bytes_get_size(b)); return g_string_free_to_bytes(s); }
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
/* The file dialog of GTK: gives it a name, and accepts it. The dialog must open in the folder of the first file.
   GTK (4.16 and later) can stop with an error if the dialog closes, or gets a different folder, while its path bar loads
   (gtk_path_bar_set_file_finish). Thus do not set the folder, and wait before the end. */
static int in_folder(GtkWidget *d, GFile *f) { GFile *g = gtk_file_chooser_get_current_folder(GTK_FILE_CHOOSER(d)); const int is = g && g_file_equal(f, g); g_clear_object(&g); return is; }
static void accept_name(const char *p) {
    GtkWidget *d = wait_window("Save the results"); char *dir = g_path_get_dirname(p); GFile *f = g_file_new_for_path(dir);
    ok(GTK_IS_FILE_CHOOSER(d), "the file dialog is that of GTK"); UNTIL(in_folder(d, f)); run_for(1);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(d), base_name(p)); run_for(.1);
    gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT); UNTIL(!window("Save the results"));
}
G_GNUC_END_IGNORE_DEPRECATIONS
static GBytes *saved(GtkWidget *w) {
    static int n; char name[32]; g_snprintf(name, sizeof name, "result %d.txt", ++n); char *p = path("search", name);
    click(w, "Save results"); accept_name(p); UNTIL(file_exists(p) && has(w, "in the file"));
    return slurp(p);
}
static void search(GtkWidget *w, const char *terms, const char *show, int index) {
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(get(w, GTK_TYPE_TEXT_VIEW, NULL, 0))), terms, -1);
    check(w, show, 1); check(w, "Use the index", index); click(w, "Search"); UNTIL(has(w, "lines agree")); UNTIL(find(w, GTK_TYPE_BUTTON, "Search", &(int){ 0 }));
}
static void t_search(void) {
    char *a = path("search", "a.lgm"), *b = path("search", "b.lgm"), *la = path("search", "a.log"), *lb = path("search", "two\nb.log"), *s; make(la, web(50000, 5)); make(lb, uni()); make(a, run(NULL, "-c", la, NULL)); make(b, run(NULL, "-c", lb, NULL));
    run(NULL, "--index", a, NULL); search_window(list_of(a, b), 0); GtkWidget *w = wait_window("Search"); GBytes *r;
    static const struct { const char *a, *b, *what; } t[] = { { "10.1.2.77", NULL, "address" }, { "404", "10.1.3.9", "2 terms" }, { "m\303\274ller3", NULL, "UTF-8 text" }, { "notthere", NULL, "no result" } };
    for (guint i = 0; i < G_N_ELEMENTS(t); i++) for (int index = 1; index >= 0; index--) {
        const char *v = t[i].b ? "--search" : NULL; char *terms = t[i].b ? g_strconcat(t[i].a, "\n", t[i].b, NULL) : g_strdup(t[i].a);
        GBytes *want = v ? join(run(NULL, "--search", t[i].a, "--search", t[i].b, a, NULL), run(NULL, "--search", t[i].a, "--search", t[i].b, b, NULL)) : join(run(NULL, "--search", t[i].a, a, NULL), run(NULL, "--search", t[i].a, b, NULL));
        search(w, terms, "Lines", index); ok(has(w, "of 53,000 lines agree"), "search, %s: the status", t[i].what);
        if (!index) continue;
        r = saved(w); ok(r && g_bytes_equal(r, want), "search, %s: the same lines as logami, %d bytes", t[i].what, (int)g_bytes_get_size(want));
    }
    search(w, "404", "Number of lines", 1); r = saved(w); s = g_strndup(g_bytes_get_data(r, NULL), g_bytes_get_size(r)); g_strdelimit(s, ",", '0');
    GBytes *c = run(NULL, "--count", "--search", "404", a, NULL); char *k = g_strndup(g_bytes_get_data(c, NULL), g_bytes_get_size(c)), num[32]; job_number(num, strtoull(k, NULL, 10));
    ok(g_strstr_len(g_bytes_get_data(r, NULL), (gssize)g_bytes_get_size(r), num) != NULL, "number of lines: %s", num);
    search(w, "404", "Templates", 1); r = saved(w); c = run(NULL, "--summary", "--search", "404", a, NULL);
    ok(g_strstr_len(g_bytes_get_data(r, NULL), (gssize)g_bytes_get_size(r), (s = g_strndup(g_bytes_get_data(c, NULL), g_bytes_get_size(c)))) != NULL && *s, "templates: the same as logami");
    search(w, "10.1.2.77", "Lines", 1); click(w, "Copy"); run_for(.1);
    if (g_strcmp0(g_getenv("GDK_BACKEND"), "x11")) printf("no test of Copy: Wayland permits it only after an input of the user\n");
    else {
        GdkContentProvider *q = gdk_clipboard_get_content(gtk_widget_get_clipboard(w)); GValue v = G_VALUE_INIT; g_value_init(&v, G_TYPE_STRING);
        ok(q && gdk_content_provider_get_value(q, &v, NULL) && strstr(g_value_get_string(&v), "10.1.2.77"), "Copy: the lines are in the clipboard"); g_value_unset(&v);
    }
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(get(w, GTK_TYPE_TEXT_VIEW, NULL, 0))), "", -1); click(w, "Search"); run_for(.2); ok(!has(w, "Stop") && windows() > 1, "search without a term: a message");
    GListModel *m = gtk_window_get_toplevels(); for (guint i = g_list_model_get_n_items(m); i-- > 0;) { GtkWidget *x = g_list_model_get_item(m, i); g_object_unref(x); if (x != w && gtk_window_get_transient_for(GTK_WINDOW(x)) == GTK_WINDOW(w)) click(x, "OK"); }
    gtk_window_close(GTK_WINDOW(w)); UNTIL(!window("Search")); ok(1, "search: the window closes");
    /* The largest text: 4 million lines, and no more */
    JobText j = { 0 }; char *big = g_strnfill(1 << 20, '\n'); int more = 1; for (int i = 0; i < 5 && more; i++) more = job_text_add(&j, big, 1 << 20); ok(!more && j.full && j.n == JOB_LINES_MAX, "text of the results: the limit of lines"); job_text_free(&j);
    char *wide = g_strnfill(1 << 20, 'x'); wide[(1 << 20) - 1] = '\n'; for (more = 1; more;) more = job_text_add(&j, wide, 1 << 20); ok(j.full && j.size == JOB_TEXT_MAX, "text of the results: the limit of bytes"); job_text_free(&j);
}
static void t_main(void) {
    char *src = path("main", "a.log"), *lgm = path("main", "a.log.lgm"), *dir = path("main", NULL); make(src, web(500, 6)); make_text(path("main", ".hidden"), "x"); make_text(path("main/sub", "c.log"), "x\n");
    main_window(dir); GtkWidget *w = wait_window("main - logami"), *d; UNTIL(has(w, "2 items"));
    GActionGroup *g = G_ACTION_GROUP(w); GtkColumnView *v = GTK_COLUMN_VIEW(get(w, GTK_TYPE_COLUMN_VIEW, NULL, 0)); GtkSelectionModel *m = gtk_column_view_get_model(v); GtkWidget *address = get(w, GTK_TYPE_ENTRY, NULL, 0);
    gtk_selection_model_select_item(m, 1, TRUE); UNTIL(has(w, "1 selected"));
    GtkWidget *b = NULL; for (int i = 0; !b; i++) if (has(get(w, GTK_TYPE_BUTTON, NULL, i), "Compress")) b = get(w, GTK_TYPE_BUTTON, NULL, i);     /* in the tool bar */
    ok(gtk_widget_is_sensitive(b), "main window: the button is on"); g_signal_emit_by_name(b, "clicked"); d = wait_window("Compress"); click(d, "Compress"); finish("Done - ", NULL, NULL);
    ok(holds(lgm, run(NULL, "-c", src, NULL)), "main window: compression"); UNTIL(g_list_model_get_n_items(G_LIST_MODEL(m)) == 3); ok(has(w, "1 selected"), "main window: the list shows the new file, and the selection stays");
    UNTIL(has(w, "500")); ok(1, "main window: the totals of the .lgm file");
    g_action_group_change_action_state(g, "hidden", g_variant_new_boolean(TRUE)); ok(g_list_model_get_n_items(G_LIST_MODEL(m)) == 4, "main window: hidden files"); g_action_group_change_action_state(g, "hidden", g_variant_new_boolean(FALSE));
    for (int i = 0; i < 7; i++) gtk_column_view_sort_by_column(v, g_list_model_get_item(gtk_column_view_get_columns(v), (guint)i), i & 1 ? GTK_SORT_DESCENDING : GTK_SORT_ASCENDING);
    Row *first = g_list_model_get_item(G_LIST_MODEL(m), 0); ok(first->dir, "main window: folders are first in each sequence");
    g_action_group_activate_action(g, "about", NULL); d = wait_window("About logami"); GtkWidget *p = get(d, GTK_TYPE_PICTURE, NULL, 0); ok(gdk_paintable_get_intrinsic_width(gtk_picture_get_paintable(GTK_PICTURE(p))) == 1152, "About: the logo"); click(d, "OK"); UNTIL(!window("About logami"));
    settings.memory = 4096; g_action_group_activate_action(g, "options", NULL); d = wait_window("Options"); choose(d, 0, 4); write_to(d, "3000"); click(d, "OK"); UNTIL(!window("Options")); JobOpt o; job_defaults(&o);
    ok(job_load(&o, g_getenv("LOGAMI_GUI_CONF")) && o.level == 5 && o.memory == 3000, "Options: the settings are in the file");
    for (int k = 0; k < 25; k++) {                           /* the list changes many times, while threads read the totals */
        for (int i = 0; i < 12; i++) g_action_group_activate_action(g, "up", NULL);
        gtk_editable_set_text(GTK_EDITABLE(address), dir); g_signal_emit_by_name(address, "activate"); g_action_group_activate_action(g, "refresh", NULL); if (k % 5 == 0) run_for(.02);
    }
    ok(!strncmp(gtk_window_get_title(GTK_WINDOW(w)), "main", 4), "main window: many changes of the folder");
    for (int i = 0; i < 12; i++) g_action_group_activate_action(g, "up", NULL);
    ok(!strcmp(gtk_editable_get_text(GTK_EDITABLE(address)), "/"), "main window: Up to the root");
    gtk_window_close(GTK_WINDOW(w)); UNTIL(!window("logami")); run_for(.3); ok(windows() == 0, "all windows closed");
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--worker")) return logami_main(argc - 1, argv + 1);
    if (argc < 3 || argc > 4 || mkdir(argv[2], 0755)) { fprintf(stderr, "usage: gtk-test logami NEW_FOLDER [GROUP]\n"); return 2; }
    cli = realpath(argv[1], NULL); root = realpath(argv[2], NULL);
    g_setenv("LOGAMI_GUI_CONF", path("gui.conf", NULL), TRUE);
    settings_load(); settings.close_when_done = 0;
    app = gtk_application_new(APP_ID, G_APPLICATION_NON_UNIQUE);
    if (!g_application_register(G_APPLICATION(app), NULL, NULL)) return 2;
    static const struct { const char *name; void (*f)(void); } t[] = { { "compress", t_compress }, { "folder", t_folder }, { "exists", t_exists }, { "damage", t_damage }, { "cancel", t_cancel }, { "search", t_search }, { "main", t_main } };
    g_set_application_name("logami"); g_set_prgname("logami-gui");
    for (guint i = 0; i < G_N_ELEMENTS(t); i++) if (argc == 3 || !strcmp(argv[3], t[i].name)) t[i].f();
    if (!count) { fprintf(stderr, "there is no test %s\n", argv[3]); return 2; }
    printf("%d of %d tests are correct\n", count - bad, count);
    return bad != 0;
}
