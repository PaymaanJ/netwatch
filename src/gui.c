/*
 * netwatch - GTK3 front-end with system tray icon
 * Author: Paymaan Jafari
 * License: MIT (see LICENSE)
 *
 * Probing runs in a GTask worker thread so the window never freezes.
 * One 1-second timer drives everything; idle CPU is effectively zero.
 * Alarms: one notification + sound when the line goes down, a silent
 * notification when it is back. "Mute alarms" silences all of it.
 */
#include "core.h"

#include <getopt.h>
#include <gtk/gtk.h>
#include <stdarg.h>
#include <string.h>

#define HIST_LINES 6

static const char *CSS =
    "window{background:#1e1e1e;}"
    ".card{padding:18px 22px;}"
    ".card label{color:#fff;}"
    ".up{background:#2e7d32;} .isp{background:#c62828;}"
    ".lan{background:#ef6c00;} .unk{background:#616161;}"
    ".big{font-size:26pt;font-weight:bold;}"
    ".log{color:#cfcfcf;font-family:monospace;font-size:9pt;}"
    "checkbutton label{color:#cfcfcf;}"
    ".credit{color:#7a7a7a;font-size:8pt;}";

static char CREDIT[96];

static struct {
    nw_cfg cfg;                 /* cfg.quiet doubles as the "muted" flag */
    nw_mon mon;
    GtkWidget *win, *card, *status, *detail, *stats, *hist;
    GtkWidget *mute_chk, *mute_item, *show_item;
    GtkStatusIcon *tray;
    GdkPixbuf *dots[4];
    int busy, since_probe;
    nw_sample last;
    char lines[HIST_LINES][128];
} A;

/* ------------------------------------------------------------- helpers */

static GdkPixbuf *make_dot(double r, double g, double b)
{
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 22, 22);
    cairo_t *c = cairo_create(s);
    GdkPixbuf *p;

    cairo_arc(c, 11, 11, 9, 0, 2 * G_PI);
    cairo_set_source_rgb(c, r, g, b);
    cairo_fill_preserve(c);
    cairo_set_source_rgba(c, 0, 0, 0, 0.55);
    cairo_set_line_width(c, 1.5);
    cairo_stroke(c);
    p = gdk_pixbuf_get_from_surface(s, 0, 0, 22, 22);
    cairo_destroy(c);
    cairo_surface_destroy(s);
    return p;
}

static void hist_push(const char *fmt, ...)
{
    char stamp[16], msg[96];
    time_t t = time(NULL);
    struct tm tm;
    va_list ap;
    GString *g = g_string_new(NULL);

    localtime_r(&t, &tm);
    strftime(stamp, sizeof stamp, "%H:%M:%S", &tm);
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);

    memmove(A.lines[1], A.lines[0], sizeof A.lines[0] * (HIST_LINES - 1));
    snprintf(A.lines[0], sizeof A.lines[0], "%s  %s", stamp, msg);
    for (int i = 0; i < HIST_LINES && A.lines[i][0]; i++)
        g_string_append_printf(g, "%s%s", i ? "\n" : "", A.lines[i]);
    gtk_label_set_text(GTK_LABEL(A.hist), g->str);
    g_string_free(g, TRUE);
}

/* ---------------------------------------------------------- mute / tray */

static void apply_mute(gboolean on)
{
    if ((gboolean)A.cfg.quiet == on) return;       /* also stops widget ping-pong */
    A.cfg.quiet = on;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(A.mute_chk), on);
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(A.mute_item), on);
    hist_push(on ? "alarms muted" : "alarms unmuted");
}

static void on_chk_toggled(GtkToggleButton *b, gpointer u)
{
    (void)u;
    apply_mute(gtk_toggle_button_get_active(b));
}

static void on_item_toggled(GtkCheckMenuItem *i, gpointer u)
{
    (void)u;
    apply_mute(gtk_check_menu_item_get_active(i));
}

static void toggle_window(void)
{
    if (gtk_widget_get_visible(A.win)) gtk_widget_hide(A.win);
    else gtk_window_present(GTK_WINDOW(A.win));
}

static void on_tray_activate(GtkStatusIcon *i, gpointer u) { (void)i; (void)u; toggle_window(); }
static void on_show_item(GtkMenuItem *i, gpointer u)       { (void)i; (void)u; toggle_window(); }
static void on_quit_item(GtkMenuItem *i, gpointer u)       { (void)i; (void)u; gtk_main_quit(); }

static void on_tray_menu(GtkStatusIcon *icon, guint button, guint time, gpointer menu)
{
    gtk_menu_popup(GTK_MENU(menu), NULL, NULL, gtk_status_icon_position_menu, icon, button, time);
}

static gboolean on_delete(GtkWidget *w, GdkEvent *e, gpointer u)
{
    (void)e; (void)u;
    if (A.tray && gtk_status_icon_is_embedded(A.tray)) {   /* close = hide to tray */
        gtk_widget_hide(w);
        return TRUE;
    }
    return FALSE;                                          /* no tray: really quit */
}

