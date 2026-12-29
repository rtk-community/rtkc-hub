/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * NEAR base par base (near.h), tâches de mh-poller : base dont l'antenne a bougé ou mise en service
 * automatiquement (watch_db.c), position d'un propriétaire confirmée (poller.c), sessions d'une base devenue réservée (poller_main.c).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "attente.h"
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

/* Bases que le hub sortirait de NEAR à ce passage, et ce qui dit s'il faut y croire. */
typedef struct {
	size_t nouvelles; /* jugées déplacées, pas encore retirées d'office */
	size_t ensemble;  /* elles, celles retirées il y a peu, celles revenues à « ok » en attente */
	size_t sorties, candidates; /* connectées que NEAR pourrait donner : hors de NEAR ensuite, en tout */
	char noms[200];
} bilan;

static int peser(mh_db *db, const char *sures, bilan *b, char *err, size_t el)
{
	char ens[16];
	snprintf(ens, sizeof ens, "%d", MH_NEAR_ENSEMBLE_S);
	const char *v[2] = {sures, ens};
	static const unsigned t[2] = {MH_OID_TEXT_ARRAY, 23};
	PGresult *r = mh_qt(db,
			    "WITH x AS (\n"
			    "  SELECT b.mountpoint, n.moved_at IS NOT NULL AS dehors, b.mountpoint = ANY($1) AND n.moved_at IS NULL AS nouvelle,\n"
			    "         COALESCE(n.moved_at > now() - make_interval(secs => $2), false) AS recente,\n"
			    "         COALESCE(n.moved_at IS NOT NULL AND " MH_NEAR_SQL_APPUYE ", false) AS attente,\n"
			    "         b.state IN ('validation', 'active', 'degraded') AND NOT COALESCE(n.excluded, false)\n"
			    "           AND EXISTS (SELECT 1 FROM sessions s WHERE s.mountpoint = b.mountpoint AND s.kind = 'source' AND s.ended_at IS NULL)\n"
			    "           AND (NOT EXISTS (SELECT 1 FROM rover_reserved_mounts m WHERE m.mountpoint = b.mountpoint)\n"
			    "                OR EXISTS (SELECT 1 FROM settings WHERE key = '" MH_RC_REGLAGE "'\n"
			    "                    AND jsonb_typeof(value) = 'object' AND value->'reserve_all' = 'true'::jsonb)) AS possible\n"
			    "    FROM bases b LEFT JOIN base_near n ON n.mountpoint = b.mountpoint LEFT JOIN base_watch w ON w.mountpoint = b.mountpoint\n"
			    "   WHERE b.origin = 'local'" MH_ATTENTE_HORS ")\n"
			    "SELECT count(*) FILTER (WHERE nouvelle), count(*) FILTER (WHERE nouvelle OR recente OR attente),\n"
			    "       count(*) FILTER (WHERE possible AND (dehors OR nouvelle)), count(*) FILTER (WHERE possible),\n"
			    "       COALESCE((SELECT string_agg(mountpoint, ', ') FROM (SELECT mountpoint FROM x WHERE nouvelle\n"
			    "                  ORDER BY mountpoint LIMIT 5) y), '') FROM x",
			    2, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1)
		return echec(r, "bases déplacées", err, el);
	*b = (bilan){.nouvelles = (size_t)mh_db_i64(r, 0, 0), .ensemble = (size_t)mh_db_i64(r, 0, 1),
		     .sorties = (size_t)mh_db_i64(r, 0, 2), .candidates = (size_t)mh_db_i64(r, 0, 3)};
	snprintf(b->noms, sizeof b->noms, "%s%s", PQgetvalue(r, 0, 4), b->nouvelles > 5 ? "…" : "");
	PQclear(r);
	return 0;
}

static int retirer(mh_db *db, const char *sures, bool *change, char *err, size_t el)
{
	const char *v[1] = {sures};
	static const unsigned t[1] = {MH_OID_TEXT_ARRAY};
	PGresult *r = mh_qt(db,
			    "WITH n AS (INSERT INTO base_near AS b (mountpoint, moved_at)\n"
			    "           SELECT mountpoint, now() FROM bases WHERE mountpoint = ANY($1) AND origin = 'local'\n"
			    "           ON CONFLICT (mountpoint) DO UPDATE SET moved_at = now() WHERE b.moved_at IS NULL\n"
			    "           RETURNING mountpoint)\n"
			    "INSERT INTO moderation_log (actor, action, target, details)\n"
			    "SELECT NULL, 'base_near_moved', mountpoint, '{\"automatic\": true}'::jsonb FROM n RETURNING target",
			    1, v, nullptr, t);
	if (!mh_db_ok(r))
		return echec(r, "retrait de NEAR", err, el);
	for (int i = 0; i < PQntuples(r); i++)
		mh_warn("NEAR : %s retirée d'office, antenne déplacée", PQgetvalue(r, i, 0));
	*change = PQntuples(r) > 0;
	PQclear(r);
	return 0;
}

