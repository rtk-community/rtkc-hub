/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Bases « proxy » absentes de la table des sources du caster local, PROPRES AU HUB C
 * (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond 404). Règles et réglage :
 * bases_absentes.h ; table base_sourcetable_presence (migration 0185), tenue par mh-poller.
 *
 *   GET /api/v1/bases-absentes            tout compte connecté (un propriétaire ne voit que ses
 *       bases ; les bases proxy n'ont pas de propriétaire) :
 *       reglage  {relayees, absence_jours, fermer_alertes, origine: "reglage"|"defaut", illisible}
 *       total    nombre d'entrées absentes (archivées comprises)
 *       items    [{mountpoint, identifier, country, network, state, lat, lon, listed_at,
 *                  absent_since, last_seen_at}] par code ; listed_at : dernière présence connue
 *                  dans la table des sources. Archiver : DELETE /api/v1/bases/{mp} ; rétablir :
 *                  POST /api/v1/bases/{mp}/state {"state": "active"} (routes existantes).
 *   PUT /api/v1/bases-absentes/settings   administrateur : {relayees?: bool, absence_jours?: 1..365,
 *       fermer_alertes?: bool}
 *       (champ absent : inchangé) ; noté au journal de modération (« bases_table_sources ») ;
 *       rend le réglage comme GET.
 *
 * Aucune donnée personnelle : codes, noms et positions publiques des bases, dates.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_absentes.h"
#include "comptes.h"
#include "db.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"

#include "mh_common.h"

#define FMT_UTC "'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'"

/* Réglage en vigueur : 1 réglé, 0 jamais réglé (défaut), -3 illisible (défaut), -2 erreur. */
static int reglage(mh_db *db, mh_ba_reglage *out)
{
	*out = mh_ba_defaut();
	const char *v[1] = {MH_BA_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int m = -2;
	if (mh_db_ok(r)) {
		m = 0;
		if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0))
			m = mh_ba_lire(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), out) ? 1 : -3;
	}
	PQclear(r);
	return m;
}

static json_t *reglage_json(const mh_ba_reglage *g, int m)
{
	return json_pack("{s:b, s:i, s:b, s:s, s:b}", "relayees", g->relayees, "absence_jours", g->jours,
			 "fermer_alertes", g->fermer_alertes, "origine", m == 1 ? "reglage" : "defaut", "illisible",
			 m == -3);
}

/* GET /api/v1/bases-absentes */
void mh_h_c_seul_bases_absentes(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	mh_ba_reglage g;
	int m = reglage(db, &g);
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	char owner[32];
	if (u.role == MH_ROLE_OWNER)
		mh_i64s(u.id, owner);
	const char *v[1] = {u.role == MH_ROLE_OWNER ? owner : nullptr};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db,
			    "SELECT COALESCE(json_agg(json_build_object('mountpoint', b.mountpoint, 'identifier', b.identifier,\n"
			    "         'country', b.country, 'network', b.network, 'state', b.state, 'lat', b.lat, 'lon', b.lon,\n"
			    "         'listed_at', to_char(a.listed_at AT TIME ZONE 'UTC', " FMT_UTC "),\n"
			    "         'absent_since', to_char(a.absent_since AT TIME ZONE 'UTC', " FMT_UTC "),\n"
			    "         'last_seen_at', to_char(b.last_seen_at AT TIME ZONE 'UTC', " FMT_UTC "))\n"
			    "         ORDER BY b.mountpoint), '[]'::json)::text\n"
			    "  FROM base_sourcetable_presence a JOIN bases b ON b.mountpoint = a.mountpoint\n"
			    " WHERE a.absent_since IS NOT NULL AND ($1::bigint IS NULL OR b.owner_id = $1)",
			    1, v, nullptr, t);
	json_t *items = nullptr, *doc = nullptr;
	if (mh_db_ok(r) && PQntuples(r) == 1) {
		json_error_t e;
		items = json_loadb(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0, &e);
	}
	PQclear(r);
	if (json_is_array(items))
		doc = json_pack("{s:o, s:I, s:O}", "reglage", reglage_json(&g, m), "total", (json_int_t)json_array_size(items),
				"items", items);
	json_decref(items);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/bases-absentes/settings : {relayees?, absence_jours?, fermer_alertes?} */
void mh_h_c_seul_bases_absentes_regler(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { RE, AJ, FA, NF };
	mh_field f[NF] = {[RE] = {.name = "relayees", .type = MH_T_OPT_BOOL},
			  [AJ] = {.name = "absence_jours", .type = MH_T_OPT_I64},
			  [FA] = {.name = "fermer_alertes", .type = MH_T_OPT_BOOL}};
	bool lu = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_ADMIN))
		goto done;
	if (mh_body_deny(c, "BasesTableSources", f, NF) != 0)
		goto done;
	lu = true;
	if (f[AJ].present && !mh_ba_jours_ok(f[AJ].i)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "absence_jours : un nombre entier de jours, de 1 à 365", 0);
		goto done;
	}
	mh_ba_reglage g;
	int m = reglage(db, &g);
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	mh_ba_reglage avant = g;
	if (f[RE].present)
		g.relayees = f[RE].b;
	if (f[AJ].present)
		g.jours = (int)f[AJ].i;
	if (f[FA].present)
		g.fermer_alertes = f[FA].b;
	char js[16], id[32];
	snprintf(js, sizeof js, "%d", g.jours);
	mh_i64s(u.id, id);
	json_t *det = json_pack("{s:{s:b, s:i, s:b}, s:{s:b, s:i, s:b}}", "avant", "relayees", avant.relayees,
				"absence_jours", avant.jours, "fermer_alertes", avant.fermer_alertes, "apres", "relayees",
				g.relayees, "absence_jours", g.jours, "fermer_alertes", g.fermer_alertes);
	char *dets = det ? json_dumps(det, JSON_COMPACT | JSON_SORT_KEYS) : nullptr;
	json_decref(det);
	if (!dets || mh_db_begin(db) != 0) {
		free(dets);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[4] = {MH_BA_CLE, g.relayees ? "true" : "false", js, g.fermer_alertes ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at)\n"
			   "VALUES ($1, jsonb_build_object('relayees', $2::boolean, 'absence_jours', $3::int,"
			   " 'fermer_alertes', $4::boolean), now())\n"
			   "ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   4, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok) {
		const char *vj[5] = {id, "bases_table_sources", MH_BA_CLE, "", dets};
		static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		r = mh_qt(db, SQL_MODERATION_LOG, 5, vj, nullptr, t);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	free(dets);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	mh_info("bases de la table des sources : entrées relayées %s, absence après %d jour(s), alertes des bases"
		" archivées ou absentes %s",
		g.relayees ? "enregistrées comme bases" : "non enregistrées", g.jours,
		g.fermer_alertes ? "closes" : "laissées ouvertes");
	m = reglage(db, &g);
	json_t *doc = m == -2 ? nullptr : reglage_json(&g, m);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
done:
	if (lu)
		mh_fields_free(f, NF);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
