/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Abonnements NTRIP 1 de la répétition sur libevent : port des fils `ecouter_base` (reseau.rs)
 * et `suivre` (mobile.rs). Le Rust a un fil par abonnement, qui lit en boucle et se reconnecte
 * après un délai ; ici chaque abonnement est une machine à états dans la boucle d'événements
 * du programme. La connexion et la lecture de l'en-tête restent bloquantes (comme en Rust,
 * `ouvrir_client`) ; la lecture des données passe par libevent. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <event2/event.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "gnss_codec/gc_nmea.h"
#include "gv_rep_abo.h"

static double monotone(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

struct gv_abo {
    gv_abo_reglages r;
    char *mountpoint;
    int fd;
    struct event *ev_lire, *ev_attente, *ev_tic;
    ge_ds dernier_refus;
    double derniere_gga, dernier_octet;
    bool fini;
};

static void dire(const char *a, const char *b, const char *c)
{
    ge_ds d = {0};
    ge_ds_cat(&d, a);
    ge_ds_cat(&d, b);
    ge_ds_cat(&d, c);
    ge_ds_ch(&d, '\n');
    if (!d.oom) gv_sortie_erreur(&d);
    ge_ds_free(&d);
}

static void connecter(gv_abo *a);

static void plus_tard(gv_abo *a, double secondes_simulees)
{
    double s = gv_horloge_duree_mur(a->r.horloge, secondes_simulees);
    struct timeval tv = {.tv_sec = (time_t)s, .tv_usec = (suseconds_t)((s - (double)(time_t)s) * 1e6)};
    evtimer_add(a->ev_attente, &tv);
}

static void fermer(gv_abo *a)
{
    if (a->ev_lire) event_free(a->ev_lire);
    a->ev_lire = nullptr;
    if (a->fd >= 0) close(a->fd);
    a->fd = -1;
}

static bool est_fini(const gv_abo *a) { return a->fini || (a->r.arret && *a->r.arret); }

static void deconnecte(gv_abo *a)
{
    fermer(a);
    if (a->r.mode == GV_ABO_BASE) dire("reseau : ", a->mountpoint, " déconnectée");
    else dire("mobile : ", a->mountpoint, " déconnecté");
    plus_tard(a, a->r.mode == GV_ABO_BASE ? 2.0 : 5.0);
}

static void livrer(gv_abo *a, const uint8_t *p, size_t n)
{
    a->dernier_octet = monotone();
    a->r.donnees(a->r.ctx, p, n);
}

/* GGA du rover à l'heure simulée. */
static void gga(const gv_abo *a, char *out, size_t cap, size_t *n)
{
    ge_civil c = ge_epoch_to_utc(gv_horloge_maintenant(a->r.horloge), ge_leap_global());
    gc_gga_fields g = {.lat = a->r.lat_deg,
                       .lon = a->r.lon_deg,
                       .alt_m = a->r.alt_m,
                       .utc_h = c.h,
                       .utc_m = c.min,
                       .utc_s = c.s,
                       .quality = 1,
                       .nsats = 12,
                       .hdop = 0.8};
    *n = 0;
    if (gc_build_gga_full(&g, out, cap, n) != GC_OK) *n = 0;
}

static void sur_lire(evutil_socket_t fd, short quoi, void *arg)
{
    gv_abo *a = arg;
    if (quoi & EV_TIMEOUT) {
        /* Base : 90 s sans octet, la lecture du Rust échoue (délai) : déconnectée. */
        deconnecte(a);
        return;
    }
    uint8_t tmp[8192];
    ssize_t k = recv(fd, tmp, sizeof tmp, 0);
    if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) return;
    if (k <= 0) {
        deconnecte(a);
        return;
    }
    livrer(a, tmp, (size_t)k);
}

/* Rover : chaque seconde, la GGA due (toutes les 10 s) et le silence de 180 s. */
static void sur_tic(evutil_socket_t fd, short quoi, void *arg)
{
    (void)fd;
    (void)quoi;
    gv_abo *a = arg;
    if (est_fini(a)) {
        fermer(a);
        if (a->ev_tic) evtimer_del(a->ev_tic);
        evtimer_del(a->ev_attente);
        return;
    }
    if (a->fd < 0) return;
    double m = monotone();
    if (a->r.avec_gga && m - a->derniere_gga >= 10.0) {
        char g[128];
        size_t n;
        gga(a, g, sizeof g, &n);
        if (gv_rep_ecrire_tout(a->fd, (const uint8_t *)g, n) != 0) {
            deconnecte(a);
            return;
        }
        a->derniere_gga = m;
    }
    if (m - a->dernier_octet >= 180.0) {
        dire("mobile : ", a->mountpoint, " muet depuis 180 s, reconnexion");
        deconnecte(a);
    }
}

static void sur_attente(evutil_socket_t fd, short quoi, void *arg)
{
    (void)fd;
    (void)quoi;
    connecter(arg);
}

