/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The search window. It also shows the first lines of a file. A thread starts one worker for each file. */
#include "gtk.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define PREVIEW_LINES 10000
typedef struct {
    GtkWidget *w, *view, *terms_text, *lines, *count, *summary, *use_index, *go, *status, *spin, *save_button, *copy; GListStore *store; GtkSelectionModel *select; GtkWidget *busy_off[9];
    Paths *run; JobOpt o; JobText text;
    char *terms; const char *term[JOB_TERMS]; int n, preview, busy, errors, has;
    GThread *thread; guint timer; int save; char *save_name, *save_tmp;   /* save: the file for the results, or -1 */
    GMutex mu; Child c; int stop;                            /* mu: for c. stop 2: then close the window */
    uint64_t found, total; gint64 start; double seconds;
    int at;                                                  /* the file of this moment */
} Find;

/* ---- the thread ---- */
typedef struct { Find *f; const char *src; uint64_t found, total; int hit; char error[1024]; } Errors;
static void message(void *v, char *line) {
    Errors *e = v; uint64_t a, b; const char *t, *p; unsigned long long x, y;
    if (job_message(line, &a, &b, &t)) return;
    if ((p = strrchr(t, ':')) && sscanf(p, ": %llu of %llu lines agree", &x, &y) == 2) {
        e->found = x; e->total = y; e->hit = 1;
        if (strchr(e->src, '\n')) e->error[0] = 0;           /* the first part of the name was not an error */
        return;
    }
    if (*t == ' ') return;                                   /* times */
    if (!e->error[0]) g_strlcpy(e->error, t, sizeof e->error);
}
static gpointer error_thread(gpointer v) { Errors *e = v; child_messages(&e->f->c, message, e); return NULL; }
static void title(Find *f, const char *a, const char *b) {
    char *t = g_strdup_printf("%s%s", a, b);
    g_strdelimit(t, "\n", ' '); job_text_title(&f->text, t); g_free(t);
}
static int stopped(Find *f) { return g_atomic_int_get(&f->stop); }
static void kill_worker(Find *f) { g_mutex_lock(&f->mu); child_stop(&f->c); g_mutex_unlock(&f->mu); }
/* The bytes of P that contain N line ends, or all of them */
static size_t lines_of(const char *p, size_t k, size_t n) {
    for (size_t i = 0; i < k; i++) if (p[i] == '\n' && !--n) return i + 1;
    return k;
}
static void one_file(Find *f, const char *src) {
    char b[1 << 16]; JobArgs a; Errors e = { .f = f, .src = src }; ssize_t k; int enough = 0;
    const int count = !f->preview && f->o.show == SHOW_AS_COUNT, window = f->save < 0;
    job_args(&a, &f->o, f->preview ? OP_PREVIEW : OP_SEARCH, src, NULL, f->term, f->n);
    if (window && !count && f->run->len > 1) title(f, src, "");
    g_mutex_lock(&f->mu);
    const int none = stopped(f), x = none ? 0 : child_start(&f->c, &a, f->save);
    g_mutex_unlock(&f->mu);
    if (x) { f->errors++; if (window) { char *t = g_strdup_printf("Error: cannot start the work (%s): ", g_strerror(x)); title(f, t, src); g_free(t); } }
    if (none || x) return;
    GThread *t = g_thread_new("messages", error_thread, &e);
    const size_t first = f->text.n;
    while (window && ((k = read(f->c.out, b, sizeof b)) > 0 || (k < 0 && errno == EINTR)))
        if (k > 0 && !count && (!job_text_add(&f->text, b, f->preview ? lines_of(b, (size_t)k, PREVIEW_LINES - (f->text.n - first) + (size_t)f->text.open) : (size_t)k) || (f->preview && f->text.n - first >= PREVIEW_LINES))) { enough = 1; kill_worker(f); break; }
    g_thread_join(t);
    child_wait(&f->c);
    g_mutex_lock(&f->mu); const int code = child_end(&f->c); g_mutex_unlock(&f->mu);
    if (window) job_text_end(&f->text);
    if (code <= 1 && e.hit) {
        f->found += e.found; f->total += e.total;
        if (count) { char c[32]; job_number(c, e.found); char *l = g_strdup_printf("%15s  %s", c, src); g_strdelimit(l, "\n", ' '); job_text_add(&f->text, l, strlen(l)); job_text_end(&f->text); g_free(l); }
    }
    if ((f->preview ? code != 0 : code > 1) && !enough && !stopped(f)) { f->errors++; if (window) title(f, "Error: ", e.error[0] ? e.error : src); }
    else if (e.error[0] && window && !stopped(f)) title(f, "Note: ", e.error);        /* for example: the index is too old */
}
static gboolean done(gpointer p);
static gpointer find_thread(gpointer v) {
    Find *f = v; const gint64 t = g_get_monotonic_time();
    for (guint i = 0; i < f->run->len && !stopped(f) && (f->save >= 0 || !f->text.full); i++) { g_atomic_int_set(&f->at, (int)i); one_file(f, path_at(f->run, i)); }
    f->seconds = (double)(g_get_monotonic_time() - t) / 1e6;
    g_idle_add_full(G_PRIORITY_DEFAULT, done, f, NULL);
    return NULL;
}

