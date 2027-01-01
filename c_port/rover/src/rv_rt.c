/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Exécution du rover : journal, horloges, diffusion, état partagé (state.rs), réseau commun
 * (voir rv_rt.h). */
#define _POSIX_C_SOURCE 200809L
#include "rover/rv_rt.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <openssl/crypto.h>

#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_time.h"
#include "rover/rl_releve.h"
#include "rover/rv_net.h"

/* ---- Journal ---------------------------------------------------------------------------- */
static rv_level g_level = RV_INFO;

void rv_log_init(void)
{
    const char *e = getenv("RUST_LOG");
    if (!e) return;
    if (!strcmp(e, "off")) g_level = 0;
    else if (!strcmp(e, "error")) g_level = RV_ERROR;
    else if (!strcmp(e, "warn")) g_level = RV_WARN;
    else if (!strcmp(e, "info")) g_level = RV_INFO;
    else if (!strcmp(e, "debug")) g_level = RV_DEBUG;
    else if (!strcmp(e, "trace")) g_level = RV_TRACE;
}

void rv_log_set_level(int level) { g_level = (rv_level)level; }

void rv_log(rv_level lvl, const char *target, const char *fmt, ...)
{
    if (lvl > g_level) return;
    static const char *const NAME[] = {"", "ERROR", " WARN", " INFO", "DEBUG", "TRACE"};
    static const char *const COL[] = {"", "\x1b[31m", "\x1b[33m", "\x1b[32m", "\x1b[34m", "\x1b[35m"};
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    gmtime_r(&ts.tv_sec, &tm);
    char when[64];
    snprintf(when, sizeof when, "%04d-%02d-%02dT%02d:%02d:%02d.%06ldZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000);
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    printf("\x1b[2m%s\x1b[0m %s%s\x1b[0m \x1b[2m%s\x1b[0m\x1b[2m:\x1b[0m %s\n", when, COL[lvl], NAME[lvl], target, msg);
    fflush(stdout);
}

int64_t rv_now_ms(void) { return gc_now_unix_ms(); }

int64_t rv_mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- Diffusion ----------------------------------------------------------------------------- */
rv_sub *rv_bus_add(rv_bus *b, rv_bytes_fn fn, rv_signal_fn sig, void *ctx)
{
    rv_sub *s = rv_xmalloc(sizeof *s);
    *s = (rv_sub){fn, sig, ctx, b->head, false};
    b->head = s;
    return s;
}

static void bus_gc(rv_bus *b)
{
    if (b->depth) return;
    rv_sub **pp = &b->head;
    while (*pp) {
        if ((*pp)->dead) {
            rv_sub *d = *pp;
            *pp = d->next;
            free(d);
        } else
            pp = &(*pp)->next;
    }
}

void rv_bus_remove(rv_bus *b, rv_sub *s)
{
    if (!s) return;
    s->dead = true;
    bus_gc(b);
}

void rv_bus_send(rv_bus *b, const uint8_t *p, size_t n)
{
    b->depth++;
    for (rv_sub *s = b->head; s; s = s->next)
        if (!s->dead && s->fn) s->fn(s->ctx, p, n);
    b->depth--;
    bus_gc(b);
}

void rv_bus_signal(rv_bus *b)
{
    b->depth++;
    for (rv_sub *s = b->head; s; s = s->next)
        if (!s->dead && s->sig) s->sig(s->ctx);
    b->depth--;
    bus_gc(b);
}

bool rv_bus_empty(const rv_bus *b)
{
    for (rv_sub *s = b->head; s; s = s->next)
        if (!s->dead) return false;
    return true;
}

static void bus_free(rv_bus *b)
{
    while (b->head) {
        rv_sub *n = b->head->next;
        free(b->head);
        b->head = n;
    }
}

/* ---- État partagé ------------------------------------------------------------------------- */
void rv_set_str(char **dst, const char *s)
{
    free(*dst);
    *dst = s ? rv_xstrndup(s, strlen(s)) : nullptr;
}

void rv_shared_init(rv_shared *s, struct event_base *base, const char *link_label, const char *corr_label,
                    const char *corr_mount, const rv_config *c)
{
    memset(s, 0, sizeof *s);
    s->base = base;
    s->started_ms = rv_now_ms();
    rv_fix_tracker_init(&s->fix);
    rv_set_str(&s->link.label, link_label);
    s->link.state = "connecting";
    s->link.sentences = rj_obj();
    s->corr.enabled = corr_label != nullptr;
    s->corr.state = corr_label ? "connecting" : "disabled";
    rv_set_str(&s->corr.label, corr_label);
    rv_set_str(&s->corr.mountpoint, corr_mount);
    s->corr.types = rj_obj();
    s->n_outs = c->n_nmea;
    s->outs = rv_xmalloc((c->n_nmea + 1) * sizeof *s->outs);
    for (size_t i = 0; i < c->n_nmea; i++) {
        memset(&s->outs[i], 0, sizeof s->outs[i]);
        ge_ds l = {0};
        rv_nmea_out_label(&l, &c->nmea[i]);
        s->outs[i].label = rv_ds_take(&l, nullptr);
        s->outs[i].state = "listening";
    }
    rv_hub_status_init(&s->hub, "disabled");
    s->source.state = "disabled";
}

void rv_shared_free(rv_shared *s)
{
    rv_fix_tracker_free(&s->fix);
    free(s->link.label);
    free(s->link.last_error);
    rj_free(&s->link.sentences);
    free(s->corr.label);
    free(s->corr.mountpoint);
    free(s->corr.last_error);
    rj_free(&s->corr.types);
    for (size_t i = 0; i < s->n_outs; i++) {
        free(s->outs[i].label);
        free(s->outs[i].address);
        free(s->outs[i].last_error);
    }
    free(s->outs);
    rv_hub_status_free(&s->hub);
    free(s->source.label);
    free(s->source.mountpoint);
    free(s->source.last_error);
    bus_free(&s->nmea);
    bus_free(&s->epochs);
    bus_free(&s->tap);
    bus_free(&s->relay);
}

bool rv_shared_caster_gga(rv_shared *s, ge_ds *out) { return rv_fix_tracker_caster_gga(&s->fix, rv_now_ms(), out); }

static rj oi(rv_oi v) { return v.has ? rj_i64(v.v) : rj_null(); }
static rj os(const char *s) { return s ? rj_str(s) : rj_null(); }

static rj age(rv_oi t, int64_t now)
{
    if (!t.has) return rj_null();
    int64_t d = now - t.v;
    return rj_f64((double)(d > 0 ? d : 0) / 1000.0);
}

rj rv_shared_position(rv_shared *s)
{
    int64_t now = rv_now_ms();
    rv_fix fix = rv_fix_snapshot(&s->fix, now);
    rv_corr_status *c = &s->corr;
    rj o = rj_obj();
    rv_oi upd = {fix.has_updated_ms, fix.updated_ms};
    rj a = age(upd, now);
    double av;
    bool stale = !rj_as_f64(&a, &av) || av > 3.0;
    rj dist = rj_null();
    if (c->has_base && fix.has_lat && fix.has_lon) {
        double h = fix.has_height_ellipsoidal_m ? fix.height_ellipsoidal_m : fix.has_height_msl_m ? fix.height_msl_m : 0.0;
        gc_ecef r = gc_llh_to_ecef((gc_llh){fix.lat, fix.lon, h});
        double d = gc_ecef_distance(r, (gc_ecef){c->base_ecef[0], c->base_ecef[1], c->base_ecef[2]});
        dist = rj_f64(round(d / 10.0) / 100.0);
    }
    rj fr = (fix.has_lat && fix.has_lon)
                ? rl_position_fr(fix.lat, fix.lon, fix.has_height_ellipsoidal_m, fix.height_ellipsoidal_m)
                : rj_null();
    rj_set(&o, "time_ms", rj_i64(now));
    rj_set(&o, "fix", rv_fix_json(&fix));
    rj_set(&o, "fr", fr);
    rj_set(&o, "hub_alerts", rj_clone(&s->hub.alerts));
    rj_set(&o, "operator_message", rj_clone(&s->hub.operator_message));
    rj_set(&o, "age_s", a);
    rj_set(&o, "stale", rj_bool(stale));
    rj_set(&o, "stale_after_s", rj_u64(3));
    rj co = rj_obj();
    rj_set(&co, "state", rj_str(c->state));
    rj_set(&co, "mountpoint", os(c->mountpoint));
    rj_set(&co, "last_frame_age_s", age(c->last_frame_ms, now));
    rj_set(&co, "base_station_id", c->has_base ? rj_u64(c->base_station_id) : rj_null());
    rj_set(&co, "base_distance_km", dist);
    rj_set(&o, "corrections", co);
    rv_fix_free(&fix);
    return o;
}

static rj link_json(const rv_link_status *l)
{
    rj o = rj_obj();
    rj_set(&o, "label", rj_str(l->label));
    rj_set(&o, "state", rj_str(l->state));
    rj_set(&o, "connected_since_ms", oi(l->connected_since_ms));
    rj_set(&o, "sessions", rj_u64(l->sessions));
    rj_set(&o, "bytes_in", rj_u64(l->bytes_in));
    rj_set(&o, "last_data_ms", oi(l->last_data_ms));
    rj d = rj_obj();
    rj_set(&d, "nmea_sentences", rj_u64(l->demux.nmea_sentences));
    rj_set(&d, "bad_checksums", rj_u64(l->demux.bad_checksums));
    rj_set(&d, "malformed", rj_u64(l->demux.malformed));
    rj_set(&d, "ubx_frames", rj_u64(l->demux.ubx_frames));
    rj_set(&d, "rtcm_frames", rj_u64(l->demux.rtcm_frames));
    rj_set(&d, "skipped_bytes", rj_u64(l->demux.skipped_bytes));
    rj_set(&o, "demux", d);
    rj_set(&o, "sentences", rj_clone(&l->sentences));
    rj_set(&o, "last_sentence_ms", oi(l->last_sentence_ms));
    rj_set(&o, "rtcm_frames_written", rj_u64(l->rtcm_frames_written));
    rj_set(&o, "rtcm_bytes_written", rj_u64(l->rtcm_bytes_written));
    rj_set(&o, "last_error", os(l->last_error));
    if (l->has_mavlink) {
        rj m = rj_obj();
        rj_set(&m, "frames", rj_u64(l->mav_frames));
        rj_set(&m, "unknown", rj_u64(l->mav_unknown));
        rj_set(&m, "bad_crc", rj_u64(l->mav_bad_crc));
        rj_set(&m, "dropped_bytes", rj_u64(l->mav_dropped));
        rj_set(&m, "autopilot_system", l->has_autopilot ? rj_u64(l->autopilot_system) : rj_null());
        rj_set(&o, "mavlink", m);
    }
    return o;
}

static rj corr_json(const rv_corr_status *c)
{
    rj o = rj_obj();
    rj_set(&o, "enabled", rj_bool(c->enabled));
    rj_set(&o, "label", os(c->label));
    rj_set(&o, "mountpoint", os(c->mountpoint));
    rj_set(&o, "state", rj_str(c->state));
    rj_set(&o, "sessions", rj_u64(c->sessions));
    rj_set(&o, "connected_since_ms", oi(c->connected_since_ms));
    rj_set(&o, "next_retry_ms", oi(c->next_retry_ms));
    rj_set(&o, "last_error", os(c->last_error));
    rj_set(&o, "conflict_hint", rj_bool(c->conflict_hint));
    rj_set(&o, "bytes_in", rj_u64(c->bytes_in));
    rj_set(&o, "frames_in", rj_u64(c->frames_in));
    rj_set(&o, "crc_errors", rj_u64(c->crc_errors));
    rj_set(&o, "discarded_bytes", rj_u64(c->discarded_bytes));
    rj_set(&o, "frames_forwarded", rj_u64(c->frames_forwarded));
    rj_set(&o, "frames_dropped", rj_u64(c->frames_dropped));
    rj_set(&o, "last_frame_ms", oi(c->last_frame_ms));
    rj_set(&o, "types", rj_clone(&c->types));
    rj_set(&o, "gga_sent", rj_u64(c->gga_sent));
    rj_set(&o, "last_gga_ms", oi(c->last_gga_ms));
    rj_set(&o, "base_station_id", c->has_base ? rj_u64(c->base_station_id) : rj_null());
    return o;
}

static rj out_json(const rv_out_status *x)
{
    rj o = rj_obj();
    rj_set(&o, "label", rj_str(x->label));
    rj_set(&o, "address", os(x->address));
    rj_set(&o, "state", rj_str(x->state));
    rj_set(&o, "clients", rj_u64(x->clients));
    rj_set(&o, "clients_total", rj_u64(x->clients_total));
    rj_set(&o, "clients_refused", rj_u64(x->clients_refused));
    rj_set(&o, "clients_dropped_slow", rj_u64(x->clients_dropped_slow));
    rj_set(&o, "sentences_sent", rj_u64(x->sentences_sent));
    rj_set(&o, "sentences_lost", rj_u64(x->sentences_lost));
    rj_set(&o, "last_error", os(x->last_error));
    return o;
}

static rj source_json(const rv_source_status *x)
{
    rj o = rj_obj();
    rj_set(&o, "enabled", rj_bool(x->enabled));
    rj_set(&o, "label", os(x->label));
    rj_set(&o, "mountpoint", os(x->mountpoint));
    rj_set(&o, "state", rj_str(x->state));
    rj_set(&o, "sessions", rj_u64(x->sessions));
    rj_set(&o, "connected_since_ms", oi(x->connected_since_ms));
    rj_set(&o, "next_retry_ms", oi(x->next_retry_ms));
    rj_set(&o, "last_error", os(x->last_error));
    rj_set(&o, "bytes_out", rj_u64(x->bytes_out));
    rj_set(&o, "chunks_out", rj_u64(x->chunks_out));
    rj_set(&o, "chunks_dropped", rj_u64(x->chunks_dropped));
    rj_set(&o, "last_send_ms", oi(x->last_send_ms));
    return o;
}

static rj osnma_json(const rv_shared *s)
{
    const rv_osnma_report *r = &s->osnma;
    /* Date de réception locale. Un saut de l'horloge civile ne rajeunit pas le rapport. */
    const int64_t expiration_s = 120;
    int64_t age_ms = rv_mono_ms() - s->osnma_received_mono_ms;
    rj o = rj_obj();
    rj_set(&o, "source", rj_str("ubx_sec_osnma"));
    rj_set(&o, "version", rj_u64(RV_OSNMA_VERSION));
    rj_set(&o, "age_s", age_ms >= 0 ? rj_f64((double)age_ms / 1000.0) : rj_null());
    rj_set(&o, "stale", rj_bool(age_ms < 0 || age_ms >= expiration_s * 1000));
    rj_set(&o, "stale_after_s", rj_i64(expiration_s));
    rj_set(&o, "enabled", rj_bool(r->enabled));
    rj_set(&o, "header_authenticated", rj_bool(r->header_authenticated));
    rj_set(&o, "service_status", rj_u64(r->service_status));
    rj_set(&o, "satellites_collecting", rj_u64(r->satellites_collecting));
    rj_set(&o, "satellites_reported", rj_u64(r->satellites_reported));
    rj_set(&o, "satellites_authenticated", rj_u64(r->satellites_authenticated));
    rj_set(&o, "no_data", rj_bool(r->no_data));
    rj_set(&o, "inconsistent_data", rj_bool(r->inconsistent_data));
    return o;
}

rj rv_shared_status(rv_shared *s)
{
    int64_t now = rv_now_ms();
    rv_fix fix = rv_fix_snapshot(&s->fix, now);
    rj o = rj_obj();
    rj_set(&o, "name", rj_str("Rover de RTK Community"));
    rj_set(&o, "version", rj_str(RV_VERSION));
    rj_set(&o, "time_ms", rj_i64(now));
    rj_set(&o, "started_ms", rj_i64(s->started_ms));
    int64_t up = now - s->started_ms;
    rj_set(&o, "uptime_s", rj_i64((up > 0 ? up : 0) / 1000));
    rj_set(&o, "stale_after_s", rj_u64(10));
    rj_set(&o, "receiver", link_json(&s->link));
    if (s->osnma.present) rj_set(&o, "osnma", osnma_json(s));
    rj p = rj_obj();
    rj_set(&p, "valid", rj_bool(fix.valid));
    rj_set(&p, "quality", rj_str(rv_quality_name(fix.quality)));
    rj_set(&p, "age_s", age((rv_oi){fix.has_updated_ms, fix.updated_ms}, now));
    rj_set(&p, "satellites_used", fix.has_satellites_used ? rj_u64(fix.satellites_used) : rj_null());
    rj_set(&o, "position", p);
    rj_set(&o, "corrections", corr_json(&s->corr));
    rj outs = rj_arr();
    for (size_t i = 0; i < s->n_outs; i++) rj_push(&outs, out_json(&s->outs[i]));
    rj_set(&o, "nmea_outputs", outs);
    rj_set(&o, "ntrip_server", source_json(&s->source));
    rj_set(&o, "hub", rv_hub_status_json(&s->hub));
    rv_fix_free(&fix);
    return o;
}

void rv_endpoint_free(rv_endpoint *e)
{
    free(e->host);
    free(e->user);
    if (e->password) {
        OPENSSL_cleanse(e->password, strlen(e->password));
        free(e->password);
    }
    free(e->agent);
    memset(e, 0, sizeof *e);
}

/* ---- Registre ------------------------------------------------------------------------------ */
typedef struct reg {
    void *p;
    rv_dtor dtor;
    struct reg *next;
} reg;

/* Un registre par fil : chaque boucle (un rover du pont Android par fil) a le sien. */
static thread_local reg *g_reg;

void rv_reg(void *p, rv_dtor dtor)
{
    reg *r = rv_xmalloc(sizeof *r);
    *r = (reg){p, dtor, g_reg};
    g_reg = r;
}

void rv_unreg(void *p)
{
    for (reg **pp = &g_reg; *pp; pp = &(*pp)->next)
        if ((*pp)->p == p) {
            reg *d = *pp;
            *pp = d->next;
            free(d);
            return;
        }
}

void rv_reg_free_all(void)
{
    while (g_reg) {
        reg *r = g_reg;
        g_reg = r->next;
        void *p = r->p;
        rv_dtor dt = r->dtor;
        free(r);
        dt(p);
    }
}

/* ---- Réseau commun ------------------------------------------------------------------------- */
void rv_io_error(ge_ds *d, int err)
{
    ge_ds_cat(d, strerror(err));
    ge_ds_cat(d, " (os error ");
    ge_ds_int(d, err, 0, false);
    ge_ds_ch(d, ')');
}

static socklen_t to_native(const rv_sockaddr *a, struct sockaddr_storage *ss)
{
    memset(ss, 0, sizeof *ss);
    if (a->v6) {
        struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)ss;
        s6->sin6_family = AF_INET6;
        s6->sin6_port = htons(a->port);
        memcpy(&s6->sin6_addr, a->a, 16);
        s6->sin6_scope_id = a->scope_id;
        return sizeof *s6;
    }
    struct sockaddr_in *s4 = (struct sockaddr_in *)ss;
    s4->sin_family = AF_INET;
    s4->sin_port = htons(a->port);
    memcpy(&s4->sin_addr, a->a, 4);
    return sizeof *s4;
}

