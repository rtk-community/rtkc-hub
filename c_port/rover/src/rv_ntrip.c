/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Protocole NTRIP (crates/ntrip : Client, Source, read_head, blocs « chunked ») et les deux
 * tâches qui s'en servent dans rover-core : corrections.rs (client) et source.rs (serveur).
 * TLS par OpenSSL (bufferevent_openssl), autorités du système. */
#define _POSIX_C_SOURCE 200809L
#include "rover/rv_rt.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/bufferevent_ssl.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_codec/gc_station.h"

#define MAX_LINE 8192
#define CONNECT_TIMEOUT_MS 10000
#define HEADER_TIMEOUT_S 15
#define READ_TIMEOUT_S 30
#define SEND_TIMEOUT_S 10

typedef enum { NE_CONNECT, NE_TIMEOUT, NE_UNAUTH, NE_NOTFOUND, NE_CONFLICT, NE_BAD, NE_TLS, NE_BADREQ, NE_IO } ne_kind;

static rv_cause classify(ne_kind k, const char *msg)
{
    switch (k) {
    case NE_UNAUTH: return RV_CAUSE_UNAUTHORIZED;
    case NE_NOTFOUND: return RV_CAUSE_NOT_FOUND;
    case NE_CONFLICT: return RV_CAUSE_CONFLICT;
    case NE_BAD: return strstr(msg, "409") ? RV_CAUSE_CONFLICT : RV_CAUSE_DISCONNECT;
    default: return RV_CAUSE_DISCONNECT;
    }
}

static const char *state_of(rv_cause c)
{
    switch (c) {
    case RV_CAUSE_DISCONNECT: return "retry";
    case RV_CAUSE_CONFLICT: return "conflict";
    case RV_CAUSE_UNAUTHORIZED: return "auth_refused";
    default: return "not_found";
    }
}

static void b64(ge_ds *d, const uint8_t *b, size_t n)
{
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i = 0;
    for (; i + 3 <= n; i += 3) {
        uint32_t v = (uint32_t)b[i] << 16 | (uint32_t)b[i + 1] << 8 | b[i + 2];
        char o[4] = {A[v >> 18 & 63], A[v >> 12 & 63], A[v >> 6 & 63], A[v & 63]};
        ge_ds_catn(d, o, 4);
    }
    if (n - i == 1) {
        uint32_t v = (uint32_t)b[i] << 16;
        char o[4] = {A[v >> 18 & 63], A[v >> 12 & 63], '=', '='};
        ge_ds_catn(d, o, 4);
    } else if (n - i == 2) {
        uint32_t v = (uint32_t)b[i] << 16 | (uint32_t)b[i + 1] << 8;
        char o[4] = {A[v >> 18 & 63], A[v >> 12 & 63], A[v >> 6 & 63], '='};
        ge_ds_catn(d, o, 4);
    }
}

void rv_base64(ge_ds *d, const uint8_t *b, size_t n);
void rv_base64(ge_ds *d, const uint8_t *b, size_t n) { b64(d, b, n); }

static bool sv_contains(ge_sv h, const char *n)
{
    size_t k = strlen(n);
    for (size_t i = 0; i + k <= h.n; i++)
        if (memcmp(h.p + i, n, k) == 0) return true;
    return false;
}

static bool bad_field(const char *v)
{
    for (const unsigned char *p = (const unsigned char *)v; v && *p; p++)
        if (*p < 0x20 || *p == 0x7f) return true;
    return false;
}

/* ---- Connexion NTRIP ---------------------------------------------------------------------- */
typedef struct ntc ntc;
typedef struct {
    void (*connected)(void *ctx);
    void (*failed)(void *ctx, ne_kind k, const char *msg);
    void (*data)(void *ctx, const uint8_t *p, size_t n);
    void (*closed)(void *ctx, const char *msg); /* nullptr : fin de flux */
} ntc_cb;

typedef enum { PH_CONNECT, PH_TLS, PH_FIRST, PH_HDRS, PH_BODY, PH_DONE } phase_t;

struct ntc {
    struct event_base *base;
    const rv_endpoint *ep;
    char *mount;
    uint8_t version;
    bool source;
    char *gga; /* GGA initiale (avec sa fin de ligne), ou nullptr */
    struct bufferevent *bev;
    struct event *head_timer;
    phase_t ph;
    bool chunked, sourcetable;
    int icy; /* séparateur « \r\n » encore attendu après ICY 200 */
    int status;
    /* blocs */
    uint64_t remaining;
    bool chunk_done;
    ge_ds line;
    ntc_cb cb;
    void *ctx;
    SSL_CTX *ssl_ctx;
};

static void ntc_free(ntc *c)
{
    if (!c) return;
    rv_unreg(c);
    if (c->bev) bufferevent_free(c->bev);
    if (c->head_timer) event_free(c->head_timer);
    if (c->ssl_ctx) SSL_CTX_free(c->ssl_ctx);
    free(c->mount);
    if (c->gga) free(c->gga);
    ge_ds_free(&c->line);
    free(c);
}

/* Fin de la connexion : notifiée hors des rappels de libevent (l'appelant libère la connexion
 * dans sa notification). */
typedef struct {
    ntc *c;
    bool closed, has_msg;
    ne_kind kind;
    char *msg;
} fin_t;

static void ntc_dtor(void *p) { ntc_free(p); }