static void build_tray(void)
{
    GtkWidget *menu = gtk_menu_new(), *quit, *who;

    A.dots[NW_UNKNOWN]  = make_dot(0.38, 0.38, 0.38);
    A.dots[NW_UP]       = make_dot(0.18, 0.62, 0.22);
    A.dots[NW_ISP_DOWN] = make_dot(0.85, 0.16, 0.16);
    A.dots[NW_LAN_DOWN] = make_dot(0.95, 0.52, 0.05);

    who = gtk_menu_item_new_with_label(CREDIT);
    gtk_widget_set_sensitive(who, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), who);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    A.show_item = gtk_menu_item_new_with_label("Show / hide window");
    A.mute_item = gtk_check_menu_item_new_with_label("Mute alarms");
    quit = gtk_menu_item_new_with_label("Quit");
    g_signal_connect(A.show_item, "activate", G_CALLBACK(on_show_item), NULL);
    g_signal_connect(A.mute_item, "toggled", G_CALLBACK(on_item_toggled), NULL);
    g_signal_connect(quit, "activate", G_CALLBACK(on_quit_item), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), A.show_item);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), A.mute_item);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), quit);
    gtk_widget_show_all(menu);

    A.tray = gtk_status_icon_new_from_pixbuf(A.dots[NW_UNKNOWN]);
    g_signal_connect(A.tray, "activate", G_CALLBACK(on_tray_activate), NULL);
    g_signal_connect(A.tray, "popup-menu", G_CALLBACK(on_tray_menu), menu);
}

/* ------------------------------------------------------------- display */

static void refresh(void)
{
    static const char *cls[] = { "unk", "up", "isp", "lan" };
    static nw_state shown = (nw_state)-1;
    static int shown_mute = -1;
    GtkStyleContext *sc = gtk_widget_get_style_context(A.card);
    char d[32], tot[32], buf[200];
    nw_mon *m = &A.mon;

    for (int i = 0; i < 4; i++) gtk_style_context_remove_class(sc, cls[i]);
    gtk_style_context_add_class(sc, cls[m->state]);

    gtk_label_set_text(GTK_LABEL(A.status), nw_state_name(m->state));
    nw_fmt_dur(nw_mon_age(m, time(NULL)), d, sizeof d);
    if (m->state == NW_UP)
        snprintf(buf, sizeof buf, "up for %s  \xc2\xb7  %d ms", d, A.last.rtt_ms);
    else if (m->state == NW_UNKNOWN)
        snprintf(buf, sizeof buf, "first check in progress");
    else
        snprintf(buf, sizeof buf, "%s\ndown for %s", nw_state_hint(m->state), d);
    gtk_label_set_text(GTK_LABEL(A.detail), buf);

    nw_fmt_dur(m->total_down_s, tot, sizeof tot);
    snprintf(buf, sizeof buf, "This session: %d outage(s), %s total downtime", m->outages, tot);
    gtk_label_set_text(GTK_LABEL(A.stats), buf);

    if (shown != m->state || shown_mute != A.cfg.quiet) {      /* tray: update on change only */
        shown = m->state;
        shown_mute = A.cfg.quiet;
        gtk_status_icon_set_from_pixbuf(A.tray, A.dots[m->state]);
        snprintf(buf, sizeof buf, "Netwatch v%s \xe2\x80\x94 %s%s", NW_VERSION,
                 nw_state_name(m->state), A.cfg.quiet ? " (alarms muted)" : "");
        gtk_status_icon_set_tooltip_text(A.tray, buf);
    }
}

/* ------------------------------------------------------------- probing */

static void probe_thread(GTask *t, gpointer src, gpointer data, GCancellable *c)
{
    nw_sample *s = g_new0(nw_sample, 1);
    (void)src; (void)data; (void)c;
    nw_sample_now(&A.cfg, s);
    g_task_return_pointer(t, s, g_free);
}

static void probe_done(GObject *o, GAsyncResult *r, gpointer u)
{
    nw_sample *s = g_task_propagate_pointer(G_TASK(r), NULL);
    nw_event ev;
    char d[32], buf[96];
    (void)o; (void)u;

    A.busy = 0;
    if (!s) return;
    A.last = *s;
    g_free(s);

    ev = nw_mon_update(&A.mon, &A.last, time(NULL));
    switch (ev) {
    case NW_EV_INIT:
        hist_push("monitoring started: online");
        break;
    case NW_EV_DOWN:
        hist_push("DOWN: %s", nw_state_name(A.mon.state));
        if (!A.cfg.quiet) nw_alert(1, 1, nw_state_name(A.mon.state), nw_state_hint(A.mon.state));
        break;
    case NW_EV_CAUSE:
        hist_push("cause now: %s", nw_state_name(A.mon.state));
        break;
    case NW_EV_UP:
        nw_fmt_dur(A.mon.last_outage_s, d, sizeof d);
        hist_push("UP: restored after %s", d);
        snprintf(buf, sizeof buf, "Connection restored after %s", d);
        if (!A.cfg.quiet) nw_alert(0, 0, "ONLINE", buf);
        break;
    default:
        break;
    }
    refresh();
}

