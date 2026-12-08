/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Essais du pont Android (rv_android.c) : les trois essais de rover-android/src/lib.rs repris
 * (relevé sans rover ; liaison de la plateforme, corrections et position face à un faux caster
 * NTRIP v1 sur 127.0.0.1 ; configuration refusée sans planter), plus l'UTF-8 modifié de Java.
 * Les fonctions JNI sont comparées à la bibliothèque Rust par compare_android.py (vraie JVM). */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "rv_android.h"
#include "rover/rv_json.h"

static int checks, failures;

#define CHECK(c)                                                                       \
    do {                                                                               \
        checks++;                                                                      \
        if (!(c)) {                                                                    \
            failures++;                                                                \
            fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c);             \
        }                                                                              \
    } while (0)

static int64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static rj parse(const char *s)
{
    rj v;
    if (!rj_parse(s, strlen(s), &v, nullptr)) return rj_null();
    return v;
}

/* ---- releve_sans_rover -------------------------------------------------------------------- */
static void test_releve(void)
{
    size_t n;
    char *r = rva_releve("{\"op\":\"projeter\",\"lat\":46.5,\"lon\":3.0}", 38, &n);
    rj v = parse(r);
    bool ok = false;
    double e = 0;
    CHECK(rj_as_bool(rj_get(&v, "ok"), &ok) && ok);
    CHECK(rj_as_f64(rj_get(&v, "e"), &e) && e == 700000.0);
    rj_free(&v);
    free(r);
    r = rva_releve("{}", 2, &n);
    v = parse(r);
    CHECK(rj_as_bool(rj_get(&v, "ok"), &ok) && !ok);
    rj_free(&v);
    free(r);
}

/* ---- faux caster NTRIP v1 ----------------------------------------------------------------- */
static uint32_t crc24q(const uint8_t *p, size_t n)
{
    uint32_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint32_t)p[i] << 16;
        for (int k = 0; k < 8; k++) {
            crc <<= 1;
            if (crc & 0x1000000) crc ^= 0x1864CFB;
        }
    }
    return crc & 0xFFFFFF;
}

/* `gnss_codec::encode_frame` : D3, longueur sur 10 bits, charge, CRC-24Q. */
static size_t frame(const uint8_t *pl, size_t n, uint8_t *out)
{
    out[0] = 0xD3;
    out[1] = (uint8_t)(n >> 8);
    out[2] = (uint8_t)n;
    memcpy(out + 3, pl, n);
    uint32_t c = crc24q(out, n + 3);
    out[n + 3] = (uint8_t)(c >> 16);
    out[n + 4] = (uint8_t)(c >> 8);
    out[n + 5] = (uint8_t)c;
    return n + 6;
}

static atomic_bool g_stop;
static pthread_t g_clients[64];
static atomic_int g_nclients;
static pthread_t g_caster;

static void *client(void *arg)
{
    int c = (int)(intptr_t)arg;
    char req[2048];
    size_t got = 0;
    while (got < sizeof req - 1) {
        ssize_t k = read(c, req + got, sizeof req - 1 - got);
        if (k <= 0) {
            close(c);
            return nullptr;
        }
        got += (size_t)k;
        req[got] = 0;
        if (strstr(req, "\r\n\r\n")) break;
    }
    if (write(c, "ICY 200 OK\r\n\r\n", 14) != 14) {
        close(c);
        return nullptr;
    }
    static const uint8_t A[] = {0x3E, 0xD0, 0x01, 0x02}, B[] = {0x43, 0x50, 0x05, 0x06, 0x07, 0x08};
    uint8_t out[64];
    size_t n = frame(A, sizeof A, out);
    n += frame(B, sizeof B, out + n);
    while (!atomic_load(&g_stop)) {
        if (write(c, out, n) != (ssize_t)n) break;
        struct timespec ts = {0, 200000000L};
        nanosleep(&ts, nullptr);
    }
    close(c);
    return nullptr;
}

static void *caster(void *arg)
{
    int l = (int)(intptr_t)arg;
    for (;;) {
        int c = accept(l, nullptr, nullptr);
        if (c < 0) return nullptr;
        int k = atomic_load(&g_nclients);
        if (k >= 64 || pthread_create(&g_clients[k], nullptr, client, (void *)(intptr_t)c) != 0)
            close(c);
        else
            atomic_store(&g_nclients, k + 1);
    }
}

