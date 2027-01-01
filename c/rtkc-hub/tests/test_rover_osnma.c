/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "rover/rv_rt.h"

static void test_demux(void)
{
    uint8_t p[28 + 4 * 63] = {
        [0] = 3, [1] = 5, [2] = 0xff, [3] = 3, [24] = 0x7f,
        [29] = 0x80, [33] = 0x80, [sizeof p - 3] = 0x80,
    };
    size_t n;
    uint8_t *trame = rv_encode_ubx(0x27, 0x0a, p, sizeof p, &n);
    rv_demux d;
    rv_demux_init(&d);
    rv_items items = {0};
    for (size_t i = 0; i + 1 < n; i++) rv_demux_push(&d, trame + i, 1, &items);
    assert(items.n == 0);
    rv_demux_push(&d, trame + n - 1, 1, &items);
    assert(items.n == 1 && d.stats.ubx_frames == 1);
    rv_osnma_report r = items.v[0].osnma;
    assert(r.present && r.enabled && r.header_authenticated && r.no_data && r.inconsistent_data);
    assert(r.service_status == 2 && r.satellites_collecting == 31);
    assert(r.satellites_reported == 63 && r.satellites_authenticated == 3);
    rv_items_free(&items);

    trame[n - 1] ^= 1;
    rv_demux_push(&d, trame, n, &items);
    assert(items.n == 0 && d.stats.ubx_frames == 1);
    free(trame);

    /* Une trame UBX reconnue reste dénombrée, même sans rapport OSNMA exploitable. */
    const uint8_t versions[] = {3, 3, 3, 2, 3, 3};
    const uint8_t ids[] = {0x0a, 0x0a, 0x0a, 0x0a, 0x09, 0x0a};
    const size_t longueurs[] = {0, 27, 29, 28, 28, 28};
    p[24] = 0;
    for (size_t i = 0; i < sizeof versions; i++) {
        p[0] = versions[i];
        trame = rv_encode_ubx(0x27, ids[i], p, longueurs[i], &n);
        rv_demux_push(&d, trame, n, &items);
        assert(items.n == 1 && items.v[0].k == RV_ITEM_UBX);
        assert(items.v[0].osnma.present == (i == sizeof versions - 1));
        rv_items_free(&items);
        free(trame);
    }
    rv_demux_free(&d);
}

static void traiter(struct event_base *base)
{
    for (int i = 0; i < 3; i++) assert(event_base_loop(base, EVLOOP_NONBLOCK) >= 0);
}

static void verifie_rapport(rv_shared *s, bool perime)
{
    rj status = rv_shared_status(s);
    const rj *rapport = rj_get(&status, "osnma");
    const rj *position = rj_get(&status, "position");
    assert(rj_get(position, "valid")->k == RJ_BOOL && !rj_get(position, "valid")->b);
    assert(rapport->k == RJ_OBJ);
    assert(rj_get(rapport, "enabled")->k == RJ_BOOL && rj_get(rapport, "enabled")->b);
    assert(rj_get(rapport, "header_authenticated")->k == RJ_BOOL && !rj_get(rapport, "header_authenticated")->b);
    assert(rj_get(rapport, "stale")->k == RJ_BOOL && rj_get(rapport, "stale")->b == perime);
    const char *source;
    size_t taille;
    assert(rj_as_str(rj_get(rapport, "source"), &source, &taille));
    assert(taille == strlen("ubx_sec_osnma") && memcmp(source, "ubx_sec_osnma", taille) == 0);
    uint64_t nb;
    double age;
    assert(rj_as_u64(rj_get(rapport, "version"), &nb) && nb == 3);
    assert(rj_as_u64(rj_get(rapport, "stale_after_s"), &nb) && nb == 120);
    assert(rj_as_u64(rj_get(rapport, "service_status"), &nb) && nb == 1);
    assert(rj_as_u64(rj_get(rapport, "satellites_authenticated"), &nb) && nb == 1);
    assert(rj_as_u64(rj_get(rapport, "satellites_reported"), &nb) && nb == 2);
    assert(rj_as_f64(rj_get(rapport, "age_s"), &age) && (perime ? age >= 120 : age < 120));
    rj_free(&status);
}

static void test_liaison(void)
{
    struct event_base *base = event_base_new();
    assert(base);
    rv_shared s;
    rv_config cfg = {0};
    rv_shared_init(&s, base, "test", nullptr, nullptr, &cfg);
    const rv_receiver r = {.kind = RV_RX_TCP};
    rv_link_start_offered(&s, &r, "test");
    int fd[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
    assert(evutil_make_socket_nonblocking(fd[0]) == 0);
    assert(rv_link_offer_fd(&s, fd[0], nullptr, nullptr));
    uint8_t p[36] = {[0] = 3, [1] = 2, [2] = 13, [24] = 2, [29] = 0x80};
    size_t n;
    uint8_t *trame = rv_encode_ubx(0x27, 0x0a, p, sizeof p, &n);
    assert(write(fd[1], trame, 17) == 17);
    traiter(base);
    assert(!s.osnma.present);
    assert(write(fd[1], trame + 17, n - 17) == (ssize_t)(n - 17));
    traiter(base);
    assert(s.osnma.present && s.epoch == 0);
    assert(!rv_shared_has_position(&s));
    verifie_rapport(&s, false);

    s.osnma_received_mono_ms -= 120000;
    verifie_rapport(&s, true);

    /* Un rapport invalide ne doit pas rajeunir le dernier rapport valable. */
    trame[n - 1] ^= 1;
    assert(write(fd[1], trame, n) == (ssize_t)n);
    traiter(base);
    verifie_rapport(&s, true);

    trame[n - 1] ^= 1;
    assert(write(fd[1], trame, n) == (ssize_t)n);
    traiter(base);
    verifie_rapport(&s, false);
    free(trame);

    assert(close(fd[1]) == 0);
    traiter(base);
    assert(!s.osnma.present);
    rj status = rv_shared_status(&s);
    assert(rj_get(&status, "osnma")->k == RJ_NULL);
    rj_free(&status);
    rv_reg_free_all();
    rv_shared_free(&s);
    event_base_free(base);
}

int main(void)
{
    test_demux();
    test_liaison();
    return 0;
}
