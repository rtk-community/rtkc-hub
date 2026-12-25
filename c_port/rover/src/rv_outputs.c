/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* rover-core : outputs.rs (serveur NMEA TCP, client TCP, UDP), gpsd.rs (serveur) et
 * local_ntrip.rs (NTRIP sur le réseau local). Un client lent (plus de RV_NMEA_QUEUE phrases en
 * attente, ou une écriture bloquée plus de 2 s) est coupé sans retenir les autres. */
#define _POSIX_C_SOURCE 200809L
#include "rover/rv_rt.h"

#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/listener.h>
#include <openssl/crypto.h>

#include "gnss_codec/gc_rs.h"
#include "rover/rv_net.h"

#define WRITE_TIMEOUT_S 2
#define SKY_EVERY_MS 1000
#define MAX_COMMAND 4096

void rv_base64(ge_ds *d, const uint8_t *b, size_t n);

static rv_out_status *out_of(rv_shared *s, size_t idx) { return idx < s->n_outs ? &s->outs[idx] : nullptr; }

static void peer_of(int fd, ge_ds *d)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    if (getpeername(fd, (struct sockaddr *)&ss, &sl) < 0) return;
    char host[64];
    if (ss.ss_family == AF_INET6) {
        struct sockaddr_in6 *a = (struct sockaddr_in6 *)&ss;
        rv_sockaddr x = {.v6 = true, .port = ntohs(a->sin6_port), .scope_id = a->sin6_scope_id};
        memcpy(x.a, &a->sin6_addr, 16);
        rv_sockaddr_display(d, &x);
    } else {
        struct sockaddr_in *a = (struct sockaddr_in *)&ss;
        rv_sockaddr x = {.port = ntohs(a->sin_port)};
        memcpy(x.a, &a->sin_addr, 4);
        rv_sockaddr_display(d, &x);
    }
    (void)host;
}

static void nodelay(int fd)
{
    int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
}

/* ---- Serveur NMEA TCP et serveur gpsd --------------------------------------------------- */
typedef struct srv srv;
struct srv {
    rv_shared *s;
    size_t idx;
    uint64_t max_clients;
    bool gpsd;
    struct evconnlistener *l;
};

typedef struct {
    srv *v;
    struct bufferevent *bev;
    rv_sub *nmea_sub, *epoch_sub;
    size_t pending;
    bool closing;
    /* gpsd */
    rv_watch watch;
    ge_ds cmd;
    bool has_last_sky;
    int64_t last_sky_ms;
} cli;

static void cli_end(cli *c, bool slow)
{
    if (c->closing) return;
    c->closing = true;
    rv_unreg(c);
    rv_shared *s = c->v->s;
    if (c->nmea_sub) rv_bus_remove(&s->nmea, c->nmea_sub);
    if (c->epoch_sub) rv_bus_remove(&s->epochs, c->epoch_sub);
    rv_out_status *o = out_of(s, c->v->idx);
    if (o) {
        if (o->clients) o->clients--;
        if (slow) o->clients_dropped_slow++;
    }
    bufferevent_free(c->bev);
    ge_ds_free(&c->cmd);
    free(c);
}

static void cli_send(cli *c, const void *p, size_t n)
{
    bufferevent_write(c->bev, p, n);
    c->pending++;
}

static void cli_written(struct bufferevent *bev, void *arg)
{
    (void)bev;
    ((cli *)arg)->pending = 0;
}

static void cli_event(struct bufferevent *bev, short what, void *arg)
{
    (void)bev;
    cli *c = arg;
    if (what & BEV_EVENT_TIMEOUT && what & BEV_EVENT_WRITING)
        cli_end(c, true);
    else if (what & (BEV_EVENT_EOF | BEV_EVENT_ERROR))
        cli_end(c, false);
}

static void nmea_msg(void *arg, const uint8_t *p, size_t n)
{
    cli *c = arg;
    if (c->closing) return;
    if (c->v->gpsd && !(c->watch.enable && c->watch.nmea)) return;
    if (c->pending >= RV_NMEA_QUEUE) {
        cli_end(c, true);
        return;
    }
    cli_send(c, p, n);
    rv_out_status *o = out_of(c->v->s, c->v->idx);
    if (o) o->sentences_sent++;
}

