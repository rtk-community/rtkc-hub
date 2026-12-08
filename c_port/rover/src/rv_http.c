/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* rover-core : api.rs (API locale) sur libevent : HTTP/1.1 écrit à la main pour reproduire les
 * réponses d'axum 0.8 et de hyper 1 (en-têtes en minuscules, dans le même ordre, `date`),
 * gardes `Host` et `Origin`, routes, 404 et 405, et le flux WebSocket (RFC 6455, SHA-1 et
 * base64 d'OpenSSL pour la poignée de main). */
#define _POSIX_C_SOURCE 200809L
#include "rover/rv_rt.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/listener.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

/* Tampon de lecture de hyper (DEFAULT_MAX_BUFFER_SIZE = 8192 + 4096 * 100) : une tête plus
 * longue reçoit 431, comme au-delà de 100 en-têtes. */
#define MAX_HEAD 417792
#define WS_HEARTBEAT_S 2
#define WS_SEND_TIMEOUT_S 5

void rv_base64(ge_ds *d, const uint8_t *b, size_t n);

typedef struct {
    rv_shared *s;
    char **origins;
    size_t *origins_n;
    size_t n_origins;
    struct evconnlistener *l;
} api_t;

typedef struct {
    api_t *a;
    struct bufferevent *bev;
    bool ws, closing, close_after, req_close;
    /* WebSocket */
    rv_sub *epoch_sub;
    struct event *hb;
    ge_ds frame; /* trame reçue en cours */
} conn_t;

static void conn_end(conn_t *c)
{
    if (c->closing) return;
    c->closing = true;
    rv_unreg(c);
    if (c->epoch_sub) rv_bus_remove(&c->a->s->epochs, c->epoch_sub);
    if (c->hb) event_free(c->hb);
    ge_ds_free(&c->frame);
    bufferevent_free(c->bev);
    free(c);
}

static void http_date(ge_ds *d)
{
    static const char *const W[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *const M[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    time_t t = time(nullptr);
    struct tm tm;
    gmtime_r(&t, &tm);
    char b[64];
    snprintf(b, sizeof b, "%s, %02d %s %04d %02d:%02d:%02d GMT", W[tm.tm_wday], tm.tm_mday, M[tm.tm_mon], tm.tm_year + 1900,
             tm.tm_hour, tm.tm_min, tm.tm_sec);
    ge_ds_cat(d, b);
}

static void request_id(char out[27])
{
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    for (int i = 0; i < 26;) {
        unsigned char b;
        if (RAND_bytes(&b, 1) != 1) b = (unsigned char)rand();
        /* rand::distributions::Alphanumeric : tirage par rejet sur 6 bits */
        unsigned v = b >> 2;
        if (v < 62) out[i++] = A[v];
    }
    out[26] = 0;
}

static const char *reason(int st)
{
    switch (st) {
    case 101: return "Switching Protocols";
    case 200: return "OK";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 426: return "Upgrade Required";
    case 431: return "Request Header Fields Too Large";
    case 503: return "Service Unavailable";
    default: return "";
    }
}

static void respond(conn_t *c, int st, const char *extra_headers, const char *ctype, const char *body, size_t bn,
                    bool head)
{
    ge_ds r = {0};
    char line[64];
    snprintf(line, sizeof line, "HTTP/1.1 %d %s\r\n", st, reason(st));
    ge_ds_cat(&r, line);
    if (ctype) {
        ge_ds_cat(&r, "content-type: ");
        ge_ds_cat(&r, ctype);
        ge_ds_cat(&r, "\r\n");
    }
    if (extra_headers) ge_ds_cat(&r, extra_headers);
    ge_ds_cat(&r, "content-length: ");
    ge_ds_uint(&r, bn, 0, false);
    if (c->req_close) ge_ds_cat(&r, "\r\nconnection: close");
    ge_ds_cat(&r, "\r\ndate: ");
    http_date(&r);
    ge_ds_cat(&r, "\r\n\r\n");
    if (!head && bn) ge_ds_catn(&r, body, bn);
    bufferevent_write(c->bev, r.s, r.len);
    ge_ds_free(&r);
}

static void api_reply(conn_t *c, int st, rj *body, const char *more, bool head)
{
    char rid[27];
    request_id(rid);
    ge_ds h = {0};
    ge_ds_cat(&h, "api-version: 1\r\ncache-control: no-store\r\nx-request-id: ");
    ge_ds_cat(&h, rid);
    ge_ds_cat(&h, "\r\n");
    if (more) ge_ds_cat(&h, more);
    if (rj_is_null(rj_get(body, "request_id")) && body->k == RJ_OBJ && rj_get(body, "code")->k == RJ_STR)
        rj_set(body, "request_id", rj_str(rid));
    size_t n;
    char *s = rj_to_string(body, &n);
    respond(c, st, h.s, "application/json", s, n, head);
    free(s);
    ge_ds_free(&h);
    rj_free(body);
}

static void api_error(conn_t *c, int st, const char *code, const char *msg, bool has_retry, uint64_t retry, const char *more,
                      bool head)
{
    rj o = rj_obj();
    rj_set(&o, "error", rj_str(msg));
    rj_set(&o, "code", rj_str(code));
    rj_set(&o, "retryable", rj_bool(has_retry));
    rj_set(&o, "retry_after_s", has_retry ? rj_u64(retry) : rj_null());
    ge_ds h = {0};
    if (has_retry) {
        ge_ds_cat(&h, "retry-after: ");
        ge_ds_uint(&h, retry, 0, false);
        ge_ds_cat(&h, "\r\n");
    }
    if (more) ge_ds_cat(&h, more);
    api_reply(c, st, &o, h.s, head);
    ge_ds_free(&h);
}

/* ---- WebSocket ------------------------------------------------------------------------------ */
static void ws_send_text(conn_t *c, const char *p, size_t n)
{
    uint8_t h[10];
    size_t hl;
    h[0] = 0x81;
    if (n < 126) {
        h[1] = (uint8_t)n;
        hl = 2;
    } else if (n < 65536) {
        h[1] = 126;
        h[2] = (uint8_t)(n >> 8);
        h[3] = (uint8_t)n;
        hl = 4;
    } else {
        h[1] = 127;
        for (int k = 0; k < 8; k++) h[2 + k] = (uint8_t)((uint64_t)n >> (56 - 8 * k));
        hl = 10;
    }
    bufferevent_write(c->bev, h, hl);
    bufferevent_write(c->bev, p, n);
}

static void ws_push(conn_t *c)
{
    rj v = rv_shared_position(c->a->s);
    size_t n;
    char *s = rj_to_string(&v, &n);
    rj_free(&v);
    ws_send_text(c, s, n);
    free(s);
    struct timeval tv = {WS_HEARTBEAT_S, 0};
    evtimer_add(c->hb, &tv);
}

static void ws_tick(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    ws_push(arg);
}

static void ws_epoch(void *arg)
{
    conn_t *c = arg;
    if (!c->closing) ws_push(c);
}

/* Trames du client : fermeture (ou erreur) seulement ; le reste est ignoré. */
static void ws_read(conn_t *c, struct evbuffer *in)
{
    for (;;) {
        size_t len = evbuffer_get_length(in);
        if (len < 2) return;
        uint8_t h[14];
        evbuffer_copyout(in, h, len < 14 ? len : 14);
        uint8_t op = h[0] & 0x0F;
        bool masked = h[1] & 0x80;
        uint64_t pl = h[1] & 0x7F;
        size_t hl = 2;
        if (pl == 126) {
            if (len < 4) return;
            pl = (uint64_t)h[2] << 8 | h[3];
            hl = 4;
        } else if (pl == 127) {
            if (len < 10) return;
            pl = 0;
            for (int k = 0; k < 8; k++) pl = pl << 8 | h[2 + k];
            hl = 10;
        }
        if (masked) hl += 4;
        if (pl > (1u << 26)) {
            conn_end(c);
            return;
        }
        if (len < hl + pl) return;
        evbuffer_drain(in, hl + (size_t)pl);
        if (op == 0x8 || !masked) {
            c->close_after = true;
            bufferevent_disable(c->bev, EV_READ);
            if (evbuffer_get_length(bufferevent_get_output(c->bev)) == 0) conn_end(c);
            return;
        }
    }
}

static void ws_open(conn_t *c, const char *key, size_t kn)
{
    ge_ds k = {0};
    ge_ds_catn(&k, key, kn);
    ge_ds_cat(&k, "258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
    uint8_t dig[SHA_DIGEST_LENGTH];
    SHA1((const unsigned char *)k.s, k.len, dig);
    ge_ds_free(&k);
    ge_ds h = {0};
    ge_ds_cat(&h, "HTTP/1.1 101 Switching Protocols\r\nconnection: upgrade\r\nupgrade: websocket\r\nsec-websocket-accept: ");
    rv_base64(&h, dig, sizeof dig);
    ge_ds_cat(&h, "\r\ndate: ");
    http_date(&h);
    ge_ds_cat(&h, "\r\n\r\n");
    bufferevent_write(c->bev, h.s, h.len);
    ge_ds_free(&h);
    c->ws = true;
    struct timeval wt = {WS_SEND_TIMEOUT_S, 0};
    bufferevent_set_timeouts(c->bev, nullptr, &wt);
    c->hb = evtimer_new(c->a->s->base, ws_tick, c);
    c->epoch_sub = rv_bus_add(&c->a->s->epochs, nullptr, ws_epoch, c);
    ws_push(c);
}

/* ---- Requêtes --------------------------------------------------------------------------------- */
typedef struct {
    ge_sv name, value;
} hdr;

static const hdr *find_hdr(const hdr *h, size_t n, const char *name)
{
    for (size_t i = 0; i < n; i++)
        if (ge_sv_eq_ignore_ascii_case(h[i].name, ge_sv_cstr(name))) return &h[i];
    return nullptr;
}

/* `HeaderValue::to_str` : caractères visibles ou tabulation. */
static bool visible(ge_sv v)
{
    for (size_t i = 0; i < v.n; i++) {
        unsigned char ch = (unsigned char)v.p[i];
        if (!(ch == '\t' || (ch >= 0x20 && ch < 0x7f))) return false;
    }
    return true;
}

static bool contains_ci(ge_sv h, const char *needle)
{
    size_t k = strlen(needle);
    for (size_t i = 0; i + k <= h.n; i++) {
        bool ok = true;
        for (size_t j = 0; j < k && ok; j++) {
            char a = h.p[i + j];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            ok = a == needle[j];
        }
        if (ok) return true;
    }
    return false;
}

static void handle(conn_t *c, ge_sv method, ge_sv target, const hdr *h, size_t nh)
{
    api_t *a = c->a;
    rv_shared *s = a->s;
    bool head = ge_sv_eq(method, "HEAD");
    const hdr *hh = find_hdr(h, nh, "host");
    bool has_host = hh && visible(hh->value);
    if (has_host && !rv_host_allowed(hh->value.p, hh->value.n)) {
        api_error(c, 403, "forbidden_host", "en-tête Host refusé : appeler l'API par son adresse IP ou par localhost", false, 0,
                  nullptr, head);
        return;
    }
    const hdr *ho = find_hdr(h, nh, "origin");
    if (ho) {
        bool ok = visible(ho->value) &&
                  rv_origin_allowed(ho->value.p, ho->value.n, has_host ? hh->value.p : nullptr, has_host ? hh->value.n : 0,
                                    has_host, a->origins, a->origins_n, a->n_origins);
        if (!ok) {
            api_error(c, 403, "forbidden_origin", "origine web non autorisée (api.allowed_origins)", false, 0, nullptr, head);
            return;
        }
    }
    ge_sv path = target;
    const char *q = memchr(target.p, '?', target.n);
    if (q) path.n = (size_t)(q - target.p);
    int route = ge_sv_eq(path, "/api/v1/position") ? 1 : ge_sv_eq(path, "/api/v1/status") ? 2 : ge_sv_eq(path, "/api/v1/stream") ? 3 : 0;
    if (route == 0) {
        api_error(c, 404, "not_found", "route inconnue", false, 0, nullptr, head);
        return;
    }
    if (!ge_sv_eq(method, "GET") && !head) {
        api_error(c, 405, "method_not_allowed", "méthode non prise en charge", false, 0, "allow: GET,HEAD\r\n", head);
        return;
    }
    if (route == 1) {
        if (!rv_shared_has_position(s)) {
            api_error(c, 503, "no_position", "aucune position reçue du récepteur pour le moment", true, 1, nullptr, head);
            return;
        }
        rj v = rv_shared_position(s);
        api_reply(c, 200, &v, nullptr, head);
        return;
    }
    if (route == 2) {
        rj v = rv_shared_status(s);
        api_reply(c, 200, &v, nullptr, head);
        return;
    }
    /* WebSocketUpgrade */
    const char *rej = nullptr;
    int st = 400;
    const hdr *x;
    if (!ge_sv_eq(method, "GET")) {
        rej = "Request method must be `GET`";
        st = 405;
    } else if (!(x = find_hdr(h, nh, "connection")) || !ge_utf8_valid(x->value.p, x->value.n) || !contains_ci(x->value, "upgrade"))
        rej = "Connection header did not include 'upgrade'";
    else if (!(x = find_hdr(h, nh, "upgrade")) || !ge_sv_eq_ignore_ascii_case(x->value, ge_sv_cstr("websocket")))
        rej = "`Upgrade` header did not include 'websocket'";
    else if (!find_hdr(h, nh, "sec-websocket-key"))
        rej = "`Sec-WebSocket-Key` header missing";
    else if (!(x = find_hdr(h, nh, "sec-websocket-version")) || !ge_sv_eq_ignore_ascii_case(x->value, ge_sv_cstr("13")))
        rej = "`Sec-WebSocket-Version` header did not include '13'";
    if (rej) {
        respond(c, st, nullptr, "text/plain; charset=utf-8", rej, strlen(rej), head);
        return;
    }
    x = find_hdr(h, nh, "sec-websocket-key");
    ws_open(c, x->value.p, x->value.n);
}

/* Lit une requête complète (en-tête et corps de Content-Length) ; faux s'il manque des octets. */
static int one_request(conn_t *c, struct evbuffer *in)
{
    struct evbuffer_ptr e = evbuffer_search(in, "\r\n\r\n", 4, nullptr);
    if (e.pos < 0) {
        if (evbuffer_get_length(in) > MAX_HEAD) return -3;
        return 0;
    }
    size_t hl = (size_t)e.pos + 4;
    if (hl > MAX_HEAD) return -3;
    char *raw = rv_xmalloc(hl + 1);
    evbuffer_copyout(in, raw, hl);
    raw[hl] = 0;
    /* Octet nul dans la tête : jeton invalide pour httparse (400, comme hyper). */
    if (memchr(raw, 0, hl)) {
        free(raw);
        return -1;
    }
    hdr hs[100];
    size_t nh = 0;
    char *line = raw, *end = raw + hl - 2;
    char *nl = strstr(line, "\r\n");
    ge_sv reqline = {line, (size_t)(nl - line)};
    line = nl + 2;
    bool bad = false;
    while (line < end) {
        nl = strstr(line, "\r\n");
        if (!nl || nl == line) break;
        char *colon = memchr(line, ':', (size_t)(nl - line));
        if (nh == 100) {
            free(raw);
            return -3;
        }
        if (!colon) {
            bad = true;
            break;
        }
        ge_sv name = {line, (size_t)(colon - line)};
        ge_sv val = {colon + 1, (size_t)(nl - colon - 1)};
        while (val.n && (val.p[0] == ' ' || val.p[0] == '\t')) val.p++, val.n--;
        while (val.n && (val.p[val.n - 1] == ' ' || val.p[val.n - 1] == '\t')) val.n--;
        for (size_t i = 0; i < name.n; i++)
            if ((unsigned char)name.p[i] <= ' ' || name.p[i] == 0x7f) bad = true;
        hs[nh++] = (hdr){name, val};
        line = nl + 2;
    }
    /* ligne de requête : méthode, cible, version */
    ge_ws_iter w = ge_ws(reqline);
    ge_sv m = {0}, t = {0}, v = {0}, extra;
    if (!ge_ws_next(&w, &m) || !ge_ws_next(&w, &t) || !ge_ws_next(&w, &v) || ge_ws_next(&w, &extra)) bad = true;
    if (!bad && !(ge_sv_eq(v, "HTTP/1.1") || ge_sv_eq(v, "HTTP/1.0"))) bad = true;
    uint64_t clen = 0;
    const hdr *cl = find_hdr(hs, nh, "content-length");
    if (cl && !ge_parse_uint(cl->value, UINT64_MAX, &clen)) bad = true;
    if (bad) {
        free(raw);
        return -1;
    }
    if (evbuffer_get_length(in) < hl + clen) {
        free(raw);
        return 0;
    }
    evbuffer_drain(in, hl + (size_t)clen);
    const hdr *conn = find_hdr(hs, nh, "connection");
    bool close = (conn && contains_ci(conn->value, "close")) ||
                 (ge_sv_eq(v, "HTTP/1.0") && !(conn && contains_ci(conn->value, "keep-alive")));
    c->req_close = close;
    handle(c, m, t, hs, nh);
    free(raw);
    if (c->ws) return 2;
    if (close) {
        c->close_after = true;
        bufferevent_disable(c->bev, EV_READ);
        return 2;
    }
    return 1;
}

static void conn_dtor(void *p) { conn_end(p); }

static void conn_read(struct bufferevent *bev, void *arg)
{
    conn_t *c = arg;
    struct evbuffer *in = bufferevent_get_input(bev);
    if (c->ws) {
        ws_read(c, in);
        return;
    }
    for (;;) {
        int r = one_request(c, in);
        if (r == 0) return;
        if (r < 0) {
            /* Erreur de lecture de hyper : « connection: close » avant la longueur. */
            c->req_close = false;
            respond(c, r == -3 ? 431 : 400, "connection: close\r\n", nullptr, "", 0, false);
            c->close_after = true;
            bufferevent_disable(c->bev, EV_READ);
            return;
        }
        if (r == 2) {
            if (c->ws) ws_read(c, in);
            return;
        }
    }
}

static void conn_written(struct bufferevent *bev, void *arg)
{
    (void)bev;
    conn_t *c = arg;
    if (c->close_after) conn_end(c);
}

static void conn_event(struct bufferevent *bev, short what, void *arg)
{
    (void)bev;
    conn_t *c = arg;
    if (what & (BEV_EVENT_EOF | BEV_EVENT_ERROR | BEV_EVENT_TIMEOUT)) conn_end(c);
}

static void api_accept(struct evconnlistener *l, evutil_socket_t fd, struct sockaddr *sa, int sl, void *arg)
{
    (void)l;
    (void)sa;
    (void)sl;
    conn_t *c = rv_xmalloc(sizeof *c);
    memset(c, 0, sizeof *c);
    c->a = arg;
    rv_reg(c, conn_dtor);
    c->bev = bufferevent_socket_new(c->a->s->base, fd, BEV_OPT_CLOSE_ON_FREE);
    bufferevent_setcb(c->bev, conn_read, conn_written, conn_event, c);
    bufferevent_enable(c->bev, EV_READ | EV_WRITE);
}

static void api_dtor(void *p)
{
    api_t *a = p;
    evconnlistener_free(a->l);
    for (size_t i = 0; i < a->n_origins; i++) free(a->origins[i]);
    free(a->origins);
    free(a->origins_n);
    free(a);
}

void rv_api_start(rv_shared *s, int fd, char **origins, const size_t *origins_n, size_t n_origins)
{
    api_t *a = rv_xmalloc(sizeof *a);
    memset(a, 0, sizeof *a);
    a->s = s;
    a->n_origins = n_origins;
    a->origins = rv_xmalloc((n_origins + 1) * sizeof *a->origins);
    a->origins_n = rv_xmalloc((n_origins + 1) * sizeof *a->origins_n);
    for (size_t i = 0; i < n_origins; i++) {
        a->origins[i] = rv_xstrndup(origins[i], origins_n[i]);
        a->origins_n[i] = origins_n[i];
    }
    a->l = evconnlistener_new(s->base, api_accept, a, LEV_OPT_CLOSE_ON_FREE, -1, fd);
    rv_reg(a, api_dtor);
}
