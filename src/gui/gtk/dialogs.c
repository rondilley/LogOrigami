/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The dialogs for compression, decompression, and options. */
#include "gtk.h"
#include <string.h>

/* ---- the files of the selected files and folders. rel: the name below the selected folder ---- */
typedef struct { Paths *full, *rel; } Files;
static int is_lgi(const char *p) { const size_t n = strlen(p); return n > 4 && !g_ascii_strcasecmp(p + n - 4, ".lgi"); }
/* lgm: 0 all files but not .lgm, 1 only .lgm, 2 .lgm in folders, and each file that the user selected */
static void add_file(Files *f, const char *full, const char *rel, int lgm) {
    if (lgm ? !is_lgm(full) && lgm != 2 : is_lgm(full) || is_lgi(full)) return;
    if (!is_file(full)) return;                              /* a read of a pipe can wait without an end */
    paths_add(f->full, full); paths_add(f->rel, rel);
}
static void add_folder(Files *f, const char *dir, const char *rel, int lgm) {
    GDir *d = g_dir_open(dir, 0, NULL); const char *n;
    if (!d) return;
    while ((n = g_dir_read_name(d))) {
        char *p = g_build_filename(dir, n, NULL), *r = g_build_filename(rel, n, NULL);
        if (!is_folder(p)) add_file(f, p, r, lgm ? 1 : 0);
        else if (!g_file_test(p, G_FILE_TEST_IS_SYMLINK)) add_folder(f, p, r, lgm);      /* a link can make a circle */
        g_free(p); g_free(r);
    }
    g_dir_close(d);
}
static Files expand(const Paths *l, int lgm) {
    Files f = { paths_new(), paths_new() };
    for (guint i = 0; i < l->len; i++) { const char *p = path_at(l, i); const char *b = strcmp(p, "/") ? base_name(p) : "root"; if (is_folder(p)) add_folder(&f, p, b, lgm); else add_file(&f, p, b, lgm); }
    return f;
}
static void files_free(Files *f) { g_ptr_array_unref(f->full); g_ptr_array_unref(f->rel); }
static int none(GtkWindow *w, const Files *f, int lgm) {
    if (f->full->len) return 0;
    say(w, "There are no files for this work", lgm ? "Select compressed files (.lgm), or folders with these files." : "Select files that are not compressed (.lgm), or folders with these files.");
    return 1;
}
static char *result_name(int op, const char *src) {
    const size_t room = strlen(src) + 8; char *o = g_malloc(room);
    if ((op == OP_DECOMPRESS || op == OP_RECOVER) && !is_lgm(src)) g_snprintf(o, room, "%s.txt", src);
    else if (!job_result_name(o, room, op, src)) g_snprintf(o, room, "%s.txt", src);
    return o;
}