static void tcp_read(struct bufferevent *bev, void *arg)
{
    (void)arg;
    struct evbuffer *in = bufferevent_get_input(bev);
    evbuffer_drain(in, evbuffer_get_length(in));
}

static void send_line([[maybe_unused]] cli *c, ge_ds *out, rj *v)
{
    rj_write(out, v);
    ge_ds_cat(out, "\r\n");
    rj_free(v);
}

static rv_fix position_gpsd(const rv_shared *s, int64_t now)
{
    rv_fix f = rv_fix_snapshot(&s->fix, now);
    rv_gpsd_actualiser_validite(&f, now);
    return f;
}

static void gpsd_read(struct bufferevent *bev, void *arg)
{
    cli *c = arg;
    rv_shared *s = c->v->s;
    struct evbuffer *in = bufferevent_get_input(bev);
    uint8_t buf[1024];
    int n;
    while (!c->closing && (n = evbuffer_remove(in, buf, sizeof buf)) > 0) {
        size_t cap = 3 * (size_t)n + 1, ol;
        char *u = rv_xmalloc(cap);
        if (gc_utf8_lossy(buf, (size_t)n, u, cap, &ol) != GC_OK) ol = 0;
        ge_ds_catn(&c->cmd, u, ol);
        free(u);
        if (c->cmd.len > MAX_COMMAND) {
            cli_end(c, false);
            return;
        }
        rv_cmd *cmds;
        size_t m = rv_take_commands(&c->cmd, &cmds);
        for (size_t i = 0; i < m; i++) {
            ge_ds out = {0};
            rj v;
            switch (cmds[i].k) {
            case RV_CMD_WATCH:
                rv_watch_apply(&c->watch, &cmds[i].args);
                v = rv_gpsd_devices(rv_shared_has_position(s), rv_now_ms());
                send_line(c, &out, &v);
                v = rv_watch_json(c->watch);
                send_line(c, &out, &v);
                break;
            case RV_CMD_POLL: {
                int64_t now = rv_now_ms();
                rv_fix f = position_gpsd(s, now);
                rj o = rj_obj();
                rj_set(&o, "class", rj_str("POLL"));
                ge_ds t = {0};
                rv_iso_from_ms(&t, rv_now_ms());
                rj_setn(&o, "time", 4, rj_strn(t.s, t.len));
                ge_ds_free(&t);
                rj_set(&o, "active", rj_u64(rv_shared_has_position(s) ? 1 : 0));
                rj tpv = rj_arr();
                rj_push(&tpv, rv_gpsd_tpv(&f));
                rj_set(&o, "tpv", tpv);
                rj sky = rj_arr(), sk;
                if (rv_gpsd_sky(&f, &sk)) rj_push(&sky, sk);
                rj_set(&o, "sky", sky);
                rv_fix_free(&f);
                send_line(c, &out, &o);
                break;
            }
            case RV_CMD_VERSION:
                v = rv_gpsd_version();
                send_line(c, &out, &v);
                break;
            case RV_CMD_DEVICES:
                v = rv_gpsd_devices(rv_shared_has_position(s), rv_now_ms());
                send_line(c, &out, &v);
                break;
            case RV_CMD_UNKNOWN: {
                rj o = rj_obj();
                rj_set(&o, "class", rj_str("ERROR"));
                ge_ds t = {0};
                ge_ds_cat(&t, "Unrecognized request '");
                ge_ds_cat(&t, cmds[i].name);
                ge_ds_ch(&t, '\'');
                rj_set(&o, "message", rj_strn(t.s, t.len));
                ge_ds_free(&t);
                send_line(c, &out, &o);
                break;
            }
            }
            cli_send(c, out.s, out.len);
            ge_ds_free(&out);
        }
        rv_cmds_free(cmds, m);
    }
}