/* Bases sûrement déplacées : retirées, ou alerte s'il ne faut pas y croire. */
static int sortir(mh_db *db, char *const *sures, size_t ns, size_t controlees, bool *change, char *err, size_t el)
{
	bilan b = {0};
	mh_buf a;
	mh_buf_init(&a, 0);
	int rc = 0;
	if (ns) {
		size_t *lens = calloc(ns, sizeof *lens);
		for (size_t i = 0; lens && i < ns; i++)
			lens[i] = strlen(sures[i]);
		if (lens)
			mh_pg_text_array(sures, lens, ns, &a);
		free(lens);
		if (mh_buf_failed(&a) || !a.data) {
			snprintf(err, el, "mémoire");
			rc = -1;
		} else {
			rc = peser(db, a.data, &b, err, el);
		}
	}
	bool anormale = mh_near_part_anormale(b.ensemble, controlees), vide = mh_near_viderait(b.sorties, b.candidates);
	if (rc == 0 && b.nouvelles && (anormale || vide)) {
		char m[700];
		if (anormale)
			snprintf(m, sizeof m,
				 "antenne jugée déplacée (%s) alors que %zu bases le sont ou l'étaient à la fois, sur %zu dont la "
				 "position est contrôlée : le calcul de position est plus suspect que les antennes ; rien n'est "
				 "retiré de NEAR d'office. Vérifiez, puis retirez la base à la main s'il le faut",
				 b.noms, b.ensemble, controlees);
		else
			snprintf(m, sizeof m,
				 "antenne jugée déplacée (%s), mais la retirer laisserait à NEAR moins de la moitié de ses bases "
				 "connectées (%zu sur %zu hors de NEAR) : rien n'est retiré d'office. Vérifiez, puis retirez la "
				 "base à la main s'il le faut",
				 b.noms, b.sorties, b.candidates);
		/* Déjà ouverte : les bases nommées et la raison sont celles de ce passage. */
		if (!mh_alert_raise(db, ALERTE_PART, "warning", "watch", m)) {
			const char *v[2] = {ALERTE_PART, m};
			PGresult *r = mh_q(db,
					   "UPDATE alerts SET message = $2 WHERE key = $1 AND resolved_at IS NULL AND message <> $2",
					   2, v, nullptr);
			if (!mh_db_ok(r))
				mh_warn("NEAR : alerte « " ALERTE_PART " » non mise à jour");
			PQclear(r);
		}
	} else if (rc == 0) {
		(void)mh_alert_resolve(db, ALERTE_PART);
		if (b.nouvelles)
			rc = retirer(db, a.data, change, err, el);
	}
	mh_buf_free(&a);
	return rc;
}

/* ---- positions en attente d'un contrôle (near.h) ---- */

/* `motif` levé si la position publiée est à 500 m au plus de la référence, ou de la 1005. Base verrouillée
 * d'abord : une nouvelle position du propriétaire attend, et sera jugée sur la 1005. */
static int confirmer(mh_db *db, const char *mp, const char *motif, bool reference)
{
	if (mh_db_begin(db) != 0)
		return -1;
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, "SELECT lat, lon FROM bases WHERE mountpoint = $1 AND lat IS NOT NULL AND lon IS NOT NULL FOR UPDATE", 1,
			   v, nullptr);
	double m = 0;
	int rc = mh_db_ok(r) ? PQntuples(r) : -1;
	if (rc > 0)
		rc = (reference ? mh_near_ecart_reference : mh_near_ecart_1005)(db, mp, strtod(PQgetvalue(r, 0, 0), nullptr),
									       strtod(PQgetvalue(r, 0, 1), nullptr), &m);
	PQclear(r);
	if (rc > 0)
		rc = m <= MH_NEAR_PROPRIETAIRE_M ? mh_near_confirmee(db, mp, motif, nullptr) : 0;
	if (rc > 0 && mh_db_commit(db) == 0)
		return 1;
	mh_db_rollback(db);
	return rc > 0 ? -1 : rc;
}

/* Bases mises en service automatiquement : verdict « ok » appuyé par des positions, tenu `stable` secondes.
 * excluded_at est le début de cette heure : la mise en service (des positions d'avant ne parlent pas de cette
 * référence), puis chaque passage sans positions. base_watch.since ne suffit pas : un flux régulier a le
 * verdict « ok » sans aucune position, et le suivi PPP peut n'être allumé que bien plus tard. */
