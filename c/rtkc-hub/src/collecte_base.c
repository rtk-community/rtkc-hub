/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Collectes des pages Vigie en base : réglage, effacement à l'extinction, purge au plafond de
 * conservation (voir collecte.h). Propre au hub C.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_absentes.h"
#include "collecte.h"

#include "mh_common.h"

static int echec(PGresult *r, const char *quoi, char *err, size_t el)
{
	snprintf(err, el, "%s : %s", quoi, r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
	return -1;
}

/* Commande : lignes touchées ajoutées à *n ; 0 ou -1. Prend `r`. */
static int lignes(PGresult *r, const char *quoi, uint64_t *n, char *err, size_t el)
{
	if (!mh_db_ok(r))
		return echec(r, quoi, err, el);
	*n += strtoull(PQcmdTuples(r), nullptr, 10);
	PQclear(r);
	return 0;
}

int mh_collecte_etat(mh_db *db, const mh_collecte_def *d, bool *actif, char depuis[32], char *err, size_t el)
{
	*actif = false;
	depuis[0] = 0;
	const char *v[1] = {d->nom};
	PGresult *r = mh_q(db, "SELECT value::text, value->>'depuis' FROM settings WHERE key = 'collecte:' || $1", 1, v,
			   nullptr);
	if (!mh_db_ok(r))
		return echec(r, "réglage de la collecte", err, el);
	if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
		bool a = false;
		if (mh_collecte_valeur_lire(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), &a) && a) {
			*actif = true;
			if (!PQgetisnull(r, 0, 1))
				snprintf(depuis, 32, "%s", PQgetvalue(r, 0, 1));
		}
	}
	PQclear(r);
	return 0;
}

/* Tout ce qu'une collecte a gardé ; une requête littérale par table. */
static int effacer(mh_db *db, const mh_collecte_def *d, uint64_t *n, char *err, size_t el)
{
	if (!strcmp(d->nom, "disponibilite"))
		return lignes(mh_q(db, "DELETE FROM base_activity_15min", 0, nullptr, nullptr), "effacement", n, err, el);
	if (!strcmp(d->nom, "rovers_distincts"))
		return lignes(mh_q(db, "DELETE FROM rover_ids_daily", 0, nullptr, nullptr), "effacement", n, err, el);
	if (!strcmp(d->nom, "rtcm"))
		return lignes(mh_q(db, "DELETE FROM rtcm_counts", 0, nullptr, nullptr), "effacement", n, err, el) != 0 ||
				       lignes(mh_q(db, "DELETE FROM rtcm_observed", 0, nullptr, nullptr), "effacement", n,
					      err, el) != 0
			       ? -1
			       : 0;
	if (!strcmp(d->nom, "ssr_ecarts"))
		return lignes(mh_q(db, "DELETE FROM ssr_deviation", 0, nullptr, nullptr), "effacement", n, err, el);
	snprintf(err, el, "collecte « %s » sans effacement", d->nom);
	return -1;
}

int mh_collecte_regler(mh_db *db, const mh_collecte_def *d, bool actif, int64_t par, uint64_t *effaces, char *err,
		       size_t el)
{
	*effaces = 0;
	if (mh_db_begin(db) != 0) {
		snprintf(err, el, "début de transaction refusé");
		return -1;
	}
	char ps[32];
	snprintf(ps, sizeof ps, "%" PRId64, par);
	const char *v[3] = {d->nom, actif ? "t" : "f", ps};
	/* Rallumer une collecte allumée garde sa date de départ et son sel (empreintes des collectes
	 * personnelles : 244 bits tirés par PostgreSQL, jamais rendus par l'API) ; l'éteindre tire un
	 * nouveau sel, les empreintes déjà faites ne peuvent plus être rapprochées. La ligne est prise en écriture : les
	 * relevés en cours (FOR SHARE) finissent avant, ceux qui suivent voient le nouveau réglage. */
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at)"
			   " VALUES ('collecte:' || $1, jsonb_build_object('actif', $2::bool, 'depuis',"
			   " to_char(now() AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), 'par', $3::bigint,"
			   " 'sel', replace(gen_random_uuid()::text || gen_random_uuid()::text, '-', '')), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = CASE WHEN $2::bool AND settings.value->>'actif' = 'true'"
			   " THEN settings.value ELSE EXCLUDED.value END, updated_at = now()",
			   3, v, nullptr);
	if (!mh_db_ok(r)) {
		echec(r, "réglage de la collecte", err, el);
		mh_db_rollback(db);
		return -1;
	}
	PQclear(r);
	if (!actif && effacer(db, d, effaces, err, el) != 0) {
		mh_db_rollback(db);
		return -1;
	}
	if (mh_db_commit(db) != 0) {
		snprintf(err, el, "fin de transaction refusée");
		mh_db_rollback(db);
		return -1;
	}
	return 0;
}