static void fin_cb(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    fin_t *fi = arg;
    if (fi->closed)
        fi->c->cb.closed(fi->c->ctx, fi->has_msg ? fi->msg : nullptr);
    else
        fi->c->cb.failed(fi->c->ctx, fi->kind, fi->msg);
    rv_unreg(fi);
    free(fi->msg);
    free(fi);
}

static void fin_dtor(void *p)
{
    fin_t *fi = p;
    free(fi->msg);
    free(fi);
}

static void finish(ntc *c, bool closed, ne_kind k, const char *msg)
{
    c->ph = PH_DONE;
    if (c->head_timer) event_del(c->head_timer);
    if (c->bev) bufferevent_disable(c->bev, EV_READ | EV_WRITE);
    fin_t *fi = rv_xmalloc(sizeof *fi);
    *fi = (fin_t){c, closed, msg != nullptr, k, msg ? rv_xstrndup(msg, strlen(msg)) : nullptr};
    struct timeval tv0 = {0, 0};
    rv_reg(fi, fin_dtor);
    event_base_once(c->base, -1, EV_TIMEOUT, fin_cb, fi, &tv0);
}

static void ntc_fail(ntc *c, ne_kind k, const char *msg) { finish(c, false, k, msg); }
static void ntc_close(ntc *c, const char *msg) { finish(c, true, NE_IO, msg); }

static void io_fail(ntc *c, int e)
{
    ge_ds d = {0};
    rv_io_error(&d, e);
    char *m = rv_ds_take(&d, nullptr);
    if (c->ph == PH_BODY)
        ntc_close(c, m);
    else
        ntc_fail(c, NE_IO, m);
    free(m);
}

/* Une ligne de l'en-tête (au plus MAX_LINE octets), sans « \r\n » : faux s'il manque des
 * octets. */
static int take_line(ntc *c, struct evbuffer *in, ge_ds *out)
{
    size_t len = evbuffer_get_length(in);
    struct evbuffer_ptr p = evbuffer_search(in, "\n", 1, nullptr);
    if (p.pos < 0) {
        if (len >= MAX_LINE) return -2;
        return 0;
    }
    size_t n = (size_t)p.pos + 1;
    if (n > MAX_LINE) return -2;
    char *b = rv_xmalloc(n + 1);
    evbuffer_remove(in, b, n);
    /* from_utf8_lossy puis trim_end_matches(['\r', '\n']) */
    size_t cap = 3 * n + 1, ol;
    char *u = rv_xmalloc(cap);
    if (gc_utf8_lossy((const uint8_t *)b, n, u, cap, &ol) != GC_OK) ol = 0;
    while (ol && (u[ol - 1] == '\r' || u[ol - 1] == '\n')) ol--;
    ge_ds_catn(out, u, ol);
    free(u);
    free(b);
    (void)c;
    return 1;
}

static void deliver_body(ntc *c, struct evbuffer *in);

static void head_done(ntc *c)
{
    if (c->head_timer) event_del(c->head_timer);
    if (!c->source && c->sourcetable) {
        ntc_fail(c, NE_NOTFOUND, "mountpoint inconnu ou inactif : le caster a renvoyé sa sourcetable");
        return;
    }
    if (c->status != 200) {
        if (c->status == 401)
            ntc_fail(c, NE_UNAUTH, "authentification refusée (401)");
        else if (c->status == 404)
            ntc_fail(c, NE_NOTFOUND, "mountpoint inconnu ou inactif : le caster a renvoyé sa sourcetable");
        else if (c->status == 409)
            ntc_fail(c, NE_CONFLICT, "point de montage déjà alimenté (409)");
        else {
            ge_ds d = {0};
            ge_ds_cat(&d, "réponse inattendue du caster : statut HTTP ");
            ge_ds_int(&d, c->status, 0, false);
            ge_ds_ch(&d, ' ');
            ge_ds_cat(&d, c->mount);
            char *m = rv_ds_take(&d, nullptr);
            ntc_fail(c, NE_BAD, m);
            free(m);
        }
        return;
    }
    c->ph = PH_BODY;
    if (!c->source && c->gga && c->version == 2) bufferevent_write(c->bev, c->gga, strlen(c->gga));
    if (c->source) bufferevent_disable(c->bev, EV_READ);
    struct timeval rt = {READ_TIMEOUT_S, 0};
    if (!c->source) bufferevent_set_timeouts(c->bev, &rt, nullptr);
    c->cb.connected(c->ctx);
}