static void gpsd_epoch(void *arg)
{
    cli *c = arg;
    if (c->closing || !(c->watch.enable && c->watch.json)) return;
    rv_shared *s = c->v->s;
    int64_t now = rv_now_ms();
    rv_fix f = position_gpsd(s, now);
    ge_ds out = {0};
    rj v = rv_gpsd_tpv(&f);
    send_line(c, &out, &v);
    if (!c->has_last_sky || now - c->last_sky_ms >= SKY_EVERY_MS) {
        rj sk;
        if (rv_gpsd_sky(&f, &sk)) {
            send_line(c, &out, &sk);
            c->has_last_sky = true;
            c->last_sky_ms = now;
        }
    }
    rv_fix_free(&f);
    cli_send(c, out.s, out.len);
    ge_ds_free(&out);
    rv_out_status *o = out_of(s, c->v->idx);
    if (o) o->sentences_sent++;
}

static void cli_dtor(void *p) { cli_end(p, false); }

static void srv_dtor(void *p)
{
    srv *v = p;
    evconnlistener_free(v->l);
    free(v);
}

static void srv_accept(struct evconnlistener *l, evutil_socket_t fd, struct sockaddr *sa, int sl, void *arg)
{
    (void)l;
    (void)sa;
    (void)sl;
    srv *v = arg;
    rv_out_status *o = out_of(v->s, v->idx);
    if (!o || o->clients >= v->max_clients) {
        if (o) o->clients_refused++;
        close(fd);
        return;
    }
    o->clients++;
    o->clients_total++;
    ge_ds p = {0};
    peer_of(fd, &p);
    rv_log(RV_DEBUG, v->gpsd ? "rover_core::gpsd" : "rover_core::outputs", "%s : client %s", v->gpsd ? "gpsd" : "nmea tcp",
           p.s ? p.s : "");
    ge_ds_free(&p);
    nodelay(fd);
    cli *c = rv_xmalloc(sizeof *c);
    memset(c, 0, sizeof *c);
    c->v = v;
    c->bev = bufferevent_socket_new(v->s->base, fd, BEV_OPT_CLOSE_ON_FREE);
    bufferevent_setcb(c->bev, v->gpsd ? gpsd_read : tcp_read, cli_written, cli_event, c);
    struct timeval wt = {WRITE_TIMEOUT_S, 0};
    bufferevent_set_timeouts(c->bev, nullptr, &wt);
    bufferevent_enable(c->bev, EV_READ | EV_WRITE);
    rv_reg(c, cli_dtor);
    c->nmea_sub = rv_bus_add(&v->s->nmea, nmea_msg, nullptr, c);
    if (v->gpsd) {
        c->epoch_sub = rv_bus_add(&v->s->epochs, nullptr, gpsd_epoch, c);
        ge_ds out = {0};
        rj ver = rv_gpsd_version();
        send_line(c, &out, &ver);
        cli_send(c, out.s, out.len);
        ge_ds_free(&out);
    }
}

static void srv_error(struct evconnlistener *l, void *arg)
{
    (void)l;
    srv *v = arg;
    rv_out_status *o = out_of(v->s, v->idx);
    ge_ds d = {0};
    rv_io_error(&d, EVUTIL_SOCKET_ERROR());
    if (o) {
        free(o->last_error);
        o->last_error = rv_ds_take(&d, nullptr);
    } else
        ge_ds_free(&d);
}

static void srv_start(rv_shared *s, size_t idx, int fd, uint64_t max_clients, bool gpsd)
{
    srv *v = rv_xmalloc(sizeof *v);
    *v = (srv){s, idx, max_clients, gpsd, nullptr};
    v->l = evconnlistener_new(s->base, srv_accept, v, LEV_OPT_CLOSE_ON_FREE, -1, fd);
    evconnlistener_set_error_cb(v->l, srv_error);
    rv_reg(v, srv_dtor);
    if (gpsd) {
        rv_out_status *o = out_of(s, idx);
        if (o) o->state = "listening";
    }
}

void rv_tcp_server_start(rv_shared *s, size_t idx, int fd, uint64_t max_clients) { srv_start(s, idx, fd, max_clients, false); }
void rv_gpsd_server_start(rv_shared *s, size_t idx, int fd, uint64_t max_clients) { srv_start(s, idx, fd, max_clients, true); }

