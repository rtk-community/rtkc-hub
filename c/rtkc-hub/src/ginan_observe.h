/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ginan observé, PROPRE AU HUB C (docs/hub-c/ssr-observe.md ; critères gelés :
 * docs/hub-c/ssr-observe-criteres.md, C1 à C9).
 *
 * Le hub demande à Ginan de publier un flux SSR sur un point de montage de son caster
 * (ssr_config.ginan_enabled, ginan_mountpoint) ; jusqu'ici, il ne regardait que la configuration
 * écrite et la présence d'une session de source. Ici, mh-poller lit ce flux comme n'importe quel
 * client : en client NTRIP, sur le caster du hub seulement (CASTER_HOST/CASTER_PORT), avec le compte
 * de service, 15 s au plus par contrôle, toutes les 30 s, et SEULEMENT si le réglage
 * « ginan:observation » est allumé (éteint par défaut : aucune connexion). Il en déduit un état
 * (absent, muet, périmé, publie), les âges des corrections (ssr_ages.h), les types de messages, et
 * dit quand ce qui est demandé et ce qui est observé ne concordent pas, avec la cause et la date
 * du début (table ginan_observation, migration 0184).
 *
 * Partie pure (classement, divergence) : sans base ni réseau, essayée par tests/test_ginan_observe.c.
 */
#ifndef MH_GINAN_OBSERVE_H
#define MH_GINAN_OBSERVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "config.h"
#include "db.h"
#include "gnss_engine/ge_ssr.h"
#include "gnss_engine/ge_time.h"

/* Clé de settings du réglage (éteint par défaut) : {"enabled": bool}. */
#define MH_GINAN_OBS_CLE "ginan:observation"
/* Cadence des contrôles et durée maximale d'une lecture (connexion comprise). */
#define MH_GINAN_OBS_PERIODE_MS 30000
#define MH_GINAN_OBS_LECTURE_MS 15000

typedef enum { MH_GOBS_ABSENT = 0, MH_GOBS_MUET, MH_GOBS_PERIME, MH_GOBS_PUBLIE } mh_gobs_etat;

/* « absent », « muet », « perime », « publie ». */
const char *mh_gobs_nom(mh_gobs_etat e);

/* État observé : point de montage lu (`connecte`), messages SSR décodés, satellites exploitables. */
mh_gobs_etat mh_gobs_classer(bool connecte, uint64_t messages_ssr, size_t exploitables);

/* Divergence entre demandé (`demande` : ssr_config.ginan_enabled) et observé (`e`, sa cause
 * `cause_etat`, peut être vide) : rend le code de la divergence (chaîne fixe, gardée tant que la
 * même divergence dure) et écrit sa cause dans `cause`, ou nullptr si les deux concordent. */
const char *mh_gobs_divergence(bool demande, mh_gobs_etat e, const char *cause_etat, char *cause, size_t n);

/* Âges (s) de l'orbite et de l'horloge les plus récentes du magasin à `now` (NAN si aucune). */
void mh_gobs_plus_recent(const ge_ssr_store *st, ge_epoch now, double *orbite_s, double *horloge_s);

/* Cause d'un état « périmé » ou « muet » (texte en français, pour le journal et Vigie). */
void mh_gobs_cause(mh_gobs_etat e, uint64_t octets, uint64_t messages_ssr, double orbite_s, double horloge_s,
		   double seuil_orbite_s, double seuil_horloge_s, int lecture_s, char *out, size_t n);

/* Un contrôle (mh-poller, fil à part, toutes les MH_GINAN_OBS_PERIODE_MS) : réglage éteint, rien
 * n'est lu ni écrit (aucune connexion) ; allumé, lecture du flux puis écriture de ginan_observation
 * (seulement si le réglage est toujours allumé). Un changement d'état ou de divergence est écrit au
 * journal de mh-poller avec sa cause. */
void mh_ginan_observer(mh_db_pool *pool, const mh_config *cfg, const char *agent, const _Atomic bool *arret);

#endif