static void ntc_read(struct bufferevent *bev, void *arg)
{
    ntc *c = arg;
    struct evbuffer *in = bufferevent_get_input(bev);
    while (c->ph == PH_FIRST || c->ph == PH_HDRS) {
        ge_ds l = {0};
        int r = take_line(c, in, &l);
        if (r == 0) {
            ge_ds_free(&l);
            return;
        }
        if (r < 0) {
            ge_ds_free(&l);
            ntc_fail(c, NE_BAD, "réponse inattendue du caster : ligne de plus de 8192 octets");
            return;
        }
        const char *s = l.s ? l.s : "";
        if (c->ph == PH_FIRST) {
            if (strncmp(s, "ICY 200", 7) == 0) {
                c->status = 200;
                c->icy = 2;
                ge_ds_free(&l);
                head_done(c);
                break;
            }
            if (strncmp(s, "SOURCETABLE 200", 15) == 0) {
                c->status = 200;
                c->sourcetable = true;
            } else if (strncmp(s, "HTTP/1.", 7) == 0) {
                ge_sv rest = {s + 7, l.len - 7};
                uint64_t st;
                ge_sv code;
                c->status = (rest.n >= 5 && ge_sv_get_from((ge_sv){rest.p, 5}, 2, &code) && code.n == 3 &&
                             ge_parse_uint(code, 65535, &st))
                                ? (int)st
                                : 0;
            } else if (strncmp(s, "ERROR - Bad Password", 20) == 0 || sv_contains((ge_sv){s, l.len}, "401")) {
                ge_ds_free(&l);
                ntc_fail(c, NE_UNAUTH, "authentification refusée (401)");
                return;
            } else if (strncmp(s, "ERROR - Mount Point Taken", 25) == 0) {
                ge_ds_free(&l);
                ntc_fail(c, NE_CONFLICT, "point de montage déjà alimenté (409)");
                return;
            } else {
                ge_ds d = {0};
                ge_ds_cat(&d, "réponse inattendue du caster : ");
                ge_ds_catn(&d, s, l.len);
                ge_ds_free(&l);
                char *m = rv_ds_take(&d, nullptr);
                ntc_fail(c, NE_BAD, m);
                free(m);
                return;
            }
            c->ph = PH_HDRS;
        } else {
            if (l.len == 0) {
                ge_ds_free(&l);
                head_done(c);
                break;
            }
            const char *colon = memchr(s, ':', l.len);
            if (colon) {
                ge_sv k = ge_sv_trim((ge_sv){s, (size_t)(colon - s)});
                ge_sv v = ge_sv_trim((ge_sv){colon + 1, l.len - (size_t)(colon - s) - 1});
                if (ge_sv_eq_ignore_ascii_case(k, ge_sv_cstr("transfer-encoding")))
                    c->chunked = ge_sv_eq_ignore_ascii_case(v, ge_sv_cstr("chunked"));
                else if (ge_sv_eq_ignore_ascii_case(k, ge_sv_cstr("content-type")) && v.n &&
                         sv_contains(v, "sourcetable"))
                    c->sourcetable = true;
            }
        }
        ge_ds_free(&l);
    }
    if (c->ph == PH_BODY) deliver_body(c, in);
}

/* Read::read sur le corps : séparateur ICY, blocs « chunked » (lignes de taille d'au plus
 * 1 024 octets), sinon les octets tels quels. */
static void deliver_body(ntc *c, struct evbuffer *in)
{
    while (c->ph == PH_BODY && evbuffer_get_length(in)) {
        if (c->icy > 0) {
            unsigned char b;
            evbuffer_copyout(in, &b, 1);
            if (b == (c->icy == 2 ? '\r' : '\n')) {
                evbuffer_drain(in, 1);
                c->icy--;
            } else
                c->icy = 0;
            continue;
        }
        if (!c->chunked) {
            uint8_t buf[8192];
            int n = evbuffer_remove(in, buf, sizeof buf);
            if (n <= 0) return;
            c->cb.data(c->ctx, buf, (size_t)n);
            continue;
        }
        if (c->chunk_done) {
            evbuffer_drain(in, evbuffer_get_length(in));
            return;
        }
        if (c->remaining == 0) {
            size_t len = evbuffer_get_length(in);
            struct evbuffer_ptr p = evbuffer_search(in, "\n", 1, nullptr);
            size_t take = p.pos >= 0 ? (size_t)p.pos + 1 : len;
            if (take > 1024 - c->line.len || c->line.len > 1024) {
                ge_ds_free(&c->line);
                ntc_close(c, "réponse inattendue du caster : ligne de plus de 1024 octets");
                return;
            }
            size_t at = c->line.len;
            ge_ds_rep(&c->line, 0, take);
            evbuffer_remove(in, c->line.s + at, take);
            if (p.pos < 0) return;
            size_t cap = 3 * c->line.len + 1, ol;
            char *u = rv_xmalloc(cap);
            if (gc_utf8_lossy((const uint8_t *)c->line.s, c->line.len, u, cap, &ol) != GC_OK) ol = 0;
            ge_ds_free(&c->line);
            while (ol && (u[ol - 1] == '\r' || u[ol - 1] == '\n')) ol--;
            ge_sv t = ge_sv_trim((ge_sv){u, ol});
            if (t.n == 0) {
                free(u);
                continue;
            }
            const char *semi = memchr(t.p, ';', t.n);
            ge_sv hex = semi ? (ge_sv){t.p, (size_t)(semi - t.p)} : t;
            uint64_t v = 0;
            bool ok = hex.n > 0;
            size_t i0 = (hex.n && hex.p[0] == '+') ? 1 : 0;
            if (i0 && hex.n == 1) ok = false;
            for (size_t i = i0; ok && i < hex.n; i++) {
                int ch = (unsigned char)hex.p[i], d;
                if (ch >= '0' && ch <= '9')
                    d = ch - '0';
                else if ((ch | 32) >= 'a' && (ch | 32) <= 'f')
                    d = (ch | 32) - 'a' + 10;
                else {
                    ok = false;
                    break;
                }
                if (v > (UINT64_MAX - (uint64_t)d) / 16) ok = false;
                v = v * 16 + (uint64_t)d;
            }
            if (!ok) {
                ge_ds d = {0};
                ge_ds_cat(&d, "réponse inattendue du caster : taille de bloc invalide : ");
                ge_ds_catn(&d, t.p, t.n);
                free(u);
                char *m = rv_ds_take(&d, nullptr);
                ntc_close(c, m);
                free(m);
                return;
            }
            free(u);
            c->remaining = v;
            if (v == 0) {
                c->chunk_done = true;
                ntc_close(c, nullptr);
                return;
            }
        }
        size_t avail = evbuffer_get_length(in);
        size_t want = c->remaining < 8192 ? (size_t)c->remaining : 8192;
        if (want > avail) want = avail;
        uint8_t buf[8192];
        int n = evbuffer_remove(in, buf, want);
        if (n <= 0) return;
        c->remaining -= (uint64_t)n;
        c->cb.data(c->ctx, buf, (size_t)n);
    }
}

