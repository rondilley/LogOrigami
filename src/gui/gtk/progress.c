/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The window that does the work: one worker process for each file, one after the other. A thread starts the workers and
   reads their messages. The result goes to a temporary file, which gets its name only at the end. Thus Cancel and an
   error do not change a file that was there before.
   The thread sends each event to the window in sequence, and waits only for the answer to "begin". */
#include "gtk.h"
#include <errno.h>
#include <string.h>
#include <unistd.h>

enum { WAITS, WORKS, GOOD, DAMAGE, BAD, SKIPPED, STOPPED };
#define LOG_MAX ((size_t)1 << 20)                            /* a damaged file can have very many messages */
typedef struct { GString *log; int state; } Line;
typedef struct {
    GtkWidget *w, *name, *bar, *status, *log, *pause, *cancel, *close, *question; GListStore *rows; GtkSingleSelection *select;
    Works l; Line *line; JobOpt o; int exists, now, busy, failed; GThread *thread; guint timer;
    GMutex mu; GCond cv; int answer; Child c;                /* mu: for c and answer */
    int stop;
    uint64_t total, before, size, at;                        /* bytes: all files, the files before this one, this file, its position */
    gint64 start, paused_at, paused;                         /* microseconds */
} Run;
enum { SKIP, WRITE, REPLACE };                               /* the answer to "begin" */
enum { BEGIN, LOG, END, DONE };
typedef struct { Run *r; int what, i, state; double seconds; char *text; } Event;

void works_add(Works *l, int op, const char *src, const char *dst) {
    if (l->n == l->cap) { l->cap = l->cap * 2 + 16; l->w = g_renew(Work, l->w, l->cap); }
    l->w[l->n++] = (Work){ .op = op, .follow = !src, .src = g_strdup(src), .dst = g_strdup(dst) };
}

/* ---- the thread ---- */
static gboolean event(gpointer p);
static void send_event(Event e) { g_idle_add_full(G_PRIORITY_DEFAULT, event, g_memdup2(&e, sizeof e), NULL); }
static int stopped(Run *r) { return g_atomic_int_get(&r->stop); }
typedef struct { Run *r; int i; size_t sent; } Reader;
static void message(void *v, char *line) {
    Reader *q = v; uint64_t at, size; const char *text;
    if (job_message(line, &at, &size, &text)) { __atomic_store_n(&q->r->at, at, __ATOMIC_RELAXED); return; }
    if ((q->sent += strlen(text) + 1) < LOG_MAX) send_event((Event){ .r = q->r, .what = LOG, .i = q->i, .text = g_utf8_make_valid(text, -1) });
}
static void note(Run *r, int i, const char *f, const char *name, int error) {
    char *n = shown(name);
    send_event((Event){ .r = r, .what = LOG, .i = i, .text = g_strdup_printf("%s%s%s%s", f, n, error ? ": " : "", error ? g_strerror(error) : "") });
    g_free(n);
}
static int do_one(Run *r, int i, int how) {
    const Work *k = r->l.w + i; char *tmp = NULL; JobArgs a; Reader q = { r, i, 0 };
    if (k->dst) {
        char *dir = g_path_get_dirname(k->dst); const int e = g_mkdir_with_parents(dir, 0777) ? errno : 0;
        if (e) note(r, i, "Cannot make the folder ", dir, e);
        g_free(dir);
        if (e) return BAD;
        for (int n = 0; !tmp || file_exists(tmp); n++) { g_free(tmp); tmp = g_strdup_printf("%s.%ld-%d.tmp", k->dst, (long)getpid(), n); }
    }
    job_args(&a, &r->o, k->op, k->src, tmp, NULL, 0);
    g_mutex_lock(&r->mu);
    const int none = stopped(r), e = none ? 0 : child_start(&r->c, &a, -1);
    g_mutex_unlock(&r->mu);
    int state = none ? STOPPED : BAD;
    if (e) note(r, i, "Cannot start the work", "", e);
    if (!none && !e) {
        child_messages(&r->c, message, &q);
        child_wait(&r->c);
        g_mutex_lock(&r->mu); const int code = child_end(&r->c); g_mutex_unlock(&r->mu);
        /* The result can be complete although the user selected Cancel. Then keep it. */
        state = !code ? GOOD : stopped(r) ? STOPPED : k->op == OP_RECOVER && tmp && file_size(tmp) ? DAMAGE : BAD;
        if (state == BAD && code >= 256) note(r, i, "The system stopped the work: ", g_strsignal(code - 256), 0);
        if (state == BAD && k->op == OP_DECOMPRESS) note(r, i, "No file was written. If the file has damage, \"Recover\" can write its good blocks.", "", 0);
    }
    if (tmp && (state == GOOD || state == DAMAGE)) {
        const int x = put_file(tmp, k->dst, how == REPLACE);
        if (x) { note(r, i, "Cannot write ", k->dst, x); state = BAD; }
    }
    if (tmp && state != GOOD && state != DAMAGE && unlink(tmp) && errno != ENOENT) note(r, i, "Cannot remove ", tmp, errno);
    g_free(tmp);
    return state;
}
static gpointer work_thread(gpointer v) {
    Run *r = v;
    for (int i = 0; i < r->l.n; i++) {
        Event e = { .r = r, .what = END, .i = i, .state = STOPPED };
        if (!stopped(r)) {
            g_mutex_lock(&r->mu); r->answer = -1; g_mutex_unlock(&r->mu);
            send_event((Event){ .r = r, .what = BEGIN, .i = i });
            g_mutex_lock(&r->mu); while (r->answer < 0) g_cond_wait(&r->cv, &r->mu); const int how = r->answer; g_mutex_unlock(&r->mu);
            /* the window wrote the state before the answer */
            if (how) e.state = do_one(r, i, how); else e.state = r->line[i].state == BAD ? BAD : stopped(r) ? STOPPED : SKIPPED;
        }
        send_event(e);
    }
    send_event((Event){ .r = r, .what = DONE });
    return NULL;
}

