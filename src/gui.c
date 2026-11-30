/*
 * netwatch - GTK3 front-end
 * Author: Paymaan Jafari
 * License: MIT (see LICENSE)
 *
 * Probing runs in a GTask worker thread so the window never freezes.
 * One 1-second timer drives everything; idle CPU is effectively zero.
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
    ".log{color:#cfcfcf;font-family:monospace;font-size:9pt;}";

static struct {
    nw_cfg cfg;
    nw_mon mon;
    GtkWidget *win, *card, *status, *detail, *stats, *hist;
    int busy, since_probe;
    nw_sample last;
    char lines[HIST_LINES][128];
} A;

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

static void refresh(void)
{
    static const char *cls[] = { "unk", "up", "isp", "lan" };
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
}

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
        if (!A.cfg.quiet) nw_alert(1, nw_state_name(A.mon.state), nw_state_hint(A.mon.state));
        gtk_window_present(GTK_WINDOW(A.win));
        break;
    case NW_EV_CAUSE:
        hist_push("cause now: %s", nw_state_name(A.mon.state));
        break;
    case NW_EV_UP:
        nw_fmt_dur(A.mon.last_outage_s, d, sizeof d);
        hist_push("UP: restored after %s", d);
        snprintf(buf, sizeof buf, "Connection restored after %s", d);
        if (!A.cfg.quiet) nw_alert(0, "ONLINE", buf);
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

static void build_ui(void)
{
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *foot = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkCssProvider *css = gtk_css_provider_new();
    char title[96];

    gtk_css_provider_load_from_data(css, CSS, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    snprintf(title, sizeof title, "Netwatch v%s", nw_version_string());
    A.win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(A.win), title);
    gtk_window_set_default_size(GTK_WINDOW(A.win), 380, 290);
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
    gtk_widget_set_margin_start(foot, 14);
    gtk_widget_set_margin_top(foot, 10);
    gtk_widget_set_margin_bottom(foot, 10);
    gtk_box_pack_start(GTK_BOX(foot), A.stats, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(foot), A.hist, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(root), A.card, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), foot, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(A.win), root);
    gtk_widget_show_all(A.win);
}

int main(int argc, char **argv)
{
    int opt;

    nw_cfg_init(&A.cfg);
    while ((opt = getopt(argc, argv, "i:t:f:T:qVh")) != -1) {
        int r = nw_cfg_opt(&A.cfg, opt, optarg);
        if (r < 0) return 2;
        if (r > 0) continue;
        switch (opt) {
        case 'V':
            printf("netwatch-gui %s\nAuthor: %s\n", nw_version_string(), NW_AUTHOR);
            return 0;
        case 'h':
            puts("netwatch-gui [-i SEC] [-t MS] [-f N] [-T IP[:PORT]]... [-q] [-V] [-h]\n"
                 "See 'netwatch -h' for the meaning of each option.");
            return 0;
        default:
            return 2;
        }
    }

    nw_init_alerts();
    nw_mon_init(&A.mon, A.cfg.fails_needed);
    g_set_prgname("netwatch");
    gtk_init(NULL, NULL);
    build_ui();
    refresh();
    g_timeout_add_seconds(1, tick, NULL);
    start_probe();
    gtk_main();
    return 0;
}
