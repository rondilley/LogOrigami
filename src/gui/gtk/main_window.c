/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The main window: the files of one folder, as in 7-Zip. A thread reads the totals at the end of each .lgm file. */
#include "gtk.h"
#include <errno.h>
#include <string.h>
#include <sys/stat.h>

enum { C_NAME, C_SIZE, C_FULL, C_RATIO, C_LINES, C_TIME, C_INDEX };
static const Column column[] = { { "Name", 0, 0 }, { "Size", 90, 1 }, { "Full text", 90, 1 }, { "Ratio", 70, 1 }, { "Lines", 110, 1 }, { "Modified", 160, 0 }, { "Index", 70, 0 } };

static GtkWidget *win, *list, *address, *state_bar, *menu; static GtkWidget *button[10];
static GListStore *store; static GtkSelectionModel *selection;
static char *dir; static int hidden;                         /* hidden: show files with a "." at the start */
static struct timespec seen;                                 /* the time of the folder when the list was made */
static int scan_id;

/* ---- the list ---- */
static GListModel *shown_rows(void) { return G_LIST_MODEL(selection); }
static Row *row_at(guint i) { Row *r = g_list_model_get_item(shown_rows(), i); if (r) g_object_unref(r); return r; }      /* the store keeps it */
static char *full(const Row *r) { return g_build_filename(dir, r->name, NULL); }
static Paths *selected(void) {
    Paths *l = paths_new(); GtkBitset *b = gtk_selection_model_get_selection(selection); GtkBitsetIter t; guint i;
    for (gboolean more = gtk_bitset_iter_init_first(&t, b, &i); more; more = gtk_bitset_iter_next(&t, &i)) g_ptr_array_add(l, full(row_at(i)));
    gtk_bitset_unref(b);
    return l;
}
typedef struct { int n, files, lgm; uint64_t size; } Sum;
static void add(Sum *s, const Row *r) { s->n++; if (!r->dir) { s->files++; s->size += r->size; s->lgm += is_lgm(r->name); } }
static Sum sum(int *some) {
    Sum s = { 0 }; GtkBitset *b = gtk_selection_model_get_selection(selection); GtkBitsetIter t; guint i;
    *some = !gtk_bitset_is_empty(b);
    if (*some) for (gboolean more = gtk_bitset_iter_init_first(&t, b, &i); more; more = gtk_bitset_iter_next(&t, &i)) add(&s, row_at(i));
    else for (i = 0; i < g_list_model_get_n_items(shown_rows()); i++) add(&s, row_at(i));
    gtk_bitset_unref(b);
    return s;
}
static void show_state(void) {
    int some; const Sum s = sum(&some); char a[32], t[96]; const int folders = s.n - s.files, other = some && (s.files > s.lgm || folders), lgm = some && (s.lgm || folders);
    job_bytes(a, s.size);
    g_snprintf(t, sizeof t, some ? "%d selected, %s" : "%d items, %s", s.n, a);
    gtk_label_set_text(GTK_LABEL(state_bar), t);
    const int on[G_N_ELEMENTS(button)] = { strcmp(dir, "/") != 0, other, lgm, lgm, 1, lgm, some && s.lgm, some && s.n == 1, some, 1 };
    for (guint i = 0; i < G_N_ELEMENTS(button); i++) gtk_widget_set_sensitive(button[i], on[i]);
}
#define CMP(p, q) ((p) > (q) ? 1 : (p) < (q) ? -1 : 0)
static double ratio(const Row *r) { return r->size ? (double)r->t.bytes / (double)r->size : 0; }
static int by_folder(gconstpointer x, gconstpointer y, gpointer p) { const Row *a = x, *b = y; (void)p; return b->dir - a->dir; }
static int order(gconstpointer x, gconstpointer y, gpointer p) {
    const Row *a = x, *b = y; int c = 0;
    switch (GPOINTER_TO_INT(p)) {
    case C_SIZE: c = CMP(a->size, b->size); break;
    case C_FULL: c = CMP(a->t.bytes, b->t.bytes); break;
    case C_RATIO: { const double u = ratio(a), v = ratio(b); c = CMP(u, v); break; }
    case C_LINES: c = CMP(a->t.lines, b->t.lines); break;
    case C_TIME: c = CMP(a->time, b->time); break;
    case C_INDEX: c = CMP(a->index, b->index); break;
    }
    return c ? c : strcmp(a->key, b->key);
}

