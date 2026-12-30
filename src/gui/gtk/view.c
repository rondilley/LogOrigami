/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Shows millions of lines. It draws only the visible lines, marks the search terms, and copies the selected lines.
   The scroll bars count lines and columns, not pixels. */
#include "gtk.h"
#include <string.h>

#define LINE_SHOWN 16384                         /* bytes of one line that it draws. Copy and Save use the full line. */
typedef struct {
    GtkWidget *area; GtkAdjustment *x, *y; GtkWidget *menu;
    const JobText *t; const char *const *term; int terms, cw, ch, some; size_t a, b, lines; double from;
} View;

static View *view(GtkWidget *w) { return g_object_get_data(G_OBJECT(w), "view"); }
static void bars(View *v) {
    PangoFontMetrics *m = pango_context_get_metrics(gtk_widget_get_pango_context(v->area), NULL, NULL);
    v->cw = MAX(1, PANGO_PIXELS(pango_font_metrics_get_approximate_digit_width(m)));
    v->ch = MAX(1, PANGO_PIXELS_CEIL(pango_font_metrics_get_ascent(m) + pango_font_metrics_get_descent(m)) + 2);
    pango_font_metrics_unref(m);
    const double rows = MAX(1, gtk_widget_get_height(v->area) / v->ch), cols = MAX(1, gtk_widget_get_width(v->area) / v->cw), widest = v->t ? (double)MIN(v->t->widest, LINE_SHOWN) : 0;
    gtk_adjustment_configure(v->y, MIN(gtk_adjustment_get_value(v->y), MAX(0, (double)v->lines - rows)), 0, MAX((double)v->lines, rows), 1, rows, rows);
    gtk_adjustment_configure(v->x, MIN(gtk_adjustment_get_value(v->x), MAX(0, widest - cols)), 0, MAX(widest, cols), 4, cols, cols);
}
static size_t top(const View *v) { return (size_t)gtk_adjustment_get_value(v->y); }
void view_update(GtkWidget *w) {
    View *v = view(w); const size_t was = v->lines;
    v->lines = v->t ? __atomic_load_n(&v->t->n, __ATOMIC_ACQUIRE) : 0;
    bars(v);
    if (was <= top(v) + (size_t)gtk_adjustment_get_page_size(v->y) + 1 || v->lines < was) gtk_widget_queue_draw(v->area);
}
void view_set(GtkWidget *w, const JobText *t, const char *const *term, int terms) {
    View *v = view(w);
    v->t = t; v->term = term; v->terms = terms; v->some = 0; v->a = v->b = v->lines = 0;
    gtk_adjustment_set_value(v->x, 0); gtk_adjustment_set_value(v->y, 0);
    view_update(w);
    gtk_widget_queue_draw(v->area);
}

/* ---- draw ---- */
static int word(char c) { return g_ascii_isalnum(c); }
/* One line as valid UTF-8: a tab goes to the next multiple of 8, and a control character shows as a point.
   at[i]: the position of column i. mark[i]: a term is there. */
