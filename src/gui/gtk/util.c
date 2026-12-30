/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

#include "gtk.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

GtkApplication *app;
JobOpt settings;

/* ---- messages. The program must not stop while a message without a window is open. ---- */
typedef struct { GtkWindow *w; int owned; void (*f)(void *); void (*g)(void *, Paths *); void *data; } Reply;
static Reply *reply_new(GtkWindow *w, void *data) {
    Reply *r = g_new0(Reply, 1);
    r->w = w; r->owned = w != NULL; r->data = data;
    if (w) g_object_add_weak_pointer(G_OBJECT(w), (gpointer *)&r->w);
    g_application_hold(G_APPLICATION(app));
    return r;
}
/* Returns 0 if the window of the question closed. Then its data is also gone. */
static int reply_end(Reply *r) {
    const int there = !r->owned || r->w;
    if (r->w) g_object_remove_weak_pointer(G_OBJECT(r->w), (gpointer *)&r->w);
    g_application_release(G_APPLICATION(app));
    return there;
}
static void answered(GObject *o, GAsyncResult *a, gpointer p) {
    Reply *r = p; const int got = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(o), a, NULL);
    if (reply_end(r) && got == 1 && r->f) r->f(r->data);
    g_free(r);
}
static void message(GtkWindow *w, const char *title, const char *text, const char *const *button, void (*f)(void *), void *data) {
    GtkAlertDialog *d = gtk_alert_dialog_new("%s", title); Reply *r = reply_new(w, data);
    r->f = f;
    gtk_alert_dialog_set_detail(d, text); gtk_alert_dialog_set_buttons(d, button); gtk_alert_dialog_set_cancel_button(d, 0); gtk_alert_dialog_set_default_button(d, 0);
    gtk_alert_dialog_choose(d, w, NULL, answered, r);
    g_object_unref(d);
}
void say(GtkWindow *w, const char *title, const char *text) { message(w, title, text, (const char *const[]){ "OK", NULL }, NULL, NULL); }
void ask(GtkWindow *w, const char *title, const char *text, const char *yes, void (*f)(void *), void *data) { message(w, title, text, (const char *const[]){ "Cancel", yes, NULL }, f, data); }

/* ---- settings: ~/.config/logami/gui.conf, or the file in LOGAMI_GUI_CONF for tests ---- */
static char *settings_path(int make) {
    const char *own = g_getenv("LOGAMI_GUI_CONF");
    if (own && *own) return g_strdup(own);
    char *d = g_build_filename(g_get_user_config_dir(), "logami", NULL), *f = g_build_filename(d, "gui.conf", NULL);
    if (make && g_mkdir_with_parents(d, 0700)) g_warning("cannot make the folder %s: %s", d, g_strerror(errno));
    g_free(d);
    return f;
}
void settings_load(void) { char *p = settings_path(0); job_defaults(&settings); job_load(&settings, p); g_free(p); }
void settings_save(void) { char *p = settings_path(1); if (!job_save(&settings, p)) g_warning("cannot write the settings to %s: %s", p, g_strerror(errno)); g_free(p); }

/* ---- paths ---- */
Paths *paths_new(void) { return g_ptr_array_new_with_free_func(g_free); }
void paths_add(Paths *l, const char *s) { g_ptr_array_add(l, g_strdup(s)); }
const char *base_name(const char *path) { const char *s = strrchr(path, '/'); return s && s[1] ? s + 1 : path; }
char *shown(const char *path) { return g_filename_display_name(path); }
int is_folder(const char *path) { struct stat s; return !stat(path, &s) && S_ISDIR(s.st_mode); }
int is_file(const char *path) { struct stat s; return !stat(path, &s) && S_ISREG(s.st_mode); }
int file_exists(const char *path) { struct stat s; return !lstat(path, &s); }
uint64_t file_size(const char *path) { struct stat s; return !stat(path, &s) && S_ISREG(s.st_mode) ? (uint64_t)s.st_size : 0; }
int same_file(const char *a, const char *b) { struct stat x, y; return !stat(a, &x) && !stat(b, &y) && x.st_dev == y.st_dev && x.st_ino == y.st_ino; }
int is_lgm(const char *path) { return job_is_lgm(base_name(path)); }
int put_file(const char *tmp, const char *dst, int replace) {
    if (replace) return rename(tmp, dst) ? errno : 0;
    /* rename() writes over a file that a different program made a moment ago. link() does not. */
    if (!link(tmp, dst)) return unlink(tmp) ? errno : 0;
    if (errno == EEXIST || file_exists(dst)) return EEXIST;
    return rename(tmp, dst) ? errno : 0;                     /* a file system without links */
}

