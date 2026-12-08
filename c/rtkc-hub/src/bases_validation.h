/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Validation des bases, PROPRE AU HUB C (défaut de l'audit Vigie du 16/12/2026 : une base « à
 * valider » mise en pause puis remise en service devenait « active » sans validation ; le hub Rust a
 * le même défaut et n'est pas corrigé, il reste en lecture seule).
 *
 * États : validation (à valider), active, degraded (dégradée), quarantine (en pause), archived.
 * Une base est VALIDÉE quand elle est active ou dégradée, ou quand, en pause (quarantaine ou
 * archivée), l'état d'avant sa pause était active ou dégradée. L'état d'avant la pause se lit dans
 * les évènements « state_changed » de l'API des stations (déclencheur de la migration 0024) :
 * dernier changement dont le départ est un état de service (SQL_BASES_AVANT_PAUSE). Évènements
 * purgés : état d'avant inconnu, la base est tenue pour jamais validée (prudence : l'équipe la
 * revalide).
 *
 * Règles (mh_bases_transition_refus), pour tous les chemins qui changent l'état à la demande
 * (POST /bases/{mp}/state, DELETE /bases/{mp}, propositions des comptes IA) :
 *   - vers validation, quarantine, archived : toujours permis ;
 *   - vers active ou degraded d'une base validée : permis (remise en service) ;
 *   - validation → active : c'est l'action de validation, permise seulement quand l'appelant le
 *     peut (opérateur ou administrateur, POST …/state ; jamais une proposition d'un compte IA) ;
 *   - tout autre passage d'une base non validée vers active ou degraded : refusé (409).
 * La surveillance automatique (watch_db.c) ne rétablit ni ne corrige une base non validée.
 * Règles pures, essayées par tests/test_bases_validation.c.
 */
#ifndef MH_BASES_VALIDATION_H
#define MH_BASES_VALIDATION_H

#include "compat.h"

/* État de service d'avant la pause de la base $1 (texte, ou aucune ligne). */
#define SQL_BASES_AVANT_PAUSE                                                                      \
	"SELECT data->>'from' FROM station_events WHERE mountpoint = $1 AND type = 'state_changed'"  \
	" AND data->>'from' IN ('validation', 'active', 'degraded') ORDER BY seq DESC LIMIT 1"

/* Vrai pour quarantine et archived (états de pause). */
NODISCARD bool mh_bases_en_pause(const char *etat);

/* Vrai si la base, dans l'état `courant`, est validée ; `avant` : état d'avant la pause (nul :
 * inconnu), lu seulement si la base est en pause. */
NODISCARD bool mh_bases_validee(const char *courant, const char *avant);

/* État que rend la remise en service d'une base en pause : `avant` s'il est active ou degraded,
 * sinon « validation ». Nul si la base n'est pas en pause. */
NODISCARD const char *mh_bases_reprise(const char *courant, const char *avant);

/* Nul si le passage de `courant` à `cible` est permis ; sinon le texte du refus (409).
 * `peut_valider` : l'appelant fait l'action de validation (opérateur ou administrateur). */
NODISCARD const char *mh_bases_transition_refus(const char *courant, const char *avant, const char *cible,
						bool peut_valider);

#endif