/* ---- Compress and Extract ---- */
typedef struct { GtkWidget *w, *out, *level, *help, *threads, *memory, *exists, *index, *verify, *recover; Files f; int op; char *raw, *text; } Dialog;
static void dialog_free(Dialog *d) { files_free(&d->f); g_free(d->raw); g_free(d->text); g_free(d); }
static void show_level(Dialog *d) {
    static const char *const s[] = { "", "Fastest. The file is larger.", "", "Good for most logs.", "", "", "", "", "", "Slowest. Uses the most memory." };
    gtk_label_set_text(GTK_LABEL(d->help), s[level_get(d->level)]);
}
static void set_out(Dialog *d, const char *path) {
    char *t = shown(path);
    g_free(d->raw); g_free(d->text); d->raw = g_strdup(path); d->text = t;
    gtk_editable_set_text(GTK_EDITABLE(d->out), t);
}
/* The path in "Write to". If the user did not change the text, it is the path of the program, which is possibly not UTF-8. */
static char *get_out(const Dialog *d) {
    const char *t = gtk_editable_get_text(GTK_EDITABLE(d->out));
    if (d->text && !strcmp(t, d->text)) return g_strdup(d->raw);
    return !strcmp(t, "~") || !strncmp(t, "~/", 2) ? g_build_filename(g_get_home_dir(), t + 1, NULL) : g_strdup(t);
}
static void start(Dialog *d) {
    JobOpt o = settings; Works l = { 0 }; const int op = d->op == OP_DECOMPRESS && is_on(d->recover) ? OP_RECOVER : d->op, n = (int)d->f.full->len, exists = (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(d->exists));
    if (op == OP_COMPRESS) { o.level = level_get(d->level); o.verify = is_on(d->verify); o.index_after = is_on(d->index); }
    else if (!memory_get(d->memory, &o.memory)) return;
    o.threads = threads_get(d->threads);
    char *t = get_out(d);
    if (!*t && n == 1) { g_free(t); say(GTK_WINDOW(d->w), "There is no name for the result", "Write the name of a file or a folder in \"Write to\"."); return; }
    char *home = g_path_get_dirname(path_at(d->f.full, 0)), *out = !*t || *t == '/' ? g_strdup(t) : g_build_filename(home, t, NULL);
    const int folder = n > 1 || is_folder(out) || g_str_has_suffix(out, "/");
    for (int i = 0; i < n; i++) {
        const char *src = path_at(d->f.full, i); char *name = result_name(op, path_at(d->f.rel, i)), *dst = !folder ? g_strdup(out) : !*out ? result_name(op, src) : g_build_filename(out, name, NULL);
        works_add(&l, op, src, dst);
        if (op == OP_COMPRESS && o.index_after) works_add(&l, OP_INDEX, NULL, NULL);
        g_free(name); g_free(dst);
    }
    g_free(home); g_free(out); g_free(t);
    run_works(&l, &o, exists);                               /* the new window first: the program stops if there is no window */
    gtk_window_destroy(GTK_WINDOW(d->w));
}
static void browsed(void *v, Paths *l) { set_out(v, path_at(l, 0)); }
static void browse(Dialog *d) {
    const int one = d->f.full->len == 1; char *now = get_out(d);
    pick(GTK_WINDOW(d->w), one ? PICK_SAVE : PICK_FOLDER, one ? "Select the name of the result" : "Select the folder of the results", *now ? now : path_at(d->f.full, 0), 0, browsed, d);
    g_free(now);
}
static GtkWidget *buttons(GtkWidget *w, const char *yes, GCallback f, void *data, int cancel) {
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *y = button_new(yes, f, data);
    gtk_widget_set_halign(b, GTK_ALIGN_END); gtk_widget_set_valign(b, GTK_ALIGN_END); gtk_widget_set_vexpand(b, TRUE);
    if (cancel) gtk_box_append(GTK_BOX(b), button_new("Cancel", G_CALLBACK(gtk_window_close), w));
    gtk_box_append(GTK_BOX(b), y);
    gtk_widget_add_css_class(y, "suggested-action"); gtk_window_set_default_widget(GTK_WINDOW(w), y);
    return b;
}
static GtkWidget *page(GtkWidget *w) {
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 8); gtk_grid_set_column_spacing(GTK_GRID(g), 10);
    gtk_widget_set_margin_start(g, 14); gtk_widget_set_margin_end(g, 14); gtk_widget_set_margin_top(g, 14); gtk_widget_set_margin_bottom(g, 14);
    gtk_window_set_child(GTK_WINDOW(w), g);
    return g;
}
static GtkWidget *box(GtkGrid *g, int row, const char *s, int on) { GtkWidget *c = gtk_check_button_new_with_mnemonic(s); gtk_check_button_set_active(GTK_CHECK_BUTTON(c), on); gtk_grid_attach(g, c, 0, row, 3, 1); return c; }
static void dialog(GtkWindow *owner, const Paths *files, int op) {
    Files f = expand(files, op == OP_COMPRESS ? 0 : 2);
    if (none(owner, &f, op != OP_COMPRESS)) { files_free(&f); return; }
    const char *title = op == OP_COMPRESS ? "Compress" : op == OP_RECOVER ? "Recover" : "Extract"; const int one = f.full->len == 1;
    Dialog *d = g_new0(Dialog, 1); GtkWidget *w = window_new(owner, title, 620, -1); GtkGrid *g = GTK_GRID(page(w)); uint64_t size = 0; char s[32], c[32];
    d->w = w; d->f = f; d->op = op == OP_RECOVER ? OP_DECOMPRESS : op;
    g_object_set_data_full(G_OBJECT(w), "dialog", d, (GDestroyNotify)dialog_free);
    for (guint i = 0; i < f.full->len; i++) size += file_size(path_at(f.full, i));
    job_bytes(s, size); job_number(c, f.full->len);
    char *p = shown(path_at(f.full, 0)), *t = one ? g_strdup_printf("%s  (%s)", p, s) : g_strdup_printf("%s files  (%s)", c, s); GtkWidget *l = gtk_label_new(t), *b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_label_set_xalign(GTK_LABEL(l), 0); gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_MIDDLE); gtk_grid_attach(g, l, 0, 0, 3, 1);
    g_free(p); g_free(t);
    d->out = gtk_entry_new(); gtk_widget_set_hexpand(d->out, TRUE); gtk_entry_set_activates_default(GTK_ENTRY(d->out), TRUE);
    l = text_label(one ? "_Write to this file:" : "_Write to this folder (empty: the folder of each source file):");
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), d->out); gtk_accessible_update_relation(GTK_ACCESSIBLE(d->out), GTK_ACCESSIBLE_RELATION_LABELLED_BY, l, NULL, -1);
    gtk_grid_attach(g, l, 0, 1, 3, 1);
    gtk_box_append(GTK_BOX(b), d->out); gtk_box_append(GTK_BOX(b), button_new("_Browse...", G_CALLBACK(browse), d)); gtk_grid_attach(g, b, 0, 2, 3, 1);
    if (one) { t = result_name(op, path_at(f.full, 0)); set_out(d, t); g_free(t); }
    if (op == OP_COMPRESS) {
        d->level = field(g, 3, "_Level:", level_new(settings.level)); d->help = gtk_label_new(NULL); gtk_label_set_xalign(GTK_LABEL(d->help), 0); gtk_widget_set_hexpand(d->help, TRUE); gtk_grid_attach(g, d->help, 2, 3, 1, 1);
        g_signal_connect_swapped(d->level, "notify::selected", G_CALLBACK(show_level), d); show_level(d);
    } else d->memory = field(g, 3, "_Memory limit (MB):", memory_new(settings.memory));
    d->threads = field(g, 4, "_Threads:", threads_new(settings.threads));
    d->exists = field(g, 5, "If the file _exists:", gtk_drop_down_new_from_strings((const char *const[]){ "Ask me", "Replace it", "Skip the file", "Keep both files", NULL }));
    if (op == OP_COMPRESS) {
        d->index = box(g, 6, "Make an _index for the search", settings.index_after);
        d->verify = box(g, 7, "_Verify: decode each block and compare it with the source (slower)", settings.verify);
        l = text_label("The source files stay. The compressed file has the same bytes for each number of threads."); gtk_grid_attach(g, l, 0, 8, 3, 1);
    } else d->recover = box(g, 6, "_Recover: the file has damage. Write all good blocks", op == OP_RECOVER);
    gtk_grid_attach(g, buttons(w, title, G_CALLBACK(start), d, 1), 0, 9, 3, 1);
    gtk_window_present(GTK_WINDOW(w)); gtk_widget_grab_focus(d->out);
}
void compress_dialog(GtkWindow *owner, const Paths *files) { dialog(owner, files, OP_COMPRESS); }
void extract_dialog(GtkWindow *owner, const Paths *files, int recover) { dialog(owner, files, recover ? OP_RECOVER : OP_DECOMPRESS); }

