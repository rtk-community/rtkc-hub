/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * NEAR base par base (near.h), tâches de mh-poller : base dont l'antenne a bougé (watch_db.c),
 * sessions d'une base devenue réservée (poller_main.c).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comptes.h"
#include "log.h"
#include "mapi.h"
#include "near.h"
#include "outils_routes.h"
#include "rovers_comptes_db.h"
#include "virtuels.h"

#include "mh_common.h"

#define ALERTE_PART "near:antennes"

static int echec(PGresult *r, const char *quoi, char *err, size_t el)
{
	snprintf(err, el, "%s : %s", quoi, r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
	return -1;
}

/* ---- base dont l'antenne a bougé ---- */

int mh_near_antennes(mh_db *db, char *const *sures, size_t ns, size_t controlees, bool *change, char *err, size_t el)
{
	*change = false;
	if (mh_near_part_anormale(ns, controlees)) {
		char m[400];
		snprintf(m, sizeof m,
			 "antenne déplacée annoncée pour %zu bases à la fois, sur %zu dont la position est contrôlée : "
			 "le calcul de position est plus suspect que les antennes ; aucune base n'est retirée de NEAR "
			 "d'office",
			 ns, controlees);
		if (mh_alert_raise(db, ALERTE_PART, "warning", "watch", m))
			mh_warn("NEAR : %s", m);
	} else {
		(void)mh_alert_resolve(db, ALERTE_PART);
		if (ns) {
			mh_buf a;
			mh_buf_init(&a, 0);
			size_t *lens = calloc(ns, sizeof *lens);
			for (size_t i = 0; lens && i < ns; i++)
				lens[i] = strlen(sures[i]);
			if (lens)
				mh_pg_text_array(sures, lens, ns, &a);
			free(lens);
			if (mh_buf_failed(&a) || !a.data) {
				mh_buf_free(&a);
				snprintf(err, el, "mémoire");
				return -1;
			}
			const char *v[1] = {a.data};
			static const unsigned t[1] = {MH_OID_TEXT_ARRAY};
			PGresult *r = mh_qt(db,
					    "WITH n AS (INSERT INTO base_near AS b (mountpoint, moved_at)\n"
					    "           SELECT mountpoint, now() FROM bases WHERE mountpoint = ANY($1) AND origin = 'local'\n"
					    "           ON CONFLICT (mountpoint) DO UPDATE SET moved_at = now() WHERE b.moved_at IS NULL\n"
					    "           RETURNING mountpoint)\n"
					    "INSERT INTO moderation_log (actor, action, target, details)\n"
					    "SELECT NULL, 'base_near_moved', mountpoint, '{\"automatic\": true}'::jsonb FROM n RETURNING target",
					    1, v, nullptr, t);
			mh_buf_free(&a);
			if (!mh_db_ok(r))
				return echec(r, "retrait de NEAR", err, el);
			for (int i = 0; i < PQntuples(r); i++)
				mh_warn("NEAR : %s retirée d'office, antenne déplacée", PQgetvalue(r, i, 0));
			*change = PQntuples(r) > 0;
			PQclear(r);
		}
	}
	/* Retour : verdict « ok » appuyé par des positions, tenu une heure et encore suivi. L'état de la
	 * base (« dégradée ») n'entre pas en compte : il sert aussi aux bases muettes. */
	char stable[16], mini[16];
	snprintf(stable, sizeof stable, "%d", MH_NEAR_STABLE_S);
	snprintf(mini, sizeof mini, "%d", MH_NEAR_SOLUTIONS_MIN);
	const char *w[2] = {stable, mini};
	static const unsigned tw[2] = {23, 23};
	PGresult *r = mh_qt(db,
			    "WITH stables AS (\n"
			    "  SELECT mountpoint FROM base_watch WHERE verdict = 'ok' AND since <= now() - make_interval(secs => $1)\n"
			    "     AND updated_at > now() - interval '10 minutes'\n"
			    "     AND CASE WHEN jsonb_typeof(evidence->'ppp_n') = 'number' THEN (evidence->>'ppp_n')::numeric ELSE 0 END >= $2),\n"
			    " gardees AS (UPDATE base_near SET moved_at = NULL WHERE moved_at IS NOT NULL AND excluded\n"
			    "              AND mountpoint IN (SELECT mountpoint FROM stables) RETURNING mountpoint),\n"
			    " rendues AS (DELETE FROM base_near WHERE moved_at IS NOT NULL AND NOT excluded\n"
			    "              AND mountpoint IN (SELECT mountpoint FROM stables) RETURNING mountpoint)\n"
			    "INSERT INTO moderation_log (actor, action, target, details)\n"
			    "SELECT NULL, 'base_near_restored', mountpoint, '{\"automatic\": true}'::jsonb\n"
			    "  FROM (SELECT mountpoint FROM gardees UNION ALL SELECT mountpoint FROM rendues) x RETURNING target",
			    2, w, nullptr, tw);
	if (!mh_db_ok(r))
		return echec(r, "retour dans NEAR", err, el);
	for (int i = 0; i < PQntuples(r); i++)
		mh_info("NEAR : %s, position de nouveau stable depuis une heure", PQgetvalue(r, i, 0));
	*change = *change || PQntuples(r) > 0;
	PQclear(r);
	return 0;
}

/* ---- base devenue réservée ---- */

int mh_near_couper_reservees(const mh_config *cfg, mh_db_pool *pool)
{
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db)
		return -1;
	int rc = -1;
	/* Tout le réseau réservé : le caster demande déjà un compte pour NEAR, et ne sait pas suivre la
	 * liste de bases du compte ; rien à couper ici. */
	int tout = mh_rc_reserve_tout(db);
	PGresult *r = nullptr;
	if (tout != 0) {
		rc = tout < 0 ? -1 : 0;
		goto out;
	}
	/* Cas courant : aucune base réservée, le relevé n'est pas ouvert. */
	r = mh_q(db, "SELECT 1 FROM rover_reserved_mounts LIMIT 1", 0, nullptr, nullptr);
	if (!mh_db_ok(r))
		goto out;
	if (PQntuples(r) == 0) {
		rc = 0;
		goto out;
	}
	PQclear(r);
	/* Seulement si le caster ne choisit plus cette base (near_candidate faux) : sinon le rover
	 * reviendrait dessus aussitôt et serait coupé sans fin. Un compte n'est connu que si NEAR en
	 * demande un ; sur un NEAR ouvert, le caster ne vérifie personne et ne nomme personne. */
	char att[16], age[16], max[16];
	snprintf(att, sizeof att, "%d", MH_NEAR_COUPURE_ATTENTE_S);
	snprintf(age, sizeof age, "%d", MH_NEAR_RELEVE_S);
	snprintf(max, sizeof max, "%d", MH_NEAR_COUPURES_MAX);
	const char *v[4] = {MH_VIRT_KEY, att, age, max};
	static const unsigned t[4] = {MH_OID_TEXT, 23, 23, 23};
	r = mh_qt(db,
		  "WITH v AS MATERIALIZED (SELECT value FROM settings WHERE key = $1 AND jsonb_typeof(value) = 'object'\n"
		  "      AND value->>'state' = 'ok' AND updated_at > now() - make_interval(secs => $3)\n"
		  "      AND jsonb_typeof(value->'rovers') = 'array' AND jsonb_typeof(value->'bases') = 'array'\n"
		  "      AND jsonb_typeof(value->'mountpoints') = 'array')\n"
		  "SELECT r.id, r.base FROM v\n"
		  " CROSS JOIN LATERAL jsonb_to_recordset(v.value->'rovers') AS r(id bigint, mountpoint text, served_by text, base text, \"user\" text)\n"
		  "  JOIN rover_reserved_mounts m ON m.mountpoint = r.base AND m.created_at < now() - make_interval(secs => $2)\n"
		  "  JOIN LATERAL jsonb_to_recordset(v.value->'bases') AS b(mountpoint text, near_candidate boolean)\n"
		  "       ON b.mountpoint = r.base AND NOT b.near_candidate\n"
		  "  JOIN LATERAL jsonb_to_recordset(v.value->'mountpoints') AS p(name text, type text)\n"
		  "       ON p.name = r.mountpoint AND p.type = 'near'\n"
		  " WHERE r.served_by = 'base' AND r.id IS NOT NULL\n"
		  "   AND NOT EXISTS (SELECT 1 FROM rover_accounts a WHERE a.username = r.\"user\" AND NOT a.suspended\n"
		  "                    AND (a.expires_at IS NULL OR a.expires_at > now()) AND (a.all_mounts OR r.base = ANY(a.mounts)))\n"
		  " ORDER BY r.base, r.id LIMIT $4",
		  4, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_warn("NEAR, bases réservées : %s", r ? PQresultErrorMessage(r) : "base injoignable");
		goto out;
	}
	/* Pas de connexion gardée pendant les appels au caster. */
	mh_db_release(pool, db);
	db = nullptr;
	int n = PQntuples(r), coupees = 0;
	char err[256] = "";
	/* Triées par base : une ligne de journal par base, sans le moindre renseignement sur les rovers. */
	for (int i = 0; i < n;) {
		const char *base = PQgetvalue(r, i, 1);
		int k = 0, vus = 0;
		for (; i < n && !strcmp(PQgetvalue(r, i, 1), base); i++, vus++)
			if (mh_mapi_drop(cfg, mh_db_i64(r, i, 0), nullptr, err, sizeof err) == 0)
				k++;
		if (k < vus)
			mh_warn("NEAR : %d session(s) de la base réservée %s non coupée(s) : %s", vus - k, base, err);
		if (!k)
			continue;
		coupees += k;
		mh_info("NEAR : %d session(s) coupée(s), base %s devenue réservée", k, base);
		if (!db)
			db = mh_db_acquire(pool, 10000);
		char nb[16];
		snprintf(nb, sizeof nb, "%d", k);
		const char *w[2] = {base, nb};
		static const unsigned tw[2] = {MH_OID_TEXT, 23};
		PGresult *j = db ? mh_qt(db,
					 "INSERT INTO moderation_log (actor, action, target, details)\n"
					 "VALUES (NULL, 'near_reserved_cut', $1, jsonb_build_object('automatic', true, 'sessions', $2::int))",
					 2, w, nullptr, tw)
				 : nullptr;
		if (!mh_db_ok(j))
			mh_warn("NEAR : coupure des sessions de %s non notée au journal", base);
		PQclear(j);
	}
	rc = coupees;
out:
	PQclear(r);
	if (db)
		mh_db_release(pool, db);
	return rc;
}
