/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Abonnements NTRIP 1 de la répétition (bases du service, voies du rover) sur libevent :
 * en-tête interne de gv_rep_abo.c. */
#ifndef GV_REP_ABO_H
#define GV_REP_ABO_H

#include <event2/event.h>

#include "gv_repetition.h"

typedef enum {
    GV_ABO_BASE = 0, /* `ecouter_base` : reconnexion après 2 s, 90 s sans octet = déconnectée */
    GV_ABO_ROVER     /* `suivre` : reconnexion après 5 s, GGA toutes les 10 s, 180 s muet */
} gv_abo_mode;

typedef struct {
    struct event_base *base;
    gv_abo_mode mode;
    const char *caster;
    const gv_horloge *horloge;
    /* Rover : une GGA à la connexion puis toutes les 10 s (`vrai` en Rust). */
    bool avec_gga;
    double lat_deg, lon_deg, alt_m;
    /* Rover : l'abonnement s'arrête quand *arret devient vrai (nul : jamais). */
    const bool *arret;
    void (*donnees)(void *ctx, const uint8_t *p, size_t n);
    void (*connecte)(void *ctx); /* facultatif : à chaque connexion (`reset_framing`) */
    void *ctx;
} gv_abo_reglages;

typedef struct gv_abo gv_abo;
/* Crée l'abonnement et tente aussitôt la première connexion. */
[[nodiscard]] int gv_abo_nouveau(const gv_abo_reglages *r, const char *mountpoint, size_t n, gv_abo **out);
void gv_abo_free(gv_abo *a);
void gv_abo_arreter(gv_abo *a);

/* Fait tourner la boucle d'événements au plus `mur_s` secondes du PC, ou jusqu'à ce que
 * fait(ctx) soit vrai (vérifié avant chaque tour). */
void gv_boucle_jusqua(struct event_base *base, double mur_s, bool (*fait)(void *), void *ctx);
double gv_monotone(void);

#endif
