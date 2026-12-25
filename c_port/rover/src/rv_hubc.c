/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* rover-core : hub.rs (événements du hub, lecture longue) sur libevent, client HTTP/1.1 écrit à
 * la main (connexion gardée entre deux requêtes comme le pool de reqwest), TLS par OpenSSL. */
#define _POSIX_C_SOURCE 200809L
#include "rover/rv_rt.h"

#include <errno.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/bufferevent_ssl.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include "rover/rv_net.h"

#define WAIT_S 30

typedef struct {
    rv_shared *s;
    bool tls;
    char *host; /* hôte (sans port) */
    char *hostport;   /* en-tête Host (port seulement s'il est écrit dans l'adresse) */
    char *connect_to; /* hôte:port de la connexion */
    char *base_path; /* chemin de base (après l'hôte), sans « / » final */
    char *token;
    char *ca_file;
    SSL_CTX *ssl;
    rv_backoff backoff;
    bool has_cursor, has_instance;
    uint64_t cursor;
    char *instance;
    struct bufferevent *bev;
    struct event *timer, *deadline;
    bool busy;
    /* réponse */
    int status;
    bool in_body, chunked, has_len, conn_close, has_retry;
    uint64_t clen, retry;
    ge_ds body;
} hub_t;

static void hub_loop(hub_t *h);

static void set_err(hub_t *h, const char *m) { rv_hub_set_str(&h->s->hub.last_error, &h->s->hub.has_last_error, m, m ? strlen(m) : 0); }

static void hub_sleep(hub_t *h, uint64_t s, uint32_t ns)
{
    struct timeval tv = {(time_t)s, (suseconds_t)(ns / 1000)};
    evtimer_add(h->timer, &tv);
}

static void retry_cb(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    hub_loop(arg);
}

static void drop_conn(hub_t *h)
{
    if (h->bev) bufferevent_free(h->bev);
    h->bev = nullptr;
}

static void wait_err(hub_t *h, const char *msg, rv_cause cause, bool has_retry, uint64_t retry)
{
    rv_decision d = rv_backoff_next(&h->backoff, cause, rv_jitter());
    uint64_t ws = d.wait_s;
    uint32_t wn = d.wait_ns;
    if (has_retry && (retry > ws || (retry == ws && wn == 0))) {
        ws = retry;
        wn = 0;
    }
    h->s->hub.state = cause == RV_CAUSE_UNAUTHORIZED ? "refused" : "waiting";
    set_err(h, msg);
    rv_log(RV_WARN, "rover_core::hub", "hub : %s ; nouvel essai dans %llu s", msg, (unsigned long long)ws);
    hub_sleep(h, ws, wn);
}

static void log_event(const rj *ev)
{
    const char *m = "", *k = "?";
    size_t mn = 0, kn = 1;
    if (!rj_as_str(rj_get(ev, "message"), &m, &mn)) mn = 0;
    if (!rj_as_str(rj_get(ev, "type"), &k, &kn)) {
        k = "?";
        kn = 1;
    }
    const char *sv;
    size_t sn;
    bool warn = rj_as_str(rj_get(ev, "severity"), &sv, &sn) &&
                ((sn == 8 && !memcmp(sv, "critical", 8)) || (sn == 7 && !memcmp(sv, "warning", 7)));
    rv_log(warn ? RV_WARN : RV_INFO, "rover_core::hub", "hub : %.*s : %.*s", (int)kn, k, (int)mn, m);
}

static void str_field(const rj *v, const char *k, char *buf, size_t cap, const char *def)
{
    const char *p;
    size_t n;
    if (rj_as_str(rj_get(v, k), &p, &n)) {
        if (n >= cap) n = cap - 1;
        memcpy(buf, p, n);
        buf[n] = 0;
    } else
        snprintf(buf, cap, "%s", def);
}