/* ---- Client NMEA TCP ------------------------------------------------------------------------ */
typedef struct {
    rv_shared *s;
    size_t idx;
    char *address;
    int wait_s;
    struct bufferevent *bev;
    rv_sub *sub;
    struct event *timer;
    size_t pending;
} tcl;

static void tcl_open(tcl *t);

static void tcl_retry(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    tcl_open(arg);
}

static void tcl_sleep(tcl *t)
{
    struct timeval tv = {t->wait_s, 0};
    evtimer_add(t->timer, &tv);
    t->wait_s = t->wait_s * 2 < 30 ? t->wait_s * 2 : 30;
}

static void tcl_end(tcl *t, const char *msg)
{
    if (t->sub) rv_bus_remove(&t->s->nmea, t->sub);
    t->sub = nullptr;
    if (t->bev) bufferevent_free(t->bev);
    t->bev = nullptr;
    rv_out_status *o = out_of(t->s, t->idx);
    if (o) {
        o->state = "error";
        o->clients = 0;
        rv_set_str(&o->last_error, msg);
    }
    tcl_sleep(t);
}

static void tcl_msg(void *arg, const uint8_t *p, size_t n)
{
    tcl *t = arg;
    if (!t->bev) return;
    if (t->pending >= RV_NMEA_QUEUE) {
        rv_out_status *o = out_of(t->s, t->idx);
        if (o) o->sentences_lost++;
        return;
    }
    bufferevent_write(t->bev, p, n);
    t->pending++;
    rv_out_status *o = out_of(t->s, t->idx);
    if (o) o->sentences_sent++;
}

static void tcl_written(struct bufferevent *bev, void *arg)
{
    (void)bev;
    ((tcl *)arg)->pending = 0;
}

static void tcl_event(struct bufferevent *bev, short what, void *arg)
{
    (void)bev;
    tcl *t = arg;
    if (what & BEV_EVENT_TIMEOUT)
        tcl_end(t, "écriture : délai dépassé");
    else if (what & BEV_EVENT_ERROR) {
        ge_ds d = {0};
        rv_io_error(&d, EVUTIL_SOCKET_ERROR() ? EVUTIL_SOCKET_ERROR() : EPIPE);
        char *m = rv_ds_take(&d, nullptr);
        tcl_end(t, m);
        free(m);
    }
}

static void tcl_connected(void *arg, int fd, const char *err)
{
    tcl *t = arg;
    rv_out_status *o = out_of(t->s, t->idx);
    if (fd < 0) {
        if (o) {
            o->state = "error";
            rv_set_str(&o->last_error, err);
        }
        tcl_sleep(t);
        return;
    }
    t->wait_s = 2;
    if (o) {
        o->state = "sending";
        o->clients = 1;
        o->clients_total++;
    }
    t->bev = bufferevent_socket_new(t->s->base, fd, BEV_OPT_CLOSE_ON_FREE);
    bufferevent_setcb(t->bev, nullptr, tcl_written, tcl_event, t);
    struct timeval wt = {WRITE_TIMEOUT_S, 0};
    bufferevent_set_timeouts(t->bev, nullptr, &wt);
    bufferevent_enable(t->bev, EV_WRITE);
    t->pending = 0;
    t->sub = rv_bus_add(&t->s->nmea, tcl_msg, nullptr, t);
}

static void tcl_open(tcl *t)
{
    rv_out_status *o = out_of(t->s, t->idx);
    if (o) o->state = "connecting";
    rv_connect(t->s->base, t->address, 10000, "connexion : délai dépassé", tcl_connected, t);
}

static void tcl_dtor(void *p)
{
    tcl *t = p;
    if (t->bev) bufferevent_free(t->bev);
    event_free(t->timer);
    free(t->address);
    free(t);
}

