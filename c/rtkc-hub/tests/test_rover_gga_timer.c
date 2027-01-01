/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Paires libevent en mémoire. La session NTRIP s'ouvre et le caster attend la GGA sans envoyer de RTCM. */
#include "../../../c_port/rover/src/rv_ntrip.c"
#include "gnss_codec/gc_nmea.h"

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d : %s\n", __FILE__, __LINE__, #expr); \
        exit(EXIT_FAILURE); \
    } \
} while (false)

/* Aucune liaison de récepteur n'est ouverte dans ce banc. */
bool rv_link_offer_rtcm(rv_shared *s, const uint8_t *frame, size_t n)
{
    (void)s;
    (void)frame;
    (void)n;
    return false;
}

static struct bufferevent *ouvrir(corr_t *k)
{
    struct bufferevent *pair[2];
    CHECK(bufferevent_pair_new(k->s->base, BEV_OPT_DEFER_CALLBACKS, pair) == 0);
    ntc *c = calloc(1, sizeof *c);
    CHECK(c != nullptr);
    c->bev = pair[0];
    c->base = k->s->base;
    c->cb = (ntc_cb){corr_connected, corr_failed, corr_data, corr_closed};
    c->ctx = k;
    c->status = 200;
    k->c = c;
    CHECK(bufferevent_enable(pair[0], EV_WRITE) == 0);
    CHECK(bufferevent_enable(pair[1], EV_READ) == 0);
    head_done(c);
    return pair[1];
}

static void epoque(rv_shared *s)
{
    /* Position et UTC fictives, identiques à chaque essai. */
    char ligne[128];
    size_t n;
    CHECK(gc_build_gga(46.5, 3.0, 100.0, 12, 0, 0.0, ligne, sizeof ligne, &n) == GC_OK);
    CHECK(rv_fix_push_line(&s->fix, ligne, n, rv_now_ms()));
}

static void tick(corr_t *k)
{
    CHECK(k->gga_timer && evtimer_pending(k->gga_timer, nullptr));
    event_active(k->gga_timer, EV_TIMEOUT, 0);
    CHECK(event_base_loop(k->s->base, EVLOOP_NONBLOCK) >= 0);
}

int main(void)
{
    struct event_base *ev = event_base_new();
    CHECK(ev != nullptr);
    rv_shared s = {.base = ev};
    corr_t *k = calloc(1, sizeof *k);
    CHECK(k != nullptr);
    k->s = &s;
    k->mount = rv_xstrndup("NEAR", 4);
    k->send_gga = true;
    k->gga_interval_ms = 1000;
    struct bufferevent *caster = ouvrir(k);
    struct evbuffer *recues = bufferevent_get_input(caster);
    CHECK(evbuffer_get_length(recues) == 0);

    epoque(&s);
    CHECK(k->gga_timer && evtimer_pending(k->gga_timer, nullptr));
    const struct timeval attente = {1, 200000};
    CHECK(event_base_loopexit(ev, &attente) == 0);
    CHECK(event_base_dispatch(ev) == 0);
    CHECK(s.corr.gga_sent == 1 && s.corr.last_gga_ms.has);
    ge_ds attendue = {0};
    CHECK(rv_shared_caster_gga(&s, &attendue));
    CHECK(evbuffer_get_length(recues) == attendue.len);
    char ligne[256];
    CHECK(attendue.len < sizeof ligne);
    CHECK(evbuffer_remove(recues, ligne, attendue.len) == (int)attendue.len);
    CHECK(memcmp(ligne, attendue.s, attendue.len) == 0);
    ge_ds_free(&attendue);

    /* Des octets RTCM entre deux échéances ne déclenchent pas une seconde GGA. */
    const uint8_t octet = 0;
    corr_data(k, &octet, 1);
    CHECK(evbuffer_get_length(recues) == 0);
    CHECK(s.corr.gga_sent == 1);

    const int64_t dernier_envoi = s.corr.last_gga_ms.v;
    s.fix.fix.updated_ms -= RV_POSITION_FRESH_MS + 1;
    tick(k);
    CHECK(evbuffer_get_length(recues) == 0);
    CHECK(s.corr.gga_sent == 1 && s.corr.last_gga_ms.v == dernier_envoi);

    epoque(&s);
    tick(k);
    CHECK(s.corr.gga_sent == 2 && evbuffer_get_length(recues) > 0);

    corr_closed(k, nullptr);
    CHECK(!evtimer_pending(k->gga_timer, nullptr));
    bufferevent_free(caster);

    /* L'événement de reconnexion ne transmet rien. La nouvelle session réarme l'échéance. */
    CHECK(evtimer_pending(k->timer, nullptr));
    event_del(k->timer);
    caster = ouvrir(k);
    CHECK(evtimer_pending(k->gga_timer, nullptr));
    corr_closed(k, nullptr);
    bufferevent_free(caster);
    CHECK(!evtimer_pending(k->gga_timer, nullptr));
    event_del(k->timer);

    k->send_gga = false;
    caster = ouvrir(k);
    CHECK(!evtimer_pending(k->gga_timer, nullptr));
    CHECK(s.corr.gga_sent == 2);
    corr_closed(k, nullptr);
    bufferevent_free(caster);
    corr_dtor(k);
    rv_shared_free(&s);
    event_base_free(ev);
    puts("GGA NTRIP : caster silencieux, fraîcheur, cadence et reconnexion vérifiées");
    return EXIT_SUCCESS;
}
