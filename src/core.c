/*
 * netwatch - shared core
 * Author: Paymaan Jafari
 * License: MIT (see LICENSE)
 *
 * Probing uses non-blocking TCP connects (no root, no raw sockets).
 * A target counts as "alive" if the connect succeeds OR is actively
 * refused (RST) - both prove packets travelled to the host and back.
 */
#include "core.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

extern char **environ;

const char *nw_version_string(void)
{
    return NW_VERSION " (build " __DATE__ ")";
}

/* ---------------------------------------------------------------- config */

static int set_target(struct sockaddr_in *sa, const char *ip, int port)
{
    memset(sa, 0, sizeof *sa);
    sa->sin_family = AF_INET;
    sa->sin_port = htons((uint16_t)port);
    return inet_pton(AF_INET, ip, &sa->sin_addr) == 1 ? 0 : -1;
}

static int parse_target(struct sockaddr_in *sa, const char *spec)
{
    char ip[64];
    int port = 443;
    const char *colon = strrchr(spec, ':');
    size_t len = colon ? (size_t)(colon - spec) : strlen(spec);

    if (len == 0 || len >= sizeof ip) return -1;
    memcpy(ip, spec, len);
    ip[len] = '\0';
    if (colon) {
        port = atoi(colon + 1);
        if (port < 1 || port > 65535) return -1;
    }
    return set_target(sa, ip, port);
}

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void nw_cfg_init(nw_cfg *c)
{
    memset(c, 0, sizeof *c);
    c->interval_s = 3;
    c->timeout_ms = 1500;
    c->fails_needed = 2;
    set_target(&c->targets[0], "1.1.1.1", 443);
    set_target(&c->targets[1], "8.8.8.8", 53);
    set_target(&c->targets[2], "9.9.9.9", 443);
    c->ntargets = 3;
}

int nw_cfg_opt(nw_cfg *c, int opt, const char *arg)
{
    switch (opt) {
    case 'i': c->interval_s  = clamp(atoi(arg), 1, 3600);   return 1;
    case 't': c->timeout_ms  = clamp(atoi(arg), 200, 10000); return 1;
    case 'f': c->fails_needed = clamp(atoi(arg), 1, 20);    return 1;
    case 'q': c->quiet = 1;                                 return 1;
    case 'T':
        if (!c->custom) { c->custom = 1; c->ntargets = 0; }
        if (c->ntargets >= NW_MAX_T || parse_target(&c->targets[c->ntargets], arg) < 0) {
            fprintf(stderr, "netwatch: bad target '%s' (use IPv4[:port], max %d)\n", arg, NW_MAX_T);
            return -1;
        }
        c->ntargets++;
        return 1;
    }
    return 0;
}

/* --------------------------------------------------------------- probing */

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* Probe all addresses in parallel; 1 as soon as any one answers. */
static int probe_any(const struct sockaddr_in *a, int n, int timeout_ms, int *rtt)
{
    struct pollfd p[NW_MAX_T];
    int np = 0, alive, ok = 0;
    long t0 = now_ms(), left;

    for (int i = 0; i < n && i < NW_MAX_T && !ok; i++) {
        int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) continue;
        if (connect(fd, (const struct sockaddr *)&a[i], sizeof a[i]) == 0) {
            ok = 1;
        } else if (errno == ECONNREFUSED) {
            ok = 1;
        } else if (errno == EINPROGRESS) {
            p[np].fd = fd;
            p[np].events = POLLOUT;
            p[np].revents = 0;
            np++;
            continue;
        }
        close(fd);              /* immediate result (ok, or e.g. ENETUNREACH) */
    }

    alive = np;
    while (!ok && alive > 0 && (left = timeout_ms - (now_ms() - t0)) > 0) {
        int r = poll(p, (nfds_t)np, (int)left);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        for (int i = 0; i < np; i++) {
            int err = 0;
            socklen_t l = sizeof err;
            if (p[i].fd < 0 || !p[i].revents) continue;
            getsockopt(p[i].fd, SOL_SOCKET, SO_ERROR, &err, &l);
            if (err == 0 || err == ECONNREFUSED) { ok = 1; break; }
            close(p[i].fd);
            p[i].fd = -1;      /* poll() ignores negative fds */
            alive--;
        }
    }
    if (ok && rtt) *rtt = (int)(now_ms() - t0);
    for (int i = 0; i < np; i++)
        if (p[i].fd >= 0) close(p[i].fd);
    return ok;
}