static int fake_caster(int *port)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t al = sizeof a;
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) != 0 || listen(s, 8) != 0 ||
        getsockname(s, (struct sockaddr *)&a, &al) != 0)
        return -1;
    *port = ntohs(a.sin_port);
    if (pthread_create(&g_caster, nullptr, caster, (void *)(intptr_t)s) != 0) return -1;
    return s;
}

static size_t gga(char *out)
{
    static const char S[] = "GNGGA,123519.00,4850.14800,N,00220.18400,E,4,12,0.58,67.012,M,46.123,M,1.0,0042";
    uint8_t x = 0;
    for (const char *p = S; *p; p++) x ^= (uint8_t)*p;
    return (size_t)snprintf(out, 128, "$%s*%02X\r\n", S, x);
}

static void test_liaison(void)
{
    int port = 0;
    int l = fake_caster(&port);
    CHECK(l >= 0);
    if (l < 0) return;
    char cfg[512];
    snprintf(cfg, sizeof cfg,
             "{\"ntrip\":{\"host\":\"127.0.0.1\",\"port\":%d,\"mountpoint\":\"NEAR\",\"version\":1,"
             "\"gga_interval_s\":1,\"wait_position_s\":5},\"nmea\":[{\"kind\":\"tcp_server\",\"listen\":\"127.0.0.1:0\"}],"
             "\"api\":{\"enabled\":false}}",
             port);
    char dir[] = "/tmp/test-android-XXXXXX";
    CHECK(mkdtemp(dir) != nullptr);
    ge_ds err = {0};
    rva_bridge *b = rva_start(cfg, strlen(cfg), dir, &err);
    CHECK(b != nullptr);
    if (!b) {
        fprintf(stderr, "  %.*s\n", (int)err.len, err.s);
        ge_ds_free(&err);
        return;
    }
    char g[128];
    size_t gl = gga(g);
    /* Sans liaison : pas de correction, l'attente a lieu quand même. */
    int64_t t0 = mono_ms();
    uint8_t *p;
    size_t n;
    CHECK(!rva_drain(b, 50, &p, &n));
    CHECK(mono_ms() - t0 >= 45);
    CHECK(!rva_feed(b, (const uint8_t *)g, gl, &err));
    CHECK(err.s && !strcmp(err.s, "aucune liaison"));
    ge_ds_free(&err);

    CHECK(rva_attach(b, &err));
    ge_ds rtcm = {0};
    bool fed = true;
    for (int i = 0; i < 50 && rtcm.len < 20; i++) {
        fed = rva_feed(b, (const uint8_t *)g, gl, &err) && fed;
        if (rva_drain(b, 200, &p, &n)) {
            ge_ds_catn(&rtcm, (const char *)p, n);
            free(p);
        }
    }
    CHECK(fed);
    CHECK(rtcm.len >= 20);
    CHECK(rtcm.len && (uint8_t)rtcm.s[0] == 0xD3);
    ge_ds_free(&rtcm);
    char *pos = rva_position(b);
    rj v = parse(pos);
    const char *q;
    size_t qn;
    double lat = 0;
    CHECK(rj_as_str(rj_get(rj_get(&v, "fix"), "quality"), &q, &qn) && qn == 5 && !memcmp(q, "fixed", 5));
    CHECK(rj_as_f64(rj_get(rj_get(&v, "fix"), "lat"), &lat) && fabs(lat - 48.8358) < 1e-3);
    CHECK(rj_as_str(rj_get(rj_get(&v, "corrections"), "mountpoint"), &q, &qn) && qn == 4 && !memcmp(q, "NEAR", 4));
    rj_free(&v);
    free(pos);
    char *st = rva_status(b);
    v = parse(st);
    bool att = false;
    CHECK(rj_as_bool(rj_get(rj_get(&v, "platform"), "attached"), &att) && att);
    const rj *outs = rj_get(&v, "nmea_outputs");
    CHECK(outs && outs->k == RJ_ARR && outs->a.n >= 1 &&
          rj_as_str(rj_get(&outs->a.v[0], "address"), &q, &qn) && qn > 10 && !memcmp(q, "127.0.0.1:", 10));
    rj_free(&v);
    free(st);

    /* Liaison perdue puis rouverte : le cœur reprend la nouvelle. */
    rva_detach(b);
    CHECK(!rva_feed(b, (const uint8_t *)g, gl, &err));
    ge_ds_free(&err);
    CHECK(rva_attach(b, &err));
    size_t again = 0;
    fed = true;
    for (int i = 0; i < 30 && !again; i++) {
        fed = rva_feed(b, (const uint8_t *)g, gl, &err) && fed;
        if (rva_drain(b, 200, &p, &n)) {
            again += n;
            free(p);
        }
    }
    CHECK(fed);
    CHECK(again > 0);
    st = rva_status(b);
    v = parse(st);
    CHECK(rj_as_bool(rj_get(rj_get(&v, "platform"), "attached"), &att) && att);
    rj_free(&v);
    free(st);
    rva_stop(b);
    ge_ds_free(&err);
    atomic_store(&g_stop, true);
    shutdown(l, SHUT_RDWR);
    CHECK(pthread_join(g_caster, nullptr) == 0);
    close(l);
    bool joined = true;
    for (int i = 0; i < atomic_load(&g_nclients); i++) joined = pthread_join(g_clients[i], nullptr) == 0 && joined;
    CHECK(joined);
    rmdir(dir);
}

