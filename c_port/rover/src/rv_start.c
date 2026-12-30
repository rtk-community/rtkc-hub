/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* rover-core : lib.rs (`start_with_connector`, `run`) : toutes les écoutes ouvertes avant de
 * lancer quoi que ce soit, puis les tâches ; arrêt sur SIGINT (Ctrl-C). */
#define _POSIX_C_SOURCE 200809L
#include "rover/rv_rt.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <event2/event.h>
#include <openssl/crypto.h>

#include "rover/rl_releve.h"
#include "rover/rv_net.h"

/* Dossier du fichier de configuration (`Path::parent`, « . » à défaut). */
static char *parent_dir(const char *path)
{
    size_t n = strlen(path);
    while (n > 1 && path[n - 1] == '/') n--;
    if (n == 0 || (n == 1 && path[0] == '/')) return rv_xstrndup(".", 1);
    size_t k = n;
    while (k > 0 && path[k - 1] != '/') k--;
    if (k == 0) return rv_xstrndup("", 0);
    size_t e = k - 1;
    while (e > 0 && path[e - 1] == '/') e--;
    if (e == 0) return rv_xstrndup("/", 1);
    return rv_xstrndup(path, e);
}

char *rv_parent_dir(const char *path);
char *rv_parent_dir(const char *path) { return parent_dir(path); }

static bool fail_ctx(ge_ds *err, const char *ctx, const char *listen, size_t ln, const ge_ds *cause)
{
    ge_ds_cat(err, ctx);
    ge_ds_catn(err, listen, ln);
    ge_ds_cat(err, RV_SEP);
    ge_ds_catn(err, cause->s ? cause->s : "", cause->len);
    return false;
}

static bool endpoint_of(rv_endpoint *ep, const char *host, size_t hn, uint16_t port, bool tls, const rv_ostr *user,
                        const rv_ostr *pf, const rv_ostr *pe, const char *base, bool required, ge_ds *err)
{
    memset(ep, 0, sizeof *ep);
    ep->host = rv_xstrndup(host, hn);
    ep->port = port;
    ep->tls = tls;
    ep->agent = rv_xstrndup(RV_AGENT, strlen(RV_AGENT));
    bool has;
    ge_ds v = {0};
    if (!rv_secret_load(pf, pe, base, &has, &v, err)) return false;
    if (!has && required) {
        ge_ds_cat(err, "serveur ntrip : mot de passe de la source introuvable");
        return false;
    }
    if (has) {
        ep->has_user = true;
        ep->user = user->has ? rv_xstrndup(user->s, user->n) : rv_xstrndup("", 0);
        ep->has_password = true;
        ep->password = rv_xstrndup(v.s ? v.s : "", v.len);
    }
    if (v.s) OPENSSL_cleanse(v.s, v.len);
    ge_ds_free(&v);
    return true;
}

struct rv_rover {
    struct event_base *base;
    rv_shared s;
    char **nmea_addrs;
    size_t n_nmea_addrs;
    bool has_api;
    char *api_addr;
    const char *offered; /* libellé d'une liaison fournie par la plateforme (OfferedLinks) */
};
typedef struct rv_rover rover_t;

/* Ce que le démarrage a pris et pas encore confié à une tâche : rendu si une étape échoue. */
typedef struct {
    rv_endpoint nep, sep; /* corrections, source */
    int *fds;             /* sorties NMEA, -1 : aucune */
    int api_fd;
} prises_t;