/* ---- the window ---- */
static void status(Find *f, const char *s) { gtk_label_set_text(GTK_LABEL(f->status), s); }
static void controls(Find *f) {
    for (guint i = 0; i < G_N_ELEMENTS(f->busy_off); i++) gtk_widget_set_sensitive(f->busy_off[i], !f->busy);
    gtk_button_set_label(GTK_BUTTON(f->go), f->busy ? "_Stop" : "_Search");
    gtk_widget_set_sensitive(f->save_button, !f->busy && f->has && f->text.n); gtk_widget_set_sensitive(f->copy, f->text.n != 0);
    gtk_spinner_set_spinning(GTK_SPINNER(f->spin), f->busy);
}
static Paths *files(const Find *f, int selected) {
    Paths *l = paths_new(); GtkBitset *s = gtk_selection_model_get_selection(f->select); const int all = !selected || gtk_bitset_is_empty(s);
    for (guint i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(f->store)); i++) if (all || gtk_bitset_contains(s, i)) { Row *r = g_list_model_get_item(G_LIST_MODEL(f->store), i); paths_add(l, r->name); g_object_unref(r); }
    gtk_bitset_unref(s);
    return l;
}
static void add_files(Find *f, const Paths *l) {
    Paths *was = files(f, 0); GHashTable *h = g_hash_table_new(g_str_hash, g_str_equal);
    for (guint i = 0; i < was->len; i++) g_hash_table_add(h, was->pdata[i]);
    for (guint i = 0; i < l->len; i++) if (g_hash_table_add(h, l->pdata[i])) { Row *r = row_new(path_at(l, i)); char *s = shown(r->name); row_set(r, 0, s); g_list_store_append(f->store, r); g_free(s); g_object_unref(r); }
    g_hash_table_destroy(h); g_ptr_array_unref(was);
}
static gboolean tick(gpointer p) {
    Find *f = p; char n[32], t[32], o[256];
    view_update(f->view);
    job_number(n, __atomic_load_n(&f->text.n, __ATOMIC_ACQUIRE)); job_time(t, (double)((g_get_monotonic_time() - f->start) / 1000000));
    g_snprintf(o, sizeof o, "File %d of %u.  %s lines.  Time %s", g_atomic_int_get(&f->at) + 1, f->run->len, n, t);
    status(f, o);
    return G_SOURCE_CONTINUE;
}
static void start(Find *f) {
    f->stop = 0; f->errors = 0; f->found = f->total = 0; f->at = 0; f->busy = 1; f->start = g_get_monotonic_time();
    controls(f); f->timer = g_timeout_add(100, tick, f);
    f->thread = g_thread_new("search", find_thread, f);
}
static void search(Find *f, int preview) {
    GtkWindow *w = GTK_WINDOW(f->w); GtkTextIter a, b; GtkTextBuffer *t = gtk_text_view_get_buffer(GTK_TEXT_VIEW(f->terms_text)); const char *term[JOB_TERMS];
    if (!g_list_model_get_n_items(G_LIST_MODEL(f->store))) { say(w, "There are no files", "Use \"Add\" to select compressed files (.lgm)."); return; }
    gtk_text_buffer_get_bounds(t, &a, &b);
    char *u = gtk_text_buffer_get_text(t, &a, &b, FALSE); const int n = preview ? 0 : job_terms(u, term);
    if (n <= 0 && !preview) {
        g_free(u); gtk_widget_grab_focus(f->terms_text);
        if (n == -1) say(w, "There are too many search terms", "The maximum is 16.");
        else if (n == -2) say(w, "A search term is too long", "The maximum is 250 bytes.");
        else say(w, "There is no search term", "Write a word, a number, an address, or a text.");
        return;
    }
    view_set(f->view, NULL, NULL, 0);
    job_text_free(&f->text); g_free(f->terms); g_ptr_array_unref(f->run);
    f->terms = u; f->n = n; memcpy(f->term, term, sizeof term[0] * (size_t)n); f->preview = preview; f->has = 1;
    f->o = settings; f->o.use_index = is_on(f->use_index); f->o.show = is_on(f->count) ? SHOW_AS_COUNT : is_on(f->summary) ? SHOW_AS_SUMMARY : SHOW_AS_LINES;
    if (!preview && (f->o.show != settings.show || f->o.use_index != settings.use_index)) { settings.show = f->o.show; settings.use_index = f->o.use_index; settings_save(); }
    f->run = files(f, 1);
    if (preview) g_ptr_array_set_size(f->run, 1);
    view_set(f->view, &f->text, f->term, f->n);
    start(f);
}
/* Closes the file and gives it its name. Returns 0 or errno. */
static int save_end(Find *f, int good, int error) {
    if (close(f->save) && good) { good = 0; error = errno; }
    f->save = -1;
    if (good && (error = put_file(f->save_tmp, f->save_name, 1))) good = 0;
    if (!good) unlink(f->save_tmp);
    g_clear_pointer(&f->save_name, g_free); g_clear_pointer(&f->save_tmp, g_free);
    return good ? 0 : error ? error : EIO;
}
static gboolean done(gpointer p) {
    Find *f = p; char a[32], b[32], t[32], e[48] = "", o[320];
    g_source_remove(f->timer); f->timer = 0; g_thread_join(f->thread); f->thread = NULL; f->busy = 0;
    view_update(f->view); gtk_widget_queue_draw(f->view);
    job_number(a, f->found); job_number(b, f->total); job_time(t, f->seconds);
    if (f->errors) g_snprintf(e, sizeof e, "  Files with an error: %d.", f->errors);
    if (f->save >= 0) {
        const int bad = save_end(f, !f->stop && !f->errors, 0);
        status(f, !bad ? "The results are in the file." : f->stop ? "Cancelled. No file was written." : "Error. No file was written.");
    } else {
        if (f->preview) { job_number(a, f->text.n); g_snprintf(o, sizeof o, "%s lines%s%s", a, f->text.n >= PREVIEW_LINES ? " from the start of the file. There can be more." : ": the full file.", e); }
        else g_snprintf(o, sizeof o, "%s%s of %s lines agree.  Time %s.%s%s", f->stop ? "Stopped.  " : "", a, b, t, e, f->text.full ? "  The window is full: it shows only the first results. Save results writes all of them." : "");
        if (f->stop && !f->total) g_snprintf(o, sizeof o, "Stopped.%s", e);
        status(f, o);
    }
    controls(f);
    if (f->stop == 2) gtk_window_destroy(GTK_WINDOW(f->w));
    return G_SOURCE_REMOVE;
}
static int write_all(int fd, const char *p, size_t n) {
    while (n) { const ssize_t k = write(fd, p, MIN(n, (size_t)1 << 24)); if (k < 0 && errno == EINTR) continue; if (k <= 0) return errno ? errno : EIO; p += k; n -= (size_t)k; }
    return 0;
}
static void cannot_write(Find *f, const char *name, int e) { char *s = shown(name), *t = g_strdup_printf("%s\n%s", s, g_strerror(e)); say(GTK_WINDOW(f->w), "Cannot write the file", t); g_free(s); g_free(t); }
static void save_now(gpointer p) {
    Find *f = p; int bad = 0;
    f->save_tmp = g_strdup_printf("%s.%ld.tmp", f->save_name, (long)getpid());
    if ((f->save = open(f->save_tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666)) < 0) { bad = errno; cannot_write(f, f->save_name, bad); g_clear_pointer(&f->save_name, g_free); g_clear_pointer(&f->save_tmp, g_free); return; }
    if (f->text.full && !f->preview && f->o.show == SHOW_AS_LINES) { start(f); return; }       /* the window does not have all lines: search again */
    /* The lines as they are. The names of the files are not part of the lines of a log. */
    const JobText *t = &f->text; const int all = !f->preview && f->o.show != SHOW_AS_LINES;
    for (size_t i = 0, k; i < t->n && !bad; i = k) {
        k = i + 1;
        if (!all && t->line[i] & JOB_TITLE) continue;
        while (k < t->n && (all || !(t->line[k] & JOB_TITLE))) k++;
        const size_t from = t->line[i] & ~JOB_TITLE, to = k < t->n ? t->line[k] & ~JOB_TITLE : t->size;
        bad = write_all(f->save, t->p + from, to - from);
    }
    char *name = g_strdup(f->save_name);
    if ((bad = save_end(f, !bad, bad))) cannot_write(f, name, bad); else status(f, "The results are in the file.");
    g_free(name);
}
static void save_name(void *v, Paths *l) {
    Find *f = v; const char *p = path_at(l, 0);
    if (f->busy) return;
    for (guint i = 0; i < f->run->len; i++) if (same_file(p, path_at(f->run, i))) { say(GTK_WINDOW(f->w), "This is a source file", "Select a different name."); return; }
    g_free(f->save_name); f->save_name = g_strdup(p);
    /* The system dialog asked the user before it accepted the name of a file that exists. */
    save_now(f);
}
static void save(Find *f) {
    char *d = g_path_get_dirname(path_at(f->run, 0)), *n = g_build_filename(d, "results.txt", NULL);
    pick(GTK_WINDOW(f->w), PICK_SAVE, "Save the results", n, 0, save_name, f);
    g_free(d); g_free(n);
}
static void go(Find *f) { if (f->busy) { g_atomic_int_set(&f->stop, 1); kill_worker(f); } else search(f, 0); }
static void preview_lines(Find *f) { search(f, 1); }
static void added(void *v, Paths *l) { Find *f = v; if (!f->busy) add_files(f, l); }
static void dropped(void *v, Paths *l) { Paths *g = lgm_files(l); added(v, g); g_ptr_array_unref(g); }
static void add(Find *f) { Paths *l = files(f, 0); pick(GTK_WINDOW(f->w), PICK_FILES, "Add compressed files", l->len ? path_at(l, 0) : NULL, 1, added, f); g_ptr_array_unref(l); }
static void remove_files(Find *f) {
    GtkBitset *s = gtk_bitset_copy(gtk_selection_model_get_selection(f->select));
    for (guint i = g_list_model_get_n_items(G_LIST_MODEL(f->store)); i-- > 0;) if (gtk_bitset_contains(s, i)) g_list_store_remove(f->store, i);
    gtk_bitset_unref(s);
}
static void make_index(Find *f) { Paths *l = files(f, 0); if (l->len) work_now(GTK_WINDOW(f->w), l, OP_INDEX); g_ptr_array_unref(l); }
static void options(Find *f) { options_dialog(GTK_WINDOW(f->w)); }
static void copy(Find *f) { view_copy(f->view); }
static gboolean closing(Find *f) {
    if (!f->busy) return FALSE;
    g_atomic_int_set(&f->stop, 2); kill_worker(f);
    return TRUE;
}
static gboolean enter(GtkWidget *w, GVariant *a, gpointer p) { (void)w; (void)a; if (!((Find *)p)->busy) search(p, 0); return TRUE; }
static void find_free(gpointer p) {
    Find *f = p;
    job_text_free(&f->text); g_ptr_array_unref(f->run); g_free(f->terms); g_mutex_clear(&f->mu); g_free(f);
}
static GtkWidget *scrolled(GtkWidget *w, int width, int h) { GtkWidget *s = gtk_scrolled_window_new(); gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s), w); gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(s), TRUE); gtk_widget_set_size_request(s, width, h); return s; }
void search_window(const Paths *list, int preview) {
    static const Column col[] = { { "Compressed files", 0, 0 } };
    Find *f = g_new0(Find, 1); GtkWidget *w = f->w = window_new(NULL, "Search", 960, 640), *g = gtk_grid_new(), *b, *l; GtkEventController *k = gtk_shortcut_controller_new();
    f->run = paths_new(); f->save = -1; f->c = (Child){ .out = -1, .err = -1 }; g_mutex_init(&f->mu);
    g_object_set_data_full(G_OBJECT(w), "find", f, find_free);
    gtk_grid_set_row_spacing(GTK_GRID(g), 6); gtk_grid_set_column_spacing(GTK_GRID(g), 12);
    gtk_widget_set_margin_start(g, 12); gtk_widget_set_margin_end(g, 12); gtk_widget_set_margin_top(g, 12); gtk_widget_set_margin_bottom(g, 12);
    f->store = g_list_store_new(row_get_type()); f->select = GTK_SELECTION_MODEL(gtk_multi_selection_new(G_LIST_MODEL(f->store)));

    GtkWidget *t = table(f->select, col, 1, 0);
    gtk_grid_attach(GTK_GRID(g), b = scrolled(t, 340, 130), 0, 0, 1, 2); gtk_widget_set_hexpand(b, TRUE);
    f->terms_text = gtk_text_view_new(); gtk_text_view_set_monospace(GTK_TEXT_VIEW(f->terms_text), TRUE); gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(f->terms_text), FALSE);
    l = text_label("Search _terms, one on each line:"); gtk_label_set_mnemonic_widget(GTK_LABEL(l), f->terms_text); gtk_accessible_update_relation(GTK_ACCESSIBLE(f->terms_text), GTK_ACCESSIBLE_RELATION_LABELLED_BY, l, NULL, -1);
    gtk_grid_attach(GTK_GRID(g), l, 1, 0, 1, 1); gtk_grid_attach(GTK_GRID(g), b = scrolled(f->terms_text, 260, 100), 1, 1, 1, 1); gtk_widget_set_hexpand(b, TRUE); gtk_widget_set_vexpand(b, FALSE);

    b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2); gtk_grid_attach(GTK_GRID(g), b, 2, 0, 1, 2);
    f->lines = gtk_check_button_new_with_mnemonic("_Lines"); f->count = gtk_check_button_new_with_mnemonic("Number of li_nes"); f->summary = gtk_check_button_new_with_mnemonic("Te_mplates"); f->use_index = gtk_check_button_new_with_mnemonic("_Use the index");
    gtk_check_button_set_group(GTK_CHECK_BUTTON(f->count), GTK_CHECK_BUTTON(f->lines)); gtk_check_button_set_group(GTK_CHECK_BUTTON(f->summary), GTK_CHECK_BUTTON(f->lines));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(settings.show == SHOW_AS_COUNT ? f->count : settings.show == SHOW_AS_SUMMARY ? f->summary : f->lines), TRUE); gtk_check_button_set_active(GTK_CHECK_BUTTON(f->use_index), settings.use_index);
    gtk_widget_set_margin_top(f->use_index, 10);
    gtk_box_append(GTK_BOX(b), f->lines); gtk_box_append(GTK_BOX(b), f->count); gtk_box_append(GTK_BOX(b), f->summary); gtk_box_append(GTK_BOX(b), f->use_index);

    b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6); gtk_grid_attach(GTK_GRID(g), b, 3, 0, 1, 2);
    GtkWidget *first = button_new("_First lines", G_CALLBACK(preview_lines), f), *o = button_new("_Options...", G_CALLBACK(options), f); f->go = button_new("_Search", G_CALLBACK(go), f); f->spin = gtk_spinner_new();
    gtk_widget_add_css_class(f->go, "suggested-action"); gtk_widget_set_tooltip_text(f->go, "Ctrl+Enter");
    gtk_box_append(GTK_BOX(b), f->go); gtk_box_append(GTK_BOX(b), first); gtk_box_append(GTK_BOX(b), o); gtk_box_append(GTK_BOX(b), f->spin);

    b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6); gtk_grid_attach(GTK_GRID(g), b, 0, 2, 1, 1);
    GtkWidget *x = button_new("_Add...", G_CALLBACK(add), f), *y = button_new("Remo_ve", G_CALLBACK(remove_files), f), *z = button_new("Make _index", G_CALLBACK(make_index), f);
    gtk_box_append(GTK_BOX(b), x); gtk_box_append(GTK_BOX(b), y); gtk_box_append(GTK_BOX(b), z);
    gtk_grid_attach(GTK_GRID(g), text_label("A line must contain all terms, as full words or values."), 1, 2, 3, 1);
    f->view = view_new(); gtk_grid_attach(GTK_GRID(g), f->view, 0, 3, 4, 1);

    b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6); gtk_grid_attach(GTK_GRID(g), b, 0, 4, 4, 1);
    f->status = gtk_label_new(NULL); gtk_label_set_xalign(GTK_LABEL(f->status), 0); gtk_label_set_ellipsize(GTK_LABEL(f->status), PANGO_ELLIPSIZE_END); gtk_widget_set_hexpand(f->status, TRUE);
    f->copy = button_new("_Copy", G_CALLBACK(copy), f); f->save_button = button_new("Save _results...", G_CALLBACK(save), f);
    gtk_box_append(GTK_BOX(b), f->status); gtk_box_append(GTK_BOX(b), f->copy); gtk_box_append(GTK_BOX(b), f->save_button);
    memcpy(f->busy_off, (GtkWidget *[]){ x, y, z, first, o, f->lines, f->count, f->summary, f->use_index }, sizeof f->busy_off);

    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(k), gtk_shortcut_new(gtk_shortcut_trigger_parse_string("<Control>Return|<Control>KP_Enter"), gtk_callback_action_new(enter, f, NULL)));
    gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE); gtk_widget_add_controller(w, k);
    accept_files(w, dropped, f);
    g_signal_connect_swapped(w, "close-request", G_CALLBACK(closing), f);
    gtk_window_set_child(GTK_WINDOW(w), g);
    if (list) { Paths *q = lgm_files(list); add_files(f, q); g_ptr_array_unref(q); }
    controls(f); status(f, "Write the search terms, then select Search.");
    gtk_window_present(GTK_WINDOW(w)); gtk_widget_grab_focus(f->terms_text);
    if (preview && g_list_model_get_n_items(G_LIST_MODEL(f->store))) search(f, 1);
}