/* ---- the thread for the totals ---- */
typedef struct { int id; char *dir; GPtrArray *rows; } Scan;
typedef struct { int id, good; Row *r; JobTotals t; } Found;
static gboolean found(gpointer p) {
    Found *f = p; Row *r = f->r; char b[32];
    if (f->id == g_atomic_int_get(&scan_id)) {
        r->t = f->t; r->state = f->good ? 1 : 2;
        if (f->good) { job_number(b, r->t.lines); row_set(r, C_LINES, b); g_snprintf(b, sizeof b, "%.1f", ratio(r)); row_set(r, C_RATIO, b); job_bytes(b, r->t.bytes); row_set(r, C_FULL, b); }
        else row_set(r, C_FULL, "damaged");
    }
    g_object_unref(r); g_free(f);
    return G_SOURCE_REMOVE;
}
static gpointer scan_thread(gpointer v) {
    Scan *s = v;
    for (guint i = 0; i < s->rows->len && g_atomic_int_get(&scan_id) == s->id; i++) {
        Row *r = s->rows->pdata[i]; char *p = g_build_filename(s->dir, r->name, NULL); Found *f = g_new0(Found, 1);
        f->id = s->id; f->r = g_object_ref(r); f->good = job_totals(p, &f->t);
        g_idle_add(found, f); g_free(p);
    }
    g_ptr_array_unref(s->rows); g_free(s->dir); g_free(s);
    return NULL;
}

/* ---- the folder ---- */
static struct timespec folder_time(const char *p) { struct stat s; return stat(p, &s) ? (struct timespec){ 0 } : s.st_mtim; }
static Row *row_of(GFileInfo *i, GHashTable *names) {
    const char *name = g_file_info_get_name(i), *type = g_file_info_get_attribute_string(i, G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE); Row *r = row_new(name); char b[32], *s = shown(name);
    r->dir = g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY; r->key = g_utf8_collate_key_for_filename(s, -1);
    r->size = r->dir ? 0 : (uint64_t)g_file_info_get_size(i); r->time = (int64_t)g_file_info_get_attribute_uint64(i, G_FILE_ATTRIBUTE_TIME_MODIFIED);
    r->icon = r->dir ? g_themed_icon_new("folder") : g_content_type_get_icon(type ? type : "application/octet-stream");
    row_set(r, C_NAME, s); g_free(s);
    if (!r->dir) { job_bytes(b, r->size); row_set(r, C_SIZE, b); }
    GDateTime *t = g_date_time_new_from_unix_local(r->time);
    if (t) { s = g_date_time_format(t, "%x %H:%M"); row_set(r, C_TIME, s); g_free(s); g_date_time_unref(t); }
    if (is_lgm(name)) { s = g_strconcat(name, ".lgi", NULL); if ((r->index = g_hash_table_contains(names, s))) row_set(r, C_INDEX, "yes"); g_free(s); }
    return r;
}
/* Shows a folder, and selects the items with the names in keep. Returns 0 if the folder does not open. */
static int go(const char *to, GHashTable *keep) {
    char *d = g_canonicalize_filename(to, dir); GFile *g = g_file_new_for_path(d); GError *e = NULL; GFileInfo *i;
    const struct timespec time = folder_time(d);
    GFileEnumerator *n = g_file_enumerate_children(g, "standard::name,standard::type,standard::size,standard::fast-content-type,time::modified", G_FILE_QUERY_INFO_NONE, NULL, &e);
    g_object_unref(g);
    if (!n) { char *s = shown(d), *t = g_strdup_printf("%s\n%s", s, e->message); say(GTK_WINDOW(win), "Cannot open the folder", t); g_free(s); g_free(t); g_error_free(e); g_free(d); return 0; }
    GPtrArray *info = g_ptr_array_new_with_free_func(g_object_unref), *rows = g_ptr_array_new_with_free_func(g_object_unref); GHashTable *names = g_hash_table_new(g_str_hash, g_str_equal);
    while ((i = g_file_enumerator_next_file(n, NULL, &e))) { const char *s = g_file_info_get_name(i); g_ptr_array_add(info, i); g_hash_table_add(names, (gpointer)(uintptr_t)s); }
    g_object_unref(n);
    for (guint k = 0; k < info->len; k++) if (hidden || *g_file_info_get_name(info->pdata[k]) != '.') g_ptr_array_add(rows, row_of(info->pdata[k], names));
    g_hash_table_destroy(names); g_ptr_array_unref(info);
    if (e) { say(GTK_WINDOW(win), "The list of the folder is not complete", e->message); g_error_free(e); }
    g_free(dir); dir = d; seen = time;
    Scan *s = g_new0(Scan, 1); s->id = g_atomic_int_add(&scan_id, 1) + 1; s->dir = g_strdup(dir); s->rows = g_ptr_array_new_with_free_func(g_object_unref);
    for (guint k = 0; k < rows->len; k++) { Row *r = rows->pdata[k]; char *p = full(r); if (!r->dir && is_lgm(r->name) && is_file(p)) g_ptr_array_add(s->rows, g_object_ref(r)); g_free(p); }
    g_list_store_splice(store, 0, g_list_model_get_n_items(G_LIST_MODEL(store)), rows->pdata, rows->len);
    g_ptr_array_unref(rows);
    char *u = shown(dir), *b = shown(base_name(dir)), *t = g_strdup_printf("%s - logami", b);
    gtk_editable_set_text(GTK_EDITABLE(address), u); gtk_window_set_title(GTK_WINDOW(win), t);
    g_free(u); g_free(b); g_free(t);
    guint first = GTK_INVALID_LIST_POSITION;
    for (guint k = 0; keep && k < g_list_model_get_n_items(shown_rows()); k++) if (g_hash_table_contains(keep, row_at(k)->name)) { gtk_selection_model_select_item(selection, k, FALSE); if (first == GTK_INVALID_LIST_POSITION) first = k; }
    if (first != GTK_INVALID_LIST_POSITION) gtk_column_view_scroll_to(GTK_COLUMN_VIEW(list), first, NULL, GTK_LIST_SCROLL_FOCUS, NULL);
    show_state();
    g_thread_unref(g_thread_new("totals", scan_thread, s));
    return 1;
}
static int go_select(const char *to, const char *name) {
    GHashTable *k = g_hash_table_new(g_str_hash, g_str_equal);
    g_hash_table_add(k, (gpointer)(uintptr_t)name);
    const int r = go(to, k);
    g_hash_table_destroy(k);
    return r;
}
void main_refresh(void) {
    if (!win || !is_folder(dir)) return;
    GHashTable *k = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL); Paths *l = selected(); char *d = g_strdup(dir);
    for (guint i = 0; i < l->len; i++) g_hash_table_add(k, g_strdup(base_name(path_at(l, i))));
    go(d, k);
    g_ptr_array_unref(l); g_hash_table_destroy(k); g_free(d);
}
static void up(void) {
    if (!strcmp(dir, "/")) return;
    char *d = g_path_get_dirname(dir), *was = g_strdup(base_name(dir));
    go_select(d, was);
    g_free(d); g_free(was);
}