void rv_tcp_client_start(rv_shared *s, size_t idx, const char *address)
{
    tcl *t = rv_xmalloc(sizeof *t);
    memset(t, 0, sizeof *t);
    t->s = s;
    t->idx = idx;
    t->address = rv_xstrndup(address, strlen(address));
    t->wait_s = 2;
    t->timer = evtimer_new(s->base, tcl_retry, t);
    rv_reg(t, tcl_dtor);
    tcl_open(t);
}

/* ---- UDP ---------------------------------------------------------------------------------------- */
typedef struct {
    rv_shared *s;
    size_t idx;
    int fd;
    struct sockaddr_storage target;
    socklen_t tl;
} udp_t;

static void udp_msg(void *arg, const uint8_t *p, size_t n)
{
    udp_t *u = arg;
    rv_out_status *o = out_of(u->s, u->idx);
    if (sendto(u->fd, p, n, MSG_DONTWAIT, (struct sockaddr *)&u->target, u->tl) >= 0) {
        if (o) o->sentences_sent++;
    } else if (o) {
        o->sentences_lost++;
        ge_ds d = {0};
        rv_io_error(&d, errno);
        free(o->last_error);
        o->last_error = rv_ds_take(&d, nullptr);
    }
}

static void udp_dtor(void *p)
{
    udp_t *u = p;
    close(u->fd);
    free(u);
}

void rv_udp_sender_start(rv_shared *s, size_t idx, int fd, const void *target, unsigned tl)
{
    udp_t *u = rv_xmalloc(sizeof *u);
    memset(u, 0, sizeof *u);
    u->s = s;
    u->idx = idx;
    u->fd = fd;
    memcpy(&u->target, target, tl);
    u->tl = tl;
    rv_out_status *o = out_of(s, idx);
    if (o) o->state = "sending";
    rv_reg(u, udp_dtor);
    rv_bus_add(&s->nmea, udp_msg, nullptr, u);
}

/* ---- NTRIP local ---------------------------------------------------------------------------- */
typedef struct {
    rv_shared *s;
    char *mount, *password;
    uint64_t max_clients, clients;
    struct evconnlistener *l;
} lnt;

typedef struct {
    lnt *v;
    struct bufferevent *bev;
    rv_sub *sub;
    ge_ds req;
    bool streaming, closing, replied;
    /* trames reçues avant « ICY 200 OK » (canal de 64) */
    uint8_t **q;
    size_t *qn, nq;
    struct event *deadline;
} lcli;

static void lcli_end(lcli *c, const char *why)
{
    if (c->closing) return;
    c->closing = true;
    rv_unreg(c);
    if (why) rv_log(RV_DEBUG, "rover_core::local_ntrip", "ntrip local : %s", why);
    if (c->sub) rv_bus_remove(&c->v->s->relay, c->sub);
    if (c->deadline) event_free(c->deadline);
    for (size_t i = 0; i < c->nq; i++) free(c->q[i]);
    free(c->q);
    free(c->qn);
    if (c->req.s) OPENSSL_cleanse(c->req.s, c->req.len);
    ge_ds_free(&c->req);
    c->v->clients--;
    bufferevent_free(c->bev);
    free(c);
}

static void lcli_frame(void *arg, const uint8_t *p, size_t n)
{
    lcli *c = arg;
    if (c->closing) return;
    if (c->streaming) {
        bufferevent_write(c->bev, p, n);
        return;
    }
    if (c->nq == RV_RELAY_QUEUE) {
        free(c->q[0]);
        memmove(c->q, c->q + 1, (c->nq - 1) * sizeof *c->q);
        memmove(c->qn, c->qn + 1, (c->nq - 1) * sizeof *c->qn);
        c->nq--;
    }
    c->q[c->nq] = rv_xmalloc(n);
    memcpy(c->q[c->nq], p, n);
    c->qn[c->nq++] = n;
}

static bool constant_eq(const char *a, size_t an, const char *b, size_t bn)
{
    size_t diff = an ^ bn, n = an > bn ? an : bn;
    for (size_t i = 0; i < n; i++) {
        unsigned char x = i < an ? (unsigned char)a[i] : 0, y = i < bn ? (unsigned char)b[i] : 0;
        diff |= (size_t)(x ^ y);
    }
    return diff == 0;
}