static void ntc_event(struct bufferevent *bev, short what, void *arg)
{
    (void)bev;
    ntc *c = arg;
    if (c->ph == PH_TLS && (what & BEV_EVENT_CONNECTED)) {
        c->ph = PH_FIRST;
        return;
    }
    if (what & BEV_EVENT_EOF) {
        if (c->ph == PH_BODY)
            ntc_close(c, nullptr);
        else if (c->ph == PH_FIRST || c->ph == PH_HDRS)
            ntc_fail(c, NE_BAD, "réponse inattendue du caster : connexion fermée par le caster");
        return;
    }
    if (what & BEV_EVENT_TIMEOUT) {
        if (c->ph == PH_BODY) ntc_close(c, "aucune donnée depuis 30 s");
        return;
    }
    if (what & BEV_EVENT_ERROR) {
        unsigned long e = bufferevent_get_openssl_error(c->bev);
        if (e && (c->ph == PH_TLS || c->ph == PH_FIRST)) {
            char b[256];
            ERR_error_string_n(e, b, sizeof b);
            ge_ds d = {0};
            ge_ds_cat(&d, "TLS : ");
            ge_ds_cat(&d, b);
            char *m = rv_ds_take(&d, nullptr);
            ntc_fail(c, NE_TLS, m);
            free(m);
            return;
        }
        io_fail(c, EVUTIL_SOCKET_ERROR() ? EVUTIL_SOCKET_ERROR() : ECONNRESET);
    }
}

static void head_timeout(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    ntc *c = arg;
    if (c->ph == PH_TLS)
        ntc_fail(c, NE_TIMEOUT, "délai dépassé (négociation TLS)");
    else if (c->ph == PH_FIRST || c->ph == PH_HDRS)
        ntc_fail(c, NE_TIMEOUT, "délai dépassé (en-têtes)");
}

static void send_request(ntc *c)
{
    const rv_endpoint *ep = c->ep;
    ge_ds r = {0};
    ge_ds auth = {0};
    if (ep->has_password) {
        ge_ds up = {0};
        ge_ds_cat(&up, ep->has_user ? ep->user : "");
        ge_ds_ch(&up, ':');
        ge_ds_cat(&up, ep->password);
        b64(&auth, (const uint8_t *)up.s, up.len);
        OPENSSL_cleanse(up.s, up.len);
        ge_ds_free(&up);
    }
    if (c->source) {
        if (c->version == 2) {
            ge_ds_cat(&r, "POST /");
            ge_ds_cat(&r, c->mount);
            ge_ds_cat(&r, " HTTP/1.1\r\nHost: ");
            ge_ds_cat(&r, ep->host);
            ge_ds_cat(&r, "\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: ");
            ge_ds_cat(&r, ep->agent);
            ge_ds_cat(&r, "\r\nAuthorization: Basic ");
            ge_ds_catn(&r, auth.s ? auth.s : "", auth.len);
            ge_ds_cat(&r, "\r\nConnection: close\r\nTransfer-Encoding: chunked\r\n\r\n");
        } else {
            ge_ds_cat(&r, "SOURCE ");
            ge_ds_cat(&r, ep->has_password ? ep->password : "");
            ge_ds_cat(&r, " /");
            ge_ds_cat(&r, c->mount);
            ge_ds_cat(&r, "\r\nSource-Agent: ");
            ge_ds_cat(&r, ep->agent);
            ge_ds_cat(&r, "\r\n\r\n");
        }
    } else {
        ge_ds_cat(&r, "GET /");
        ge_ds_cat(&r, c->mount);
        ge_ds_cat(&r, " HTTP/1.1\r\nHost: ");
        ge_ds_cat(&r, ep->host);
        ge_ds_cat(&r, "\r\nUser-Agent: ");
        ge_ds_cat(&r, ep->agent);
        ge_ds_cat(&r, "\r\n");
        if (c->version == 2) ge_ds_cat(&r, "Ntrip-Version: Ntrip/2.0\r\nConnection: close\r\n");
        if (ep->has_password) {
            ge_ds_cat(&r, "Authorization: Basic ");
            ge_ds_catn(&r, auth.s, auth.len);
            ge_ds_cat(&r, "\r\n");
        }
        if (c->gga && c->version == 2) {
            size_t n = strlen(c->gga);
            ge_sv t = ge_sv_trim_end((ge_sv){c->gga, n});
            ge_ds_cat(&r, "Ntrip-GGA: ");
            ge_ds_catn(&r, t.p, t.n);
            ge_ds_cat(&r, "\r\n");
        }
        ge_ds_cat(&r, "\r\n");
        if (c->gga && c->version == 1) ge_ds_cat(&r, c->gga);
    }
    bufferevent_write(c->bev, r.s, r.len);
    if (r.s) OPENSSL_cleanse(r.s, r.len);
    if (auth.s) OPENSSL_cleanse(auth.s, auth.len);
    ge_ds_free(&r);
    ge_ds_free(&auth);
    /* la GGA initiale en NTRIP 2 repart aussi en ligne après l'en-tête (send_gga) */
    if (c->gga && c->version == 2 && !c->source) {
        size_t n = strlen(c->gga);
        ge_sv t = ge_sv_trim_end((ge_sv){c->gga, n});
        char *g = rv_xmalloc(t.n + 3);
        memcpy(g, t.p, t.n);
        memcpy(g + t.n, "\r\n", 3);
        free(c->gga);
        c->gga = g;
    }
}

