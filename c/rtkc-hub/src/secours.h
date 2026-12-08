/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Assistant de la machine de secours (Système › Secours), PROPRE AU HUB C : réponses de
 * l'administrateur, contrôles, étapes et proposition de réglage. Rien ici n'agit : ni bascule,
 * ni isolement, ni écriture de la configuration du contrôleur (deploy/failover). La bascule
 * automatique reste coupée (AGENTS.md § 5) ; l'assistant le dit et dit pourquoi.
 *
 * Réponses gardées (objet JSON, clé « bascule:assistant » de `settings`) :
 *   standby_host     nom ou adresse de la machine de secours (253 octets au plus)
 *   location         meme_hebergeur | autre_hebergeur | autre_pays
 *   isolation        boitier | hebergeur | aucun
 *   device_host      adresse du boîtier d'isolement (isolation = boitier)
 *   device_outlet    sortie à couper, 1 à 16
 *   failure_seconds  durée d'échecs continus avant décision, 30 à 300 s (deploy/failover)
 *   reviewed_at, reviewed_by   relecture (effacée par tout changement)
 */
#ifndef MH_SECOURS_H
#define MH_SECOURS_H

#include <jansson.h>
#include <stdint.h>

/* Intervalle maximal entre deux observations du contrôleur (deploy/failover/controller.py). */
#define MH_SECOURS_OBSERVATION_S 7.5
#define MH_SECOURS_ECHEC_MIN 30
#define MH_SECOURS_ECHEC_MAX 300
#define MH_SECOURS_ECHEC_DEFAUT 30
#define MH_SECOURS_SORTIE_MAX 16
#define MH_SECOURS_HOTE_MAX 253

/* Applique la demande `patch` (objet : clé → valeur, ou null pour effacer ; « reviewed »: true
 * ou false) aux réponses `stock` (objet, peut être vide) et rend le nouvel état dans `*out`
 * (référence neuve). `acteur` : numéro du compte, `maintenant` : heure RFC 3339 (relecture).
 * Rend nullptr si tout va bien, sinon le motif du refus (texte fixe) et `*out` reste nullptr. */
const char *mh_secours_appliquer(const json_t *stock, const json_t *patch, int64_t acteur, const char *maintenant,
				 json_t **out);

/* Essais de bascule enregistrés par le contrôleur (deploy/failover/reporting.py, fichier
 * transitions.json à côté du rapport FAILOVER_STATUS_FILE) : chaque promotion ou réintégration
 * tentée, avec son début, sa fin, son résultat et qui l'a demandée (opérateur ou automatique).
 * `raw`/`n` : contenu du fichier ; raw == nullptr : fichier absent ou illisible, `etat` dit
 * pourquoi (« unconfigured » : aucun rapport réglé ; « unavailable » : fichier absent, pas privé
 * ou trop gros). Contrôle strict (schéma 1, clés exactes, 20 essais au plus) : sinon « invalid »
 * et rien n'est montré. Rend {state, count, last, last_promote} (référence neuve, ou nullptr :
 * mémoire) ; un essai = {kind, origin, result, started_at, ended_at, duration_seconds,
 * generation}, heures RFC 3339 en UTC, null quand le contrôleur n'a pas pu lire son horloge. */
#define MH_SECOURS_ESSAIS_MAX 20
json_t *mh_secours_essais(const char *raw, size_t n, const char *etat);

/* Vue de l'assistant : réponses, étapes, proposition de réglage, état de la copie, essais de
 * bascule. `redondance` : état rendu par mh_redundancy_status (objet, ou nullptr si illisible) ;
 * `essais` : rendu de mh_secours_essais (ou nullptr). L'étape « essai » est faite quand une
 * promotion réussie est enregistrée. Référence neuve, ou nullptr (mémoire). */
json_t *mh_secours_vue(const json_t *stock, const json_t *redondance, const json_t *essais);

#endif