static int columns(const View *v, const char *p, size_t n, GString *o, int *at, char *mark) {
    static char hit[LINE_SHOWN]; int k = 0;
    memset(hit, 0, n);
    for (int i = 0; i < v->terms; i++) {
        const size_t m = strlen(v->term[i]);
        for (size_t s = 0; m && s + m <= n;) {
            const char *f = memchr(p + s, v->term[i][0], n - s - m + 1);
            if (!f) break;
            s = (size_t)(f - p);
            /* as the search: "22" is not in "220" */
            if (!memcmp(f, v->term[i], m) && !(s && word(f[0]) && word(f[-1])) && !(s + m < n && word(f[m - 1]) && word(f[m]))) { memset(hit + s, 1, m); s += m; } else s++;
        }
    }
    g_string_truncate(o, 0);
#define COLUMN(text, bytes) (at[k] = (int)o->len, mark[k++] = hit[i], g_string_append_len(o, text, bytes))
    for (size_t i = 0; i < n;) {
        const unsigned char c = (unsigned char)p[i]; size_t len = 1;
        if (c == '\t') do COLUMN(" ", 1); while (k % 8);
        else if (c < 32 || c == 127) COLUMN("\302\267", 2);
        else if (c < 128) COLUMN(p + i, 1);
        else {
            const gunichar u = g_utf8_get_char_validated(p + i, (gssize)(n - i));
            if (u == (gunichar)-1 || u == (gunichar)-2) COLUMN("\357\277\275", 3);
            else { len = (size_t)g_unichar_to_utf8(u, NULL); COLUMN(p + i, (gssize)len); }
        }
        i += len;
    }
#undef COLUMN
    at[k] = (int)o->len;
    return k;
}
static void draw(GtkDrawingArea *w, cairo_t *c, int width, int height, gpointer p) {
    static int at[LINE_SHOWN * 8 + 1]; static char mark[LINE_SHOWN * 8 + 1];
    View *v = p; GString *s = g_string_new(NULL); PangoLayout *l = gtk_widget_create_pango_layout(GTK_WIDGET(w), NULL); GdkRGBA fg;
    const int left = (int)gtk_adjustment_get_value(v->x), cols = width / v->cw + 2, focus = gtk_widget_has_focus(GTK_WIDGET(w));
    const size_t lo = MIN(v->a, v->b), hi = MAX(v->a, v->b);
    gtk_widget_get_color(GTK_WIDGET(w), &fg);
    pango_layout_set_single_paragraph_mode(l, TRUE); pango_layout_set_auto_dir(l, FALSE);
    for (int y = 0; y <= height / v->ch; y++) {
        const size_t i = top(v) + (size_t)y; size_t n;
        if (i >= v->lines) break;
        const int title = (v->t->line[i] & JOB_TITLE) != 0, sel = v->some && i >= lo && i <= hi;
        if (sel || title) {
            if (sel) cairo_set_source_rgba(c, .21, .52, .89, focus ? .45 : .25); else cairo_set_source_rgba(c, .5, .5, .5, .25);
            cairo_rectangle(c, 0, y * v->ch, width, v->ch); cairo_fill(c);
        }
        const char *q = job_text_line(v->t, i, &n); const int k = columns(v, q, MIN(n, LINE_SHOWN), s, at, mark), end = MIN(k, left + cols);
        if (left >= end) continue;
        PangoAttrList *a = pango_attr_list_new();
        for (int e, b = left; !title && !sel && b < end; b = e) {
            for (e = b + 1; e < end && mark[e] == mark[b]; ) e++;
            if (!mark[b]) continue;
            PangoAttribute *x[] = { pango_attr_background_new(0xFFFF, 0xE2E2, 0x7878), pango_attr_foreground_new(0, 0, 0) };
            for (int z = 0; z < 2; z++) { x[z]->start_index = (guint)(at[b] - at[left]); x[z]->end_index = (guint)(at[e] - at[left]); pango_attr_list_insert(a, x[z]); }
        }
        pango_layout_set_text(l, s->str + at[left], at[end] - at[left]); pango_layout_set_attributes(l, a); pango_attr_list_unref(a);
        gdk_cairo_set_source_rgba(c, &fg); cairo_move_to(c, v->cw / 2, y * v->ch + 1); pango_cairo_show_layout(c, l);
    }
    g_object_unref(l); g_string_free(s, TRUE);
}