static void ntc_connected(void *arg, int fd, const char *err)
{
    ntc *c = arg;
    if (fd < 0) {
        ge_ds d = {0};
        if (strcmp(err, "délai dépassé (connexion)") == 0) {
            ntc_fail(c, NE_TIMEOUT, err);
            return;
        }
        ge_ds_cat(&d, "connexion impossible à ");
        ge_ds_cat(&d, c->ep->host);
        ge_ds_ch(&d, ':');
        ge_ds_uint(&d, c->ep->port, 0, false);
        ge_ds_cat(&d, " : ");
        ge_ds_cat(&d, err);
        char *m = rv_ds_take(&d, nullptr);
        ntc_fail(c, NE_CONNECT, m);
        free(m);
        return;
    }
    if (c->ep->tls) {
        c->ssl_ctx = SSL_CTX_new(TLS_client_method());
        SSL_CTX_set_default_verify_paths(c->ssl_ctx);
        SSL_CTX_set_verify(c->ssl_ctx, SSL_VERIFY_PEER, nullptr);
        SSL_CTX_set_min_proto_version(c->ssl_ctx, TLS1_2_VERSION);
        SSL *ssl = SSL_new(c->ssl_ctx);
        SSL_set_tlsext_host_name(ssl, c->ep->host);
        X509_VERIFY_PARAM_set1_host(SSL_get0_param(ssl), c->ep->host, 0);
        c->bev = bufferevent_openssl_socket_new(c->base, fd, ssl, BUFFEREVENT_SSL_CONNECTING,
                                                BEV_OPT_CLOSE_ON_FREE);
        c->ph = PH_TLS;
    } else {
        c->bev = bufferevent_socket_new(c->base, fd, BEV_OPT_CLOSE_ON_FREE);
        c->ph = PH_FIRST;
    }
    bufferevent_setcb(c->bev, ntc_read, nullptr, ntc_event, c);
    bufferevent_enable(c->bev, EV_READ | EV_WRITE);
    c->head_timer = evtimer_new(c->base, head_timeout, c);
    struct timeval tv = {HEADER_TIMEOUT_S, 0};
    if (c->ep->tls) tv.tv_sec = CONNECT_TIMEOUT_MS / 1000 + HEADER_TIMEOUT_S;
    evtimer_add(c->head_timer, &tv);
    send_request(c);
}

/* Client::connect / Source::connect. */
static ntc *ntc_open(struct event_base *base, const rv_endpoint *ep, const char *mount, uint8_t version, bool source,
                     const char *gga, ntc_cb cb, void *ctx)
{
    ntc *c = rv_xmalloc(sizeof *c);
    memset(c, 0, sizeof *c);
    c->base = base;
    c->ep = ep;
    c->mount = rv_xstrndup(mount, strlen(mount));
    c->version = version;
    c->source = source;
    c->gga = gga ? rv_xstrndup(gga, strlen(gga)) : nullptr;
    c->cb = cb;
    c->ctx = ctx;
    rv_reg(c, ntc_dtor);
    const char *what = nullptr;
    if (bad_field(mount))
        what = "le point de montage";
    else if (bad_field(ep->host))
        what = "le nom du caster";
    else if (bad_field(ep->agent))
        what = "l'agent";
    else if (bad_field(ep->has_user ? ep->user : ""))
        what = "l'identifiant";
    else if (bad_field(ep->has_password ? ep->password : ""))
        what = "le mot de passe";
    else if (gga) {
        ge_sv t = ge_sv_trim_end(ge_sv_cstr(gga));
        char *g = rv_xstrndup(t.p, t.n);
        if (bad_field(g)) what = "la GGA";
        free(g);
    }
    if (what) {
        ge_ds d = {0};
        ge_ds_cat(&d, "requête refusée : ");
        ge_ds_cat(&d, what);
        ge_ds_cat(&d, " contient un caractère interdit (fin de ligne, contrôle)");
        char *m = rv_ds_take(&d, nullptr);
        ntc_fail(c, NE_BADREQ, m);
        free(m);
        return c;
    }
    if (source && version == 2 && !ep->has_password) {
        /* `basic_auth().ok_or(Unauthorized)` après la connexion : même effet. */
    }
    char hp[600];
    snprintf(hp, sizeof hp, "%s:%u", ep->host, ep->port);
    c->ph = PH_CONNECT;
    rv_connect(base, hp, CONNECT_TIMEOUT_MS, "délai dépassé (connexion)", ntc_connected, c);
    return c;
}