/* ---- work without a dialog ---- */
void work_now(GtkWindow *owner, const Paths *files, int op) {
    Files f = expand(files, op == OP_COMPRESS ? 0 : 1); Works l = { 0 };
    if (!none(owner, &f, op != OP_COMPRESS)) for (guint i = 0; i < f.full->len; i++) {
        char *dst = op == OP_TEST ? NULL : result_name(op, path_at(f.full, i));
        works_add(&l, op, path_at(f.full, i), dst);
        if (op == OP_COMPRESS && settings.index_after) works_add(&l, OP_INDEX, NULL, NULL);
        g_free(dst);
    }
    files_free(&f);
    run_works(&l, &settings, EXISTS_ASK);
}
Paths *lgm_files(const Paths *files) { Files f = expand(files, 1); g_ptr_array_unref(f.rel); return f.full; }

/* ---- options ---- */
typedef struct { GtkWidget *w, *level, *threads, *memory, *index; } Options;
static void options_done(Options *o) {
    int mb;
    if (!memory_get(o->memory, &mb)) return;
    settings.memory = mb; settings.level = level_get(o->level); settings.threads = threads_get(o->threads); settings.index_after = is_on(o->index);
    settings_save();
    gtk_window_destroy(GTK_WINDOW(o->w));
}
void options_dialog(GtkWindow *owner) {
    Options *o = g_new0(Options, 1); GtkWidget *w = o->w = window_new(owner, "Options", 420, -1); GtkGrid *g = GTK_GRID(page(w));
    g_object_set_data_full(G_OBJECT(w), "dialog", o, g_free);
    o->level = field(g, 0, "_Level:", level_new(settings.level)); o->threads = field(g, 1, "_Threads:", threads_new(settings.threads)); o->memory = field(g, 2, "_Memory limit (MB):", memory_new(settings.memory));
    gtk_widget_set_hexpand(o->level, TRUE);
    o->index = box(g, 3, "Make an _index after each compression", settings.index_after);
    gtk_grid_attach(g, buttons(w, "OK", G_CALLBACK(options_done), o, 1), 0, 4, 3, 1);
    gtk_window_present(GTK_WINDOW(w));
}