static bool autorise(const char *demande, size_t dn, const char *password)
{
    ge_ds up = {0}, att = {0};
    ge_ds_cat(&up, "rover:");
    ge_ds_cat(&up, password);
    ge_ds_cat(&att, "Basic ");
    rv_base64(&att, (const uint8_t *)up.s, up.len);
    OPENSSL_cleanse(up.s, up.len);
    ge_ds_free(&up);
    bool vu = false;
    ge_lines it;
    ge_lines_init(&it, demande, dn);
    ge_sv l;
    while (ge_lines_next(&it, &l)) {
        const char *colon = memchr(l.p, ':', l.n);
        ge_sv nom = ge_sv_trim(colon ? (ge_sv){l.p, (size_t)(colon - l.p)} : l);
        ge_sv val = ge_sv_trim(colon ? (ge_sv){colon + 1, l.n - (size_t)(colon - l.p) - 1} : (ge_sv){"", 0});
        bool bon_nom = ge_sv_eq_ignore_ascii_case(nom, ge_sv_cstr("Authorization"));
        bool bon_jeton = constant_eq(val.p, val.n, att.s, att.len);
        vu |= bon_nom && bon_jeton;
    }
    OPENSSL_cleanse(att.s, att.len);
    ge_ds_free(&att);
    return vu;
}

static void lcli_reply(lcli *c, const char *txt, bool stream)
{
    c->replied = true;
    bufferevent_write(c->bev, txt, strlen(txt));
    if (!stream) {
        /* fermeture après l'envoi */
        bufferevent_disable(c->bev, EV_READ);
        c->streaming = false;
        c->closing = false;
        return;
    }
    c->streaming = true;
    for (size_t i = 0; i < c->nq; i++) {
        bufferevent_write(c->bev, c->q[i], c->qn[i]);
        free(c->q[i]);
    }
    c->nq = 0;
}

static bool contains_crlf2(const ge_ds *d)
{
    for (size_t i = 0; i + 4 <= d->len; i++)
        if (memcmp(d->s + i, "\r\n\r\n", 4) == 0) return true;
    return false;
}

static void lcli_written(struct bufferevent *bev, void *arg);

static void lcli_read(struct bufferevent *bev, void *arg)
{
    lcli *c = arg;
    struct evbuffer *in = bufferevent_get_input(bev);
    if (c->streaming || c->req.len >= 4096 || contains_crlf2(&c->req)) {
        evbuffer_drain(in, evbuffer_get_length(in));
        return;
    }
    while (c->req.len < 4096 && !contains_crlf2(&c->req)) {
        uint8_t b[256];
        int n = evbuffer_remove(in, b, sizeof b);
        if (n <= 0) return;
        ge_ds_catn(&c->req, (const char *)b, (size_t)n);
    }
    evbuffer_drain(in, evbuffer_get_length(in));
    event_del(c->deadline);
    if (!ge_utf8_valid(c->req.s, c->req.len)) {
        lcli_end(c, "requête NTRIP illisible");
        return;
    }
    lnt *v = c->v;
    if (v->password && !autorise(c->req.s, c->req.len, v->password)) {
        lcli_reply(c, "HTTP/1.1 401 Unauthorized\r\n\r\n", false);
        bufferevent_setcb(c->bev, nullptr, lcli_written, nullptr, c);
        return;
    }
    ge_lines it;
    ge_lines_init(&it, c->req.s, c->req.len);
    ge_sv first = {"", 0};
    (void)ge_lines_next(&it, &first);
    ge_ws_iter w = ge_ws(first);
    ge_sv tok = {"", 0}, path = {"", 0};
    if (ge_ws_next(&w, &tok) && ge_ws_next(&w, &tok)) path = tok;
    const char *q = memchr(path.p, '?', path.n);
    if (q) path.n = (size_t)(q - path.p);
    bool ok = path.n == strlen(v->mount) + 1 && path.p[0] == '/' && memcmp(path.p + 1, v->mount, path.n - 1) == 0;
    if (!ok) {
        ge_ds t = {0};
        ge_ds_cat(&t, "SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\nSTR;");
        ge_ds_cat(&t, v->mount);
        ge_ds_cat(&t, ";local;RTCM 3;0;FRA;0;0;1;0;none;B;N;\r\nENDSOURCETABLE\r\n");
        char *m = rv_ds_take(&t, nullptr);
        lcli_reply(c, m, false);
        free(m);
        bufferevent_setcb(c->bev, nullptr, lcli_written, nullptr, c);
        return;
    }
    lcli_reply(c, "ICY 200 OK\r\n\r\n", true);
}