/* ---- the window ---- */
static const char *const state_text[] = { "", "In work", "OK", "Damaged: good blocks written", "Error", "Skipped", "Cancelled" };
static const char *const op_text[] = { "Compress", "Extract", "Test", "Recover", "Index" };
static gint64 started;                                       /* of the file in work, without the pauses */
static gint64 clock_of(const Run *r) { return (r->paused_at ? r->paused_at : g_get_monotonic_time()) - r->start - r->paused; }
static void cell(Run *r, int i, int c, const char *s) { Row *k = g_list_model_get_item(G_LIST_MODEL(r->rows), (guint)i); row_set(k, c, s); g_object_unref(k); }
static void cell_name(Run *r, int i, const char *path) { char *s = shown(base_name(path)); cell(r, i, 0, s); g_free(s); }
static void show_log(Run *r) {
    const guint i = gtk_single_selection_get_selected(r->select); const GString *s = i < (guint)r->l.n ? r->line[i].log : NULL;
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(r->log)), s ? s->str : "", -1);
}
static void add_log(Run *r, int i, const char *s) {
    Line *l = r->line + i;
    if (!l->log) l->log = g_string_new(NULL);
    g_string_append(l->log, s); g_string_append_c(l->log, '\n');
}
static void reply(Run *r, int answer) { g_mutex_lock(&r->mu); r->answer = answer; g_cond_signal(&r->cv); g_mutex_unlock(&r->mu); }
static void refuse(Run *r, const char *why) { add_log(r, r->now, why); r->line[r->now].state = BAD; reply(r, SKIP); }