/* ---- commands ---- */
static void launched(GObject *o, GAsyncResult *a, gpointer p) {
    GError *e = NULL; (void)p;
    if (!gtk_file_launcher_launch_finish(GTK_FILE_LAUNCHER(o), a, &e)) { if (win && !g_error_matches(e, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)) say(GTK_WINDOW(win), "Cannot open the file", e->message); g_error_free(e); }
}
static void open_row(const Row *r) {
    char *p = full(r);
    if (r->dir) go(p, NULL);
    else if (is_lgm(p)) { Paths *l = paths_new(); paths_add(l, p); search_window(l, 1); g_ptr_array_unref(l); }
    else { GFile *f = g_file_new_for_path(p); GtkFileLauncher *l = gtk_file_launcher_new(f); gtk_file_launcher_launch(l, GTK_WINDOW(win), NULL, launched, NULL); g_object_unref(l); g_object_unref(f); }
    g_free(p);
}
static void activated(GtkColumnView *v, guint i, gpointer p) { (void)v; (void)p; open_row(row_at(i)); }
static Row *first_selected(void) { GtkBitset *b = gtk_selection_model_get_selection(selection); Row *r = gtk_bitset_is_empty(b) ? NULL : row_at(gtk_bitset_get_minimum(b)); gtk_bitset_unref(b); return r; }
static void info(void) {
    const Row *k = first_selected(); char a[32], b[32], c[32], d[32], *t;
    if (!k) return;
    char *p = full(k), *s = shown(p); const char *time = k->cell[C_TIME] ? k->cell[C_TIME] : "";
    job_number(a, k->size); job_number(b, k->t.bytes); job_number(c, k->t.lines); job_number(d, k->t.blocks);
    if (k->dir) t = g_strdup_printf("%s\n\nFolder\nModified: %s", s, time);
    else if (!is_lgm(p)) t = g_strdup_printf("%s\n\nSize: %s bytes\nModified: %s", s, a, time);
    else if (k->state == 1) t = g_strdup_printf("%s\n\nCompressed: %s bytes\nFull text: %s bytes\nRatio: %.2f times smaller\nLines: %s\nBlocks: %s\nIndex: %s\n\nThese numbers are from the end of the file. \"Test\" examines all data.", s, a, b, ratio(k), c, d, k->index ? "yes" : "no");
    else t = g_strdup_printf("%s\n\nCompressed: %s bytes\n\n%s", s, a, k->state ? "The end of the file is not correct. The file is damaged, is not complete, or is not a .lgm file. \"Recover\" can possibly write its good blocks." : "The totals are not known.");
    say(GTK_WINDOW(win), k->cell[C_NAME], t);
    g_free(p); g_free(s); g_free(t);
}
static Paths *to_trash;
static void trash(gpointer p) {
    GString *bad = g_string_new(NULL); (void)p;
    for (guint i = 0; i < to_trash->len; i++) { GFile *f = g_file_new_for_path(path_at(to_trash, i)); GError *e = NULL; if (!g_file_trash(f, NULL, &e)) { if (bad->len < 1000) g_string_append_printf(bad, "%s\n", e->message); g_error_free(e); } g_object_unref(f); }
    if (bad->len) say(GTK_WINDOW(win), "Some items did not go to the trash", bad->str);
    g_string_free(bad, TRUE); main_refresh();
}
enum { DO_OPEN, DO_BROWSE, DO_COMPRESS, DO_EXTRACT, DO_EXTRACT_HERE, DO_TEST, DO_DELETE, DO_COPY_PATH, DO_INFO, DO_EXIT, DO_UP, DO_REFRESH, DO_ALL, DO_SEARCH, DO_INDEX, DO_RECOVER, DO_OPTIONS, DO_ABOUT, DO_ADDRESS };
static void work(int c, const Paths *l) {
    GtkWindow *w = GTK_WINDOW(win);
    switch (c) {
    case DO_COMPRESS: compress_dialog(w, l); break;
    case DO_EXTRACT: case DO_RECOVER: extract_dialog(w, l, c == DO_RECOVER); break;
    case DO_EXTRACT_HERE: work_now(w, l, OP_DECOMPRESS); break;
    case DO_TEST: work_now(w, l, OP_TEST); break;
    case DO_INDEX: work_now(w, l, OP_INDEX); break;
    }
}
static void picked_files(void *c, Paths *l) { if (win) work(GPOINTER_TO_INT(c), l); }
static void picked_folder(void *x, Paths *l) { (void)x; if (win) go(path_at(l, 0), NULL); }
static void command(int c) {
    Paths *l = selected(); GtkWindow *w = GTK_WINDOW(win);
    switch (c) {
    case DO_COMPRESS: case DO_EXTRACT: case DO_EXTRACT_HERE: case DO_TEST: case DO_INDEX: case DO_RECOVER:
        if (l->len) work(c, l); else pick(w, PICK_FILES, "Select the files", dir, c != DO_COMPRESS, picked_files, GINT_TO_POINTER(c));
        break;
    case DO_OPEN: { const Row *r = first_selected(); if (r) open_row(r); break; }
    case DO_BROWSE: pick(w, PICK_FOLDER, "Open a folder", dir, 0, picked_folder, NULL); break;
    case DO_DELETE: if (l->len) {
        char *t = l->len == 1 ? shown(path_at(l, 0)) : g_strdup_printf("%u items in %s", l->len, gtk_editable_get_text(GTK_EDITABLE(address)));
        if (to_trash) g_ptr_array_unref(to_trash);
        to_trash = g_ptr_array_ref(l);
        ask(w, "Move to the trash?", t, "Move", trash, NULL); g_free(t);
        break;
    } break;
    case DO_COPY_PATH: if (l->len) { GString *s = g_string_new(NULL); for (guint i = 0; i < l->len; i++) { char *p = shown(path_at(l, i)); g_string_append_printf(s, "%s%s", i ? "\n" : "", p); g_free(p); } gdk_clipboard_set_text(gtk_widget_get_clipboard(win), s->str); g_string_free(s, TRUE); } break;
    case DO_INFO: info(); break;
    case DO_UP: up(); break;
    case DO_REFRESH: main_refresh(); break;
    case DO_ALL: gtk_selection_model_select_all(selection); break;
    case DO_SEARCH: search_window(l, 0); break;
    case DO_OPTIONS: options_dialog(w); break;
    case DO_ABOUT: about(w); break;
    case DO_ADDRESS: gtk_widget_grab_focus(address); break;
    case DO_EXIT: gtk_window_close(w); break;
    }
    g_ptr_array_unref(l);
}
/* The name of a command, its text in a menu, and its key. local: the key is only for the list, because the address also uses it. */
static const struct { const char *name, *text, *key; int local; } act[] = {
    [DO_OPEN] = { "open", "_Open", "Return", 1 }, [DO_BROWSE] = { "browse", "Open _folder...", "<Control>o", 0 }, [DO_COMPRESS] = { "compress", "_Compress...", "<Control>n", 0 }, [DO_EXTRACT] = { "extract", "_Extract...", "<Control>e", 0 },
    [DO_EXTRACT_HERE] = { "extract-here", "Extract _here", NULL, 0 }, [DO_TEST] = { "test", "_Test", "<Control>t", 0 }, [DO_DELETE] = { "delete", "_Delete", "Delete", 1 }, [DO_COPY_PATH] = { "copy-path", "Copy _path", "<Control><Shift>c", 0 },
    [DO_INFO] = { "info", "_Properties", "<Alt>Return", 0 }, [DO_EXIT] = { "exit", "E_xit", "<Control>q", 0 }, [DO_UP] = { "up", "_Up", "BackSpace", 1 }, [DO_REFRESH] = { "refresh", "_Refresh", "F5", 0 }, [DO_ALL] = { "all", "Select _all", "<Control>a", 1 },
    [DO_SEARCH] = { "search", "_Search...", "<Control>f", 0 }, [DO_INDEX] = { "index", "Make _index", "<Control>i", 0 }, [DO_RECOVER] = { "recover", "_Recover a damaged file...", NULL, 0 }, [DO_OPTIONS] = { "options", "_Options...", NULL, 0 }, [DO_ABOUT] = { "about", "_About logami", NULL, 0 }, [DO_ADDRESS] = { "address", NULL, "<Control>l", 0 } };
