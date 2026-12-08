/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Historique des envois des notifications d'alerte, PROPRE AU HUB C (table alert_deliveries,
 * migration 0157 ; « Prévenu par » de la page Vigie « Alertes »). Décision du propriétaire du
 * 16/12/2026 : « oui garde l'historique avec purge auto au bout d'un certain moment configurable ».
 *
 * Une ligne par envoi tenté et par canal (courriel, Telegram, webhook) : alerte, canal, au réseau ou
 * au propriétaire de la base, ouverture ou résolution, réussi ou échoué, date. Jamais l'adresse du
 * destinataire, le jeton ni le contenu (RGPD : seulement le nom du canal). Un échec répété n'est
 * noté qu'une fois par heure (nouvel essai à chaque cycle de mh-poller).
 *
 * Durée gardée : réglage de l'administrateur (table `settings`, clé « alertes:envois_jours »,
 * {"jours": N}, N de 1 à 182), 90 jours sans réglage ; jamais plus que le plafond de conservation
 * (conservation.h). 1 jour au moins : ces lignes ne servent qu'à dire qui a été prévenu, rien ne
 * se calcule dessus ; garder moins longtemps ne protège que mieux.
 */
#ifndef MH_ALERTES_ENVOIS_H
#define MH_ALERTES_ENVOIS_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

enum { MH_ENVOIS_DEFAUT_JOURS = 90, MH_ENVOIS_MIN_JOURS = 1, MH_ENVOIS_MAX_JOURS = 182 };

#define MH_ENVOIS_CLE "alertes:envois_jours"

typedef enum { MH_ENVOI_COURRIEL, MH_ENVOI_TELEGRAM, MH_ENVOI_WEBHOOK } mh_envoi_canal;

/* Vrai si 1 ≤ j ≤ 182. */
bool mh_envois_jours_valides(int64_t j);

/* Durée en vigueur : `reglage` (0 : absent) s'il est valable, sinon 90 ; puis au plus `plafond`. */
int32_t mh_envois_jours(int64_t reglage, int32_t plafond);

/* Nom du canal en base (« email », « telegram », « webhook »). */
const char *mh_envoi_canal_nom(mh_envoi_canal c);

/* Valeur de la clé en base : {"jours": N}, N de 1 à 182. Faux sinon (*jours inchangé). */
NODISCARD bool mh_envois_reglage_lire(const char *txt, size_t n, int32_t *jours);

#endif
