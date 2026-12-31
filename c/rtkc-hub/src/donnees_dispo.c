/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/stats/availability, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub
 * Rust répond 404). Voir donnees_dispo.h et docs/api.md.
 *
 * Réponse :
 *   {enabled, since, hours | days, step_s, mountpoint, country,
 *    pct      : part des relevés où les bases diffusaient, en %, 2 décimales (null sans relevé),
 *    polls    : nombre de relevés pris en compte,
 *    slots    : [{at, active, total, pct}] par quart d'heure (hours) ou par jour UTC (days) :
 *               active = bases présentes au moins une fois, total = bases relevées,
 *    by_country : [{country, bases, pct}],
 *    outages  : [{from, to}] (avec mountpoint seulement) : quarts d'heure consécutifs où la base,
 *               relevée, n'a jamais été présente}
 *
 * Personnel : tout ; propriétaire : une de ses bases (mountpoint obligatoire).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_absentes.h"
#include "collecte.h"
#include "donnees_dispo.h"
#include "outils_routes.h"
#include "routes_bases.h"

#include "mh_common.h"

/* Relevés de la fenêtre regroupés d'abord par (pas, base) : une ligne par base et par pas, au
 * lieu d'une par quart d'heure relue quatre fois (7 s sur 30 jours et 1 400 bases). Même JSON
 * qu'avant, au bit près (tools/essai_rovers_carte.py, contre l'ancienne forme) : sommes entières
 * exactes quel que soit le regroupement ; `active` = bases ayant un relevé présent dans le pas
 * (bool_or), `total` = lignes du pas (une par base) ; pays et filtre de pays après le regroupement
 * (le pays ne dépend que de la base, clé de `bases`). */
#define SQL_DISPO                                                                                                     \
	"WITH a AS (SELECT y.at, y.mountpoint, b.country, y.polls, y.up_polls, y.actif"                               \
	"             FROM (SELECT to_timestamp(floor(extract(epoch FROM x.slot)::float8 / $2) * $2) AS at,"          \
	"                          x.mountpoint, sum(x.polls) AS polls, sum(x.up_polls) AS up_polls,"                 \
	"                          bool_or(x.up_polls > 0) AS actif"                                                  \
	"                     FROM base_activity_15min x"                                                             \
	"                    WHERE x.slot > now() - make_interval(secs => $1)"                                        \
	"                      AND ($3::text IS NULL OR x.mountpoint = $3)"                                         \
	"                      AND ($3::text IS NOT NULL OR NOT " MH_BA_SQL_ABSENTE("x") ") GROUP BY 1, 2) y"     \
	"             LEFT JOIN bases b ON b.mountpoint = y.mountpoint"                                               \
	"            WHERE ($4::text IS NULL OR b.country = $4))"                                                     \
	" SELECT json_build_object("                                                                                  \
	"  'pct', (SELECT round(100.0 * sum(up_polls) / NULLIF(sum(polls), 0), 2)::float8 FROM a),"                    \
	"  'polls', (SELECT COALESCE(sum(polls), 0)::bigint FROM a),"                                                 \
	"  'slots', COALESCE((SELECT json_agg(json_build_object('at',"                                                \
	"        to_char(s.at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), 'active', s.active,"             \
	"        'total', s.total, 'pct', s.pct) ORDER BY s.at) FROM ("                                               \
	"      SELECT at, count(*) FILTER (WHERE actif) AS active, count(*) AS total,"                                \
	"             round(100.0 * sum(up_polls) / NULLIF(sum(polls), 0), 2)::float8 AS pct"                         \
	"        FROM a GROUP BY 1) s), '[]'::json),"                                                                 \
	"  'by_country', COALESCE((SELECT json_agg(json_build_object('country', k.country, 'bases', k.bases,"         \
	"        'pct', k.pct) ORDER BY k.country NULLS LAST) FROM ("                                                 \
	"      SELECT country, count(DISTINCT mountpoint) AS bases,"                                                  \
	"             round(100.0 * sum(up_polls) / NULLIF(sum(polls), 0), 2)::float8 AS pct"                         \
	"        FROM a GROUP BY country) k), '[]'::json))"

#define SQL_DISPO_MUETS                                                                                               \
	"SELECT extract(epoch FROM slot)::bigint FROM base_activity_15min"                                            \
	" WHERE mountpoint = $1 AND slot > now() - make_interval(secs => $2) AND polls > 0 AND up_polls = 0"          \
	" ORDER BY slot"

/* Coupures d'une base : tableau [{from, to}], ou nullptr et l'erreur écrite. */
static json_t *coupures(mh_ctx *c, mh_db *db, const mh_dispo_params *p, const char *secs)
{
	const char *v[2] = {p->mountpoint, secs};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_FLOAT8};
	PGresult *r = mh_qt(db, SQL_DISPO_MUETS, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		return nullptr;
	}
	size_t n = (size_t)PQntuples(r);
	int64_t *m = calloc(n + 1, sizeof *m);
	int64_t(*iv)[2] = calloc(n + 1, sizeof *iv);
	json_t *out = json_array();
	if (!m || !iv || !out) {
		free(m);
		free(iv);
		json_decref(out);
		PQclear(r);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		return nullptr;
	}
	for (size_t i = 0; i < n; i++)
		m[i] = strtoll(PQgetvalue(r, (int)i, 0), nullptr, 10);
	PQclear(r);
	size_t k = mh_dispo_coupures(m, n, 900, iv);
	for (size_t i = 0; i < k; i++) {
		char de[32], a[32];
		if (mh_dispo_date(iv[i][0], de) && mh_dispo_date(iv[i][1], a))
			json_array_append_new(out, json_pack("{s:s,s:s}", "from", de, "to", a));
	}
	free(m);
	free(iv);
	return out;
}