static void ntc_send_raw(ntc *c, const void *p, size_t n) { bufferevent_write(c->bev, p, n); }

/* ---- Corrections (corrections.rs) --------------------------------------------------------- */
typedef struct {
    rv_shared *s;
    rv_endpoint ep;
    char *mount;
    uint8_t version;
    bool send_gga, relay;
    int64_t gga_interval_ms;
    uint64_t wait_position_s;
    rv_backoff backoff;
    ntc *c;
    struct event *timer;  /* attente de position, reprise */
    struct event *gga_timer;
    rv_sub *epoch_sub;
    gc_framer framer;
    int64_t since_mono;
    char *gga;
    bool waiting, framer_on;
} corr_t;

static void corr_loop(corr_t *k);

static void corr_retry(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    corr_loop(arg);
}

static void corr_after(corr_t *k, rv_cause cause)
{
    if (k->gga_timer) event_del(k->gga_timer);
    rv_decision d = rv_backoff_next(&k->backoff, cause, rv_jitter());
    rv_corr_status *cs = &k->s->corr;
    cs->state = state_of(cause);
    cs->next_retry_ms = (rv_oi){true, rv_now_ms() + (int64_t)(d.wait_s * 1000 + d.wait_ns / 1000000)};
    cs->conflict_hint = d.conflict_hint;
    if (d.conflict_hint)
        rv_log(RV_WARN, "rover_core::corrections", "ntrip %s : 409 persistant, un autre appareil utilise peut-être ce compte",
               k->mount);
    if (k->timer) event_free(k->timer);
    k->timer = evtimer_new(k->s->base, corr_retry, k);
    struct timeval tv = {(time_t)d.wait_s, (suseconds_t)(d.wait_ns / 1000)};
    evtimer_add(k->timer, &tv);
}

static void corr_failed(void *arg, ne_kind kind, const char *msg)
{
    corr_t *k = arg;
    rv_log(RV_WARN, "rover_core::corrections", "ntrip %s : %s", k->mount, msg);
    rv_set_str(&k->s->corr.last_error, msg);
    rv_cause cause = classify(kind, msg);
    ntc *c = k->c;
    k->c = nullptr;
    ntc_free(c);
    corr_after(k, cause);
}

static void corr_gga_tick(evutil_socket_t fd, short what, void *arg);

static void corr_connected(void *arg)
{
    corr_t *k = arg;
    rv_corr_status *cs = &k->s->corr;
    k->since_mono = rv_mono_ms();
    cs->state = "connected";
    rv_hub_nouvelle_session(&k->s->hub);
    cs->sessions++;
    cs->connected_since_ms = (rv_oi){true, rv_now_ms()};
    cs->next_retry_ms.has = false;
    cs->conflict_hint = false;
    if (k->gga) {
        cs->gga_sent++;
        cs->last_gga_ms = (rv_oi){true, rv_now_ms()};
    }
    rv_log(RV_INFO, "rover_core::corrections", "ntrip %s : connecté", k->mount);
    gc_framer_init(&k->framer);
    k->framer_on = true;
    if (k->send_gga) {
        if (!k->gga_timer)
            k->gga_timer = event_new(k->s->base, -1, EV_PERSIST, corr_gga_tick, k);
        const struct timeval tv = {(time_t)(k->gga_interval_ms / 1000),
                                   (suseconds_t)((k->gga_interval_ms % 1000) * 1000)};
        if (!k->gga_timer || event_add(k->gga_timer, &tv) != 0)
            rv_log(RV_ERROR, "rover_core::corrections", "ntrip %s : impossible de programmer l'envoi des GGA", k->mount);
    }
}

static void corr_data(void *arg, const uint8_t *p, size_t n)
{
    corr_t *k = arg;
    rv_shared *s = k->s;
    rv_corr_status *cs = &s->corr;
    if (gc_framer_push(&k->framer, p, n) != GC_OK) return;
    int64_t now = rv_now_ms();
    uint64_t fwd = 0, drop = 0, nt = 0;
    gc_frame f;
    bool has_base = false;
    gc_station_position base = {0};
    while (gc_framer_next_frame(&k->framer, &f) == GC_OK) {
        uint16_t t = gc_frame_msg_type(f.raw, f.len);
        nt++;
        char key[8];
        snprintf(key, sizeof key, "%u", t);
        uint64_t cur = 0;
        (void)rj_as_u64(rj_get(&cs->types, key), &cur);
        rj_set(&cs->types, key, rj_u64(cur + 1));
        if (t == 1005 || t == 1006) {
            size_t off, pl;
            gc_frame_payload(f.raw, f.len, &off, &pl);
            gc_station_position b;
            if (gc_decode_1005(f.raw + off, pl, &b) == GC_OK) {
                base = b;
                has_base = true;
            }
        }
        if (k->relay) rv_bus_send(&s->relay, f.raw, f.len);
        if (rv_link_offer_rtcm(s, f.raw, f.len))
            fwd++;
        else
            drop++;
    }
    cs->bytes_in += n;
    cs->frames_in += nt;
    cs->frames_forwarded += fwd;
    cs->frames_dropped += drop;
    cs->crc_errors = k->framer.crc_errors;
    cs->discarded_bytes = k->framer.discarded;
    if (nt) cs->last_frame_ms = (rv_oi){true, now};
    if (has_base) {
        cs->has_base = true;
        cs->base_station_id = base.station_id;
        cs->base_ecef[0] = base.x;
        cs->base_ecef[1] = base.y;
        cs->base_ecef[2] = base.z;
    }
}