/* ---- system dialogs ---- */
static void picked(GObject *o, GAsyncResult *a, gpointer p) {
    GtkFileDialog *d = GTK_FILE_DIALOG(o); Reply *r = p; const int how = GPOINTER_TO_INT(g_object_get_data(o, "how")); Paths *l = paths_new(); GListModel *m = NULL; GFile *one = NULL; int other = 0;
    if (how == PICK_FILES) m = gtk_file_dialog_open_multiple_finish(d, a, NULL);
    else one = how == PICK_FOLDER ? gtk_file_dialog_select_folder_finish(d, a, NULL) : gtk_file_dialog_save_finish(d, a, NULL);
    for (guint i = 0; m && i < g_list_model_get_n_items(m); i++) { GFile *f = g_list_model_get_item(m, i); char *s = g_file_get_path(f); if (s) g_ptr_array_add(l, s); else other = 1; g_object_unref(f); }
    if (one) { char *s = g_file_get_path(one); if (s) g_ptr_array_add(l, s); else other = 1; }
    g_clear_object(&m); g_clear_object(&one);
    if (reply_end(r)) {
        if (other) say(r->w, "This location is not possible", "Select a file or a folder that is in the file system of this computer.");
        else if (l->len) r->g(r->data, l);
    }
    g_ptr_array_unref(l); g_free(r);
}
void pick(GtkWindow *w, int how, const char *title, const char *start, int lgm, void (*f)(void *, Paths *), void *data) {
    GtkFileDialog *d = gtk_file_dialog_new(); Reply *r = reply_new(w, data);
    r->g = f;
    g_object_set_data(G_OBJECT(d), "how", GINT_TO_POINTER(how));
    gtk_file_dialog_set_title(d, title);
    if (lgm) {
        GListStore *l = g_list_store_new(GTK_TYPE_FILE_FILTER); GtkFileFilter *a = gtk_file_filter_new(), *b = gtk_file_filter_new();
        gtk_file_filter_set_name(a, "Compressed logs (*.lgm)"); gtk_file_filter_add_suffix(a, "lgm"); gtk_file_filter_set_name(b, "All files"); gtk_file_filter_add_pattern(b, "*");
        g_list_store_append(l, a); g_list_store_append(l, b); gtk_file_dialog_set_filters(d, G_LIST_MODEL(l));
        g_object_unref(a); g_object_unref(b); g_object_unref(l);
    }
    if (start && *start) {
        char *dir = is_folder(start) ? g_strdup(start) : g_path_get_dirname(start); GFile *g = g_file_new_for_path(dir);
        gtk_file_dialog_set_initial_folder(d, g);
        if (how == PICK_SAVE && !is_folder(start)) { char *n = shown(base_name(start)); gtk_file_dialog_set_initial_name(d, n); g_free(n); }
        g_object_unref(g); g_free(dir);
    }
    if (how == PICK_FILES) gtk_file_dialog_open_multiple(d, w, NULL, picked, r);
    else if (how == PICK_FOLDER) gtk_file_dialog_select_folder(d, w, NULL, picked, r);
    else gtk_file_dialog_save(d, w, NULL, picked, r);
    g_object_unref(d);
}
typedef struct { void (*f)(void *, Paths *); void *data; } Accept;
static gboolean dropped(GtkDropTarget *t, const GValue *v, double x, double y, gpointer p) {
    const Accept *a = p; Paths *l = paths_new(); (void)t; (void)x; (void)y;
    for (GSList *i = g_value_get_boxed(v); i; i = i->next) { char *s = g_file_get_path(i->data); if (s) g_ptr_array_add(l, s); }
    const int some = l->len != 0;
    if (some) a->f(a->data, l);
    g_ptr_array_unref(l);
    return some;
}
void accept_files(GtkWidget *w, void (*f)(void *, Paths *), void *data) {
    GtkDropTarget *t = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY); Accept *a = g_new(Accept, 1);
    *a = (Accept){ f, data };
    g_signal_connect_data(t, "drop", G_CALLBACK(dropped), a, (GClosureNotify)(void (*)(void))g_free, 0);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(t));
}

