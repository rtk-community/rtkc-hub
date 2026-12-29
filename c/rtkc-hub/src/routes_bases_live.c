/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/bases-live : bases qui diffusent maintenant, PROPRE AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Sert à :
 * titre et tuile de l'Accueil (« 139 bases sur 148 »), bases muettes et depuis quand, filtre
 * « Muettes » des pages Bases et Modération.
 *
 * Instantané : la liste des sources vivantes est demandée au caster (/adm/api/v1/livesources) à
 * chaque appel ; rien n'est gardé ni écrit. Aucune donnée personnelle. Mêmes droits que GET
 * /api/v1/bases : tout compte connecté ; un propriétaire ne voit que ses bases.
 *
 *   ?continuity=true   toutes les bases locales actives, dégradées ou en validation, équipe uniquement, sans filtre
 *   ?live=true|false   seulement les bases qui diffusent, ou seulement les muettes
 *   ?origin=…          comme /api/v1/bases
 *
 * Bases proxy absentes de la table des sources (migration 0183, bases_absentes.h) : hors de
 * `bases_total`, `bases_live`, `bases_silent` et `items` ; comptées à part dans `absentes`, avec
 * leurs codes dans `absentes_mp` (liste complète : GET /api/v1/bases-absentes).
 *
 * Caster injoignable : `caster_up` faux, `bases_live`, `bases_silent` et chaque `live` à null (on
 * ne sait pas) ; un filtre `live` ne rend alors aucune base. Rien n'est deviné d'un seuil sur
 * `last_seen_at`.
 */
#include <stdlib.h>
#include <string.h>

#include "bases_absentes.h"
#include "bases_live.h"
#include "comptes.h"
#include "db.h"
#include "mapi.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"

#include "mh_common.h"

void mh_h_c_seul_bases_live(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[3] = {{.name = "live", .type = MH_Q_BOOL}, {.name = "origin", .type = MH_Q_STR},
			  {.name = "continuity", .type = MH_Q_BOOL}};
	mh_live_set set = {0};
	mh_buf body, arr;
	mh_buf_init(&body, 0);
	mh_buf_init(&arr, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 3) != 0)
		goto done;
	bool parc = q[2].present && q[2].b;
	if (parc) {
		if (!mh_require(c, &u, MH_ROLE_OPERATOR))
			goto done;
		PGresult *r = mh_q(db, "SELECT to_regprocedure('vigie_reseau(text[])') IS NOT NULL", 0, nullptr, nullptr);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto done;
		}
		bool installe = PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
		PQclear(r);
		if (!installe) {
			mh_resp_json(c, 200, json_pack("{s:b}", "installed", false));
			goto done;
		}
	}
	if (q[1].present && mh_nul_500(c, q[1].s, q[1].len))
		goto done;
	/* Le caster est interrogé sans garder la connexion à la base : rendue puis reprise. */
	mh_db_release(c->app->db, db);
	db = nullptr;
	bool up = mh_mapi_get(&c->app->cfg, "livesources", &body) == 0 &&
		  mh_live_parse(body.data ? body.data : "", body.len, &set) == 0;
	if (up) {
		size_t *len = calloc(set.n ? set.n : 1, sizeof *len);
		if (!len) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
		for (size_t i = 0; i < set.n; i++)
			len[i] = strlen(set.v[i]);
		mh_pg_text_array(set.v, len, set.n, &arr);
		free(len);
		if (mh_buf_failed(&arr)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
	}
	if (!(db = mh_db_or_500(c)))
		goto done;
	if (parc) {
		const char *points[] = {up ? arr.data : nullptr};
		static const unsigned types[] = {MH_OID_TEXT_ARRAY};
		mh_json_reply(c, mh_qt(db, "SELECT vigie_reseau($1)", 1, points, nullptr, types));
		goto done;
	}
	char owner[32];
	if (u.role == MH_ROLE_OWNER)
		mh_i64s(u.id, owner);
	const char *v[4] = {up ? arr.data : nullptr, u.role == MH_ROLE_OWNER ? owner : nullptr,
			    q[0].present ? (q[0].b ? "true" : "false") : nullptr, q[1].present ? q[1].s : nullptr};
	static const unsigned t[4] = {MH_OID_TEXT_ARRAY, MH_OID_INT8, MH_OID_BOOL, MH_OID_TEXT};
	mh_json_reply(
	    c, mh_qt(db,
		     "WITH t AS (SELECT mountpoint, origin, state, last_seen_at, " MH_BA_SQL_ABSENTE("bases") " AS absente,\n"
		     "                  CASE WHEN $1::text[] IS NULL THEN NULL ELSE mountpoint = ANY($1) END AS live\n"
		     "             FROM bases WHERE state <> 'archived' AND ($2::bigint IS NULL OR owner_id = $2)\n"
		     "              AND ($4::text IS NULL OR origin = $4)),\n"
		     "     b AS (SELECT * FROM t WHERE NOT absente)\n"
		     "SELECT json_build_object(\n"
		     "  'caster_up', $1::text[] IS NOT NULL,\n"
		     "  'absentes', (SELECT count(*) FROM t WHERE absente),\n"
		     "  'absentes_mp', COALESCE((SELECT json_agg(mountpoint ORDER BY mountpoint) FROM t WHERE absente), '[]'::json),\n"
		     "  'bases_total', (SELECT count(*) FROM b),\n"
		     "  'bases_live', CASE WHEN $1::text[] IS NULL THEN NULL ELSE (SELECT count(*) FROM b WHERE live) END,\n"
		     "  'bases_silent', CASE WHEN $1::text[] IS NULL THEN NULL ELSE (SELECT count(*) FROM b WHERE NOT live) END,\n"
		     "  'items', COALESCE((SELECT json_agg(json_build_object('mountpoint', mountpoint, 'origin', origin,\n"
		     "        'state', state, 'live', live, 'last_seen_at', last_seen_at,\n"
		     "        'silent_s', CASE WHEN live IS FALSE AND last_seen_at IS NOT NULL\n"
		     "                         THEN floor(extract(epoch FROM now() - last_seen_at))::bigint END)\n"
		     "        ORDER BY mountpoint) FROM b WHERE $3::bool IS NULL OR live = $3), '[]'::json))",
		     4, v, nullptr, t));
done:
	mh_qfields_free(q, 3);
	mh_user_free(&u);
out:
	mh_live_free(&set);
	mh_buf_free(&body);
	mh_buf_free(&arr);
	if (db)
		mh_db_release(c->app->db, db);
}