static void from_native(const struct sockaddr *sa, rv_sockaddr *a)
{
    memset(a, 0, sizeof *a);
    if (sa->sa_family == AF_INET6) {
        const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)sa;
        a->v6 = true;
        memcpy(a->a, &s6->sin6_addr, 16);
        a->port = ntohs(s6->sin6_port);
        a->scope_id = s6->sin6_scope_id;
    } else {
        const struct sockaddr_in *s4 = (const struct sockaddr_in *)sa;
        memcpy(a->a, &s4->sin_addr, 4);
        a->port = ntohs(s4->sin_port);
    }
}

int rv_listen_tcp(const char *addr, size_t n, ge_ds *err, ge_ds *bound)
{
    rv_sockaddr a;
    if (!rv_sockaddr_parse(addr, n, &a)) {
        ge_ds_cat(err, "invalid socket address");
        return -1;
    }
    struct sockaddr_storage ss;
    socklen_t sl = to_native(&a, &ss);
    int fd = socket(ss.ss_family, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        rv_io_error(err, errno);
        return -1;
    }
    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(fd, (struct sockaddr *)&ss, sl) < 0 || listen(fd, 1024) < 0) {
        rv_io_error(err, errno);
        close(fd);
        return -1;
    }
    (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    if (bound) rv_local_addr(fd, bound);
    return fd;
}