static void lcli_written(struct bufferevent *bev, void *arg)
{
    (void)bev;
    lcli *c = arg;
    if (c->replied && !c->streaming) lcli_end(c, nullptr);
}

static void lcli_event(struct bufferevent *bev, short what, void *arg)
{
    (void)bev;
    lcli *c = arg;
    if (what & BEV_EVENT_TIMEOUT)
        lcli_end(c, "écriture NTRIP trop lente");
    else if (what & BEV_EVENT_EOF) {
        /* Après la requête, le Rust ne lit plus : la fin de lecture n'est pas vue. */
        if (!c->replied) lcli_end(c, "requête NTRIP coupée");
    }
    else if (what & BEV_EVENT_ERROR)
        lcli_end(c, "erreur de connexion");
}

static void lcli_slow(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    lcli_end(arg, "requête NTRIP trop lente");
}

static void lcli_dtor(void *p) { lcli_end(p, nullptr); }

static void lnt_dtor(void *p)
{
    lnt *v = p;
    evconnlistener_free(v->l);
    free(v->mount);
    if (v->password) {
        OPENSSL_cleanse(v->password, strlen(v->password));
        free(v->password);
    }
    free(v);
}

static void lnt_accept(struct evconnlistener *l, evutil_socket_t fd, struct sockaddr *sa, int sl, void *arg)
{
    (void)l;
    (void)sa;
    (void)sl;
    lnt *v = arg;
    ge_ds p = {0};
    peer_of(fd, &p);
    if (v->clients >= v->max_clients) {
        rv_log(RV_DEBUG, "rover_core::local_ntrip", "ntrip local : trop de clients, %s refusé", p.s ? p.s : "");
        ge_ds_free(&p);
        close(fd);
        return;
    }
    v->clients++;
    rv_log(RV_INFO, "rover_core::local_ntrip", "ntrip local : %s", p.s ? p.s : "");
    ge_ds_free(&p);
    lcli *c = rv_xmalloc(sizeof *c);
    memset(c, 0, sizeof *c);
    c->v = v;
    c->q = rv_xmalloc(RV_RELAY_QUEUE * sizeof *c->q);
    c->qn = rv_xmalloc(RV_RELAY_QUEUE * sizeof *c->qn);
    c->bev = bufferevent_socket_new(v->s->base, fd, BEV_OPT_CLOSE_ON_FREE);
    bufferevent_setcb(c->bev, lcli_read, lcli_written, lcli_event, c);
    struct timeval wt = {WRITE_TIMEOUT_S, 0};
    bufferevent_set_timeouts(c->bev, nullptr, &wt);
    bufferevent_enable(c->bev, EV_READ | EV_WRITE);
    rv_reg(c, lcli_dtor);
    c->sub = rv_bus_add(&v->s->relay, lcli_frame, nullptr, c);
    c->deadline = evtimer_new(v->s->base, lcli_slow, c);
    struct timeval five = {5, 0};
    evtimer_add(c->deadline, &five);
}

void rv_local_ntrip_start(rv_shared *s, int fd, const char *mount, uint64_t max_clients, const char *password)
{
    lnt *v = rv_xmalloc(sizeof *v);
    memset(v, 0, sizeof *v);
    v->s = s;
    v->mount = rv_xstrndup(mount, strlen(mount));
    v->password = password ? rv_xstrndup(password, strlen(password)) : nullptr;
    v->max_clients = max_clients;
    v->l = evconnlistener_new(s->base, lnt_accept, v, LEV_OPT_CLOSE_ON_FREE, -1, fd);
    rv_reg(v, lnt_dtor);
}