static void corr_closed(void *arg, const char *msg)
{
    corr_t *k = arg;
    const char *m = msg ? msg : "fin de flux";
    rv_log(RV_WARN, "rover_core::corrections", "ntrip %s : %s", k->mount, m);
    k->s->corr.connected_since_ms.has = false;
    rv_set_str(&k->s->corr.last_error, m);
    int64_t el = rv_mono_ms() - k->since_mono;
    rv_backoff_session_ended(&k->backoff, (uint64_t)(el / 1000), (uint32_t)(el % 1000) * 1000000u);
    gc_framer_free(&k->framer);
    k->framer_on = false;
    ntc *c = k->c;
    k->c = nullptr;
    ntc_free(c);
    corr_after(k, RV_CAUSE_DISCONNECT);
}

static void corr_connect(corr_t *k)
{
    if (k->epoch_sub) {
        rv_bus_remove(&k->s->epochs, k->epoch_sub);
        k->epoch_sub = nullptr;
    }
    k->waiting = false;
    k->s->corr.state = "connecting";
    ntc_cb cb = {corr_connected, corr_failed, corr_data, corr_closed};
    k->c = ntc_open(k->s->base, &k->ep, k->mount, k->version, false, k->gga, cb, k);
}

static void corr_got_gga(corr_t *k)
{
    if (k->timer) event_del(k->timer);
    corr_connect(k);
}

static void corr_epoch(void *arg)
{
    corr_t *k = arg;
    if (!k->waiting) return;
    ge_ds g = {0};
    if (rv_shared_caster_gga(k->s, &g)) {
        free(k->gga);
        k->gga = rv_ds_take(&g, nullptr);
        corr_got_gga(k);
    } else
        ge_ds_free(&g);
}

static void corr_wait_timeout(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    corr_t *k = arg;
    ge_ds g = {0};
    free(k->gga);
    k->gga = rv_shared_caster_gga(k->s, &g) ? rv_ds_take(&g, nullptr) : nullptr;
    ge_ds_free(&g);
    corr_connect(k);
}

static void corr_loop(corr_t *k)
{
    free(k->gga);
    k->gga = nullptr;
    if (!k->send_gga) {
        corr_connect(k);
        return;
    }
    k->s->corr.state = "waiting_position";
    ge_ds g = {0};
    if (rv_shared_caster_gga(k->s, &g)) {
        k->gga = rv_ds_take(&g, nullptr);
        corr_connect(k);
        return;
    }
    ge_ds_free(&g);
    k->waiting = true;
    k->epoch_sub = rv_bus_add(&k->s->epochs, nullptr, corr_epoch, k);
    if (k->timer) event_free(k->timer);
    k->timer = evtimer_new(k->s->base, corr_wait_timeout, k);
    struct timeval tv = {(time_t)k->wait_position_s, 0};
    evtimer_add(k->timer, &tv);
}

static void corr_gga_tick(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    corr_t *k = arg;
    if (!k->send_gga || !k->c) return;
    /* NEAR peut attendre une position alors que sa connexion ne livre encore aucun RTCM. */
    ge_ds g = {0};
    if (rv_shared_caster_gga(k->s, &g) && bufferevent_write(k->c->bev, g.s, g.len) == 0) {
        k->s->corr.gga_sent++;
        k->s->corr.last_gga_ms = (rv_oi){true, rv_now_ms()};
    }
    ge_ds_free(&g);
}

static void corr_dtor(void *p)
{
    corr_t *k = p;
    if (k->timer) event_free(k->timer);
    if (k->gga_timer) event_free(k->gga_timer);
    if (k->framer_on) gc_framer_free(&k->framer);
    free(k->mount);
    free(k->gga);
    rv_endpoint_free(&k->ep);
    free(k);
}

void rv_corrections_start(rv_shared *s, rv_endpoint ep, const char *mount, uint8_t version, bool send_gga,
                          uint64_t gga_interval_s, uint64_t wait_position_s, bool relay)
{
    corr_t *k = rv_xmalloc(sizeof *k);
    memset(k, 0, sizeof *k);
    k->s = s;
    k->ep = ep;
    k->mount = rv_xstrndup(mount, strlen(mount));
    k->version = version;
    k->send_gga = send_gga;
    k->relay = relay;
    k->gga_interval_ms = (int64_t)gga_interval_s * 1000;
    k->wait_position_s = wait_position_s;
    rv_reg(k, corr_dtor);
    corr_loop(k);
}

/* ---- Sortie serveur NTRIP (source.rs) ------------------------------------------------------ */
typedef struct {
    rv_shared *s;
    rv_endpoint ep;
    char *mount;
    uint8_t version;
    rv_backoff backoff;
    ntc *c;
    struct event *timer;
    rv_sub *sub;
    int64_t since_mono;
    size_t pending;
} src_t;

static void src_loop(src_t *k);

static void src_retry(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    src_loop(arg);
}

static void src_after(src_t *k, rv_cause cause)
{
    rv_decision d = rv_backoff_next(&k->backoff, cause, rv_jitter());
    k->s->source.state = state_of(cause);
    k->s->source.next_retry_ms = (rv_oi){true, rv_now_ms() + (int64_t)(d.wait_s * 1000 + d.wait_ns / 1000000)};
    if (k->timer) event_free(k->timer);
    k->timer = evtimer_new(k->s->base, src_retry, k);
    struct timeval tv = {(time_t)d.wait_s, (suseconds_t)(d.wait_ns / 1000)};
    evtimer_add(k->timer, &tv);
}