static void on_action(GSimpleAction *a, GVariant *v, gpointer p) { (void)a; (void)v; command(GPOINTER_TO_INT(p)); }
static void on_hidden(GSimpleAction *a, GVariant *v, gpointer p) { (void)p; hidden = g_variant_get_boolean(v); g_simple_action_set_state(a, v); main_refresh(); }
/* items: commands. -1: a line between two groups. -2: the end */
static GMenu *menu_of(const int *items) {
    GMenu *m = g_menu_new(), *s = g_menu_new();
    for (;; items++) {
        if (*items >= 0) { char *n = g_strconcat("win.", act[*items].name, NULL); GMenuItem *i = g_menu_item_new(act[*items].text, n); if (act[*items].key) g_menu_item_set_attribute(i, "accel", "s", act[*items].key); g_menu_append_item(s, i); g_object_unref(i); g_free(n); continue; }
        if (g_menu_model_get_n_items(G_MENU_MODEL(s))) g_menu_append_section(m, NULL, G_MENU_MODEL(s));
        g_object_unref(s);
        if (*items == -2) return m;
        s = g_menu_new();
    }
}
static GtkWidget *menu_bar(void) {
    GMenu *m = g_menu_new(), *s, *h = g_menu_new(); GMenuItem *i = g_menu_item_new("Show _hidden files", "win.hidden");
    g_menu_append_submenu(m, "_File", G_MENU_MODEL(s = menu_of((const int[]){ DO_OPEN, DO_BROWSE, -1, DO_COMPRESS, DO_EXTRACT, DO_EXTRACT_HERE, DO_TEST, -1, DO_DELETE, DO_COPY_PATH, DO_INFO, -1, DO_EXIT, -2 }))); g_object_unref(s);
    s = menu_of((const int[]){ DO_UP, DO_REFRESH, DO_ALL, -2 }); g_menu_item_set_attribute(i, "accel", "s", "<Control>h"); g_menu_append_item(h, i); g_menu_append_section(s, NULL, G_MENU_MODEL(h)); g_object_unref(i); g_object_unref(h);
    g_menu_append_submenu(m, "_View", G_MENU_MODEL(s)); g_object_unref(s);
    g_menu_append_submenu(m, "_Tools", G_MENU_MODEL(s = menu_of((const int[]){ DO_SEARCH, DO_INDEX, DO_RECOVER, -1, DO_OPTIONS, -2 }))); g_object_unref(s);
    g_menu_append_submenu(m, "_Help", G_MENU_MODEL(s = menu_of((const int[]){ DO_ABOUT, -2 }))); g_object_unref(s);
    GtkWidget *b = gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(m)); g_object_unref(m);
    return b;
}
static void context_menu(double x, double y) {
    int some; const Sum s = sum(&some); const int folders = some ? s.n - s.files : 0, lgm = some ? s.lgm : 0, other = some ? s.files - s.lgm : 0; int a[16], n = 0; graphene_point_t at;
    if (some) { a[n++] = DO_OPEN; a[n++] = -1; } else { a[n++] = DO_REFRESH; a[n++] = DO_UP; }
    if (other + folders) a[n++] = DO_COMPRESS;
    if (lgm + folders) { a[n++] = DO_EXTRACT; a[n++] = DO_EXTRACT_HERE; a[n++] = DO_TEST; a[n++] = DO_SEARCH; a[n++] = DO_INDEX; a[n++] = DO_RECOVER; }
    if (some) { a[n++] = -1; a[n++] = DO_COPY_PATH; a[n++] = DO_DELETE; a[n++] = DO_INFO; }
    a[n] = -2;
    GMenu *m = menu_of(a);
    gtk_popover_menu_set_menu_model(GTK_POPOVER_MENU(menu), G_MENU_MODEL(m)); g_object_unref(m);
    if (gtk_widget_compute_point(list, gtk_widget_get_parent(menu), &GRAPHENE_POINT_INIT((float)x, (float)y), &at)) { x = at.x; y = at.y; }
    gtk_popover_set_pointing_to(GTK_POPOVER(menu), &(GdkRectangle){ (int)x, (int)y, 1, 1 }); gtk_popover_popup(GTK_POPOVER(menu));
}
/* The row at a point of the list, or GTK_INVALID_LIST_POSITION. The cells know their row. */
static guint row_under(double x, double y) {
    for (GtkWidget *w = gtk_widget_pick(list, x, y, GTK_PICK_DEFAULT); w && w != list; w = gtk_widget_get_parent(w)) {
        if (!strcmp(gtk_widget_get_css_name(w), "listview")) break;                          /* below the last row */
        for (GtkWidget *c = w; c; c = gtk_widget_get_first_child(c)) { GtkListItem *i = g_object_get_data(G_OBJECT(c), "item"); if (i) return gtk_list_item_get_position(i); }
        if (!strcmp(gtk_widget_get_css_name(w), "row")) break;
    }
    return GTK_INVALID_LIST_POSITION;
}
static void right_click(GtkGestureClick *g, int n, double x, double y, gpointer p) {
    const guint i = row_under(x, y); (void)g; (void)n; (void)p;
    if (i == GTK_INVALID_LIST_POSITION) gtk_selection_model_unselect_all(selection); else if (!gtk_selection_model_is_selected(selection, i)) gtk_selection_model_select_item(selection, i, TRUE);
    context_menu(x, y);
}
static gboolean list_key(GtkEventControllerKey *k, guint a, guint code, GdkModifierType m, gpointer p) {
    (void)k; (void)code; (void)p;
    if (m & (GDK_CONTROL_MASK | GDK_ALT_MASK)) return FALSE;
    switch (a) {
    case GDK_KEY_BackSpace: command(DO_UP); return TRUE;
    case GDK_KEY_Delete: case GDK_KEY_KP_Delete: command(DO_DELETE); return TRUE;
    case GDK_KEY_Menu: context_menu(40, 40); return TRUE;
    case GDK_KEY_F10: if (m & GDK_SHIFT_MASK) { context_menu(40, 40); return TRUE; } return FALSE;
    }
    return FALSE;
}
static void address_done(void) {
    const char *t = gtk_editable_get_text(GTK_EDITABLE(address)); char *own = shown(dir), *p = !strcmp(t, own) ? g_strdup(dir) : !strcmp(t, "~") || !strncmp(t, "~/", 2) ? g_build_filename(g_get_home_dir(), t + 1, NULL) : g_canonicalize_filename(*t ? t : "/", dir);
    if (!file_exists(p) || is_folder(p)) go(p, NULL);
    else { char *d = g_path_get_dirname(p); go_select(d, base_name(p)); g_free(d); }
    g_free(own); g_free(p); gtk_widget_grab_focus(list);
}
static gboolean address_key(GtkEventControllerKey *k, guint a, guint code, GdkModifierType m, gpointer p) {
    (void)k; (void)code; (void)m; (void)p;
    if (a != GDK_KEY_Escape) return FALSE;
    char *s = shown(dir); gtk_editable_set_text(GTK_EDITABLE(address), s); g_free(s); gtk_widget_grab_focus(list);
    return TRUE;
}
static void active(void) {
    if (!win || !gtk_window_is_active(GTK_WINDOW(win))) return;
    const struct timespec t = folder_time(dir);
    if (t.tv_sec != seen.tv_sec || t.tv_nsec != seen.tv_nsec) main_refresh();
}
static void dropped(void *v, Paths *l) {
    int lgm = 1; (void)v;
    for (guint i = 0; i < l->len; i++) lgm &= is_lgm(path_at(l, i));
    if (l->len == 1 && is_folder(path_at(l, 0))) go(path_at(l, 0), NULL);
    else if (lgm) extract_dialog(GTK_WINDOW(win), l, 0);
    else compress_dialog(GTK_WINDOW(win), l);
}
static void gone(void) { g_atomic_int_inc(&scan_id); win = NULL; }

