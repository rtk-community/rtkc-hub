/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Position calculée par la Station, PROPRE AU HUB C (contrat
 * docs/contrat-api/24-position-calculee.md).
 *
 *   POST /api/v1/station/computed-position       Station (reference:declare) : envoi → 201
 *   GET  /api/v1/station/computed-position       Station (status:read) : contrôle du dernier « applied »
 *   GET  /api/v1/bases/{mp}/computed-positions   équipe, ou propriétaire de la base : 20 derniers
 *
 * Le hub n'adopte rien et ne corrige rien : il compare la position envoyée au vecteur que ses
 * lignes de base RTK mesurent avec les voisines (base_rtk). Une seule alerte par mouvement : la clé
 * « watch:moved:<montage> » de la surveillance, niveau « warning », sans toucher à l'état de la base.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comptes.h"
#include "db.h"
#include "demande_moyenne.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "position_calculee.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "position_calculee_db.h"
#include "station.h"
#include "text.h"

#include "mh_common.h"

#define PC_UTC(x) "to_char(" x " AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')"

static const unsigned T_TX[2] = {MH_OID_TEXT, MH_OID_TEXT};

/* ------------------------------------------------------------------ routes de la Station */

/* Enveloppe des stations + `m` (pris) ; nullptr si la réponse d'erreur est écrite. */
static json_t *enveloppe(mh_ctx *c, mh_db *db, const char *mp, json_t *m)
{
	char inst[64];
	if (!m) {
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return nullptr;
	}
	if (mh_station_instance(c, db, inst) != 0) {
		json_decref(m);
		return nullptr;
	}
	json_t *e = mh_station_envelope(mp, inst);
	if (!e || json_object_update(e, m) != 0) {
		json_decref(e);
		json_decref(m);
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return nullptr;
	}
	json_decref(m);
	return e;
}

static void accepter(mh_ctx *c, mh_db *db, const char *mp, bool rejoue)
{
	json_t *rep = enveloppe(c, db, mp, json_pack("{s:b, s:s}", "accepted", 1, "check", "pending"));
	if (!rep)
		return;
	if (rejoue)
		mh_resp_header(&c->resp, "idempotent-replayed", "true");
	mh_station_reply(c, 201, rep);
}

/* Suite de la surveillance d'une Station, quand son seuil est éprouvé. */
static void suivre_serie(mh_ctx *c, mh_db *db, const char *mp, const json_t *v)
{
	const json_t *serie = json_object_get(v, "series");
	const char *etat = json_string_value(json_object_get(serie, "state"));
	if (!etat || !mh_pc_seuils_de(&c->app->cfg).mouvement_eprouve)
		return;
	if (!strcmp(etat, "moved_suspected")) {
		char m[200];
		snprintf(m, sizeof m,
			 "calcul de la Station de %s : déplacement possible de l'antenne sur %lld jours, à vérifier", mp,
			 (long long)json_integer_value(json_object_get(serie, "days")));
		mh_pc_signaler(db, mp, m);
	} else if (!strcmp(etat, "stable")) {
		mh_pc_lever(db, mp);
	}
}