int mh_collectes_purger(mh_db *db, int32_t jours, uint64_t *n, char *err, size_t el)
{
	char js[16];
	snprintf(js, sizeof js, "%" PRId32, jours);
	const char *v[1] = {js};
	static const unsigned I4[1] = {23};
	if (lignes(mh_qt(db, "DELETE FROM base_activity_15min WHERE slot < now() - make_interval(days => $1)", 1, v,
			 nullptr, I4),
		   "purge de la disponibilité", n, err, el) != 0)
		return -1;
	/* Un jour est effacé `jours` jours après son début (0 h UTC). */
	if (lignes(mh_qt(db, "DELETE FROM rover_ids_daily WHERE day < now() - make_interval(days => $1)", 1, v,
			 nullptr, I4),
		   "purge des rovers distincts", n, err, el) != 0)
		return -1;
	/* Une heure est effacée `jours` jours après son début. */
	if (lignes(mh_qt(db, "DELETE FROM rtcm_counts WHERE hour < now() - make_interval(days => $1)", 1, v, nullptr,
			 I4),
		   "purge des messages RTCM", n, err, el) != 0 ||
	    lignes(mh_qt(db, "DELETE FROM rtcm_observed WHERE hour < now() - make_interval(days => $1)", 1, v, nullptr,
			 I4),
		   "purge des messages RTCM", n, err, el) != 0)
		return -1;
	if (lignes(mh_qt(db, "DELETE FROM ssr_deviation WHERE minute < now() - make_interval(days => $1)", 1, v,
			 nullptr, I4),
		   "purge des écarts SSR", n, err, el) != 0)
		return -1;
	return 0;
}

int mh_collecte_ssr_relever(mh_db *db, char *err, size_t el)
{
	/* Une source n'est relevée que si gnss-ssr l'a comparée au combiné dans les 2 dernières minutes
	 * (ssr_source_daily.updated_at, écrit à chaque comparaison retenue) : un écart figé n'est pas
	 * recopié. rms : [radial, tangentiel, normal, horloge] en m. */
	PGresult *r = mh_q(db,
			   "INSERT INTO ssr_deviation (minute, source_id, radial, along, cross_track, clock)"
			   " SELECT date_trunc('minute', now()), s.source_id, (s.rms->>0)::float8, (s.rms->>1)::float8,"
			   "        (s.rms->>2)::float8, (s.rms->>3)::float8"
			   "   FROM ssr_source_state s"
			   "   JOIN (SELECT 1 FROM settings WHERE key = 'collecte:ssr_ecarts' AND value->>'actif' = 'true'"
			   "          FOR SHARE) c ON true"
			   "  WHERE s.status = 'up' AND jsonb_typeof(s.rms) = 'array' AND jsonb_array_length(s.rms) = 4"
			   "    AND jsonb_typeof(s.rms->0) = 'number' AND jsonb_typeof(s.rms->1) = 'number'"
			   "    AND jsonb_typeof(s.rms->2) = 'number' AND jsonb_typeof(s.rms->3) = 'number'"
			   "    AND EXISTS (SELECT 1 FROM ssr_source_daily d WHERE d.source_id = s.source_id"
			   "                  AND d.updated_at > now() - interval '2 minutes')"
			   " ON CONFLICT DO NOTHING",
			   0, nullptr, nullptr);
	uint64_t k = 0;
	return lignes(r, "écarts SSR", &k, err, el);
}

