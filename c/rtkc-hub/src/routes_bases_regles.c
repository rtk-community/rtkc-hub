/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Règles automatiques des bases, PROPRES AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub
 * Rust répond 404). Décision D7 du propriétaire du 16/12/2026 ; page Vigie Bases › Modération.
 * Règles et seuils : bases_regles.h ; table base_rules (migration 0164).
 *
 *   PUT /api/v1/moderation/moved-action : action et surveillance dans une transaction.
 *   POST /api/v1/moderation/bases/{mp}/motion-seen : prise en compte du mouvement.
 *   GET /api/v1/moderation/base-rules/history : pagination par date, séquence et base.
 *   GET /api/v1/moderation/base-rules         équipe (lecteur et plus) :
 *       rules      [{code, enabled, updated_at|null}] dans l'ordre de la page (sans ligne : éteinte)
 *       thresholds {silent_min, altitude_m}
 *       findings   [{mountpoint, code, since|null, …}] : ce que les règles retiennent maintenant
 *                  muette       bases rétrogradées par la règle (base_rule_actions), même coupée
 *                  hors_plaque  mouvement « autrement » (GET /api/v1/bases-motion) : deviation_mm_yr,
 *                               comparison
 *                  altitude     |hauteur mesurée − déclarée| > 50 m (indices de la surveillance :
 *                               PPP, RTK ou réseau, 3 solutions au moins) : declared_m, measured_m,
 *                               source
 *                  mobile       situation « mobile » : hors VBS et Ginan
 *                  mer          base en validation en mer, sans situation « en mer » ni « mobile »
 *                  (une règle coupée ne retient rien, sauf « muette » : ce qu'elle a déjà fait)
 *       history    30 derniers changements d'état des bases [{mountpoint, at, from, to, by, reason}]
 *                  (évènements de l'API des stations ; « by » : operator, watch, regles, hub…)
 *       decisions  {mp: {at, from, to, by, reason}} : dernier changement d'état de chaque base non
 *                  archivée
 *   PUT /api/v1/moderation/base-rules/{code}  opérateur ou administrateur : {"enabled": bool} ;
 *       noté au journal de modération (regle_base_on / regle_base_off) ; {code, enabled}
 *
 * Aucune donnée personnelle : codes de bases, états, positions de bases, rôle de l'auteur.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_hauteur.h"
#include "bases_regles.h"
#include "comptes.h"
#include "db.h"
#include "outils_routes.h"
#include "routes.h"
#include "query.h"
#include "routes_bases.h"
#include "routes_bases_regles.h"

#include "mh_common.h"

#define FMT_UTC "'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'"

/* Masque des règles coupées (toute règle sans ligne ou à « enabled = false » : éteinte par défaut) ;
 * -1 si la lecture échoue. */
static int64_t coupes(mh_db *db, PGresult **lignes)
{
	PGresult *r = mh_q(db, "SELECT code, enabled, to_char(updated_at AT TIME ZONE 'UTC', " FMT_UTC ") FROM base_rules", 0,
			   nullptr, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	uint32_t m = (UINT32_C(1) << MH_BR_N) - 1;
	for (int i = 0; i < PQntuples(r); i++) {
		int k = mh_br_indice(PQgetvalue(r, i, 0), (size_t)PQgetlength(r, i, 0));
		if (k >= 0 && mh_db_bool(r, i, 1))
			m &= ~(UINT32_C(1) << k);
	}
	if (lignes)
		*lignes = r;
	else
		PQclear(r);
	return m;
}

const char *mh_br_refus_mer_position(double lat, double lon, const char *situation)
{
	if (!mh_br_mer_declaree(situation) && mh_point_en_mer(lat, lon))
		return "base en mer non déclarée : dites d'abord si elle est fixe (situation « en mer », plateforme) "
		       "ou mobile (navire) ; elle reste en validation";
	return nullptr;
}

const char *mh_br_refus_mer(mh_db *db, const char *mp, size_t n)
{
	char code[128];
	if (n == 0 || n >= sizeof code || memchr(mp, 0, n))
		return nullptr;
	memcpy(code, mp, n);
	code[n] = 0;
	const char *v[1] = {code};
	PGresult *r = mh_q(db,
			   "SELECT b.lat, b.lon, s.situation FROM bases b LEFT JOIN base_situation s ON s.mountpoint = b.mountpoint\n"
			   " WHERE b.mountpoint = $1 AND b.lat IS NOT NULL AND b.lon IS NOT NULL\n"
			   "   AND " MH_BR_MER_ACTIVE,
			   1, v, nullptr);
	const char *refus = nullptr;
	if (mh_db_ok(r) && PQntuples(r) == 1) {
		double lat = strtod(PQgetvalue(r, 0, 0), nullptr), lon = strtod(PQgetvalue(r, 0, 1), nullptr);
		const char *sit = PQgetisnull(r, 0, 2) ? nullptr : PQgetvalue(r, 0, 2);
		refus = mh_br_refus_mer_position(lat, lon, sit);
	}
	PQclear(r);
	return refus;
}

static json_t *texte(const PGresult *r, int i, int j)
{
	return PQgetisnull(r, i, j) ? json_null() : json_string(PQgetvalue(r, i, j));
}

static json_t *ou_null(json_t *v)
{
	return v ? v : json_null();
}

static bool ajouter(json_t *a, json_t *o)
{
	return o && json_array_append_new(a, o) == 0;
}

static double arrondi(double v, double k)
{
	return round(v * k) / k;
}

/* Ce que les règles retiennent maintenant (voir l'en-tête). Faux si la mémoire manque ou si une
 * lecture échoue (err rempli). */
static bool constats(mh_db *db, uint32_t m, json_t *f, mh_buf *err)
{
	PGresult *r = mh_q(db,
			   "SELECT a.mountpoint, to_char(a.at AT TIME ZONE 'UTC', " FMT_UTC ") FROM base_rule_actions a\n"
			   "  JOIN bases b ON b.mountpoint = a.mountpoint WHERE a.code = 'muette' ORDER BY a.mountpoint",
			   0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	for (int i = 0; ok && i < PQntuples(r); i++)
		ok = ajouter(f, json_pack("{s:s, s:s, s:o}", "mountpoint", PQgetvalue(r, i, 0), "code", "muette", "since",
					  texte(r, i, 1)));
	PQclear(r);
	if (ok && !mh_br_coupe(m, "hors_plaque")) {
		json_t *mv = mh_bases_mouvement_copie(db, err);
		const char *mp;
		json_t *it;
		/* Une seule lecture, y compris si plusieurs milliers de bases sont retenues. */
		r = mh_q(db, "SELECT mountpoint,extract(epoch FROM now()-seen_at)::float8,deviation_mm_yr,"
			     " to_char(seen_at AT TIME ZONE 'UTC', " FMT_UTC ") FROM base_motion_seen", 0, nullptr, nullptr);
		json_t *vues = json_object();
		ok = mv && vues && mh_db_ok(r);
		for (int i = 0; ok && i < PQntuples(r); i++)
			ok = !json_object_set_new(vues, PQgetvalue(r, i, 0), json_integer(i));
		json_object_foreach(mv, mp, it)
		{
			const char *st = json_string_value(json_object_get(it, "status"));
			if (!ok || !st || strcmp(st, "autrement") != 0 || json_is_true(json_object_get(it, "mobile")))
				continue;
			json_t *res = json_object_get(it, "result");
			json_t *ligne = json_object_get(vues, mp), *ecart = json_object_get(res, "deviation_mm_yr");
			int j = (int)json_integer_value(ligne);
			bool vu = ligne && json_is_number(ecart) && mh_br_vu(strtod(PQgetvalue(r, j, 1), nullptr),
					strtod(PQgetvalue(r, j, 2), nullptr), json_number_value(ecart));
			ok = ajouter(f, json_pack("{s:s, s:s, s:n, s:O, s:O, s:O, s:o}", "mountpoint", mp, "code", "hors_plaque", "since",
						  "deviation_mm_yr", ou_null(json_object_get(res, "deviation_mm_yr")),
						  "comparison", ou_null(json_object_get(it, "comparison")), "last_day",
						  ou_null(json_object_get(it, "last_day")), "seen_at", vu ? texte(r, j, 3) : json_null()));
		}
		json_decref(vues);
		PQclear(r);
		json_decref(mv);
	}
	if (ok && !mh_br_coupe(m, "altitude")) {
		r = mh_q(db,
			 "SELECT b.mountpoint, b.ref_x, b.ref_y, b.ref_z, (w.evidence->>'ppp_du_med')::float8,\n"
			 "       coalesce((w.evidence->>'ppp_n')::bigint, 0), w.evidence->>'pos_source',\n"
			 "       to_char(w.updated_at AT TIME ZONE 'UTC', " FMT_UTC ")\n"
			 "  FROM bases b JOIN base_watch w ON w.mountpoint = b.mountpoint\n"
			 " WHERE b.state <> 'archived' AND b.ref_x IS NOT NULL AND b.ref_y IS NOT NULL AND b.ref_z IS NOT NULL\n"
			 "   AND jsonb_typeof(w.evidence->'ppp_du_med') = 'number' AND jsonb_typeof(w.evidence->'ppp_n') = 'number'\n"
			 " ORDER BY b.mountpoint",
			 0, nullptr, nullptr);
		ok = mh_db_ok(r);
		for (int i = 0; ok && i < PQntuples(r); i++) {
			double x = strtod(PQgetvalue(r, i, 1), nullptr), y = strtod(PQgetvalue(r, i, 2), nullptr),
			       z = strtod(PQgetvalue(r, i, 3), nullptr), du = strtod(PQgetvalue(r, i, 4), nullptr), h;
			if (strtoll(PQgetvalue(r, i, 5), nullptr, 10) < 3 || !mh_br_altitude_hors(du) || !mh_base_hauteur(x, y, z, &h))
				continue;
			const char *src = PQgetisnull(r, i, 6) ? "" : PQgetvalue(r, i, 6);
			ok = ajouter(f, json_pack("{s:s, s:s, s:o, s:f, s:f, s:s}", "mountpoint", PQgetvalue(r, i, 0), "code",
						  "altitude", "since", texte(r, i, 7), "declared_m", arrondi(h, 10.0),
						  "measured_m", arrondi(h + du, 10.0), "source", src));
		}
		PQclear(r);
	}
	if (ok && !mh_br_coupe(m, "mobile")) {
		r = mh_q(db,
			 "SELECT s.mountpoint, to_char(s.updated_at AT TIME ZONE 'UTC', " FMT_UTC ") FROM base_situation s\n"
			 "  JOIN bases b ON b.mountpoint = s.mountpoint WHERE s.situation = 'mobile' AND b.state <> 'archived'\n"
			 " ORDER BY s.mountpoint",
			 0, nullptr, nullptr);
		ok = mh_db_ok(r);
		for (int i = 0; ok && i < PQntuples(r); i++)
			ok = ajouter(f, json_pack("{s:s, s:s, s:o}", "mountpoint", PQgetvalue(r, i, 0), "code", "mobile", "since",
						  texte(r, i, 1)));
		PQclear(r);
	}
	if (ok && !mh_br_coupe(m, "mer")) {
		r = mh_q(db,
			 "SELECT b.mountpoint, b.lat, b.lon, s.situation, to_char(b.created_at AT TIME ZONE 'UTC', " FMT_UTC ")\n"
			 "  FROM bases b LEFT JOIN base_situation s ON s.mountpoint = b.mountpoint\n"
			 " WHERE b.state = 'validation' AND b.lat IS NOT NULL AND b.lon IS NOT NULL ORDER BY b.mountpoint",
			 0, nullptr, nullptr);
		ok = mh_db_ok(r);
		for (int i = 0; ok && i < PQntuples(r); i++) {
			const char *sit = PQgetisnull(r, i, 3) ? nullptr : PQgetvalue(r, i, 3);
			if (mh_br_mer_declaree(sit) ||
			    !mh_point_en_mer(strtod(PQgetvalue(r, i, 1), nullptr), strtod(PQgetvalue(r, i, 2), nullptr)))
				continue;
			ok = ajouter(f, json_pack("{s:s, s:s, s:o}", "mountpoint", PQgetvalue(r, i, 0), "code", "mer", "since",
						  texte(r, i, 4)));
		}
		PQclear(r);
	}
	if (!ok && !err->len)
		mh_buf_puts(err, "lecture des règles des bases impossible");
	return ok;
}

/* Changement d'état d'une ligne d'évènement (colonnes 1 à 5 : at, from, to, by, reason). */
static json_t *changement(const PGresult *r, int i)
{
	return json_pack("{s:o, s:o, s:o, s:o, s:o}", "at", texte(r, i, 1), "from", texte(r, i, 2), "to", texte(r, i, 3), "by",
			 texte(r, i, 4), "reason", texte(r, i, 5));
}

static bool lire_historique(mh_db *db, json_t *doc, bool initial, const mh_br_page *p, int limite)
{
	char nb[16];
	snprintf(nb, sizeof nb, "%d", limite + 1);
	const char *v[] = {p ? p->us : nullptr, p ? p->seq : nullptr, p ? p->mp : nullptr, nb};
	PGresult *r = mh_q(db,
		"SELECT e.mountpoint, to_char(e.at AT TIME ZONE 'UTC', " FMT_UTC "), e.data->>'from', e.data->>'to',"
		" e.data->>'by', e.data->>'reason', (extract(epoch FROM e.at)*1000000)::bigint::text || '.' ||"
		" e.seq::text || '.' || e.mountpoint"
		" FROM station_events e WHERE e.type = 'state_changed' AND ($1::bigint IS NULL OR"
		" (extract(epoch FROM e.at)*1000000, e.seq) < ($1::bigint, $2::bigint) OR"
		" (extract(epoch FROM e.at)*1000000 = $1 AND e.seq = $2 AND e.mountpoint > $3))"
		" ORDER BY e.at DESC, e.seq DESC, e.mountpoint LIMIT $4::int", 4, v, nullptr);
	json_t *liste = json_array();
	bool ok = mh_db_ok(r) && liste;
	for (int i = 0; ok && i < limite && i < PQntuples(r); i++) {
		json_t *o = changement(r, i);
		ok = o && !json_object_set_new(o, "mountpoint", texte(r, i, 0)) && !json_array_append(liste, o);
		json_decref(o);
	}
	if (ok) {
		bool suite = PQntuples(r) > limite;
		ok = (!suite || PQgetlength(r, limite - 1, 6) <= MH_BR_CURSEUR) &&
		     !json_object_set(doc, initial ? "history" : "items", liste) &&
		     !json_object_set_new(doc, initial ? "history_next" : "next",
					  suite ? texte(r, limite - 1, 6) : json_null());
	}
	json_decref(liste);
	PQclear(r);
	return ok;
}

void mh_h_c_seul_moderation_historique(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[] = {{.name = "before", .type = MH_Q_STR}, {.name = "limit", .type = MH_Q_I64}};
	if (mh_auth_user(c, db, &u))
		goto out;
	if (!mh_staff(c, &u) || mh_query(c, q, 2))
		goto done;
	mh_br_page page;
	if (q[0].present) {
		json_t *nom = mh_br_curseur(q[0].s, q[0].len, &page) ? json_string(page.mp) : nullptr;
		if (!nom) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "curseur illisible", 0);
			goto libere;
		}
		json_decref(nom);
	}
	int64_t n = q[1].present ? q[1].i : 30;
	json_t *doc = json_object();
	if (doc && lire_historique(db, doc, false, q[0].present ? &page : nullptr, n < 1 ? 1 : n > 100 ? 100 : (int)n))
		mh_resp_json(c, 200, doc);
	else {
		json_decref(doc);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	}
libere:
	mh_qfields_free(q, 2);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

static const char *action_actuelle(mh_db *db, bool verrou)
{
#define ACTION_BASE "SELECT coalesce((SELECT enabled FROM base_rules WHERE code='deplacee'),false)," \
		    " auto_degrade, auto_quarantine FROM watch_config WHERE id=1"
	PGresult *r = verrou ? mh_q(db, ACTION_BASE " FOR UPDATE", 0, nullptr, nullptr) :
			       mh_q(db, ACTION_BASE, 0, nullptr, nullptr);
#undef ACTION_BASE
	const char *a = mh_db_ok(r) && PQntuples(r) == 1 ?
		mh_br_action(mh_db_bool(r, 0, 0), mh_db_bool(r, 0, 1), mh_db_bool(r, 0, 2)) : nullptr;
	PQclear(r);
	return a;
}

/* GET /api/v1/moderation/base-rules */
void mh_h_c_seul_moderation_regles_bases(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_buf err;
	mh_buf_init(&err, 0);
	PGresult *lignes = nullptr, *d = nullptr;
	json_t *doc = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_staff(c, &u))
		goto done;
	int64_t m = coupes(db, &lignes);
	d = mh_q(db,
		 "SELECT DISTINCT ON (e.mountpoint) e.mountpoint, to_char(e.at AT TIME ZONE 'UTC', " FMT_UTC "),\n"
		 "       e.data->>'from', e.data->>'to', e.data->>'by', e.data->>'reason'\n"
		 "  FROM station_events e JOIN bases b ON b.mountpoint = e.mountpoint\n"
		 " WHERE e.type = 'state_changed' AND b.state <> 'archived'\n"
		 " ORDER BY e.mountpoint, e.at DESC, e.seq DESC",
		 0, nullptr, nullptr);
	if (m < 0 || !mh_db_ok(d)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	json_t *rules = json_array(), *f = json_array(), *dec = json_object();
	doc = json_pack("{s:o, s:{s:f, s:f}, s:o, s:o}", "rules", rules, "thresholds", "silent_min",
			MH_BR_MUETTE_S / 60.0, "altitude_m", MH_BR_ALTITUDE_M, "findings", f, "decisions",
			dec);
	bool ok = doc != nullptr;
	for (int i = 0; ok && i < MH_BR_N; i++) {
		json_t *quand = json_null();
		for (int k = 0; k < PQntuples(lignes); k++)
			if (!strcmp(PQgetvalue(lignes, k, 0), MH_BR_CODES[i]))
				quand = texte(lignes, k, 2);
		ok = ajouter(rules, json_pack("{s:s, s:b, s:o}", "code", MH_BR_CODES[i], "enabled",
					      !(((uint32_t)m >> i) & 1u), "updated_at", quand));
	}
	const char *action = action_actuelle(db, false);
	ok = ok && action && !json_object_set_new(doc, "moved_action", json_string(action)) &&
	     lire_historique(db, doc, true, nullptr, 30);
	for (int i = 0; ok && i < PQntuples(d); i++)
		ok = json_object_set_new(dec, PQgetvalue(d, i, 0), changement(d, i)) == 0;
	ok = ok && constats(db, (uint32_t)m, f, &err);
	if (!ok) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	mh_resp_json(c, 200, doc);
	doc = nullptr;
done:
	mh_user_free(&u);
out:
	json_decref(doc);
	PQclear(lignes);
	PQclear(d);
	mh_buf_free(&err);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/moderation/base-rules/{code} {"enabled": true|false} */
void mh_h_c_seul_moderation_regle_base_regler(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "enabled", .type = MH_T_BOOL}};
	bool lu = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t cl;
	const char *code = mh_bases_path(c, "code", &cl);
	if (!code || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	int k = mh_br_indice(code, cl);
	if (k < 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	if (mh_body(c, "BaseRule", f, 1) != 0)
		goto done;
	lu = true;
	bool on = f[0].b;
	char uid[32];
	snprintf(uid, sizeof uid, "%lld", (long long)u.id);
	const char *v[3] = {MH_BR_CODES[k], on ? "true" : "false", uid};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	PGresult *r = mh_q(db,
			   "INSERT INTO base_rules (code, enabled, updated_at, updated_by) VALUES ($1, $2::boolean, now(), $3::bigint)"
			   " ON CONFLICT (code) DO UPDATE SET enabled = EXCLUDED.enabled, updated_at = now(), updated_by = EXCLUDED.updated_by",
			   3, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok) {
		const char *vj[3] = {uid, on ? "regle_base_on" : "regle_base_off", MH_BR_CODES[k]};
		r = mh_q(db,
			 "INSERT INTO moderation_log (actor, action, target, details) VALUES ($1::bigint, $2, $3,"
			 " jsonb_build_object('enabled', $2 = 'regle_base_on'))",
			 3, vj, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:s, s:b}", "code", MH_BR_CODES[k], "enabled", on));
done:
	mh_user_free(&u);
out:
	if (lu)
		mh_fields_free(f, 1);
	mh_db_release(c->app->db, db);
}

static bool journal_action(mh_db *db, const char *uid, const char *avant, const char *apres)
{
	const char *v[] = {uid, avant, apres};
	PGresult *r = mh_q(db, "INSERT INTO moderation_log (actor,action,target,details)"
				" VALUES ($1::bigint,'moved_action','deplacee',"
				" jsonb_build_object('from',$2::text,'to',$3::text))", 3, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

void mh_h_c_seul_moderation_deplacement(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[] = {{.name = "action", .type = MH_T_STR}};
	if (mh_auth_user(c, db, &u))
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR) || mh_body(c, "MovedAction", f, 1))
		goto done;
	const char *a = f[0].s;
	if (strlen(a) != f[0].len || (strcmp(a, "notify") && strcmp(a, "degrade") && strcmp(a, "cut"))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "action inconnue", 0);
		goto libere;
	}
	char uid[32];
	snprintf(uid, sizeof uid, "%lld", (long long)u.id);
	const char *v[] = {uid, !strcmp(a, "notify") ? "false" : "true", !strcmp(a, "cut") ? "true" : "false"};
	if (mh_db_begin(db))
		goto erreur;
	/* La ligne peut ne pas exister. Sérialiser aussi le premier réglage avec le PUT unitaire. */
	PGresult *r = mh_q(db, "LOCK TABLE base_rules IN SHARE ROW EXCLUSIVE MODE", 0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	const char *avant = ok ? action_actuelle(db, true) : nullptr;
	if (!avant)
		goto annuler;
	r = mh_q(db, "INSERT INTO base_rules(code,enabled,updated_at,updated_by)"
		     " VALUES ('deplacee',$2::boolean,now(),$1::bigint)"
		     " ON CONFLICT(code) DO UPDATE SET enabled=excluded.enabled, updated_at=now(),"
		     " updated_by=excluded.updated_by WHERE base_rules.enabled IS DISTINCT FROM excluded.enabled",
		 2, v, nullptr);
	ok = mh_db_ok(r);
	PQclear(r);
	if (!ok)
		goto annuler;
	r = mh_q(db, "UPDATE watch_config SET auto_degrade=true, auto_quarantine=$1::boolean WHERE id=1"
		     " AND (NOT auto_degrade OR auto_quarantine IS DISTINCT FROM $1::boolean)", 1, v + 2, nullptr);
	ok = mh_db_ok(r);
	PQclear(r);
	const char *apres = ok ? action_actuelle(db, false) : nullptr;
	if (!apres || strcmp(apres, a) || (strcmp(avant, apres) && !journal_action(db, uid, avant, apres)))
		goto annuler;
	if (mh_db_commit(db))
		goto erreur;
	mh_resp_json(c, 200, json_pack("{s:s}", "action", apres));
	goto libere;
annuler:
	mh_db_rollback(db);
erreur:
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
libere:
	mh_fields_free(f, 1);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

void mh_h_c_seul_moderation_mouvement_vu(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_buf err;
	mh_buf_init(&err, 0);
	if (mh_auth_user(c, db, &u))
		goto out;
	size_t n;
	const char *mp = mh_bases_path(c, "mp", &n);
	if (!mp || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	char uid[32], valeur[64];
	snprintf(uid, sizeof uid, "%lld", (long long)u.id);
	const char *v[] = {mp, uid, valeur};
	if (mh_db_begin(db))
		goto erreur;
	PGresult *r = mh_q(db, "SELECT 1 FROM bases WHERE mountpoint=$1 AND state<>'archived' FOR SHARE", 1, v, nullptr);
	bool ok = mh_db_ok(r), existe = ok && PQntuples(r) == 1;
	PQclear(r);
	if (!ok)
		goto annuler;
	if (!existe) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	r = mh_q(db, "SELECT enabled FROM base_rules WHERE code='hors_plaque' FOR SHARE", 0, nullptr, nullptr);
	ok = mh_db_ok(r);
	bool active = ok && PQntuples(r) && mh_db_bool(r, 0, 0);
	PQclear(r);
	if (!ok)
		goto annuler;
	json_t *mv = active ? mh_bases_mouvement_copie(db, &err) : json_object();
	if (!mv)
		goto annuler;
	json_t *it = json_object_get(mv, mp);
	const char *etat = json_string_value(json_object_get(it, "status"));
	json_t *ecart = json_object_get(json_object_get(it, "result"), "deviation_mm_yr");
	double mm = json_number_value(ecart);
	bool retenue = etat && !strcmp(etat, "autrement") && !json_is_true(json_object_get(it, "mobile")) &&
			json_is_number(ecart) && isfinite(mm) && mm >= 0;
	json_decref(mv);
	if (!retenue) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "rien à marquer comme vu", 0);
		goto done;
	}
	snprintf(valeur, sizeof valeur, "%.17g", mm);
	r = mh_q(db, "WITH vu AS (INSERT INTO base_motion_seen(mountpoint,deviation_mm_yr)"
		     " VALUES ($1,$3::float8) ON CONFLICT(mountpoint) DO UPDATE SET"
		     " seen_at=now(),deviation_mm_yr=excluded.deviation_mm_yr RETURNING seen_at),"
		     " journal AS (INSERT INTO moderation_log(actor,action,target,details)"
		     " SELECT $2::bigint,'motion_seen',$1,jsonb_build_object('deviation_mm_yr',$3::float8) FROM vu"
		     " RETURNING target) SELECT to_char(seen_at AT TIME ZONE 'UTC', " FMT_UTC ") FROM vu CROSS JOIN journal",
		 3, v, nullptr);
	json_t *doc = mh_db_ok(r) && PQntuples(r) == 1 ?
		json_pack("{s:s,s:s,s:f}", "mountpoint", mp, "seen_at", PQgetvalue(r, 0, 0), "deviation_mm_yr", mm) : nullptr;
	PQclear(r);
	if (!doc)
		goto annuler;
	if (mh_db_commit(db)) {
		json_decref(doc);
		goto erreur;
	}
	mh_resp_json(c, 200, doc);
	goto done;
annuler:
	mh_db_rollback(db);
erreur:
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
done:
	mh_user_free(&u);
out:
	mh_buf_free(&err);
	mh_db_release(c->app->db, db);
}