/* ---- copy and select ---- */
static void copy(View *v) {
    if (!v->lines) return;
    const size_t a = v->some ? MIN(v->a, v->b) : 0, b = v->some ? MAX(v->a, v->b) : v->lines - 1; size_t size = 1, n;
    for (size_t i = a; i <= b; i++) { job_text_line(v->t, i, &n); size += n + 1; }
    if (size > 256u << 20) { say(GTK_WINDOW(gtk_widget_get_root(v->area)), "There is too much text for the clipboard", "Select fewer lines, or use \"Save results\"."); return; }
    GString *s = g_string_sized_new(size);
    for (size_t i = a; i <= b; i++) {
        const char *p = job_text_line(v->t, i, &n); const size_t from = s->len;
        g_string_append_len(s, p, (gssize)n);
        for (size_t k = from; k < s->len; k++) if (!s->str[k]) s->str[k] = ' ';
        if (a != b) g_string_append_c(s, '\n');
    }
    char *good = g_utf8_make_valid(s->str, (gssize)s->len);
    gdk_clipboard_set_text(gtk_widget_get_clipboard(v->area), good);
    g_free(good); g_string_free(s, TRUE);
}
void view_copy(GtkWidget *w) { copy(view(w)); }
static void all(View *v) { if (v->lines) { v->a = 0; v->b = v->lines - 1; v->some = 1; gtk_widget_queue_draw(v->area); } }
static void select_line(View *v, double i, int more) {
    if (!v->lines) return;
    const double rows = gtk_adjustment_get_page_size(v->y), t = (double)top(v);
    v->b = i < 0 ? 0 : i >= (double)v->lines ? v->lines - 1 : (size_t)i;
    if (!more || !v->some) v->a = v->b;
    v->some = 1;
    if ((double)v->b < t) gtk_adjustment_set_value(v->y, (double)v->b); else if ((double)v->b >= t + rows) gtk_adjustment_set_value(v->y, (double)v->b - rows + 1);
    gtk_widget_queue_draw(v->area);
}
static gboolean key(GtkEventControllerKey *k, guint a, guint code, GdkModifierType m, gpointer p) {
    View *v = p; const int shift = (m & GDK_SHIFT_MASK) != 0, ctrl = (m & GDK_CONTROL_MASK) != 0;
    const double at = v->some ? (double)v->b : (double)top(v), page = gtk_adjustment_get_page_size(v->y), x = gtk_adjustment_get_value(v->x);
    (void)k; (void)code;
    switch (a) {
    case GDK_KEY_Up: case GDK_KEY_KP_Up: select_line(v, at - 1, shift); break;
    case GDK_KEY_Down: case GDK_KEY_KP_Down: select_line(v, v->some ? at + 1 : at, shift); break;
    case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up: select_line(v, at - page, shift); break;
    case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down: select_line(v, at + page, shift); break;
    case GDK_KEY_Home: case GDK_KEY_KP_Home: if (ctrl) select_line(v, 0, shift); else gtk_adjustment_set_value(v->x, 0); break;
    case GDK_KEY_End: case GDK_KEY_KP_End: if (ctrl) select_line(v, (double)v->lines - 1, shift); break;
    case GDK_KEY_Left: case GDK_KEY_KP_Left: gtk_adjustment_set_value(v->x, x - 8); break;
    case GDK_KEY_Right: case GDK_KEY_KP_Right: gtk_adjustment_set_value(v->x, x + 8); break;
    case GDK_KEY_a: case GDK_KEY_A: if (!ctrl) return FALSE; all(v); break;
    case GDK_KEY_c: case GDK_KEY_C: if (!ctrl) return FALSE; copy(v); break;
    default: return FALSE;
    }
    return TRUE;
}
static void press(GtkGestureDrag *g, double x, double y, gpointer p) {
    View *v = p; (void)x;
    gtk_widget_grab_focus(v->area); v->from = y;
    select_line(v, (double)top(v) + (int)(y / v->ch), (gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(g)) & GDK_SHIFT_MASK) != 0);
}
static void drag(GtkGestureDrag *g, double x, double dy, gpointer p) {
    View *v = p; const double y = v->from + dy; (void)g; (void)x;
    if (dy) select_line(v, y < 0 ? (double)top(v) - 1 : (double)top(v) + (int)(y / v->ch), 1);
}
static gboolean wheel(GtkEventControllerScroll *s, double dx, double dy, gpointer p) {
    View *v = p; const int px = gtk_event_controller_scroll_get_unit(s) == GDK_SCROLL_UNIT_SURFACE;
    if (gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(s)) & GDK_SHIFT_MASK && !dx) { dx = dy; dy = 0; }
    gtk_adjustment_set_value(v->y, gtk_adjustment_get_value(v->y) + (px ? dy / v->ch : dy * 3));
    gtk_adjustment_set_value(v->x, gtk_adjustment_get_value(v->x) + (px ? dx / v->cw : dx * 10));
    return TRUE;
}
static void act_copy(GSimpleAction *a, GVariant *x, gpointer p) { (void)a; (void)x; copy(p); }
static void act_all(GSimpleAction *a, GVariant *x, gpointer p) { (void)a; (void)x; all(p); }
static void context(GtkGestureClick *g, int n, double x, double y, gpointer p) {
    View *v = p; (void)g; (void)n;
    gtk_popover_set_pointing_to(GTK_POPOVER(v->menu), &(GdkRectangle){ (int)x, (int)y, 1, 1 });
    gtk_popover_popup(GTK_POPOVER(v->menu));
}
static void resized(GtkDrawingArea *a, int w, int h, gpointer p) { (void)a; (void)w; (void)h; bars(p); }
static void again(View *v) { gtk_widget_queue_draw(v->area); }
static void area_gone(GtkWidget *w, gpointer p) { (void)w; gtk_widget_unparent(((View *)p)->menu); }