/* ---- about ---- */
static GtkWidget *logo(void) {
    GdkTexture *t = gdk_texture_new_from_resource(RESOURCES "logo.jpeg"); const int w = gdk_texture_get_width(t), h = gdk_texture_get_height(t); const gsize row = (gsize)w * 4; guchar *px = g_malloc(row * (gsize)h);
    gdk_texture_download(t, px, row); g_object_unref(t);
    for (gsize i = 0; i < row * (gsize)h; i++) if (px[i] > 240) px[i] = 255;                 /* the paper of the logo is not fully white */
    GBytes *b = g_bytes_new_take(px, row * (gsize)h); t = gdk_memory_texture_new(w, h, GDK_MEMORY_DEFAULT, b, row);
    GtkWidget *p = gtk_picture_new_for_paintable(GDK_PAINTABLE(t));
    g_bytes_unref(b); g_object_unref(t);
    gtk_picture_set_alternative_text(GTK_PICTURE(p), "LogOrigami logo"); gtk_widget_set_size_request(p, 330, 259); gtk_widget_set_vexpand(p, TRUE);
    return p;
}
void about(GtkWindow *owner) {
    static const char *const s[] = { "A lossless compressor for logs, with search in the compressed files.", "Copyright (c) 2026, Ron Dilley\nLicense GPLv3+: GNU GPL version 3 or later. There is NO WARRANTY.", "This program contains zstd, Copyright (c) Meta Platforms, Inc. and affiliates\n(BSD license)." };
    GtkWidget *w = window_new(owner, "About logami", 460, -1), *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), *n = gtk_label_new("logami " PACKAGE_VERSION), *k = button_new("OK", G_CALLBACK(gtk_window_close), w);
    static GtkCssProvider *css;                              /* the logo is black on white, so the window is also */
    if (!css) { css = gtk_css_provider_new(); gtk_css_provider_load_from_string(css, ".logami-about > box { background: white; color: black; }"); gtk_style_context_add_provider_for_display(gtk_widget_get_display(w), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION); }
    gtk_widget_add_css_class(w, "logami-about"); gtk_widget_add_css_class(n, "title-2");
    gtk_box_append(GTK_BOX(b), logo()); gtk_box_append(GTK_BOX(b), n);
    for (guint i = 0; i < G_N_ELEMENTS(s); i++) { GtkWidget *l = gtk_label_new(s[i]); gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER); gtk_widget_set_margin_start(l, 16); gtk_widget_set_margin_end(l, 16); gtk_box_append(GTK_BOX(b), l); }
    gtk_widget_set_halign(k, GTK_ALIGN_CENTER); gtk_widget_set_margin_bottom(k, 14); gtk_box_append(GTK_BOX(b), k);
    gtk_window_set_child(GTK_WINDOW(w), b); gtk_window_set_default_widget(GTK_WINDOW(w), k);
    gtk_window_present(GTK_WINDOW(w));
}