/* ---- tables ---- */
G_DEFINE_TYPE(Row, row, G_TYPE_OBJECT)
static guint changed;
static void row_finalize(GObject *o) {
    Row *r = LGM_ROW(o);
    for (int i = 0; i < CELLS; i++) g_free(r->cell[i]);
    g_clear_object(&r->icon); g_free(r->name); g_free(r->key);
    G_OBJECT_CLASS(row_parent_class)->finalize(o);
}
static void row_class_init(RowClass *c) { G_OBJECT_CLASS(c)->finalize = row_finalize; changed = g_signal_new("changed", row_get_type(), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0); }
static void row_init(Row *r) { (void)r; }
Row *row_new(const char *name) { Row *r = g_object_new(row_get_type(), NULL); r->name = g_strdup(name); return r; }
void row_set(Row *r, int c, const char *s) { g_free(r->cell[c]); r->cell[c] = g_strdup(s); g_signal_emit(r, changed, 0); }

static void cell_show(Row *r, GtkListItem *i) {
    GtkWidget *b = gtk_list_item_get_child(i), *l = gtk_widget_get_last_child(b), *p = gtk_widget_get_first_child(b); const int c = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "column"));
    gtk_label_set_text(GTK_LABEL(l), r->cell[c] ? r->cell[c] : "");
    if (p != l) gtk_image_set_from_gicon(GTK_IMAGE(p), r->icon);
}
static void cell_setup(GtkSignalListItemFactory *f, GtkListItem *i, gpointer p) {
    const int c = GPOINTER_TO_INT(p), right = c & 256, icon = c & 512; GtkWidget *b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *l = gtk_label_new(NULL); (void)f;
    gtk_label_set_xalign(GTK_LABEL(l), right ? 1 : 0); gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_MIDDLE); gtk_widget_set_hexpand(l, TRUE);
    if (icon) gtk_box_append(GTK_BOX(b), gtk_image_new());
    gtk_box_append(GTK_BOX(b), l);
    g_object_set_data(G_OBJECT(b), "column", GINT_TO_POINTER(c & 255)); g_object_set_data(G_OBJECT(b), "item", i);
    gtk_list_item_set_child(i, b);
}
static void cell_bind(GtkSignalListItemFactory *f, GtkListItem *i, gpointer p) { Row *r = gtk_list_item_get_item(i); (void)f; (void)p; g_signal_connect(r, "changed", G_CALLBACK(cell_show), i); cell_show(r, i); }
static void cell_unbind(GtkSignalListItemFactory *f, GtkListItem *i, gpointer p) { (void)f; (void)p; g_signal_handlers_disconnect_by_data(gtk_list_item_get_item(i), i); }
GtkWidget *table(GtkSelectionModel *m, const Column *c, int n, int icons) {
    GtkWidget *v = gtk_column_view_new(m);
    for (int i = 0; i < n; i++) {
        GtkListItemFactory *f = gtk_signal_list_item_factory_new(); gpointer p = GINT_TO_POINTER(i | (c[i].right ? 256 : 0) | (icons && !i ? 512 : 0));
        g_signal_connect(f, "setup", G_CALLBACK(cell_setup), p); g_signal_connect(f, "bind", G_CALLBACK(cell_bind), NULL); g_signal_connect(f, "unbind", G_CALLBACK(cell_unbind), NULL);
        GtkColumnViewColumn *k = gtk_column_view_column_new(c[i].title, f);
        gtk_column_view_column_set_resizable(k, TRUE);
        if (i) gtk_column_view_column_set_fixed_width(k, c[i].width); else gtk_column_view_column_set_expand(k, TRUE);
        gtk_column_view_append_column(GTK_COLUMN_VIEW(v), k); g_object_unref(k);
    }
    gtk_widget_add_css_class(v, "data-table");
    return v;
}

