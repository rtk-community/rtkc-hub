/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Parité du port de config.rs et des adresses (lot D). Format : oracle-rover/src/config.rs. */
#include <stdlib.h>
#include <string.h>

#include "gc_test/harness.h"
#include "rover/rv_config.h"
#include "rover/rv_net.h"

static void xd(sb_t *o, ge_ds *d)
{
    sb_x(o, d->s ? d->s : "", d->len);
    ge_ds_free(d);
}

static void ostr(sb_t *o, const rv_ostr *s)
{
    if (s->has)
        sb_x(o, s->s, s->n);
    else
        sb_none(o);
}

static void dump(sb_t *o, const rv_config *c)
{
    sb_u(o, c->version);
    ge_ds d = {0};
    rv_receiver_label(&d, &c->receiver);
    xd(o, &d);
    const rv_receiver *r = &c->receiver;
    switch (r->kind) {
    case RV_RX_SERIAL:
        sb_u(o, 0);
        sb_x(o, r->device, r->device_n);
        sb_u(o, r->baud);
        break;
    case RV_RX_TCP:
        sb_u(o, 1);
        sb_x(o, r->address, r->address_n);
        break;
    case RV_RX_MAVLINK:
        sb_u(o, 2);
        ostr(o, &r->mdevice);
        sb_u(o, r->baud);
        ostr(o, &r->maddress);
        sb_u(o, r->system_id);
        sb_u(o, r->component_id);
        sb_u(o, r->target_system);
        sb_b(o, r->second_gps);
        break;
    }
    if (r->kind == RV_RX_MAVLINK) {
        sb_u(o, r->system_id);
        sb_u(o, r->component_id);
        sb_u(o, r->target_system);
        sb_b(o, r->second_gps);
    } else
        sb_none(o);
    if (!c->has_ntrip)
        sb_none(o);
    else {
        const rv_ntrip_cfg *n = &c->ntrip;
        rv_ntrip_label(&d, n);
        xd(o, &d);
        sb_x(o, n->host, n->host_n);
        sb_u(o, n->port);
        sb_x(o, n->mountpoint, n->mountpoint_n);
        sb_u(o, n->version);
        ostr(o, &n->user);
        ostr(o, &n->password_file);
        ostr(o, &n->password_env);
        sb_b(o, n->send_gga);
        sb_u(o, n->gga_interval_s);
        sb_u(o, n->wait_position_s);
        sb_b(o, n->tls);
        sb_b(o, rv_secret_is_set(&n->password_file, &n->password_env));
    }
    sb_u(o, c->n_nmea);
    for (size_t i = 0; i < c->n_nmea; i++) {
        const rv_nmea_out *x = &c->nmea[i];
        rv_nmea_out_label(&d, x);
        xd(o, &d);
        sb_u(o, (uint64_t)x->kind);
        sb_x(o, x->listen, x->listen_n);
        if (x->kind == RV_OUT_TCP_SERVER || x->kind == RV_OUT_GPSD) sb_u(o, x->max_clients);
        if (x->kind == RV_OUT_UDP) ostr(o, &x->bind);
    }
    sb_b(o, c->api.enabled);
    sb_x(o, c->api.listen, c->api.listen_n);
    sb_u(o, c->api.n_origins);
    for (size_t i = 0; i < c->api.n_origins; i++) sb_x(o, c->api.origins[i], c->api.origins_n[i]);
    if (!c->has_hub)
        sb_none(o);
    else {
        const rv_hub_cfg *h = &c->hub;
        rv_hub_label(&d, h);
        xd(o, &d);
        sb_x(o, h->url, h->url_n);
        sb_x(o, h->token_file, h->token_file_n);
        ostr(o, &h->ca_file);
        sb_b(o, h->events);
        if (rv_hub_validate(h, &d)) {
            ge_ds_free(&d);
            sb_tok(o, "ok");
        } else
            xd(o, &d);
    }
    if (!c->has_ntrip_server)
        sb_none(o);
    else {
        const rv_ntrip_server_cfg *n = &c->ntrip_server;
        rv_ntrip_server_label(&d, n);
        xd(o, &d);
        sb_x(o, n->host, n->host_n);
        sb_u(o, n->port);
        sb_x(o, n->mountpoint, n->mountpoint_n);
        sb_u(o, n->version);
        ostr(o, &n->user);
        ostr(o, &n->password_file);
        ostr(o, &n->password_env);
        sb_b(o, n->tls);
        sb_b(o, n->raw);
    }
    if (!c->has_ntrip_local)
        sb_none(o);
    else {
        const rv_ntrip_local_cfg *n = &c->ntrip_local;
        sb_x(o, n->listen, n->listen_n);
        sb_x(o, n->mountpoint, n->mountpoint_n);
        sb_u(o, n->max_clients);
        ostr(o, &n->password_file);
        ostr(o, &n->password_env);
    }
    if (rv_config_validate(c, &d)) {
        ge_ds_free(&d);
        sb_tok(o, "ok");
    } else {
        rv_err_alt(&d);
        xd(o, &d);
    }
    ge_ds open = {0};
    size_t n = rv_config_open_to_network(c, &open);
    sb_u(o, n);
    size_t a = 0;
    for (size_t k = 0; k < open.len; k++)
        if (open.s[k] == '\n') {
            sb_x(o, open.s + a, k - a);
            a = k + 1;
        }
    ge_ds_free(&open);
}

static bool h_config(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *t = tr_x(in, &n);
    rv_config c;
    ge_ds e = {0};
    bool ok = rv_config_parse((const char *)t, n, &c, &e);
    rv_err_alt(&e);
    if (ok) {
        sb_tok(out, "O");
        dump(out, &c);
        rv_config_free(&c);
    } else if (e.len >= 28 && memcmp(e.s, "rover.toml invalide: TOML : ", 28) == 0)
        sb_tok(out, "S");
    else {
        sb_tok(out, "E");
        sb_x(out, e.s, e.len);
    }
    ge_ds_free(&e);
    return true;
}

static bool h_addr(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *s = tr_x(in, &n);
    rv_sockaddr a;
    ge_ds d = {0};
    if (rv_sockaddr_parse((const char *)s, n, &a)) {
        rv_sockaddr_display(&d, &a);
        xd(out, &d);
        sb_b(out, rv_ip_is_loopback(&a));
        sb_u(out, a.port);
    } else
        sb_none(out);
    if (rv_ip_parse((const char *)s, n, &a)) {
        rv_ip_display(&d, &a);
        xd(out, &d);
        sb_b(out, rv_ip_is_loopback(&a));
    } else
        sb_none(out);
    return true;
}

const handler_t CONFIG_HANDLERS[] = {{"rv_config", h_config}, {"rv_addr", h_addr}, {nullptr, nullptr}};