GtkWidget *view_new(void) {
    View *v = g_new0(View, 1); GtkWidget *g = gtk_grid_new(), *f = gtk_frame_new(NULL), *a = v->area = gtk_drawing_area_new();
    v->x = gtk_adjustment_new(0, 0, 1, 1, 1, 1); v->y = gtk_adjustment_new(0, 0, 1, 1, 1, 1); v->cw = v->ch = 1;
    g_object_set_data_full(G_OBJECT(f), "view", v, g_free);
    gtk_widget_add_css_class(a, "monospace"); gtk_widget_add_css_class(a, "view");
    gtk_widget_set_hexpand(a, TRUE); gtk_widget_set_vexpand(a, TRUE); gtk_widget_set_focusable(a, TRUE);
    gtk_accessible_update_property(GTK_ACCESSIBLE(a), GTK_ACCESSIBLE_PROPERTY_LABEL, "Results", -1);
    gtk_grid_attach(GTK_GRID(g), a, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(g), gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL, v->y), 1, 0, 1, 1); gtk_grid_attach(GTK_GRID(g), gtk_scrollbar_new(GTK_ORIENTATION_HORIZONTAL, v->x), 0, 1, 1, 1);
    gtk_frame_set_child(GTK_FRAME(f), g);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(a), draw, v, NULL);
    g_signal_connect(a, "resize", G_CALLBACK(resized), v);
    g_signal_connect_swapped(v->x, "value-changed", G_CALLBACK(again), v); g_signal_connect_swapped(v->y, "value-changed", G_CALLBACK(again), v);
    g_signal_connect_swapped(a, "notify::has-focus", G_CALLBACK(again), v);

    GtkEventController *k = gtk_event_controller_key_new(), *s = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES); GtkGesture *d = gtk_gesture_drag_new(), *r = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(r), GDK_BUTTON_SECONDARY);
    g_signal_connect(k, "key-pressed", G_CALLBACK(key), v); g_signal_connect(s, "scroll", G_CALLBACK(wheel), v);
    g_signal_connect(d, "drag-begin", G_CALLBACK(press), v); g_signal_connect(d, "drag-update", G_CALLBACK(drag), v); g_signal_connect(r, "pressed", G_CALLBACK(context), v);
    gtk_widget_add_controller(a, k); gtk_widget_add_controller(a, s); gtk_widget_add_controller(a, GTK_EVENT_CONTROLLER(d)); gtk_widget_add_controller(a, GTK_EVENT_CONTROLLER(r));

    static const GActionEntry e[] = { { .name = "copy", .activate = act_copy }, { .name = "all", .activate = act_all } };
    GSimpleActionGroup *q = g_simple_action_group_new(); GMenu *m = g_menu_new();
    g_action_map_add_action_entries(G_ACTION_MAP(q), e, G_N_ELEMENTS(e), v);
    gtk_widget_insert_action_group(a, "view", G_ACTION_GROUP(q)); g_object_unref(q);
    g_menu_append(m, "Copy lines", "view.copy"); g_menu_append(m, "Select all", "view.all");
    v->menu = gtk_popover_menu_new_from_model(G_MENU_MODEL(m)); g_object_unref(m);
    gtk_popover_set_has_arrow(GTK_POPOVER(v->menu), FALSE); gtk_widget_set_halign(v->menu, GTK_ALIGN_START); gtk_widget_set_parent(v->menu, a);
    g_signal_connect(a, "destroy", G_CALLBACK(area_gone), v);
    return f;
}