static void src_end(src_t *k, const char *msg)
{
    if (k->sub) {
        rv_bus_remove(&k->s->tap, k->sub);
        k->sub = nullptr;
    }
    rv_log(RV_WARN, "rover_core::source", "serveur ntrip %s : %s", k->mount, msg);
    k->s->source.connected_since_ms.has = false;
    rv_set_str(&k->s->source.last_error, msg);
    int64_t el = rv_mono_ms() - k->since_mono;
    rv_backoff_session_ended(&k->backoff, (uint64_t)(el / 1000), 0);
    ntc *c = k->c;
    k->c = nullptr;
    ntc_free(c);
    src_after(k, RV_CAUSE_DISCONNECT);
}

static void src_failed(void *arg, ne_kind kind, const char *msg)
{
    src_t *k = arg;
    if (k->s->source.state && strcmp(k->s->source.state, "connected") == 0) {
        ge_ds d = {0};
        ge_ds_cat(&d, "envoi : ");
        ge_ds_cat(&d, msg);
        char *m = rv_ds_take(&d, nullptr);
        src_end(k, m);
        free(m);
        return;
    }
    rv_log(RV_WARN, "rover_core::source", "serveur ntrip %s : %s", k->mount, msg);
    rv_set_str(&k->s->source.last_error, msg);
    ntc *c = k->c;
    k->c = nullptr;
    ntc_free(c);
    src_after(k, classify(kind, msg));
}

static void src_chunk(void *arg, const uint8_t *p, size_t n)
{
    src_t *k = arg;
    if (!k->c || k->c->ph != PH_BODY) return;
    if (k->pending >= RV_SOURCE_QUEUE) {
        k->s->source.chunks_dropped++;
        return;
    }
    if (k->version == 2) {
        if (n == 0) return;
        char h[32];
        int hl = snprintf(h, sizeof h, "%zx\r\n", n);
        ntc_send_raw(k->c, h, (size_t)hl);
        ntc_send_raw(k->c, p, n);
        ntc_send_raw(k->c, "\r\n", 2);
    } else
        ntc_send_raw(k->c, p, n);
    k->pending++;
    k->s->source.bytes_out += n;
    k->s->source.chunks_out++;
    k->s->source.last_send_ms = (rv_oi){true, rv_now_ms()};
}

static void src_written(struct bufferevent *bev, void *arg)
{
    (void)bev;
    src_t *k = arg;
    k->pending = 0;
}

static void src_event(struct bufferevent *bev, short what, void *arg)
{
    (void)bev;
    src_t *k = arg;
    if (what & BEV_EVENT_TIMEOUT) {
        src_end(k, "envoi : délai dépassé");
        return;
    }
    if (what & BEV_EVENT_ERROR) {
        ge_ds d = {0};
        ge_ds_cat(&d, "envoi : ");
        rv_io_error(&d, EVUTIL_SOCKET_ERROR() ? EVUTIL_SOCKET_ERROR() : EPIPE);
        char *m = rv_ds_take(&d, nullptr);
        src_end(k, m);
        free(m);
    }
}

static void src_connected(void *arg)
{
    src_t *k = arg;
    k->since_mono = rv_mono_ms();
    k->s->source.state = "connected";
    k->s->source.sessions++;
    k->s->source.connected_since_ms = (rv_oi){true, rv_now_ms()};
    k->s->source.next_retry_ms.has = false;
    rv_log(RV_INFO, "rover_core::source", "serveur ntrip %s : connecté", k->mount);
    if (k->version == 2 && !k->ep.has_password) {
        /* NTRIP 2 sans mot de passe : `Unauthorized` (validate l'interdit). */
    }
    bufferevent_setcb(k->c->bev, nullptr, src_written, src_event, k);
    struct timeval wt = {SEND_TIMEOUT_S, 0};
    bufferevent_set_timeouts(k->c->bev, nullptr, &wt);
    k->pending = 0;
    k->sub = rv_bus_add(&k->s->tap, src_chunk, nullptr, k);
}

static void src_data(void *arg, const uint8_t *p, size_t n)
{
    (void)arg;
    (void)p;
    (void)n;
}

static void src_closed(void *arg, const char *msg)
{
    (void)arg;
    (void)msg;
}

static void src_loop(src_t *k)
{
    k->s->source.state = "connecting";
    ntc_cb cb = {src_connected, src_failed, src_data, src_closed};
    k->c = ntc_open(k->s->base, &k->ep, k->mount, k->version, true, nullptr, cb, k);
}

static void src_dtor(void *p)
{
    src_t *k = p;
    if (k->timer) event_free(k->timer);
    free(k->mount);
    rv_endpoint_free(&k->ep);
    free(k);
}

void rv_source_start(rv_shared *s, rv_endpoint ep, const char *mount, uint8_t version)
{
    src_t *k = rv_xmalloc(sizeof *k);
    memset(k, 0, sizeof *k);
    k->s = s;
    k->ep = ep;
    k->mount = rv_xstrndup(mount, strlen(mount));
    k->version = version;
    rv_reg(k, src_dtor);
    src_loop(k);
}