static bool start_steps(rover_t *r, const rv_config *c, const char *base, ge_ds *err, prises_t *pr)
{
    if (!rv_config_validate(c, err)) return false;
    if (c->has_ntrip && !endpoint_of(&pr->nep, c->ntrip.host, c->ntrip.host_n, c->ntrip.port, c->ntrip.tls, &c->ntrip.user,
                                     &c->ntrip.password_file, &c->ntrip.password_env, base, false, err))
        return false;
    if (c->has_ntrip_server &&
        !endpoint_of(&pr->sep, c->ntrip_server.host, c->ntrip_server.host_n, c->ntrip_server.port, c->ntrip_server.tls,
                     &c->ntrip_server.user, &c->ntrip_server.password_file, &c->ntrip_server.password_env, base, true, err))
        return false;
    ge_ds cl = {0}, nl = {0};
    if (r->offered)
        ge_ds_cat(&cl, r->offered);
    else
        rv_connector_label(&cl, &c->receiver);
    char *corr_label = nullptr, *corr_mount = nullptr;
    if (c->has_ntrip) {
        rv_ntrip_label(&nl, &c->ntrip);
        corr_label = rv_ds_take(&nl, nullptr);
        corr_mount = rv_xstrndup(c->ntrip.mountpoint, c->ntrip.mountpoint_n);
    }
    rv_shared_init(&r->s, r->base, cl.s ? cl.s : "", corr_label, corr_mount, c);
    ge_ds_free(&cl);
    free(corr_label);
    free(corr_mount);
    rv_shared *s = &r->s;
    /* Écoutes et sockets, dans l'ordre de la configuration. */
    int *fds = pr->fds = rv_xmalloc((c->n_nmea + 1) * sizeof *fds);
    for (size_t i = 0; i < c->n_nmea; i++) fds[i] = -1;
    for (size_t i = 0; i < c->n_nmea; i++) {
        const rv_nmea_out *o = &c->nmea[i];
        ge_ds e = {0}, bound = {0};
        if (o->kind == RV_OUT_TCP_SERVER || o->kind == RV_OUT_GPSD) {
            fds[i] = rv_listen_tcp(o->listen, o->listen_n, &e, &bound);
            if (fds[i] < 0) {
                fail_ctx(err, o->kind == RV_OUT_GPSD ? "écoute gpsd sur " : "écoute NMEA TCP sur ", o->listen, o->listen_n, &e);
                ge_ds_free(&e);
                return false;
            }
            r->nmea_addrs = rv_xrealloc(r->nmea_addrs, (r->n_nmea_addrs + 1) * sizeof *r->nmea_addrs);
            r->nmea_addrs[r->n_nmea_addrs++] = rv_xstrndup(bound.s ? bound.s : "", bound.len);
            s->outs[i].address = rv_ds_take(&bound, nullptr);
        } else if (o->kind == RV_OUT_TCP_CLIENT) {
            s->outs[i].state = "connecting";
        } else {
            rv_sockaddr t;
            (void)rv_sockaddr_parse(o->listen, o->listen_n, &t);
            const char *bind_s;
            size_t bind_n;
            if (o->bind.has) {
                bind_s = o->bind.s;
                bind_n = o->bind.n;
            } else if (rv_ip_is_loopback(&t)) {
                bind_s = "127.0.0.1:0";
                bind_n = 11;
            } else if (t.v6) {
                bind_s = "[::]:0";
                bind_n = 6;
            } else {
                bind_s = "0.0.0.0:0";
                bind_n = 9;
            }
            rv_sockaddr b;
            int fd = -1;
            if (rv_sockaddr_parse(bind_s, bind_n, &b)) {
                struct sockaddr_storage ss = {0};
                socklen_t sl;
                if (b.v6) {
                    struct sockaddr_in6 *a6 = (struct sockaddr_in6 *)&ss;
                    a6->sin6_family = AF_INET6;
                    a6->sin6_port = htons(b.port);
                    memcpy(&a6->sin6_addr, b.a, 16);
                    sl = sizeof *a6;
                } else {
                    struct sockaddr_in *a4 = (struct sockaddr_in *)&ss;
                    a4->sin_family = AF_INET;
                    a4->sin_port = htons(b.port);
                    memcpy(&a4->sin_addr, b.a, 4);
                    sl = sizeof *a4;
                }
                fd = socket(ss.ss_family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
                if (fd >= 0 && bind(fd, (struct sockaddr *)&ss, sl) < 0) {
                    int er = errno;
                    close(fd);
                    fd = -1;
                    errno = er;
                }
                if (fd < 0) rv_io_error(&e, errno);
            } else
                ge_ds_cat(&e, "invalid socket address");
            if (fd < 0) {
                fail_ctx(err, "socket UDP sur ", bind_s, bind_n, &e);
                ge_ds_free(&e);
                return false;
            }
            if (!t.v6 && t.a[3] == 255) {
                int one = 1;
                (void)setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
            }
            rv_local_addr(fd, &bound);
            s->outs[i].address = rv_ds_take(&bound, nullptr);
            fds[i] = fd;
        }
    }
    if (c->api.enabled) {
        ge_ds e = {0}, bound = {0};
        pr->api_fd = rv_listen_tcp(c->api.listen, c->api.listen_n, &e, &bound);
        if (pr->api_fd < 0) {
            fail_ctx(err, "écoute de l'API locale sur ", c->api.listen, c->api.listen_n, &e);
            ge_ds_free(&e);
            return false;
        }
        r->has_api = true;
        r->api_addr = rv_ds_take(&bound, nullptr);
    }
    /* Tâches */
    for (size_t i = 0; i < c->n_nmea; i++) {
        const rv_nmea_out *o = &c->nmea[i];
        switch (o->kind) {
        case RV_OUT_TCP_SERVER: rv_tcp_server_start(s, i, fds[i], o->max_clients); break;
        case RV_OUT_GPSD: rv_gpsd_server_start(s, i, fds[i], o->max_clients); break;
        case RV_OUT_TCP_CLIENT: {
            char *a = rv_xstrndup(o->listen, o->listen_n);
            rv_tcp_client_start(s, i, a);
            free(a);
            break;
        }
        case RV_OUT_UDP: {
            rv_sockaddr t;
            (void)rv_sockaddr_parse(o->listen, o->listen_n, &t);
            struct sockaddr_storage ss = {0};
            socklen_t sl;
            if (t.v6) {
                struct sockaddr_in6 *a6 = (struct sockaddr_in6 *)&ss;
                a6->sin6_family = AF_INET6;
                a6->sin6_port = htons(t.port);
                memcpy(&a6->sin6_addr, t.a, 16);
                a6->sin6_scope_id = t.scope_id;
                sl = sizeof *a6;
            } else {
                struct sockaddr_in *a4 = (struct sockaddr_in *)&ss;
                a4->sin_family = AF_INET;
                a4->sin_port = htons(t.port);
                memcpy(&a4->sin_addr, t.a, 4);
                sl = sizeof *a4;
            }
            rv_udp_sender_start(s, i, fds[i], &ss, sl);
            break;
        }
        }
    }
    free(fds);
    pr->fds = nullptr;
    if (pr->api_fd >= 0) rv_api_start(s, pr->api_fd, c->api.origins, c->api.origins_n, c->api.n_origins);
    pr->api_fd = -1;
    if (c->has_ntrip_server) {
        ge_ds l = {0};
        rv_ntrip_server_label(&l, &c->ntrip_server);
        s->source.enabled = true;
        s->source.state = "connecting";
        s->source.label = rv_ds_take(&l, nullptr);
        s->source.mountpoint = rv_xstrndup(c->ntrip_server.mountpoint, c->ntrip_server.mountpoint_n);
        s->has_tap = true;
        s->tap_raw = c->ntrip_server.raw;
        char *m = rv_xstrndup(c->ntrip_server.mountpoint, c->ntrip_server.mountpoint_n);
        rv_source_start(s, pr->sep, m, c->ntrip_server.version);
        pr->sep = (rv_endpoint){0};
        free(m);
    }
    if (r->offered)
        rv_link_start_offered(s, &c->receiver, r->offered);
    else
        rv_link_start(s, &c->receiver);
    bool relay = false;
    if (c->has_ntrip_local) {
        const rv_ntrip_local_cfg *n = &c->ntrip_local;
        ge_ds e = {0}, bound = {0};
        int fd = rv_listen_tcp(n->listen, n->listen_n, &e, &bound);
        if (fd < 0) {
            fail_ctx(err, "écoute NTRIP locale sur ", n->listen, n->listen_n, &e);
            ge_ds_free(&e);
            return false;
        }
        char *m = rv_xstrndup(n->mountpoint, n->mountpoint_n);
        rv_log(RV_INFO, "rover_core", "ntrip local : %s point %s", bound.s ? bound.s : "", m);
        ge_ds_free(&bound);
        bool has;
        ge_ds pw = {0};
        if (!rv_secret_load(&n->password_file, &n->password_env, base, &has, &pw, err)) {
            free(m);
            close(fd);
            return false;
        }
        char *p = has ? rv_xstrndup(pw.s ? pw.s : "", pw.len) : nullptr;
        if (pw.s) OPENSSL_cleanse(pw.s, pw.len);
        ge_ds_free(&pw);
        rv_local_ntrip_start(s, fd, m, n->max_clients, p);
        if (p) {
            OPENSSL_cleanse(p, strlen(p));
            free(p);
        }
        free(m);
        relay = true;
    }
    if (c->has_ntrip) {
        char *m = rv_xstrndup(c->ntrip.mountpoint, c->ntrip.mountpoint_n);
        rv_corrections_start(s, pr->nep, m, c->ntrip.version, c->ntrip.send_gga, c->ntrip.gga_interval_s,
                             c->ntrip.wait_position_s, relay);
        pr->nep = (rv_endpoint){0};
        free(m);
    }
    if (c->has_hub && c->hub.events) rv_hub_start(s, &c->hub, base);
    return true;
}

static bool start(rover_t *r, const rv_config *c, const char *base, ge_ds *err)
{
    prises_t pr = {.api_fd = -1};
    if (start_steps(r, c, base, err, &pr)) return true;
    rv_endpoint_free(&pr.nep);
    rv_endpoint_free(&pr.sep);
    if (pr.fds)
        for (size_t i = 0; i < c->n_nmea; i++)
            if (pr.fds[i] >= 0) close(pr.fds[i]);
    free(pr.fds);
    if (pr.api_fd >= 0) close(pr.api_fd);
    return false;
}

static void on_sigint(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    event_base_loopbreak(arg);
}

static void print_err(const ge_ds *e)
{
    ge_ds o = {0};
    rv_err_debug(&o, e->s ? e->s : "", e->len);
    fprintf(stderr, "Error: %.*s\n", (int)o.len, o.s ? o.s : "");
    ge_ds_free(&o);
}

static void rover_release(rover_t *r)
{
    rv_reg_free_all();
    rv_shared_free(&r->s);
    for (size_t i = 0; i < r->n_nmea_addrs; i++) free(r->nmea_addrs[i]);
    free(r->nmea_addrs);
    free(r->api_addr);
}

static void rover_free(rover_t *r)
{
    rover_release(r);
    event_base_free(r->base);
    free(r);
}

rv_rover *rv_rover_start(struct event_base *base, const rv_config *c, const char *dir, const char *offered, ge_ds *err)
{
    rover_t *r = rv_xmalloc(sizeof *r);
    memset(r, 0, sizeof *r);
    r->base = base;
    r->offered = offered;
    if (!start(r, c, dir, err)) {
        rover_release(r);
        free(r);
        return nullptr;
    }
    return r;
}

rv_shared *rv_rover_shared(rv_rover *r) { return &r->s; }

void rv_rover_free(rv_rover *r)
{
    if (!r) return;
    rover_release(r);
    free(r);
}

int rv_run(const char *config_path)
{
    rv_config c;
    ge_ds err = {0};
    if (!rv_config_load(config_path, &c, &err)) {
        print_err(&err);
        ge_ds_free(&err);
        return 1;
    }
    if (!rv_config_validate(&c, &err)) {
        rv_config_free(&c);
        print_err(&err);
        ge_ds_free(&err);
        return 1;
    }
    char *base = parent_dir(config_path);
    if (!base[0] && config_path[0]) {
        /* `parent()` de « rover.toml » est « » : gardé tel quel (Path::join l'ignore). */
    }
    ge_ds open = {0};
    (void)rv_config_open_to_network(&c, &open);
    for (size_t a = 0, k = 0; k < open.len; k++)
        if (open.s[k] == '\n') {
            rv_log(RV_WARN, "rover_core", "%.*s : ouvert au réseau local (choix explicite de la configuration)", (int)(k - a),
                   open.s + a);
            a = k + 1;
        }
    ge_ds_free(&open);
    rover_t *r = rv_xmalloc(sizeof *r);
    memset(r, 0, sizeof *r);
    r->base = event_base_new();
    signal(SIGPIPE, SIG_IGN);
    if (!start(r, &c, base, &err)) {
        print_err(&err);
        ge_ds_free(&err);
        rover_free(r);
        rv_config_free(&c);
        free(base);
        return 1;
    }
    ge_ds l = {0};
    rv_receiver_label(&l, &c.receiver);
    rv_log(RV_INFO, "rover_core", "Rover de RTK Community " RV_VERSION " : récepteur %s", l.s ? l.s : "");
    ge_ds_free(&l);
    if (c.has_ntrip) {
        rv_ntrip_label(&l, &c.ntrip);
        rv_log(RV_INFO, "rover_core", "corrections : %s", l.s);
        ge_ds_free(&l);
    }
    for (size_t i = 0; i < r->n_nmea_addrs; i++) rv_log(RV_INFO, "rover_core", "NMEA TCP sur %s", r->nmea_addrs[i]);
    if (r->has_api) rv_log(RV_INFO, "rover_core", "API locale sur http://%s/api/v1/position", r->api_addr);
    struct event *sig = evsignal_new(r->base, SIGINT, on_sigint, r->base);
    event_add(sig, nullptr);
    event_base_dispatch(r->base);
    rv_log(RV_INFO, "rover_core", "arrêt");
    fflush(stdout);
    /* Comme `RoverHandle::shutdown` : les tâches sont abandonnées, puis tout est libéré. */
    event_free(sig);
    rover_free(r);
    rv_config_free(&c);
    free(base);
    rl_grids_release();
    return 0;
}