/* 0 = no default route, 1 = via gateway (written to out), 2 = on-link (e.g. PPP) */
static int default_route(char *out, size_t n)
{
    FILE *f = fopen("/proc/net/route", "r");
    char line[256];
    int res = 0;

    out[0] = '\0';
    if (!f) return 0;
    if (!fgets(line, sizeof line, f)) { fclose(f); return 0; }   /* header */
    while (fgets(line, sizeof line, f)) {
        char ifn[32];
        unsigned long dst, gw, flags;
        if (sscanf(line, "%31s %lx %lx %lx", ifn, &dst, &gw, &flags) != 4) continue;
        if (dst != 0 || !(flags & 1)) continue;                  /* default + UP */
        if (gw) {
            struct in_addr ia = { .s_addr = (in_addr_t)gw };
            inet_ntop(AF_INET, &ia, out, (socklen_t)n);
            res = 1;
            break;
        }
        res = 2;
    }
    fclose(f);
    return res;
}

void nw_sample_now(const nw_cfg *c, nw_sample *s)
{
    int rtt = -1, route;
    struct sockaddr_in gw[4];
    static const int gports[4] = { 80, 443, 53, 23 };

    memset(s, 0, sizeof *s);
    s->rtt_ms = -1;

    if (probe_any(c->targets, c->ntargets, c->timeout_ms, &rtt)) {
        s->state = NW_UP;
        s->rtt_ms = rtt;
        return;
    }

    /* Internet unreachable: is it the local link or the ADSL/ISP side? */
    route = default_route(s->gateway, sizeof s->gateway);
    if (route == 0) { s->state = NW_LAN_DOWN; return; }
    if (route == 2) { s->state = NW_ISP_DOWN; return; }
    for (int i = 0; i < 4; i++) set_target(&gw[i], s->gateway, gports[i]);
    s->state = probe_any(gw, 4, c->timeout_ms < 1000 ? c->timeout_ms : 1000, NULL)
                   ? NW_ISP_DOWN : NW_LAN_DOWN;
}

/* ----------------------------------------------------------- state logic */

void nw_mon_init(nw_mon *m, int fails_needed)
{
    memset(m, 0, sizeof *m);
    m->fails_needed = fails_needed < 1 ? 1 : fails_needed;
}

nw_event nw_mon_update(nw_mon *m, const nw_sample *s, time_t now)
{
    if (s->state == NW_UP) {
        nw_state prev = m->state;
        m->fail_count = 0;
        if (prev == NW_UP) return NW_EV_NONE;
        m->state = NW_UP;
        m->state_since = now;
        if (prev == NW_UNKNOWN) return NW_EV_INIT;
        m->last_outage_s = (long)(now - m->down_since);
        m->total_down_s += m->last_outage_s;
        m->outages++;
        nw_log_outage(m->down_since, now, prev);
        return NW_EV_UP;
    }

    if (++m->fail_count == 1) m->first_fail = now;
    if (m->fail_count < m->fails_needed) return NW_EV_NONE;

    if (m->state == NW_UP || m->state == NW_UNKNOWN) {
        m->state = s->state;
        m->state_since = now;
        m->down_since = m->first_fail;
        return NW_EV_DOWN;
    }
    if (m->state != s->state) {
        m->state = s->state;
        return NW_EV_CAUSE;
    }
    return NW_EV_NONE;
}

long nw_mon_age(const nw_mon *m, time_t now)
{
    time_t t0 = (m->state == NW_UP) ? m->state_since : m->down_since;
    return (m->state == NW_UNKNOWN || now < t0) ? 0 : (long)(now - t0);
}

const char *nw_state_name(nw_state s)
{
    switch (s) {
    case NW_UP:       return "ONLINE";
    case NW_ISP_DOWN: return "INTERNET DOWN";
    case NW_LAN_DOWN: return "LOCAL LINK DOWN";
    default:          return "CHECKING...";
    }
}

const char *nw_state_hint(nw_state s)
{
    switch (s) {
    case NW_ISP_DOWN: return "router answers, internet does not (ADSL/ISP side)";
    case NW_LAN_DOWN: return "cannot reach your router (Wi-Fi / cable / router)";
    default:          return "";
    }
}

void nw_fmt_dur(long s, char *b, size_t n)
{
    if (s < 0) s = 0;
    if (s >= 3600)    snprintf(b, n, "%ldh %02ldm %02lds", s / 3600, (s % 3600) / 60, s % 60);
    else if (s >= 60) snprintf(b, n, "%ldm %02lds", s / 60, s % 60);
    else              snprintf(b, n, "%lds", s);
}