static void start_probe(void)
{
    GTask *t;
    A.busy = 1;
    A.since_probe = 0;
    t = g_task_new(NULL, NULL, probe_done, NULL);
    g_task_run_in_thread(t, probe_thread);
    g_object_unref(t);
}

static gboolean tick(gpointer u)
{
    (void)u;
    if (++A.since_probe >= A.cfg.interval_s && !A.busy) start_probe();
    refresh();
    return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------------ UI */

static void build_ui(int start_hidden)
{
    GtkWidget *credit;
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *foot = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkCssProvider *css = gtk_css_provider_new();
    char title[96];
    int muted = A.cfg.quiet;

    gtk_css_provider_load_from_data(css, CSS, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    snprintf(title, sizeof title, "Netwatch v%s", nw_version_string());
    A.win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(A.win), title);
    gtk_window_set_default_size(GTK_WINDOW(A.win), 380, 335);
    g_signal_connect(A.win, "delete-event", G_CALLBACK(on_delete), NULL);
    g_signal_connect(A.win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    A.card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(A.card), "card");
    A.status = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(A.status), "big");
    A.detail = gtk_label_new("");
    gtk_label_set_justify(GTK_LABEL(A.detail), GTK_JUSTIFY_CENTER);
    gtk_box_pack_start(GTK_BOX(A.card), A.status, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(A.card), A.detail, FALSE, FALSE, 0);

    A.stats = gtk_label_new("");
    A.hist = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(A.stats), "log");
    gtk_style_context_add_class(gtk_widget_get_style_context(A.hist), "log");
    gtk_widget_set_halign(A.stats, GTK_ALIGN_START);
    gtk_widget_set_halign(A.hist, GTK_ALIGN_START);

    A.mute_chk = gtk_check_button_new_with_label("Mute alarms (sound + notifications)");
    gtk_widget_set_halign(A.mute_chk, GTK_ALIGN_START);
    g_signal_connect(A.mute_chk, "toggled", G_CALLBACK(on_chk_toggled), NULL);

    gtk_widget_set_margin_start(foot, 14);
    gtk_widget_set_margin_top(foot, 10);
    gtk_widget_set_margin_bottom(foot, 10);
    gtk_box_pack_start(GTK_BOX(foot), A.mute_chk, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(foot), A.stats, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(foot), A.hist, FALSE, FALSE, 0);

    credit = gtk_label_new(CREDIT);
    gtk_style_context_add_class(gtk_widget_get_style_context(credit), "credit");
    gtk_widget_set_halign(credit, GTK_ALIGN_START);
    gtk_widget_set_valign(credit, GTK_ALIGN_END);
    gtk_widget_set_margin_top(credit, 6);
    gtk_box_pack_end(GTK_BOX(foot), credit, TRUE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(root), A.card, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), foot, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(A.win), root);

    build_tray();
    if (muted) {                          /* -q: start with alarms muted */
        A.cfg.quiet = 0;
        apply_mute(TRUE);
    }

    if (!start_hidden) gtk_widget_show_all(A.win);
    else gtk_widget_show_all(root);       /* realize children, keep window hidden */
}

int main(int argc, char **argv)
{
    int opt, hidden = 0, owns_log;

    nw_cfg_init(&A.cfg);
    while ((opt = getopt(argc, argv, "i:t:f:T:qmVh")) != -1) {
        int r = nw_cfg_opt(&A.cfg, opt, optarg);
        if (r < 0) return 2;
        if (r > 0) continue;
        switch (opt) {
        case 'm': hidden = 1; break;
        case 'V':
            printf("netwatch-gui %s\nAuthor: %s\n", nw_version_string(), NW_AUTHOR);
            return 0;
        case 'h':
            puts("netwatch-gui [-i SEC] [-t MS] [-f N] [-T IP[:PORT]]... [-q] [-m] [-V] [-h]\n"
                 "  -q  start with alarms muted      -m  start hidden in the tray\n"
                 "See 'netwatch -h' for the other options.");
            return 0;
        default:
            return 2;
        }
    }

    owns_log = nw_log_lock();
    nw_init_alerts();
    nw_mon_init(&A.mon, A.cfg.fails_needed);
    snprintf(CREDIT, sizeof CREDIT, "Netwatch v%s \xc2\xb7 by %s", NW_VERSION, NW_AUTHOR);
    g_set_prgname("netwatch");
    gtk_init(NULL, NULL);
    build_ui(hidden);
    if (!owns_log) hist_push("another netwatch is logging; this one won't");
    refresh();
    g_timeout_add_seconds(1, tick, NULL);
    start_probe();
    gtk_main();
    return 0;
}