void main_window(const char *path) {
    static const struct { int act; const char *icon, *text; } b[G_N_ELEMENTS(button)] = { { DO_UP, "go-up-symbolic", "Up" }, { DO_COMPRESS, "package-x-generic-symbolic", "Compress" }, { DO_EXTRACT, "folder-open-symbolic", "Extract" }, { DO_TEST, "object-select-symbolic", "Test" },
        { DO_SEARCH, "edit-find-symbolic", "Search" }, { DO_INDEX, "view-list-symbolic", "Index" }, { DO_RECOVER, "edit-undo-symbolic", "Recover" }, { DO_INFO, "dialog-information-symbolic", "Info" }, { DO_DELETE, "user-trash-symbolic", "Delete" }, { DO_OPTIONS, "emblem-system-symbolic", "Options" } };
    GtkWidget *all = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2), *s = gtk_scrolled_window_new();
    win = gtk_application_window_new(app); gtk_window_set_default_size(GTK_WINDOW(win), 960, 600);
    g_signal_connect(win, "destroy", G_CALLBACK(gone), NULL); g_signal_connect(win, "notify::is-active", G_CALLBACK(active), NULL);
    for (int i = 0; i < (int)G_N_ELEMENTS(act); i++) {
        GSimpleAction *a = g_simple_action_new(act[i].name, NULL); char *n = g_strconcat("win.", act[i].name, NULL);
        g_signal_connect(a, "activate", G_CALLBACK(on_action), GINT_TO_POINTER(i)); g_action_map_add_action(G_ACTION_MAP(win), G_ACTION(a)); g_object_unref(a);
        if (act[i].key && !act[i].local) gtk_application_set_accels_for_action(app, n, (const char *const[]){ act[i].key, NULL });
        g_free(n);
    }
    GSimpleAction *h = g_simple_action_new_stateful("hidden", NULL, g_variant_new_boolean(FALSE)); g_signal_connect(h, "change-state", G_CALLBACK(on_hidden), NULL); g_action_map_add_action(G_ACTION_MAP(win), G_ACTION(h)); g_object_unref(h);
    gtk_application_set_accels_for_action(app, "win.hidden", (const char *const[]){ "<Control>h", NULL });

    for (guint i = 0; i < G_N_ELEMENTS(button); i++) {
        GtkWidget *x = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2), *m = gtk_image_new_from_icon_name(b[i].icon); button[i] = gtk_button_new();
        gtk_image_set_pixel_size(GTK_IMAGE(m), 22); gtk_box_append(GTK_BOX(x), m); gtk_box_append(GTK_BOX(x), gtk_label_new(b[i].text));
        gtk_button_set_child(GTK_BUTTON(button[i]), x); gtk_widget_add_css_class(button[i], "flat"); gtk_widget_set_size_request(button[i], 72, -1); gtk_accessible_update_property(GTK_ACCESSIBLE(button[i]), GTK_ACCESSIBLE_PROPERTY_LABEL, b[i].text, -1);
        g_signal_connect_swapped(button[i], "clicked", G_CALLBACK(command), GINT_TO_POINTER(b[i].act)); gtk_box_append(GTK_BOX(bar), button[i]);
        if (i == 0 || i == 3 || i == 5 || i == 8) gtk_box_append(GTK_BOX(bar), gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    }
    store = g_list_store_new(row_get_type());
    GtkMultiSorter *sort = gtk_multi_sorter_new(); GtkSortListModel *sorted = gtk_sort_list_model_new(G_LIST_MODEL(store), NULL);
    selection = GTK_SELECTION_MODEL(gtk_multi_selection_new(G_LIST_MODEL(sorted))); list = table(selection, column, G_N_ELEMENTS(column), 1);
    GListModel *c = gtk_column_view_get_columns(GTK_COLUMN_VIEW(list));
    for (guint i = 0; i < G_N_ELEMENTS(column); i++) { GtkColumnViewColumn *k = g_list_model_get_item(c, i); GtkSorter *o = GTK_SORTER(gtk_custom_sorter_new(order, GINT_TO_POINTER((int)i), NULL)); gtk_column_view_column_set_sorter(k, o); if (!i) gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(list), k, GTK_SORT_ASCENDING); g_object_unref(o); g_object_unref(k); }
    gtk_multi_sorter_append(sort, GTK_SORTER(gtk_custom_sorter_new(by_folder, NULL, NULL))); gtk_multi_sorter_append(sort, g_object_ref(gtk_column_view_get_sorter(GTK_COLUMN_VIEW(list))));   /* folders are first */
    gtk_sort_list_model_set_sorter(sorted, GTK_SORTER(sort)); g_object_unref(sort);
    g_signal_connect(list, "activate", G_CALLBACK(activated), NULL); g_signal_connect(selection, "selection-changed", G_CALLBACK(show_state), NULL);
    GtkEventController *k = gtk_event_controller_key_new(), *e = gtk_event_controller_key_new(); GtkGesture *r = gtk_gesture_click_new();
    g_signal_connect(k, "key-pressed", G_CALLBACK(list_key), NULL); gtk_widget_add_controller(list, k);
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(r), GDK_BUTTON_SECONDARY); g_signal_connect(r, "pressed", G_CALLBACK(right_click), NULL); gtk_widget_add_controller(list, GTK_EVENT_CONTROLLER(r));
    /* a menu that is a child of the table gets an incorrect size. The box removes it. */
    menu = gtk_popover_menu_new_from_model(NULL); gtk_popover_set_has_arrow(GTK_POPOVER(menu), FALSE); gtk_widget_set_halign(menu, GTK_ALIGN_START); gtk_widget_set_parent(menu, all);

    address = gtk_entry_new(); state_bar = gtk_label_new(NULL); gtk_label_set_xalign(GTK_LABEL(state_bar), 0);
    gtk_accessible_update_property(GTK_ACCESSIBLE(address), GTK_ACCESSIBLE_PROPERTY_LABEL, "Folder", -1);
    g_signal_connect(address, "activate", G_CALLBACK(address_done), NULL); g_signal_connect(e, "key-pressed", G_CALLBACK(address_key), NULL); gtk_event_controller_set_propagation_phase(e, GTK_PHASE_CAPTURE); gtk_widget_add_controller(address, e);
    gtk_widget_set_margin_start(bar, 4); gtk_widget_set_margin_start(address, 6); gtk_widget_set_margin_end(address, 6); gtk_widget_set_margin_top(address, 4); gtk_widget_set_margin_bottom(address, 6);
    gtk_widget_set_margin_start(state_bar, 8); gtk_widget_set_margin_top(state_bar, 4); gtk_widget_set_margin_bottom(state_bar, 4);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s), list); gtk_widget_set_vexpand(s, TRUE);
    gtk_box_append(GTK_BOX(all), menu_bar()); gtk_box_append(GTK_BOX(all), bar); gtk_box_append(GTK_BOX(all), address); gtk_box_append(GTK_BOX(all), s); gtk_box_append(GTK_BOX(all), state_bar);
    gtk_window_set_child(GTK_WINDOW(win), all); accept_files(win, dropped, NULL);

    dir = g_strdup("/");
    if (is_folder(path)) { if (!go(path, NULL)) go("/", NULL); }
    else { char *d = g_path_get_dirname(path); if (!go_select(d, base_name(path))) go("/", NULL); g_free(d); }
    gtk_window_present(GTK_WINDOW(win)); gtk_widget_grab_focus(list);
}