static int controler(mh_db *db, const char *stable, bool *change, char *err, size_t el)
{
	const char *v[2] = {stable, MH_NEAR_A_CONTROLER};
	static const unsigned t[2] = {23};
	PGresult *r = mh_q(db,
			   "UPDATE base_near n SET excluded_at = now() WHERE excluded AND reason = $1\n"
			   "   AND NOT EXISTS (SELECT 1 FROM base_watch w WHERE w.mountpoint = n.mountpoint AND " MH_NEAR_SQL_APPUYE ")",
			   1, v + 1, nullptr);
	if (!mh_db_ok(r))
		return echec(r, "positions à contrôler", err, el);
	PQclear(r);
	r = mh_qt(db,
		  "SELECT n.mountpoint FROM base_near n JOIN base_watch w ON w.mountpoint = n.mountpoint\n"
		  " WHERE n.excluded AND n.reason = $2 AND greatest(n.excluded_at, w.since) <= now() - make_interval(secs => $1)\n"
		  "   AND " MH_NEAR_SQL_APPUYE " ORDER BY 1",
		  2, v, nullptr, t);
	if (!mh_db_ok(r))
		return echec(r, "positions à contrôler", err, el);
	int rc = 0;
	for (int i = 0; i < PQntuples(r); i++) {
		const char *mp = PQgetvalue(r, i, 0);
		int k = confirmer(db, mp, MH_NEAR_A_CONTROLER, true);
		if (k > 0) {
			mh_info("NEAR : %s, position contrôlée depuis une heure", mp);
			*change = true;
		}
		if (k < 0) {
			snprintf(err, el, "position de %s non contrôlée", mp);
			rc = -1;
		}
	}
	PQclear(r);
	return rc;
}

int mh_near_antennes(mh_db *db, char *const *sures, size_t ns, size_t controlees, bool *change, char *err, size_t el)
{
	*change = false;
	if (sortir(db, sures, ns, controlees, change, err, el) != 0)
		return -1;
	/* Retour : verdict « ok » appuyé par des positions, tenu une heure et encore suivi. L'état de la
	 * base (« dégradée ») n'entre pas en compte : il sert aussi aux bases muettes. */
	char stable[16];
	snprintf(stable, sizeof stable, "%d", MH_NEAR_STABLE_S);
	const char *w[1] = {stable};
	static const unsigned tw[1] = {23};
	PGresult *r = mh_qt(db,
			    "WITH stables AS (\n"
			    "  SELECT w.mountpoint FROM base_watch w WHERE w.since <= now() - make_interval(secs => $1)\n"
			    "     AND " MH_NEAR_SQL_APPUYE "),\n"
			    " gardees AS (UPDATE base_near SET moved_at = NULL WHERE moved_at IS NOT NULL AND excluded\n"
			    "              AND mountpoint IN (SELECT mountpoint FROM stables) RETURNING mountpoint),\n"
			    " rendues AS (DELETE FROM base_near WHERE moved_at IS NOT NULL AND NOT excluded\n"
			    "              AND mountpoint IN (SELECT mountpoint FROM stables) RETURNING mountpoint)\n"
			    "INSERT INTO moderation_log (actor, action, target, details)\n"
			    "SELECT NULL, 'base_near_restored', mountpoint, '{\"automatic\": true}'::jsonb\n"
			    "  FROM (SELECT mountpoint FROM gardees UNION ALL SELECT mountpoint FROM rendues) x RETURNING target",
			    1, w, nullptr, tw);
	if (!mh_db_ok(r))
		return echec(r, "retour dans NEAR", err, el);
	for (int i = 0; i < PQntuples(r); i++)
		mh_info("NEAR : %s, position de nouveau stable depuis une heure", PQgetvalue(r, i, 0));
	*change = *change || PQntuples(r) > 0;
	PQclear(r);
	return controler(db, stable, change, err, el);
}

int mh_near_confirmer(mh_db *db, char *err, size_t el)
{
	const char *v[1] = {MH_NEAR_A_CONFIRMER};
	PGresult *r = mh_q(db, "SELECT mountpoint FROM base_near WHERE excluded AND reason = $1 ORDER BY mountpoint", 1, v, nullptr);
	if (!mh_db_ok(r))
		return echec(r, "positions à confirmer", err, el);
	int rc = 0;
	for (int i = 0; i < PQntuples(r); i++) {
		const char *mp = PQgetvalue(r, i, 0);
		int k = confirmer(db, mp, MH_NEAR_A_CONFIRMER, false);
		if (k > 0)
			mh_info("NEAR : %s, position du propriétaire confirmée par la 1005 reçue", mp);
		if (k < 0) {
			snprintf(err, el, "position de %s non confirmée", mp);
			rc = -1;
		}
	}
	PQclear(r);
	return rc;
}

/* ---- base devenue réservée ---- */

int mh_near_couper_reservees(const mh_config *cfg, mh_db_pool *pool)
{
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db)
		return -1;
	int rc = -1;
	/* Tout le réseau réservé : le caster demande déjà un compte pour NEAR et, clé
	 * near_respect_rights allumée, suit sa liste de bases ; rien à couper ici. */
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