static void on_response(hub_t *h)
{
    rv_hub_status *hs = &h->s->hub;
    rj body;
    if (!rj_parse(h->body.s ? h->body.s : "", h->body.len, &body, nullptr)) body = rj_null();
    int st = h->status;
    char code[256];
    if (st == 200) {
        rv_backoff_session_ended(&h->backoff, 60, 0);
        const char *id = nullptr;
        size_t idn = 0;
        bool has_id = rj_as_str(rj_get(&body, "hub_instance_id"), &id, &idn);
        uint64_t last = 0;
        (void)rj_as_u64(rj_get(&body, "last_seq"), &last);
        bool same = has_id == h->has_instance && (!has_id || (strlen(h->instance) == idn && !memcmp(h->instance, id, idn)));
        if (h->has_instance && !same) {
            rv_hub_nouvelle_session(hs);
            hs->has_last_seq = false;
            rv_log(RV_WARN, "rover_core::hub", "hub : nouvelle instance, reprise des événements à %llu", (unsigned long long)last);
            h->has_cursor = false;
        }
        free(h->instance);
        h->instance = has_id ? rv_xstrndup(id, idn) : nullptr;
        h->has_instance = has_id;
        if (!h->has_cursor) {
            h->has_cursor = true;
            h->cursor = last;
        } else {
            const rj *evs = rj_get(&body, "events");
            for (size_t i = 0; evs->k == RJ_ARR && i < evs->a.n; i++) {
                const rj *ev = &evs->a.v[i];
                log_event(ev);
                rv_hub_status_apply(hs, ev);
                uint64_t sq;
                if (rj_as_u64(rj_get(ev, "seq"), &sq)) h->cursor = h->cursor > sq ? h->cursor : sq;
            }
        }
        hs->state = "listening";
        set_err(h, nullptr);
        rv_hub_set_str(&hs->hub_instance_id, &hs->has_hub_instance_id, has_id ? id : nullptr, idn);
        uint64_t prev = hs->has_last_seq ? hs->last_seq : 0;
        hs->last_seq = prev > last ? prev : last;
        hs->has_last_seq = true;
        rj_free(&body);
        hub_loop(h);
        return;
    }
    if (st == 409 || st == 410) {
        rv_hub_nouvelle_session(hs);
        uint64_t last;
        bool has_last = rj_as_u64(rj_get(&body, "last_seq"), &last);
        str_field(&body, "code", code, sizeof code, "resynchronisation");
        rv_log(RV_WARN, "rover_core::hub", "hub : %s ; reprise au dernier événement du hub", code);
        hs->has_last_seq = has_last;
        hs->last_seq = has_last ? last : 0;
        h->has_cursor = has_last;
        h->cursor = has_last ? last : 0;
        const char *id;
        size_t idn;
        bool has_id = rj_as_str(rj_get(&body, "hub_instance_id"), &id, &idn);
        free(h->instance);
        h->instance = has_id ? rv_xstrndup(id, idn) : nullptr;
        h->has_instance = has_id;
        rj_free(&body);
        hub_loop(h);
        return;
    }
    ge_ds m = {0};
    if (st == 401 || st == 403) {
        str_field(&body, "code", code, sizeof code, "unauthorized");
        ge_ds_cat(&m, "jeton refusé par le hub (");
        ge_ds_cat(&m, code);
        ge_ds_ch(&m, ')');
        char *ms = rv_ds_take(&m, nullptr);
        rj_free(&body);
        wait_err(h, ms, RV_CAUSE_UNAUTHORIZED, false, 0);
        free(ms);
        return;
    }
    str_field(&body, "code", code, sizeof code, "http_error");
    ge_ds_cat(&m, "réponse ");
    ge_ds_int(&m, st, 0, false);
    ge_ds_cat(&m, " (");
    ge_ds_cat(&m, code);
    ge_ds_ch(&m, ')');
    bool hr = h->has_retry;
    uint64_t r = h->retry;
    if (!hr) hr = rj_as_u64(rj_get(&body, "retry_after_s"), &r);
    char *ms = rv_ds_take(&m, nullptr);
    rj_free(&body);
    wait_err(h, ms, RV_CAUSE_DISCONNECT, hr, r);
    free(ms);
}

static void net_error(hub_t *h)
{
    h->busy = false;
    event_del(h->deadline);
    drop_conn(h);
    wait_err(h, "error sending request", RV_CAUSE_DISCONNECT, false, 0);
}

static void deadline_cb(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    net_error(arg);
}