/* ------------------------------------------------------------ outage log */

static void tfmt(time_t t, char *b, size_t n)
{
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(b, n, "%Y-%m-%d %H:%M:%S", &tm);
}

const char *nw_log_path(void)
{
    static char path[512];
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");

    if (x && *x)      snprintf(path, sizeof path, "%s/netwatch/outages.csv", x);
    else if (h && *h) snprintf(path, sizeof path, "%s/.local/share/netwatch/outages.csv", h);
    else              snprintf(path, sizeof path, "outages.csv");
    return path;
}

static void mkdirs(const char *path)
{
    char tmp[512];
    char *s;

    snprintf(tmp, sizeof tmp, "%s", path);
    s = strrchr(tmp, '/');
    if (!s) return;
    *s = '\0';
    for (char *p = tmp + 1; *p; p++)
        if (*p == '/') { *p = '\0'; mkdir(tmp, 0755); *p = '/'; }
    mkdir(tmp, 0755);
}

void nw_log_outage(time_t from, time_t to, nw_state cause)
{
    const char *path = nw_log_path();
    char a[32], b[32];
    int fresh;
    FILE *f;

    mkdirs(path);
    fresh = access(path, F_OK) != 0;
    f = fopen(path, "a");
    if (!f) return;
    tfmt(from, a, sizeof a);
    tfmt(to, b, sizeof b);
    if (fresh) fputs("down_at,up_at,duration_s,cause\n", f);
    fprintf(f, "%s,%s,%ld,%s\n", a, b, (long)(to - from),
            cause == NW_LAN_DOWN ? "local" : "isp");
    fclose(f);
}

int nw_report(FILE *out)
{
    FILE *f = fopen(nw_log_path(), "r");
    char line[256], first[24] = "", last[24] = "", d[32];
    long n = 0, isp = 0, total = 0, longest = 0;

    if (!f) {
        fprintf(out, "No outages logged yet (%s)\n", nw_log_path());
        return 0;
    }
    if (!fgets(line, sizeof line, f)) { fclose(f); return 0; }   /* header */
    while (fgets(line, sizeof line, f)) {
        char a[24], b[24], c[16];
        long dur;
        if (sscanf(line, "%19[^,],%19[^,],%ld,%15s", a, b, &dur, c) != 4) continue;
        if (!n) snprintf(first, sizeof first, "%s", a);
        snprintf(last, sizeof last, "%s", a);
        n++;
        total += dur;
        if (dur > longest) longest = dur;
        if (!strcmp(c, "isp")) isp++;
    }
    fclose(f);

    fprintf(out, "Outage report  (%s)\n", nw_log_path());
    fprintf(out, "  outages : %ld  (internet/ISP side: %ld, local link: %ld)\n", n, isp, n - isp);
    nw_fmt_dur(total, d, sizeof d);
    fprintf(out, "  total   : %s\n", d);
    nw_fmt_dur(longest, d, sizeof d);
    fprintf(out, "  longest : %s\n", d);
    if (n) fprintf(out, "  first   : %s\n  last    : %s\n", first, last);
    return 0;
}

/* ---------------------------------------------------------------- alerts */

void nw_init_alerts(void)
{
    signal(SIGCHLD, SIG_IGN);       /* fire-and-forget helpers, no zombies */
}

static void spawn_quiet(char *const argv[])
{
    posix_spawn_file_actions_t fa;
    pid_t pid;

    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
}

void nw_alert(int down, int sound, const char *title, const char *body)
{
    /* Normal urgency + timeout so the popup dismisses itself (critical ones are sticky
     * on Cinnamon). The synchronous hint lets a new popup replace the previous one. */
    char *notify[] = { "notify-send", "-a", "netwatch",
                       "-u", "normal",
                       "-t", down ? "10000" : "5000",
                       "-h", "string:x-canonical-private-synchronous:netwatch",
                       "-i", down ? "network-offline" : "network-transmit-receive",
                       (char *)title, (char *)body, NULL };
    const char *snd = "/usr/share/sounds/freedesktop/stereo/dialog-warning.oga";

    spawn_quiet(notify);
    if (sound && access(snd, R_OK) == 0) {
        char *play[] = { "paplay", (char *)snd, NULL };
        spawn_quiet(play);
    }
}