/* POST /api/v1/station/computed-position (Station, portée reference:declare) */
void mh_h_c_seul_station_position_calculee(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_station s;
	json_t *v = nullptr;
	char *corps = nullptr;
	bool tx = false;
	if (mh_station_auth(c, db, &s) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	if (!mh_station_require(c, &s, "reference:declare"))
		goto fin;
	char cle[37];
	const mh_slice *k = mh_header_str(c, "idempotency-key");
	if (!k || !mh_uuid_parse(k->p, k->n, cle)) {
		mh_station_error(c, 400, "idempotency_key_invalid", "en-tête Idempotency-Key (UUID) obligatoire", -1);
		goto fin;
	}
	char champ[65];
	mh_pc_err e = mh_pc_lire(c->body, c->body_len, s.mountpoint, &v, champ);
	if (e != MH_PC_OK) {
		char m[160];
		if (champ[0] && (e == MH_PC_E_CHAMPS || e == MH_PC_E_VALEUR))
			snprintf(m, sizeof m, "champ %s : %s", champ,
				 e == MH_PC_E_CHAMPS ? "inconnu ou absent" : "valeur refusée");
		else
			snprintf(m, sizeof m, "%s",
				 e == MH_PC_E_TROP_GROS	 ? "corps de 16 Kio au plus"
				 : e == MH_PC_E_IDENTITE ? "le point de montage du corps n'est pas celui du jeton"
				 : e == MH_PC_E_JSON	 ? "corps JSON invalide (objet attendu, sans clé en double)"
							 : "corps refusé");
		mh_station_error(c, mh_pc_statut(e), mh_pc_code(e), m, -1);
		goto fin;
	}
	corps = json_dumps(v, JSON_COMPACT | JSON_SORT_KEYS);
	if (!corps) {
		mh_station_error(c, 500, "internal", "mémoire", -1);
		goto fin;
	}
	char empreinte[65];
	mh_sha256_hex(c->body, c->body_len, empreinte);
	if (mh_db_begin(db) != 0) {
		mh_station_error(c, 503, "unavailable", "BEGIN refusé", -1);
		goto fin;
	}
	tx = true;
	const char *v1[1] = {s.mountpoint};
	/* Un envoi à la fois par base : la clé, le calcul et le débit se lisent sous ce verrou. */
	PGresult *r = mh_qt(db, "SELECT pg_advisory_xact_lock(hashtext('computed-position:' || $1))", 1, v1, nullptr, T_TX);
	if (!mh_db_ok(r))
		goto panne;
	PQclear(r);
	r = mh_qt(db, "SELECT 1 FROM bases WHERE mountpoint = $1 AND state <> 'archived'", 1, v1, nullptr, T_TX);
	if (!mh_db_ok(r))
		goto panne;
	bool connue = PQntuples(r) == 1;
	PQclear(r);
	if (!connue) {
		mh_station_error(c, 404, "base_unknown", "base inconnue ou archivée", -1);
		goto fin;
	}
	const char *v2[2] = {s.mountpoint, cle};
	r = mh_qt(db, "SELECT body_sha256 FROM station_computed_positions WHERE mountpoint = $1 AND idem_key = $2", 2, v2,
		  nullptr, T_TX);
	if (!mh_db_ok(r))
		goto panne;
	if (PQntuples(r) == 1) {
		bool meme = !strcmp(PQgetvalue(r, 0, 0), empreinte);
		PQclear(r);
		if (meme)
			accepter(c, db, s.mountpoint, true);
		else
			mh_station_error(c, 422, "idempotency_key_reused", "clé déjà utilisée pour un autre envoi", -1);
		goto fin;
	}
	PQclear(r);
	const char *vc[2] = {s.mountpoint, json_string_value(json_object_get(v, "computation_id"))};
	r = mh_qt(db, "SELECT 1 FROM station_computed_positions WHERE mountpoint = $1 AND computation_id = $2", 2, vc,
		  nullptr, T_TX);
	if (!mh_db_ok(r))
		goto panne;
	bool connu = PQntuples(r) == 1;
	PQclear(r);
	if (connu) {
		accepter(c, db, s.mountpoint, false);
		goto fin;
	}
	r = mh_qt(db,
		  "SELECT count(*), COALESCE(ceil(EXTRACT(EPOCH FROM min(received_at) + interval '1 day' - now()))::bigint, 1)"
		  " FROM station_computed_positions WHERE mountpoint = $1 AND received_at > now() - interval '1 day'",
		  1, v1, nullptr, T_TX);
	if (!mh_db_ok(r))
		goto panne;
	int64_t envois = mh_db_i64(r, 0, 0), attente = mh_db_i64(r, 0, 1);
	PQclear(r);
	if (envois >= MH_PC_PAR_JOUR) {
		mh_station_error(c, 429, "rate_limited", "6 envois de position par jour au plus pour cette base",
				 (long)(attente > 0 ? attente : 1));
		goto fin;
	}
	const char *vi[6] = {s.mountpoint, cle, empreinte, vc[1], json_string_value(json_object_get(v, "kind")), corps};
	static const unsigned ti[6] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	r = mh_qt(db,
		  "INSERT INTO station_computed_positions (mountpoint, idem_key, body_sha256, computation_id, kind, data,"
		  " check_state) VALUES ($1, $2, $3, $4, $5, $6, CASE WHEN $5 = 'applied' THEN 'pending' END)",
		  6, vi, nullptr, ti);
	if (!mh_db_ok(r))
		goto panne;
	PQclear(r);
	if (mh_db_commit(db) != 0) {
		tx = false;
		mh_station_error(c, 503, "unavailable", "COMMIT refusé", -1);
		goto fin;
	}
	tx = false;
	suivre_serie(c, db, s.mountpoint, v);
	accepter(c, db, s.mountpoint, false);
	goto fin;
panne:
	mh_db_rollback(db);
	tx = false;
	mh_station_unavailable(c, r);
fin:
	if (tx)
		mh_db_rollback(db);
	free(corps);
	json_decref(v);
	mh_station_free(&s);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/station/computed-position (Station, portée status:read) : aucune coordonnée. */
void mh_h_c_seul_station_position_calculee_lire(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_station s;
	if (mh_station_auth(c, db, &s) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	if (!mh_station_require(c, &s, "status:read"))
		goto fin;
	if (mh_pc_controler(db, &c->app->cfg, s.mountpoint) != 0) {
		mh_station_error(c, 503, "unavailable", "contrôle impossible pour l'instant", -1);
		goto fin;
	}
	const char *v1[1] = {s.mountpoint};
	PGresult *r = mh_qt(db,
			    "SELECT json_build_object('computation_id', computation_id, 'check', check_state, 'reason', check_reason,"
			    " 'neighbours_used', neighbours_used, 'horizontal_m', horizontal_m, 'up_m', up_m,"
			    " 'checked_at_utc', " PC_UTC("checked_at") ")"
			    " FROM station_computed_positions WHERE mountpoint = $1 AND kind = 'applied'"
			    " ORDER BY received_at DESC, id DESC LIMIT 1",
			    1, v1, nullptr, T_TX);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto fin;
	}
	json_t *m = PQntuples(r) ? json_loads(PQgetvalue(r, 0, 0), 0, nullptr) : json_pack("{s:n}", "check");
	PQclear(r);
	json_t *rep = enveloppe(c, db, s.mountpoint, m);
	if (rep)
		mh_station_reply(c, 200, rep);
fin:
	mh_station_free(&s);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/bases/{mp}/computed-positions (équipe, ou propriétaire de la base) */
void mh_h_c_seul_bases_positions_calculees(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_nul_500(c, mp, mpl))
		goto done;
	const char *v[1] = {mp};
	PGresult *r = mh_qt(db, "SELECT owner_id FROM bases WHERE mountpoint = $1", 1, v, nullptr, T_TX);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool connue = PQntuples(r) == 1;
	bool proprio = connue && !PQgetisnull(r, 0, 0) && u.id != 0 && mh_db_i64(r, 0, 0) == u.id;
	PQclear(r);
	/* Mêmes lecteurs que les demandes de nouvelle moyenne de la base. */
	if (!mh_dm_peut_lire(u.role, u.agent, proprio)) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	if (!connue) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	if (mh_pc_controler(db, &c->app->cfg, mp) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "contrôle impossible", 0);
		goto done;
	}
	const char *vl[2] = {mp, mh_pc_seuils_de(&c->app->cfg).mouvement_eprouve ? "true" : "false"};
	static const unsigned tl[2] = {MH_OID_TEXT, MH_OID_TEXT};
	mh_json_reply(c, mh_qt(db,
			       "SELECT json_build_object('mountpoint', $1::text, 'items', COALESCE((SELECT json_agg(x.j ORDER BY x.at DESC, x.id DESC)"
			       " FROM (SELECT json_build_object('received_at_utc', " PC_UTC("received_at") ", 'kind', kind,"
			       " 'observed_day', data->>'observed_day', 'duration_h', data->'duration_h', 'verdict', data->>'verdict',"
			       " 'reasons', data->'reasons', 'pride', data->'pride'->>'status', 'pride_reason', data->'pride'->>'reason',"
			       " 'pride_horizontal_m', data->'pride'->'horizontal_m', 'pride_up_m', data->'pride'->'up_m', 'from_broadcast', data->'from_broadcast',"
			       " 'series', data->'series', 'check', check_state, 'reason', check_reason,"
			       " 'neighbours_used', neighbours_used, 'horizontal_m', horizontal_m, 'up_m', up_m, 'movement_proven', $2::boolean) AS j,"
			       " received_at AS at, id FROM station_computed_positions WHERE mountpoint = $1"
			       " ORDER BY received_at DESC, id DESC LIMIT 20) x), '[]'::json))",
			       2, vl, nullptr, tl));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