/* ---- parts of the windows ---- */
static gboolean escape(GtkWidget *w, GVariant *a, gpointer p) { (void)a; (void)p; gtk_window_close(GTK_WINDOW(w)); return TRUE; }
GtkWidget *window_new(GtkWindow *owner, const char *title, int w, int h) {
    GtkWidget *n = gtk_window_new(); GtkEventController *k = gtk_shortcut_controller_new();
    gtk_window_set_application(GTK_WINDOW(n), app); gtk_window_set_title(GTK_WINDOW(n), title); gtk_window_set_default_size(GTK_WINDOW(n), w, h);
    if (owner) { gtk_window_set_transient_for(GTK_WINDOW(n), owner); gtk_window_set_modal(GTK_WINDOW(n), TRUE); }
    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(k), gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, 0), gtk_callback_action_new(escape, NULL, NULL)));
    gtk_widget_add_controller(n, k);
    return n;
}
GtkWidget *text_label(const char *s) { GtkWidget *l = gtk_label_new_with_mnemonic(s); gtk_label_set_xalign(GTK_LABEL(l), 0); return l; }
GtkWidget *button_new(const char *s, GCallback f, void *data) { GtkWidget *b = gtk_button_new_with_mnemonic(s); g_signal_connect_swapped(b, "clicked", f, data); return b; }
GtkWidget *field(GtkGrid *g, int row, const char *s, GtkWidget *w) {
    GtkWidget *l = text_label(s);
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), w); gtk_accessible_update_relation(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_RELATION_LABELLED_BY, l, NULL, -1);
    gtk_grid_attach(g, l, 0, row, 1, 1); gtk_grid_attach(g, w, 1, row, 1, 1);
    return w;
}
GtkWidget *level_new(int level) {
    GtkWidget *w = gtk_drop_down_new_from_strings((const char *const[]){ "1 - fastest", "2", "3 - default", "4", "5", "6", "7", "8", "9 - smallest file", NULL });
    gtk_drop_down_set_selected(GTK_DROP_DOWN(w), (guint)level - 1);
    return w;
}
int level_get(GtkWidget *w) { return (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(w)) + 1; }
GtkWidget *threads_new(int threads) {
    GtkStringList *l = gtk_string_list_new((const char *const[]){ "Automatic", "All CPUs", NULL }); const int cpus = (int)MIN(g_get_num_processors(), 256);
    for (int i = 1; i <= MAX(threads, cpus); i++) { char b[16]; g_snprintf(b, sizeof b, "%d", i); gtk_string_list_append(l, b); }
    GtkWidget *w = gtk_drop_down_new(G_LIST_MODEL(l), NULL);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(w), (guint)(threads + 1));
    return w;
}
int threads_get(GtkWidget *w) { return (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(w)) - 1; }
/* A number that the user writes, and a menu with the usual values. */
static void memory_set(GSimpleAction *a, GVariant *v, gpointer p) { (void)a; gtk_editable_set_text(GTK_EDITABLE(p), g_variant_get_string(v, NULL)); }
GtkWidget *memory_new(int mb) {
    static const char *const s[] = { "Automatic", "No limit", "1024", "2048", "4096", "8192", "16384" };
    static const GActionEntry e[] = { { .name = "set", .activate = memory_set, .parameter_type = "s" } };
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *t = gtk_entry_new(), *d = gtk_menu_button_new(); GMenu *m = g_menu_new(); GSimpleActionGroup *g = g_simple_action_group_new(); char n[16];
    g_snprintf(n, sizeof n, "%d", mb);
    gtk_editable_set_text(GTK_EDITABLE(t), mb < 0 ? s[0] : mb ? n : s[1]); gtk_widget_set_hexpand(t, TRUE);
    for (guint i = 0; i < G_N_ELEMENTS(s); i++) { char *x = g_strdup_printf("memory.set::%s", s[i]); if (strchr(s[i], ' ')) { g_free(x); x = g_strdup_printf("memory.set('%s')", s[i]); } g_menu_append(m, s[i], x); g_free(x); }
    g_action_map_add_action_entries(G_ACTION_MAP(g), e, 1, t); gtk_widget_insert_action_group(b, "memory", G_ACTION_GROUP(g)); g_object_unref(g);
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(d), G_MENU_MODEL(m)); g_object_unref(m);
    gtk_accessible_update_property(GTK_ACCESSIBLE(d), GTK_ACCESSIBLE_PROPERTY_LABEL, "Usual values", -1);
    gtk_box_append(GTK_BOX(b), t); gtk_box_append(GTK_BOX(b), d); gtk_widget_add_css_class(b, "linked");
    return b;
}
int memory_get(GtkWidget *w, int *mb) {
    char *t = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(gtk_widget_get_first_child(w))))), *e; const long v = strtol(t, &e, 10); int good = 1;
    if (!*t || !g_ascii_strcasecmp(t, "Automatic")) *mb = -1;
    else if (!g_ascii_strcasecmp(t, "No limit")) *mb = 0;
    else if (e == t || *e || v < 0 || v > 1 << 24) { good = 0; say(GTK_WINDOW(gtk_widget_get_root(w)), "The memory limit is not correct", "Write a number of megabytes from 0 to 16777216, or select \"Automatic\" or \"No limit\"."); }
    else *mb = (int)v;
    g_free(t);
    return good;
}