void rv_local_addr(int fd, ge_ds *out)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    if (getsockname(fd, (struct sockaddr *)&ss, &sl) < 0) return;
    rv_sockaddr a;
    from_native((struct sockaddr *)&ss, &a);
    rv_sockaddr_display(out, &a);
}

/* Connexion asynchrone : adresses résolues essayées dans l'ordre, délai global. */
typedef struct {
    struct event_base *base;
    struct addrinfo *res, *cur;
    int fd;
    struct event *ev, *timer;
    rv_connect_fn cb;
    void *ctx;
    char *timeout_msg;
    int last_err;
} conn;

static void conn_done(conn *c, int fd, const char *err)
{
    if (c->ev) event_free(c->ev);
    if (c->timer) event_free(c->timer);
    if (c->res) freeaddrinfo(c->res);
    rv_connect_fn cb = c->cb;
    void *ctx = c->ctx;
    char *tm = c->timeout_msg;
    rv_unreg(c);
    free(c);
    cb(ctx, fd, err);
    free(tm);
}

static void conn_next(conn *c);

static void conn_dtor(void *p)
{
    conn *c = p;
    if (c->fd >= 0) close(c->fd);
    if (c->ev) event_free(c->ev);
    if (c->timer) event_free(c->timer);
    if (c->res) freeaddrinfo(c->res);
    free(c->timeout_msg);
    free(c);
}

