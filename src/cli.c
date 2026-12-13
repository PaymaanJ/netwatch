/*
 * netwatch - terminal front-end
 * Author: Paymaan Jafari
 * License: MIT (see LICENSE)
 */
#include "core.h"

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t stop;
static volatile sig_atomic_t mute_req;
static void on_sig(int s) { (void)s; stop = 1; }
static void on_usr1(int s) { (void)s; mute_req = 1; }

static void usage(FILE *o)
{
    fputs("netwatch - lightweight network connectivity monitor\n"
          "Usage: netwatch [options]\n\n"
          "  -i SEC        probe interval (default 3)\n"
          "  -t MS         probe timeout (default 1500)\n"
          "  -f N          consecutive failures before an outage is declared (default 2)\n"
          "  -T IP[:PORT]  custom internet target, repeatable (default 1.1.1.1, 8.8.8.8, 9.9.9.9)\n"
          "  -q            start muted: no desktop notification or sound\n"
          "                (toggle while running: kill -USR1 <pid>)\n"
          "  -v            print every probe on its own line\n"
          "  -r            print outage report from the log and exit\n"
          "  -s DATE       with -r: only outages since DATE (YYYY-MM-DD or 'YYYY-MM-DD HH:MM')\n"
          "  -V            show version\n"
          "  -h            show this help\n", o);
}

static void stamp(char *b, size_t n)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(b, n, "%H:%M:%S", &tm);
}

int main(int argc, char **argv)
{
    nw_cfg cfg;
    nw_mon mon;
    nw_sample s;
    struct timespec next, cur;
    struct sigaction sa;
    int opt, verbose = 0, tty, report = 0;
    time_t since = 0;

    nw_cfg_init(&cfg);
    while ((opt = getopt(argc, argv, "i:t:f:T:qvrs:Vh")) != -1) {
        int r = nw_cfg_opt(&cfg, opt, optarg);
        if (r < 0) return 2;
        if (r > 0) continue;
        switch (opt) {
        case 'v': verbose = 1; break;
        case 'r': report = 1; break;
        case 's':
            since = nw_parse_date(optarg);
            if (!since) {
                fprintf(stderr, "netwatch: bad date '%s' (use YYYY-MM-DD or 'YYYY-MM-DD HH:MM')\n", optarg);
                return 2;
            }
            break;
        case 'V': printf("netwatch %s\nAuthor: %s\n", nw_version_string(), NW_AUTHOR); return 0;
        case 'h': usage(stdout); return 0;
        default:  usage(stderr); return 2;
        }
    }

    if (report) return nw_report(stdout, since);
    if (!nw_log_lock())
        fprintf(stderr, "note: another netwatch is already writing the outage log; this one will not log.\n");

    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sig;                 /* no SA_RESTART: sleep is interruptible */
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sa.sa_handler = on_usr1;
    sigaction(SIGUSR1, &sa, NULL);
    nw_init_alerts();
    nw_mon_init(&mon, cfg.fails_needed);
    tty = isatty(STDOUT_FILENO);

    printf("netwatch %s - %s\n", nw_version_string(), NW_AUTHOR);
    printf("interval %ds, timeout %dms, outage after %d failed probes. Ctrl+C to stop.\n",
           cfg.interval_s, cfg.timeout_ms, cfg.fails_needed);
    fflush(stdout);

    clock_gettime(CLOCK_MONOTONIC, &next);
    while (!stop) {
        char t[16], d[32], line[160];
        nw_event ev;
        time_t now = time(NULL);

        if (mute_req) {
            mute_req = 0;
            cfg.quiet = !cfg.quiet;
            if (tty) printf("\r\033[K");
            printf("[%s] alarms %s\n", (stamp(t, sizeof t), t), cfg.quiet ? "MUTED" : "unmuted");
        }

        nw_sample_now(&cfg, &s);
        now = time(NULL);
        ev = nw_mon_update(&mon, &s, now);
        stamp(t, sizeof t);

        if (ev != NW_EV_NONE && tty) printf("\r\033[K");
        switch (ev) {
        case NW_EV_INIT:
            printf("[%s] monitoring started: ONLINE (%d ms)\n", t, s.rtt_ms);
            break;
        case NW_EV_DOWN:
            printf("[%s] DOWN  %s - %s\n", t, nw_state_name(mon.state), nw_state_hint(mon.state));
            if (!cfg.quiet) nw_alert(1, 1, nw_state_name(mon.state), nw_state_hint(mon.state));
            break;
        case NW_EV_CAUSE:
            printf("[%s] still down, cause now: %s - %s\n", t, nw_state_name(mon.state),
                   nw_state_hint(mon.state));
            break;
        case NW_EV_UP:
            nw_fmt_dur(mon.last_outage_s, d, sizeof d);
            printf("[%s] UP    connection restored after %s\n", t, d);
            snprintf(line, sizeof line, "Connection restored after %s", d);
            if (!cfg.quiet) nw_alert(0, 0, "ONLINE", line);
            break;
        default:
            break;
        }

        if (verbose) {
            printf("[%s] probe: %s", t, nw_state_name(s.state));
            if (s.rtt_ms >= 0) printf(" %d ms", s.rtt_ms);
            putchar('\n');
        } else if (tty) {
            nw_fmt_dur(nw_mon_age(&mon, now), d, sizeof d);
            printf("\r\033[K[%s] %s", t, nw_state_name(mon.state));
            if (mon.state == NW_UP && s.rtt_ms >= 0) printf("  %d ms", s.rtt_ms);
            printf("  for %s", d);
        }
        fflush(stdout);

        next.tv_sec += cfg.interval_s;
        clock_gettime(CLOCK_MONOTONIC, &cur);
        if (next.tv_sec < cur.tv_sec) next = cur;    /* don't burst to catch up */
        while (!stop && !mute_req && clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL) == EINTR)
            ;
    }

    {
        char d[32];
        nw_fmt_dur(mon.total_down_s, d, sizeof d);
        if (tty) printf("\r\033[K");
        printf("Stopped. This session: %d outage(s), %s total downtime.\n", mon.outages, d);
    }
    return 0;
}