/* Le taux est pondéré par le nombre de relevés. La couverture dénombre les
 * quarts d'heure renseignés. Les trous ne sont ni des pannes ni des succès.
 * Une seule plage indexable de 2 880 lignes au plus pour la base demandée. */
static const char sql_fenetres[] =
	"WITH borne AS (SELECT to_timestamp(floor(extract(epoch FROM now()) / 900) * 900) AS fin),"
	" mesures AS MATERIALIZED ("
	" SELECT slot, polls, up_polls FROM base_activity_15min, borne"
	" WHERE mountpoint = $1 AND polls > 0 AND slot >= fin - interval '720 hours' AND slot < fin"
	"), bilan AS ("
	" SELECT h, count(slot) AS couverts, coalesce(sum(polls),0) AS releves,"
	" round(100.0 * sum(up_polls) / nullif(sum(polls),0),2) AS taux"
	" FROM (VALUES (24),(168),(720)) AS durees(h) CROSS JOIN borne"
	" LEFT JOIN mesures ON slot >= fin - h * interval '1 hour' GROUP BY h"
	") SELECT json_build_object('until', (SELECT fin FROM borne),"
	" 'windows', json_agg(json_build_object('hours', h, 'covered', couverts,"
	" 'polls', releves, 'pct', taux) ORDER BY h)) FROM bilan";

/* GET /api/v1/stats/availability */
void mh_h_c_seul_stats_availability(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_dispo_params p = {0};
	json_t *doc = nullptr, *out = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto fin;
	if (mh_dispo_params_lire(c, &p) != 0)
		goto done;
	if (u.role == MH_ROLE_OWNER) {
		if (!p.mountpoint) {
			mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
			goto done;
		}
		if (mh_bases_check_owner(c, db, &u, p.mountpoint, strlen(p.mountpoint)) != 0)
			goto done;
	}
	const mh_collecte_def *d = mh_collecte_trouver("disponibilite", 13);
	bool actif = false;
	char depuis[32], err[256];
	if (!d || mh_collecte_etat(db, d, &actif, depuis, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	if (p.fenetres) {
		const char *base[] = {p.mountpoint};
		doc = mh_json_cell(c, mh_db_exec_(db, sql_fenetres, 1, base, nullptr, nullptr));
		if (!doc)
			goto done;
		if (json_object_set_new(doc, "mountpoint", json_string(p.mountpoint)) ||
		    json_object_set_new(doc, "enabled", json_boolean(actif))) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
		mh_resp_json(c, 200, json_incref(doc));
		goto done;
	}
	char secs[32], pas[32];
	snprintf(secs, sizeof secs, "%lld", (long long)p.secondes);
	snprintf(pas, sizeof pas, "%lld", (long long)p.pas);
	const char *v[4] = {secs, pas, p.mountpoint, p.pays};
	static const unsigned t[4] = {MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_TEXT, MH_OID_TEXT};
	if (!(doc = mh_json_cell(c, mh_qt(db, SQL_DISPO, 4, v, nullptr, t))))
		goto done;
	json_t *outages = json_null();
	if (p.mountpoint && !(outages = coupures(c, db, &p, secs)))
		goto done;
	out = json_pack("{s:b,s:o,s:o,s:o,s:I,s:o,s:o,s:O,s:O,s:O,s:O,s:o}", "enabled", actif, "since",
			actif && depuis[0] ? json_string(depuis) : json_null(), "hours",
			p.par_jour ? json_null() : json_integer(p.heures), "days",
			p.par_jour ? json_integer(p.jours) : json_null(), "step_s", (json_int_t)p.pas, "mountpoint",
			p.mountpoint ? json_string(p.mountpoint) : json_null(), "country",
			p.pays ? json_string(p.pays) : json_null(), "pct", json_object_get(doc, "pct"), "polls",
			json_object_get(doc, "polls"), "slots", json_object_get(doc, "slots"), "by_country",
			json_object_get(doc, "by_country"), "outages", outages);
	if (!out) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_resp_json(c, 200, out);
done:
	json_decref(doc);
	mh_dispo_params_free(&p);
	mh_user_free(&u);
fin:
	mh_db_release(c->app->db, db);
}