static void conn_ready(evutil_socket_t fd, short what, void *arg)
{
    (void)what;
    conn *c = arg;
    int e = 0;
    socklen_t el = sizeof e;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el) < 0) e = errno;
    event_free(c->ev);
    c->ev = nullptr;
    if (e == 0) {
        int one = 1;
        (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        c->fd = -1;
        conn_done(c, fd, nullptr);
        return;
    }
    close(fd);
    c->fd = -1;
    c->last_err = e;
    c->cur = c->cur->ai_next;
    conn_next(c);
}

static void conn_next(conn *c)
{
    for (; c->cur; c->cur = c->cur->ai_next) {
        int fd = socket(c->cur->ai_family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (fd < 0) {
            c->last_err = errno;
            continue;
        }
        if (connect(fd, c->cur->ai_addr, c->cur->ai_addrlen) == 0 || errno == EINPROGRESS) {
            c->fd = fd;
            c->ev = event_new(c->base, fd, EV_WRITE, conn_ready, c);
            event_add(c->ev, nullptr);
            return;
        }
        c->last_err = errno;
        close(fd);
    }
    ge_ds d = {0};
    if (c->last_err)
        rv_io_error(&d, c->last_err);
    else
        ge_ds_cat(&d, "could not resolve to any address");
    char *m = rv_ds_take(&d, nullptr);
    conn_done(c, -1, m);
    free(m);
}

static void conn_timeout(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    conn *c = arg;
    if (c->fd >= 0) close(c->fd);
    c->fd = -1;
    char *m = rv_xstrndup(c->timeout_msg, strlen(c->timeout_msg));
    conn_done(c, -1, m);
    free(m);
}

void rv_connect(struct event_base *base, const char *hostport, int timeout_ms, const char *timeout_msg, rv_connect_fn cb,
                void *ctx)
{
    conn *c = rv_xmalloc(sizeof *c);
    memset(c, 0, sizeof *c);
    c->base = base;
    c->fd = -1;
    c->cb = cb;
    c->ctx = ctx;
    c->timeout_msg = rv_xstrndup(timeout_msg, strlen(timeout_msg));
    size_t n = strlen(hostport);
    rv_sockaddr a;
    char host[512], port[16];
    if (rv_sockaddr_parse(hostport, n, &a)) {
        if (a.v6)
            inet_ntop(AF_INET6, a.a, host, sizeof host);
        else
            inet_ntop(AF_INET, a.a, host, sizeof host);
        snprintf(port, sizeof port, "%u", a.port);
    } else {
        const char *colon = strrchr(hostport, ':');
        uint64_t p;
        if (!colon) {
            free(c->timeout_msg);
            free(c);
            cb(ctx, -1, "invalid socket address");
            return;
        }
        if (!ge_parse_uint(ge_sv_of(colon + 1, strlen(colon + 1)), 65535, &p)) {
            free(c->timeout_msg);
            free(c);
            cb(ctx, -1, "invalid port value");
            return;
        }
        size_t hl = (size_t)(colon - hostport);
        if (hl >= sizeof host) hl = sizeof host - 1;
        memcpy(host, hostport, hl);
        host[hl] = 0;
        snprintf(port, sizeof port, "%u", (unsigned)p);
    }
    struct addrinfo hints = {0};
    hints.ai_socktype = SOCK_STREAM;
    int r = getaddrinfo(host, port, &hints, &c->res);
    if (r != 0) {
        ge_ds d = {0};
        ge_ds_cat(&d, "failed to lookup address information: ");
        ge_ds_cat(&d, r == EAI_SYSTEM ? strerror(errno) : gai_strerror(r));
        char *m = rv_ds_take(&d, nullptr);
        free(c->timeout_msg);
        free(c);
        cb(ctx, -1, m);
        free(m);
        return;
    }
    c->cur = c->res;
    rv_reg(c, conn_dtor);
    c->timer = evtimer_new(base, conn_timeout, c);
    struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    evtimer_add(c->timer, &tv);
    conn_next(c);
}