static int hex_digit(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

/* Lecture de la réponse : ligne d'état, en-têtes, corps (longueur, blocs ou fin de flux). */
static void hub_read(struct bufferevent *bev, void *arg)
{
    hub_t *h = arg;
    struct evbuffer *in = bufferevent_get_input(bev);
    if (!h->busy) {
        evbuffer_drain(in, evbuffer_get_length(in));
        return;
    }
    if (!h->in_body) {
        struct evbuffer_ptr e = evbuffer_search(in, "\r\n\r\n", 4, nullptr);
        if (e.pos < 0) return;
        size_t hl = (size_t)e.pos + 4;
        char *raw = rv_xmalloc(hl + 1);
        evbuffer_remove(in, raw, hl);
        raw[hl] = 0;
        if (memchr(raw, 0, hl)) {
            /* Tête illisible pour hyper : erreur d'envoi, comme une coupure. */
            free(raw);
            net_error(h);
            return;
        }
        h->status = 0;
        if (strncmp(raw, "HTTP/1.", 7) == 0 && hl > 12) h->status = atoi(raw + 9);
        h->chunked = h->has_len = h->conn_close = h->has_retry = false;
        char *line = strstr(raw, "\r\n") + 2;
        while (*line && line < raw + hl - 2) {
            char *nl = strstr(line, "\r\n");
            char *colon = memchr(line, ':', (size_t)(nl - line));
            if (colon) {
                ge_sv k = ge_sv_trim((ge_sv){line, (size_t)(colon - line)});
                ge_sv v = ge_sv_trim((ge_sv){colon + 1, (size_t)(nl - colon - 1)});
                if (ge_sv_eq_ignore_ascii_case(k, ge_sv_cstr("content-length")))
                    h->has_len = ge_parse_uint(v, UINT64_MAX, &h->clen);
                else if (ge_sv_eq_ignore_ascii_case(k, ge_sv_cstr("transfer-encoding")))
                    h->chunked = ge_sv_eq_ignore_ascii_case(v, ge_sv_cstr("chunked"));
                else if (ge_sv_eq_ignore_ascii_case(k, ge_sv_cstr("connection")))
                    h->conn_close = ge_sv_eq_ignore_ascii_case(v, ge_sv_cstr("close"));
                else if (ge_sv_eq_ignore_ascii_case(k, ge_sv_cstr("retry-after")))
                    h->has_retry = ge_parse_uint(v, UINT64_MAX, &h->retry);
            }
            line = nl + 2;
        }
        free(raw);
        h->in_body = true;
        ge_ds_free(&h->body);
    }
    if (h->chunked) {
        for (;;) {
            struct evbuffer_ptr e = evbuffer_search(in, "\r\n", 2, nullptr);
            if (e.pos < 0) return;
            char szl[64] = {0};
            size_t ll = (size_t)e.pos < sizeof szl - 1 ? (size_t)e.pos : sizeof szl - 1;
            evbuffer_copyout(in, szl, ll);
            /* Taille en hexadécimal (extension « ; … » permise), sinon erreur comme hyper. */
            uint64_t sz = 0;
            size_t nd = 0;
            bool okz = ll > 0;
            for (; nd < ll && szl[nd] != ';'; nd++) {
                int dg = hex_digit(szl[nd]);
                if (dg < 0 || ckd_mul(&sz, sz, 16u) || ckd_add(&sz, sz, (uint64_t)dg)) {
                    okz = false;
                    break;
                }
            }
            size_t need;
            if (!okz || nd == 0 || ckd_add(&need, (size_t)e.pos, (size_t)4) || ckd_add(&need, need, sz)) {
                net_error(h);
                return;
            }
            if (evbuffer_get_length(in) < need) return;
            evbuffer_drain(in, (size_t)e.pos + 2);
            char *b = rv_xmalloc(sz + 1);
            evbuffer_remove(in, b, sz);
            evbuffer_drain(in, 2);
            ge_ds_catn(&h->body, b, sz);
            free(b);
            if (sz == 0) break;
        }
    } else if (h->has_len) {
        if (evbuffer_get_length(in) < h->clen) return;
        char *b = rv_xmalloc(h->clen + 1);
        evbuffer_remove(in, b, h->clen);
        ge_ds_catn(&h->body, b, h->clen);
        free(b);
    } else {
        size_t n = evbuffer_get_length(in);
        char *b = rv_xmalloc(n + 1);
        evbuffer_remove(in, b, n);
        ge_ds_catn(&h->body, b, n);
        free(b);
        return; /* fin à la fermeture */
    }
    h->busy = false;
    h->in_body = false;
    event_del(h->deadline);
    if (h->conn_close) drop_conn(h);
    on_response(h);
}

static void hub_event(struct bufferevent *bev, short what, void *arg)
{
    (void)bev;
    hub_t *h = arg;
    if (h->busy && h->in_body && !h->has_len && !h->chunked && (what & BEV_EVENT_EOF)) {
        h->busy = false;
        h->in_body = false;
        event_del(h->deadline);
        drop_conn(h);
        on_response(h);
        return;
    }
    if (what & (BEV_EVENT_EOF | BEV_EVENT_ERROR)) {
        if (h->busy)
            net_error(h);
        else
            drop_conn(h);
    }
}

static void send_req(hub_t *h, uint64_t after, uint64_t wait)
{
    ge_ds r = {0};
    char q[96];
    snprintf(q, sizeof q, "/rover/events?after=%llu&wait_s=%llu", (unsigned long long)after, (unsigned long long)wait);
    ge_ds_cat(&r, "GET ");
    ge_ds_cat(&r, h->base_path);
    ge_ds_cat(&r, "/api/v1");
    ge_ds_cat(&r, q);
    ge_ds_cat(&r, " HTTP/1.1\r\nauthorization: Bearer ");
    ge_ds_cat(&r, h->token);
    ge_ds_cat(&r, "\r\naccept: application/json\r\nuser-agent: RtkcRover/" RV_VERSION "\r\nhost: ");
    ge_ds_cat(&r, h->hostport);
    ge_ds_cat(&r, "\r\n\r\n");
    bufferevent_write(h->bev, r.s, r.len);
    OPENSSL_cleanse(r.s, r.len);
    ge_ds_free(&r);
    struct timeval tv = {(time_t)(wait + 15), 0};
    evtimer_add(h->deadline, &tv);
}

typedef struct {
    hub_t *h;
    uint64_t after, wait;
} pend_t;

static void connected(void *arg, int fd, const char *err)
{
    pend_t *p = arg;
    hub_t *h = p->h;
    uint64_t after = p->after, wait = p->wait;
    rv_unreg(p);
    free(p);
    if (fd < 0) {
        (void)err;
        net_error(h);
        return;
    }
    if (h->tls) {
        SSL *ssl = SSL_new(h->ssl);
        SSL_set_tlsext_host_name(ssl, h->host);
        X509_VERIFY_PARAM_set1_host(SSL_get0_param(ssl), h->host, 0);
        h->bev = bufferevent_openssl_socket_new(h->s->base, fd, ssl, BUFFEREVENT_SSL_CONNECTING, BEV_OPT_CLOSE_ON_FREE);
    } else
        h->bev = bufferevent_socket_new(h->s->base, fd, BEV_OPT_CLOSE_ON_FREE);
    bufferevent_setcb(h->bev, hub_read, nullptr, hub_event, h);
    bufferevent_enable(h->bev, EV_READ | EV_WRITE);
    send_req(h, after, wait);
}

static void hub_loop(hub_t *h)
{
    if (strcmp(h->s->hub.state, "listening") != 0) h->s->hub.state = "connecting";
    uint64_t after = h->has_cursor ? h->cursor : 0, wait = h->has_cursor ? WAIT_S : 0;
    h->busy = true;
    h->in_body = false;
    if (h->bev) {
        send_req(h, after, wait);
        return;
    }
    pend_t *p = rv_xmalloc(sizeof *p);
    *p = (pend_t){h, after, wait};
    rv_reg(p, free);
    rv_connect(h->s->base, h->connect_to, 10000, "délai de connexion dépassé", connected, p);
}

static char *join(const char *base, const char *p)
{
    ge_ds d = {0};
    if (p[0] == '/' || !base[0])
        ge_ds_cat(&d, p);
    else {
        ge_ds_cat(&d, base);
        if (base[strlen(base) - 1] != '/') ge_ds_ch(&d, '/');
        ge_ds_cat(&d, p);
    }
    return rv_ds_take(&d, nullptr);
}

static void hub_dtor(void *p)
{
    hub_t *h = p;
    drop_conn(h);
    event_free(h->timer);
    event_free(h->deadline);
    if (h->ssl) SSL_CTX_free(h->ssl);
    free(h->host);
    free(h->hostport);
    free(h->connect_to);
    free(h->base_path);
    if (h->token) {
        OPENSSL_cleanse(h->token, strlen(h->token));
        free(h->token);
    }
    free(h->ca_file);
    free(h->instance);
    ge_ds_free(&h->body);
    free(h);
}

void rv_hub_start(rv_shared *s, const rv_hub_cfg *cfg, const char *base_dir)
{
    hub_t *h = rv_xmalloc(sizeof *h);
    memset(h, 0, sizeof *h);
    h->s = s;
    s->hub.state = "connecting";
    ge_ds lab = {0};
    rv_hub_label(&lab, cfg);
    rv_hub_set_str(&s->hub.label, &s->hub.has_label, lab.s, lab.len);
    ge_ds_free(&lab);
    ge_ds err = {0}, base = {0};
    bool tls;
    char *fail = nullptr;
    if (!rv_hub_check_url(cfg->url, cfg->url_n, &tls, &base, &err)) {
        fail = rv_ds_take(&err, nullptr);
    } else {
        /* jeton : `resolve(token_file)` puis `Secret::load(base_dir)` (le chemin relatif est joint
         * deux fois quand base_dir n'est pas vide : comportement du Rust conservé). */
        char *tf = rv_xstrndup(cfg->token_file, cfg->token_file_n);
        char *resolved = join(base_dir, tf);
        free(tf);
        rv_ostr file = {true, resolved, strlen(resolved)}, env = {0};
        bool has;
        ge_ds val = {0}, lerr = {0};
        if (!rv_secret_load(&file, &env, base_dir, &has, &val, &lerr)) {
            /* `e.to_string()` d'anyhow : le contexte seul, sans la cause */
            char *full = rv_ds_take(&lerr, nullptr);
            char *colon = strchr(full, RV_SEP[0]);
            if (colon) *colon = 0;
            fail = full;
        } else {
            size_t dots = 0;
            for (size_t i = 0; i < val.len; i++) dots += val.s[i] == '.';
            if (val.len < 4 || memcmp(val.s, "rv1.", 4) != 0 || dots != 2) {
                fail = rv_xstrndup("jeton du hub : forme rv1.<identifiant>.<secret> attendue", 56);
            } else
                h->token = rv_ds_take(&val, nullptr);
        }
        if (val.s) OPENSSL_cleanse(val.s, val.len);
        ge_ds_free(&val);
        ge_ds_free(&lerr);
        free(resolved);
        if (!fail && cfg->ca_file.has) {
            char *ca = rv_xstrndup(cfg->ca_file.s, cfg->ca_file.n);
            char *cp = join(base_dir, ca);
            free(ca);
            FILE *f = fopen(cp, "rb");
            if (!f)
                fail = rv_xstrndup("lecture de l'AC du hub", 22);
            else {
                X509 *x = PEM_read_X509(f, nullptr, nullptr, nullptr);
                fclose(f);
                if (!x)
                    fail = rv_xstrndup("AC du hub illisible", 19);
                else {
                    X509_free(x);
                    h->ca_file = cp;
                    cp = nullptr;
                }
            }
            free(cp);
        }
    }
    ge_ds_free(&err);
    if (fail) {
        s->hub.state = "refused";
        set_err(h, fail);
        rv_log(RV_ERROR, "rover_core::hub", "hub : %s", fail);
        free(fail);
        ge_ds_free(&base);
        free(h->token);
        free(h);
        return;
    }
    h->tls = tls;
    const char *u = base.s + (tls ? 8 : 7);
    const char *slash = strchr(u, '/');
    size_t hpn = slash ? (size_t)(slash - u) : strlen(u);
    h->hostport = rv_xstrndup(u, hpn);
    h->base_path = rv_xstrndup(slash ? slash : "", slash ? strlen(slash) : 0);
    /* hôte sans le port */
    if (h->hostport[0] == '[') {
        const char *e = strchr(h->hostport, ']');
        h->host = rv_xstrndup(h->hostport + 1, e ? (size_t)(e - h->hostport - 1) : hpn - 1);
    } else {
        const char *c = strrchr(h->hostport, ':');
        h->host = rv_xstrndup(h->hostport, c ? (size_t)(c - h->hostport) : hpn);
    }
    {
        const char *after = h->hostport;
        if (after[0] == '[') {
            const char *e = strchr(after, ']');
            after = e ? e : after;
        }
        ge_ds hp = {0};
        ge_ds_cat(&hp, h->hostport);
        if (!strchr(after, ':')) ge_ds_cat(&hp, tls ? ":443" : ":80");
        h->connect_to = rv_ds_take(&hp, nullptr);
    }
    ge_ds_free(&base);
    if (tls) {
        h->ssl = SSL_CTX_new(TLS_client_method());
        SSL_CTX_set_verify(h->ssl, SSL_VERIFY_PEER, nullptr);
        SSL_CTX_set_min_proto_version(h->ssl, TLS1_2_VERSION);
        if (h->ca_file)
            SSL_CTX_load_verify_locations(h->ssl, h->ca_file, nullptr);
        else
            SSL_CTX_set_default_verify_paths(h->ssl);
    }
    h->timer = evtimer_new(s->base, retry_cb, h);
    h->deadline = evtimer_new(s->base, deadline_cb, h);
    rv_reg(h, hub_dtor);
    hub_loop(h);
}
