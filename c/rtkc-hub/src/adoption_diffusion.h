/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôle de la diffusion des positions de référence adoptées, PROPRE AU HUB C (mh-poller ;
 * docs/hub-c/adoption-ppp.md). Pour chaque adoption « diffusion_en_attente » (table
 * base_reference_adoptions, migration 0182), le flux de chaque relais qui diffuse la référence de
 * la base (règle position_from_reference) est lu sur le caster du hub, comme un client NTRIP : la
 * première 1005/1006 reçue doit porter la position adoptée (1 mm au plus par axe). Tous conformes :
 * « diffusee_verifiee » ; sinon l'adoption reste en attente, avec la date et la cause du contrôle,
 * une ligne au journal quand la cause change et, après 5 minutes, l'alerte « adoption:<base> ».
 * Rien n'est gardé en mémoire : un poller relancé reprend où la base en est.
 */
#ifndef MH_ADOPTION_DIFFUSION_H
#define MH_ADOPTION_DIFFUSION_H

#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "db.h"
#include "gnss_codec/gc_frame.h"

#include "compat.h"

/* Écart toléré entre la 1005 lue et la position adoptée, par axe (m) : la 1005 a une résolution
 * de 0,1 mm. */
#define MH_ADOPTION_TOLERANCE_M 0.001
/* Lecture d'un relais : au plus ce délai (ms) pour recevoir une 1005/1006. */
#define MH_ADOPTION_LECTURE_MS 15000
/* Attente avant l'alerte « adoption:<base> » (s). */
#define MH_ADOPTION_ALERTE_S 300.0

/* Pur (essais, fuzzing) : première position 1005/1006 d'un flux RTCM (octets bruts) ; 1 et la
 * position, 0 si aucune trame 1005/1006 lisible. */
NODISCARD int mh_adoption_premiere_1005(const uint8_t *flux, size_t n, double pos[3]);
/* Pur : première 1005/1006 des trames prêtes dans le Framer (consommées jusqu'à elle) ; 1 et
 * la position, sinon 0. */
NODISCARD int mh_adoption_premiere_du_framer(gc_framer *fr, double pos[3]);
/* Pur : vrai si `lu` est à la tolérance près de `adopte` sur chaque axe. */
NODISCARD bool mh_adoption_conforme(const double lu[3], const double adopte[3]);

/* Un tour : contrôle les adoptions en attente. `agent` : User-Agent NTRIP. `arret` : abandon
 * demandé (nullptr : jamais). */
void mh_adoption_controler(mh_db_pool *pool, const mh_config *cfg, const char *agent, const _Atomic bool *arret);

#endif