static void connecter(gv_abo *a)
{
    if (est_fini(a)) return;
    char g[128];
    size_t ng = 0;
    if (a->r.avec_gga) gga(a, g, sizeof g, &ng);
    ge_ds err = {0};
    ge_string reste = {0};
    int fd;
    int rc = gv_rep_ouvrir_client(a->r.caster, ge_sv_cstr(a->mountpoint), a->r.avec_gga ? g : nullptr, ng, &fd, &reste,
                                  &err);
    if (rc != GC_OK) {
        if (rc == GC_ERR_DOMAIN && !err.oom) {
            ge_ds_cat(&err, "");
            if (a->r.mode == GV_ABO_BASE) {
                ge_ds d = {0};
                ge_ds_cat(&d, "reseau : ");
                ge_ds_cat(&d, a->mountpoint);
                ge_ds_cat(&d, " : ");
                ge_ds_catn(&d, err.s, err.len);
                ge_ds_ch(&d, '\n');
                if (!d.oom) gv_sortie_erreur(&d);
                ge_ds_free(&d);
            } else if (!(a->dernier_refus.len == err.len && memcmp(a->dernier_refus.s, err.s, err.len) == 0)) {
                ge_ds d = {0};
                ge_ds_cat(&d, "mobile : ");
                ge_ds_cat(&d, a->mountpoint);
                ge_ds_cat(&d, " : ");
                ge_ds_catn(&d, err.s, err.len);
                ge_ds_ch(&d, '\n');
                if (!d.oom) gv_sortie_erreur(&d);
                ge_ds_free(&d);
                a->dernier_refus.len = 0;
                ge_ds_catn(&a->dernier_refus, err.s, err.len);
            }
        }
        ge_ds_free(&err);
        plus_tard(a, a->r.mode == GV_ABO_BASE ? 2.0 : 5.0);
        return;
    }
    ge_ds_free(&err);
    a->fd = fd;
    if (a->r.mode == GV_ABO_BASE) {
        dire("reseau : ", a->mountpoint, " connectée");
    } else {
        a->dernier_refus.len = 0;
        dire("mobile : abonné à ", a->mountpoint, "");
    }
    if (a->r.connecte) a->r.connecte(a->r.ctx);
    a->derniere_gga = a->dernier_octet = monotone();
    if (reste.len) livrer(a, (const uint8_t *)reste.s, reste.len);
    ge_string_free(&reste);
    if (a->fd < 0) return;
    evutil_make_socket_nonblocking(fd);
    a->ev_lire = event_new(a->r.base, fd, EV_READ | EV_PERSIST, sur_lire, a);
    if (!a->ev_lire) {
        deconnecte(a);
        return;
    }
    if (a->r.mode == GV_ABO_BASE) {
        struct timeval tv = {.tv_sec = 90};
        event_add(a->ev_lire, &tv);
    } else {
        event_add(a->ev_lire, nullptr);
    }
}

int gv_abo_nouveau(const gv_abo_reglages *r, const char *mountpoint, size_t n, gv_abo **out)
{
    gv_abo *a = calloc(1, sizeof *a);
    if (!a) return GC_ERR_NOMEM;
    a->r = *r;
    a->fd = -1;
    a->mountpoint = malloc(n + 1);
    a->ev_attente = evtimer_new(r->base, sur_attente, a);
    if (r->mode == GV_ABO_ROVER) a->ev_tic = event_new(r->base, -1, EV_PERSIST, sur_tic, a);
    if (!a->mountpoint || !a->ev_attente || (r->mode == GV_ABO_ROVER && !a->ev_tic)) {
        gv_abo_free(a);
        return GC_ERR_NOMEM;
    }
    memcpy(a->mountpoint, mountpoint, n);
    a->mountpoint[n] = 0;
    if (a->ev_tic) {
        struct timeval un = {.tv_sec = 1};
        event_add(a->ev_tic, &un);
    }
    *out = a;
    connecter(a);
    return GC_OK;
}

void gv_abo_free(gv_abo *a)
{
    if (!a) return;
    fermer(a);
    if (a->ev_attente) event_free(a->ev_attente);
    if (a->ev_tic) event_free(a->ev_tic);
    free(a->mountpoint);
    ge_ds_free(&a->dernier_refus);
    free(a);
}

void gv_abo_arreter(gv_abo *a)
{
    if (!a) return;
    a->fini = true;
    fermer(a);
    evtimer_del(a->ev_attente);
    if (a->ev_tic) evtimer_del(a->ev_tic);
}

/* ---- Attente dans la boucle d'événements ------------------------------------------------------ */
static void sur_reveil(evutil_socket_t fd, short quoi, void *arg)
{
    (void)fd;
    (void)quoi;
    (void)arg;
}

void gv_boucle_jusqua(struct event_base *base, double mur_s, bool (*fait)(void *), void *ctx)
{
    struct event *ev = evtimer_new(base, sur_reveil, nullptr);
    double s = mur_s < 0 ? 0 : mur_s;
    struct timeval tv = {.tv_sec = (time_t)s, .tv_usec = (suseconds_t)((s - (double)(time_t)s) * 1e6)};
    if (ev) evtimer_add(ev, &tv);
    double fin = monotone() + s;
    while (!(fait && fait(ctx))) {
        event_base_loop(base, EVLOOP_ONCE);
        if (!(monotone() < fin && ev && evtimer_pending(ev, nullptr))) break;
    }
    if (ev) event_free(ev);
}

double gv_monotone(void) { return monotone(); }