int mh_collecte_rtcm_relever(mh_db *db, const char *mountpoint, const char *comptes, const char *octets,
			     uint32_t secondes, char *err, size_t el)
{
	char s[16];
	snprintf(s, sizeof s, "%" PRIu32, secondes);
	const char *v[4] = {mountpoint, comptes, octets, s};
	static const unsigned t[4] = {25u, 3802u, 3802u, 20u}; /* text, jsonb, jsonb, int8 */
	PGresult *r = mh_qt(db,
			    "WITH c AS (SELECT 1 FROM settings WHERE key = 'collecte:rtcm' AND value->>'actif' = 'true'"
			    "            FOR SHARE),"
			    " o AS (INSERT INTO rtcm_observed (hour, mountpoint, seconds, windows)"
			    "        SELECT date_trunc('hour', now()), $1, $4, 1 FROM c"
			    "       ON CONFLICT (hour, mountpoint) DO UPDATE SET seconds = rtcm_observed.seconds"
			    "          + EXCLUDED.seconds, windows = rtcm_observed.windows + 1 RETURNING 1)"
			    " INSERT INTO rtcm_counts (hour, mountpoint, type, n, bytes)"
			    " SELECT date_trunc('hour', now()), $1, n.key::int, n.value::bigint, COALESCE(b.value::bigint, 0)"
			    "   FROM c, jsonb_each_text($2) n LEFT JOIN jsonb_each_text($3) b ON b.key = n.key"
			    "  WHERE n.key ~ '^[0-9]{1,4}$' AND n.value ~ '^[0-9]{1,18}$'"
			    "    AND (b.value IS NULL OR b.value ~ '^[0-9]{1,18}$')"
			    " ON CONFLICT (hour, mountpoint, type) DO UPDATE SET n = rtcm_counts.n + EXCLUDED.n,"
			    "    bytes = rtcm_counts.bytes + EXCLUDED.bytes",
			    4, v, nullptr, t);
	uint64_t k = 0;
	return lignes(r, "messages RTCM", &k, err, el);
}

int mh_collecte_distincts_relever(mh_db *db, char *err, size_t el)
{
	PGresult *r = mh_q(db,
			   "INSERT INTO rover_ids_daily (day, mountpoint, ident)"
			   " SELECT DISTINCT date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC',"
			   "        COALESCE(s.virtual_mountpoint, s.mountpoint, ''),"
			   "        encode(sha256(convert_to(c.sel || '|' || COALESCE(s.user_hash, '') || '|'"
			   "                                 || COALESCE(s.ip, ''), 'UTF8')), 'hex')"
			   "   FROM sessions s, (SELECT value->>'sel' AS sel FROM settings"
			   "                      WHERE key = 'collecte:rovers_distincts' AND value->>'actif' = 'true'"
			   "                        AND length(value->>'sel') >= 32 FOR SHARE) c"
			   "  WHERE s.kind = 'client' AND s.last_seen_at > now() - interval '2 minutes'"
			   " ON CONFLICT DO NOTHING",
			   0, nullptr, nullptr);
	uint64_t k = 0;
	return lignes(r, "rovers distincts", &k, err, el);
}

int mh_collecte_dispo_relever(mh_db *db, char *const *sources, const size_t *lens, size_t n, char *err, size_t el)
{
	mh_buf arr;
	mh_buf_init(&arr, 0);
	if (n)
		mh_pg_text_array(sources, lens, n, &arr);
	else
		mh_buf_puts(&arr, "{}");
	if (mh_buf_failed(&arr)) {
		mh_buf_free(&arr);
		snprintf(err, el, "mémoire");
		return -1;
	}
	const char *v[1] = {arr.data};
	static const unsigned t[1] = {MH_OID_TEXT_ARRAY};
	PGresult *r = mh_qt(db,
			    "INSERT INTO base_activity_15min (slot, mountpoint, polls, up_polls)"
			    " SELECT to_timestamp(floor(extract(epoch FROM now()) / 900) * 900), b.mountpoint, 1,"
			    "        CASE WHEN b.mountpoint = ANY($1::text[]) THEN 1 ELSE 0 END"
			    "   FROM bases b, (SELECT 1 FROM settings WHERE key = 'collecte:disponibilite'"
			    "                     AND value->>'actif' = 'true' FOR SHARE) s"
			    "  WHERE b.state IN ('active', 'degraded') AND NOT " MH_BA_SQL_ABSENTE("b")
			    " ON CONFLICT (slot, mountpoint) DO UPDATE SET polls = base_activity_15min.polls + 1,"
			    "    up_polls = base_activity_15min.up_polls + EXCLUDED.up_polls",
			    1, v, nullptr, t);
	mh_buf_free(&arr);
	uint64_t k = 0;
	return lignes(r, "disponibilité des bases", &k, err, el);
}
