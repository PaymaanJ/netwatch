/*
 * netwatch - lightweight network connectivity monitor
 * Shared core: probing, state machine, outage log, alerts.
 *
 * Author: Paymaan Jafari
 * License: MIT (see LICENSE)
 */
#ifndef NETWATCH_CORE_H
#define NETWATCH_CORE_H

#include <netinet/in.h>
#include <stdio.h>
#include <time.h>

#define NW_VERSION "1.3.0"
#define NW_AUTHOR  "Paymaan Jafari"
#define NW_MAX_T   8

typedef enum { NW_UNKNOWN = 0, NW_UP, NW_ISP_DOWN, NW_LAN_DOWN } nw_state;
typedef enum { NW_EV_NONE = 0, NW_EV_INIT, NW_EV_DOWN, NW_EV_UP, NW_EV_CAUSE } nw_event;

typedef struct {
    int interval_s;                       /* seconds between probes        */
    int timeout_ms;                       /* per-probe timeout             */
    int fails_needed;                     /* consecutive failures = outage */
    int quiet;                            /* no notifications / sound      */
    int custom;                           /* user supplied -T targets      */
    int ntargets;
    struct sockaddr_in targets[NW_MAX_T]; /* internet probe targets        */
} nw_cfg;

typedef struct {
    nw_state state;                       /* raw, unconfirmed result */
    int rtt_ms;                           /* -1 when not UP          */
    char gateway[16];                     /* "" when unknown         */
} nw_sample;

typedef struct {
    int fails_needed;
    nw_state state;                       /* confirmed state */
    int fail_count;
    time_t state_since, first_fail, down_since;
    int outages;
    long total_down_s, last_outage_s;
} nw_mon;

const char *nw_version_string(void);      /* "1.0.0 (build Nov 30 2026)" */

void nw_cfg_init(nw_cfg *c);
/* 1 = option handled, 0 = not ours, -1 = bad value */
int  nw_cfg_opt(nw_cfg *c, int opt, const char *arg);

void nw_sample_now(const nw_cfg *c, nw_sample *s);

void     nw_mon_init(nw_mon *m, int fails_needed);
nw_event nw_mon_update(nw_mon *m, const nw_sample *s, time_t now);
long     nw_mon_age(const nw_mon *m, time_t now);

const char *nw_state_name(nw_state s);
const char *nw_state_hint(nw_state s);
void        nw_fmt_dur(long secs, char *buf, size_t n);

const char *nw_log_path(void);
void        nw_log_outage(time_t from, time_t to, nw_state cause);
int         nw_log_lock(void);                 /* 1 = this process owns the log, 0 = another does */
time_t      nw_parse_date(const char *s);      /* "YYYY-MM-DD[ HH:MM]" -> time_t, 0 on error */
int         nw_report(FILE *out, time_t since); /* since = 0: whole log */

void nw_init_alerts(void);
/* sound: play a warning tone (DOWN only; restore notices stay silent) */
void nw_alert(int down, int sound, const char *title, const char *body);

#endif