static void go(Run *r, int how) {
    const int i = r->now; const Work *k = r->l.w + i; char u[32];
    r->size = file_size(k->src); r->line[i].state = WORKS; started = clock_of(r);
    cell(r, i, 6, state_text[WORKS]); job_bytes(u, r->size); cell(r, i, 2, u);
    gtk_single_selection_set_selected(r->select, (guint)i);
    char *a = shown(k->src), *b = k->dst ? shown(k->dst) : NULL, *t = b ? g_strdup_printf("%s: %s  >  %s", op_text[k->op], a, b) : g_strdup_printf("%s: %s", op_text[k->op], a);
    gtk_label_set_text(GTK_LABEL(r->name), t);
    g_free(a); g_free(b); g_free(t);
    reply(r, how);
}
/* The result file is there, and the user decided. */
static void decided(Run *r, int how) {
    Work *k = r->l.w + r->now;
    if (how == EXISTS_REPLACE) { go(r, REPLACE); return; }
    if (how == EXISTS_SKIP) { add_log(r, r->now, "Skipped: the file exists."); reply(r, SKIP); return; }
    const char *b = base_name(k->dst), *dot = strrchr(b, '.'); const int stem = (int)((dot && dot != b ? dot : b + strlen(b)) - k->dst); char *n = NULL;
    for (int i = 2; !n || file_exists(n); i++) { g_free(n); n = g_strdup_printf("%.*s (%d)%s", stem, k->dst, i, k->dst + stem); }
    g_free(k->dst); k->dst = n;
    go(r, WRITE);
}
static void question_end(Run *r, int how) {
    GtkWidget *q = r->question, *all = g_object_get_data(G_OBJECT(q), "all");
    if (all && is_on(all) && how != EXISTS_ASK) r->exists = how;
    r->question = NULL; gtk_window_destroy(GTK_WINDOW(q));
    if (how == EXISTS_ASK) { g_atomic_int_set(&r->stop, 1); reply(r, SKIP); } else decided(r, how);
}
static void question_replace(Run *r) { question_end(r, EXISTS_REPLACE); }
static void question_rename(Run *r) { question_end(r, EXISTS_RENAME); }
static void question_skip(Run *r) { question_end(r, EXISTS_SKIP); }
static gboolean question_cancel(Run *r) { if (r->question) question_end(r, EXISTS_ASK); return TRUE; }
static void question(Run *r) {
    const Work *k = r->l.w + r->now; GtkWidget *w = r->question = window_new(GTK_WINDOW(r->w), "logami", 460, -1), *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), *h = gtk_label_new("A file with this name exists"), *f = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    char u[32]; job_bytes(u, file_size(k->dst)); char *n = shown(k->dst), *t = g_strdup_printf("%s\n%s", n, u); GtkWidget *l = gtk_label_new(t);
    g_free(n); g_free(t);
    gtk_widget_set_margin_start(b, 16); gtk_widget_set_margin_end(b, 16); gtk_widget_set_margin_top(b, 16); gtk_widget_set_margin_bottom(b, 16);
    gtk_widget_add_css_class(h, "title-4"); gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_append(GTK_BOX(b), h); gtk_box_append(GTK_BOX(b), l);
    if (r->l.n > 1) { GtkWidget *a = gtk_check_button_new_with_mnemonic("Do this for _all files"); g_object_set_data(G_OBJECT(w), "all", a); gtk_box_append(GTK_BOX(b), a); }
    GtkWidget *skip = button_new("_Skip", G_CALLBACK(question_skip), r);
    gtk_box_append(GTK_BOX(f), button_new("Cancel", G_CALLBACK(question_cancel), r)); gtk_box_append(GTK_BOX(f), skip); gtk_box_append(GTK_BOX(f), button_new("_Keep both", G_CALLBACK(question_rename), r)); gtk_box_append(GTK_BOX(f), button_new("_Replace", G_CALLBACK(question_replace), r));
    gtk_widget_set_halign(f, GTK_ALIGN_END); gtk_box_append(GTK_BOX(b), f);
    gtk_window_set_child(GTK_WINDOW(w), b); gtk_window_set_default_widget(GTK_WINDOW(w), skip);
    g_signal_connect_swapped(w, "close-request", G_CALLBACK(question_cancel), r);
    gtk_window_present(GTK_WINDOW(w));
}
static void begin(Run *r, int i) {
    Work *k = r->l.w + i;
    r->now = i; __atomic_store_n(&r->at, 0, __ATOMIC_RELAXED);
    if (stopped(r)) { reply(r, SKIP); return; }
    if (k->follow) {                                         /* the index of the result before this one */
        const Work *p = k - 1;
        if (r->line[i - 1].state != GOOD) { add_log(r, i, "Skipped: there is no new compressed file."); reply(r, SKIP); return; }
        k->src = g_strdup(p->dst); k->dst = g_strdup_printf("%s.lgi", p->dst); k->follow = 0;
        cell_name(r, i, k->src);
    }
    if (!k->dst || !file_exists(k->dst)) go(r, WRITE);
    else if (same_file(k->src, k->dst)) refuse(r, "The result has the same name as the source file.");
    else if (is_folder(k->dst)) refuse(r, "The name of the result is a folder.");
    else if (k->op == OP_INDEX && is_file(k->dst) && job_is_index(k->dst)) go(r, REPLACE);
    else if (r->exists == EXISTS_ASK) question(r);
    else decided(r, r->exists);
}
static void ended(Run *r, int i, int state) {
    const Work *k = r->l.w + i; char b[32]; JobTotals t;
    r->line[i].state = state; cell(r, i, 6, state_text[state]);
    r->failed += state == BAD || state == DAMAGE;
    if (k->op != OP_INDEX) r->before += r->size;
    r->size = 0; __atomic_store_n(&r->at, 0, __ATOMIC_RELAXED);
    if (state == GOOD || state == DAMAGE) {
        const uint64_t in = file_size(k->src); uint64_t out = k->dst ? file_size(k->dst) : 0;
        if (k->op == OP_TEST && job_totals(k->src, &t)) out = t.bytes;
        const uint64_t big = k->op == OP_COMPRESS ? in : out, small = k->op == OP_COMPRESS ? out : in;
        job_bytes(b, out); cell(r, i, 3, b);
        if (k->op != OP_INDEX && small) { g_snprintf(b, sizeof b, "%.1f", (double)big / (double)small); cell(r, i, 4, b); }
        job_time(b, (double)(clock_of(r) - started) / 1e6); cell(r, i, 5, b);
    }
    if (gtk_single_selection_get_selected(r->select) == (guint)i) show_log(r);
}
static gboolean tick(gpointer p) {
    Run *r = p; const int indexing = r->l.w[r->now].op == OP_INDEX; const uint64_t done = r->before + (indexing ? 0 : __atomic_load_n(&r->at, __ATOMIC_RELAXED));
    const double s = (double)clock_of(r) / 1e6, part = r->total ? MIN(1, (double)done / (double)r->total) : 0;
    char a[32], b[32], el[32], left[32], v[32], o[256];
    if (indexing) { if (!r->paused_at) gtk_progress_bar_pulse(GTK_PROGRESS_BAR(r->bar)); } else gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(r->bar), part);
    job_bytes(a, done); job_bytes(b, r->total); job_time(el, (double)(uint64_t)s); job_bytes(v, s > 0.2 ? (uint64_t)((double)done / s) : 0);
    job_time(left, done && s > 1 ? (double)(uint64_t)(s * (double)(r->total - MIN(done, r->total)) / (double)done + 0.5) : 0);
    g_snprintf(o, sizeof o, "File %d of %d.  %s of %s.  Time %s%s%s.  %s/s%s", r->now + 1, r->l.n, a, b, el, done && s > 1 ? ", remaining " : "", done && s > 1 ? left : "", v, r->paused_at ? ".  Paused" : "");
    gtk_label_set_text(GTK_LABEL(r->status), o);
    g_snprintf(o, sizeof o, "%d%% - logami", (int)(part * 100)); gtk_window_set_title(GTK_WINDOW(r->w), o);
    return G_SOURCE_CONTINUE;
}
static void pause_work(Run *r) {
    if (!r->busy) return;
    g_mutex_lock(&r->mu); child_pause(&r->c, !r->paused_at); const int is = r->c.paused; g_mutex_unlock(&r->mu);
    if (is && !r->paused_at) r->paused_at = g_get_monotonic_time();
    if (!is && r->paused_at) { r->paused += g_get_monotonic_time() - r->paused_at; r->paused_at = 0; }
    gtk_button_set_label(GTK_BUTTON(r->pause), is ? "_Continue" : "_Pause");
}
static void done(Run *r) {
    int n[7] = { 0 }; char o[256], el[32]; const double s = (double)clock_of(r) / 1e6;
    g_thread_join(r->thread); r->thread = NULL; r->busy = 0; g_source_remove(r->timer); r->timer = 0;
    for (int i = 0; i < r->l.n; i++) n[r->line[i].state]++;
    job_time(el, s);
    g_snprintf(o, sizeof o, "%s  %d OK, %d with an error, %d skipped, %d cancelled.  Time %s", stopped(r) ? "Cancelled." : r->failed ? "Done, with errors." : "Done.", n[GOOD], n[BAD] + n[DAMAGE], n[SKIPPED], n[STOPPED], el);
    gtk_label_set_text(GTK_LABEL(r->status), o); gtk_window_set_title(GTK_WINDOW(r->w), stopped(r) ? "Cancelled - logami" : r->failed ? "Errors - logami" : "Done - logami");
    if (!stopped(r)) gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(r->bar), 1);
    gtk_widget_set_sensitive(r->pause, FALSE); gtk_button_set_label(GTK_BUTTON(r->cancel), "Close"); gtk_widget_grab_focus(r->cancel);
    for (int i = 0; i < r->l.n; i++) if (r->line[i].state == BAD || r->line[i].state == DAMAGE) { gtk_single_selection_set_selected(r->select, (guint)i); break; }
    show_log(r); main_refresh();
    if (!r->failed && !stopped(r) && is_on(r->close)) gtk_window_destroy(GTK_WINDOW(r->w));
}
static gboolean event(gpointer p) {
    Event *e = p;
    switch (e->what) {
    case BEGIN: begin(e->r, e->i); break;
    case LOG: add_log(e->r, e->i, e->text); break;
    case END: ended(e->r, e->i, e->state); break;
    default: done(e->r);
    }
    g_free(e->text); g_free(e);
    return G_SOURCE_REMOVE;
}
/* Cancel, Escape, or the close button. The window stays open until the work stops, and shows the result. */
static gboolean cancel(Run *r) {
    if (!r->busy) { gtk_window_destroy(GTK_WINDOW(r->w)); return TRUE; }
    g_atomic_int_set(&r->stop, 1);
    g_mutex_lock(&r->mu); child_stop(&r->c); g_mutex_unlock(&r->mu);
    if (r->question) question_cancel(r);
    return TRUE;
}
static void close_changed(Run *r) { settings.close_when_done = is_on(r->close); settings_save(); }
static void run_free(gpointer p) {
    Run *r = p;
    for (int i = 0; i < r->l.n; i++) { g_free(r->l.w[i].src); g_free(r->l.w[i].dst); if (r->line[i].log) g_string_free(r->line[i].log, TRUE); }
    g_free(r->l.w); g_free(r->line); g_mutex_clear(&r->mu); g_cond_clear(&r->cv); g_free(r);
}
static GtkWidget *scrolled(GtkWidget *w, int h) { GtkWidget *s = gtk_scrolled_window_new(); gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s), w); gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(s), TRUE); gtk_widget_set_size_request(s, -1, h); gtk_widget_set_vexpand(s, TRUE); return s; }
void run_works(Works *l, const JobOpt *o, int exists) {
    static const Column col[] = { { "File", 0, 0 }, { "Work", 85, 0 }, { "Size", 90, 1 }, { "Result", 90, 1 }, { "Ratio", 65, 1 }, { "Time", 75, 1 }, { "Status", 130, 0 } };
    if (!l->n) return;
    /* no owner: this window continues when a different window closes */
    Run *r = g_new0(Run, 1); GtkWidget *w = r->w = window_new(NULL, "logami", 820, 460), *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *f = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    r->l = *l; r->o = *o; r->exists = exists; r->line = g_new0(Line, l->n); r->c = (Child){ .out = -1, .err = -1 };
    *l = (Works){ 0 };
    g_mutex_init(&r->mu); g_cond_init(&r->cv);
    g_object_set_data_full(G_OBJECT(w), "run", r, run_free);
    r->rows = g_list_store_new(row_get_type());
    for (int i = 0; i < r->l.n; i++) {
        const Work *k = r->l.w + i; Row *x = row_new(NULL);
        g_list_store_append(r->rows, x); g_object_unref(x);
        if (k->src) cell_name(r, i, k->src);
        cell(r, i, 1, op_text[k->op]);
        if (k->src && k->op != OP_INDEX) r->total += file_size(k->src);
    }
    r->select = gtk_single_selection_new(G_LIST_MODEL(r->rows));
    r->name = gtk_label_new(NULL); r->status = gtk_label_new(NULL); r->bar = gtk_progress_bar_new(); r->log = gtk_text_view_new();
    gtk_label_set_xalign(GTK_LABEL(r->name), 0); gtk_label_set_ellipsize(GTK_LABEL(r->name), PANGO_ELLIPSIZE_MIDDLE); gtk_label_set_xalign(GTK_LABEL(r->status), 0); gtk_label_set_ellipsize(GTK_LABEL(r->status), PANGO_ELLIPSIZE_END);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(r->log), FALSE); gtk_text_view_set_monospace(GTK_TEXT_VIEW(r->log), TRUE); gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(r->log), GTK_WRAP_WORD_CHAR);
    gtk_accessible_update_property(GTK_ACCESSIBLE(r->log), GTK_ACCESSIBLE_PROPERTY_LABEL, "Messages", -1);
    r->close = gtk_check_button_new_with_mnemonic("C_lose this window if there is no error"); gtk_check_button_set_active(GTK_CHECK_BUTTON(r->close), settings.close_when_done); gtk_widget_set_hexpand(r->close, TRUE);
    r->pause = button_new("_Pause", G_CALLBACK(pause_work), r); r->cancel = button_new("Cancel", G_CALLBACK(cancel), r);
    gtk_widget_set_margin_start(b, 12); gtk_widget_set_margin_end(b, 12); gtk_widget_set_margin_top(b, 12); gtk_widget_set_margin_bottom(b, 12);
    gtk_box_append(GTK_BOX(f), r->close); gtk_box_append(GTK_BOX(f), r->pause); gtk_box_append(GTK_BOX(f), r->cancel);
    gtk_box_append(GTK_BOX(b), r->name); gtk_box_append(GTK_BOX(b), r->bar); gtk_box_append(GTK_BOX(b), r->status);
    gtk_box_append(GTK_BOX(b), scrolled(table(GTK_SELECTION_MODEL(r->select), col, 7, 0), 160)); gtk_box_append(GTK_BOX(b), scrolled(r->log, 90)); gtk_box_append(GTK_BOX(b), f);
    gtk_window_set_child(GTK_WINDOW(w), b); gtk_window_set_default_widget(GTK_WINDOW(w), r->cancel);
    g_signal_connect_swapped(r->select, "notify::selected", G_CALLBACK(show_log), r); g_signal_connect_swapped(r->close, "toggled", G_CALLBACK(close_changed), r); g_signal_connect_swapped(w, "close-request", G_CALLBACK(cancel), r);
    r->start = g_get_monotonic_time(); r->busy = 1; r->timer = g_timeout_add(100, tick, r);
    gtk_window_present(GTK_WINDOW(w));
    r->thread = g_thread_new("work", work_thread, r);
}
