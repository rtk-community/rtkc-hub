/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Comptes des rovers (rovers_comptes.h) : lecture de la base pour les fichiers du caster. */
#ifndef MH_ROVERS_COMPTES_DB_H
#define MH_ROVERS_COMPTES_DB_H

#include "buf.h"
#include "compat.h"
#include "db.h"

/* Clé du réglage dans `settings` : {"reserve_all": bool} (absent : false, accès ouvert). */
#define MH_RC_REGLAGE "rovers:comptes"

/* rover.auth dans `rauth` (comptes suspendus ou expirés écrits avec 0 session : refusés, leurs
 * sessions fermées au rechargement), et, dans la sourcetable `st`, les bases réservées marquées
 * « no-near » (NEAR, ouvert, ne sert jamais une base réservée). `service` : mot de passe du compte
 * de service MH_RC_SERVICE (NTRIP_SERVICE_PASSWORD), ou nul pour aucun compte de service.
 * 0, ou -1 et le message dans err. */
NODISCARD int mh_rc_fichiers(mh_db *db, const char *service, mh_buf *st, mh_buf *rauth, char *err, size_t el);
/* Journal des connexions par compte (U2) : réglage {"extended": bool, "days": N}. */
#define MH_RC_REGLAGE_JOURNAL "rovers:comptes:journal"
/* Durée effective du journal, en jours, lue en SQL (mêmes règles que mh_rc_journal_jours). */
#define MH_RC_SQL_JOURNAL_JOURS                                                                              \
	"COALESCE((SELECT CASE WHEN jsonb_typeof(value->'extended') = 'boolean' AND (value->>'extended')::bool\n" \
	"                       AND jsonb_typeof(value->'days') = 'number'\n"                                    \
	"                      THEN LEAST(GREATEST(floor((value->>'days')::numeric), 8), 365)::int END\n"        \
	"            FROM settings WHERE key = 'rovers:comptes:journal'), 7)"
/* Totaux d'usage par jour : réglage {"enabled": bool, "days": N} (absent : éteint, rien gardé). */
#define MH_RC_REGLAGE_USAGE "rovers:comptes:usage"
/* Durée de conservation des totaux, en jours, lue en SQL : 0 si éteint (mh_rc_usage_jours). */
#define MH_RC_SQL_USAGE_JOURS                                                                                \
	"COALESCE((SELECT CASE WHEN jsonb_typeof(value->'enabled') = 'boolean' AND (value->>'enabled')::bool\n"  \
	"                      THEN CASE WHEN jsonb_typeof(value->'days') = 'number'\n"                         \
	"                                THEN LEAST(GREATEST(floor((value->>'days')::numeric), 30), 730)::int\n" \
	"                                ELSE 365 END\n"                                                         \
	"                      ELSE 0 END\n"                                                                     \
	"            FROM settings WHERE key = 'rovers:comptes:usage'), 0)"
/* Session d'un compte vue ouverte par mh-poller : ligne du journal créée ou mise à jour (session
 * `sid` de la table sessions, identifiant NTRIP `user`, base, début en texte SQL, octets envoyés).
 * Identifiant inconnu des comptes : rien. 0, ou -1 et le message dans err. */
NODISCARD int mh_rc_journal_relever(mh_db *db, int64_t sid, const char *user, size_t ul, const char *mp,
				    const char *debut, int64_t envoyes, char *err, size_t el);
/* Efface ce qui dépasse la durée du journal. Nombre de lignes effacées, ou -1. */
NODISCARD long mh_rc_journal_purger(mh_db *db, char *err, size_t el);
/* Totaux d'usage : si le réglage est allumé, recalcule depuis le journal les jours entiers qu'il
 * contient encore en totalité (de « aujourd'hui − durée du journal + 1 » à hier, en UTC) ; les jours
 * plus anciens ne bougent plus. À appeler avant mh_rc_journal_purger. Lignes écrites, ou -1. */
NODISCARD long mh_rc_usage_cumuler(mh_db *db, char *err, size_t el);
/* Efface les totaux plus vieux que leur durée, ou tous si le réglage est éteint. Lignes, ou -1. */
NODISCARD long mh_rc_usage_purger(mh_db *db, char *err, size_t el);
/* Tout le réseau est-il réservé aux comptes ? -1 si la base ne répond pas. */
NODISCARD int mh_rc_reserve_tout(mh_db *db);

#endif