/* ---- configuration_refusee_sans_planter --------------------------------------------------- */
static void test_refus(void)
{
    ge_ds e = {0};
    CHECK(!rva_start("pas du json", 11, ".", &e));
    CHECK(e.s && !strcmp(e.s, "configuration JSON illisible: expected value at line 1 column 1"));
    ge_ds_free(&e);
    static const char C[] = "{\"ntrip\": {\"host\": \"\", \"port\": 2101, \"mountpoint\": \"X\"}}";
    CHECK(!rva_start(C, sizeof C - 1, ".", &e));
    CHECK(e.s && !strcmp(e.s, "ntrip : `host` vide"));
    ge_ds_free(&e);
    CHECK(!rva_start("[1]", 3, ".", &e));
    CHECK(e.s && !strcmp(e.s, "configuration : objet JSON attendu"));
    ge_ds_free(&e);
    static const char D[] = "{\"ntrip\": {\"host\": \"h\", \"port\": null, \"mountpoint\": \"X\"}}";
    CHECK(!rva_start(D, sizeof D - 1, ".", &e));
    CHECK(e.s && !strcmp(e.s, "configuration du rover: invalid type: null, expected u16"));
    ge_ds_free(&e);
    rva_set_error("essai", 5);
    size_t n;
    char *m = rva_last_error(&n);
    CHECK(n == 5 && !strcmp(m, "essai"));
    free(m);
}

/* ---- UTF-8 modifié ------------------------------------------------------------------------ */
static void mutf8(const char *in, size_t n, const char *want, size_t wn)
{
    ge_ds d = {0};
    rva_from_mutf8(in, n, &d);
    CHECK(d.len == wn && (!wn || !memcmp(d.s, want, wn)));
    ge_ds_free(&d);
}

static void test_mutf8(void)
{
    mutf8("abc", 3, "abc", 3);
    mutf8("a\xC0\x80" "b", 4, "a\0b", 3);
    mutf8("\xED\xA0\xBD\xED\xB8\x80", 6, "\xF0\x9F\x98\x80", 4);
    /* surrogat isolé : lecture « lossy » de tous les octets */
    mutf8("\xED\xA0\x80x\xC0\x80", 6, "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBDx\xEF\xBF\xBD\xEF\xBF\xBD", 16);
    ge_ds d = {0};
    rva_to_mutf8("a\0\xF0\x9F\x98\x80\xC3\xA9", 8, &d);
    CHECK(d.len == 11 && !memcmp(d.s, "a\xC0\x80\xED\xA0\xBD\xED\xB8\x80\xC3\xA9", 11));
    ge_ds_free(&d);
}

int main(void)
{
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) return 1;
    test_mutf8();
    test_releve();
    test_refus();
    test_liaison();
    rva_shutdown();
    printf("test_android : %d vérifications, %d échecs\n", checks, failures);
    return failures ? 1 : 0;
}
