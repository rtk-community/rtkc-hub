/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Données des bases ajoutées pour les pages Vigie, PROPRES AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Les routes communes (/api/v1/bases, /overview)
 * restent identiques à celles du hub Rust : ces données sont servies à part.
 *
 *   GET /api/v1/bases-extras              tout compte connecté (un propriétaire : ses bases) :
 *                                         données en plus de chaque base non archivée
 *                                         ?origin=…, ?situation=<code>|unset,
 *                                         ?alt_min=…&alt_max=… (m, hauteur ellipsoïdale),
 *                                         ?region=<code> (code de région de geo/pays/<pays>.json)
 *   PUT /api/v1/bases/{mp}/situation      propriétaire de la base ou équipe : {"situation": code}
 *                                         ou {"situation": null} (effacer)
 *
 * Situation de l'antenne (liste fermée, bases_situation.h), saisie à la main, aucune
 * donnée personnelle ; table base_situation (migration 0121). Le changement est noté au journal
 * des bases s'il est activé (bases_journal.h).
 *
 * Hauteur de chaque base (`ellipsoidal_height_m`, bases_hauteur.h), calculée à la
 * lecture depuis sa position de référence ; null sans position de référence plausible. Les filtres
 * de hauteur écartent les bases sans hauteur. Les comptes par situation portent sur toutes les
 * bases visibles, avant les filtres de situation et de hauteur.
 *
 * Altitude au-dessus de la mer (`orthometric_height_m`, alti_hub.h) : hauteur ellipsoïdale moins
 * l'ondulation du géoïde réglé dans le back-office (RAF20 par défaut en France), avec le modèle
 * utilisé (`geoid_model`) ; ÉTEINTE PAR DÉFAUT ; sans grille, null et une raison
 * (`orthometric_reason`), jamais un chiffre inventé.
 *
 * Pays, région et (en France) département de chaque base (`country`, `region`,
 * `department` : {id, name}), déduits à la lecture de lat/lon et des fonds de carte déjà chargés
 * par le hub (bases_region.h) ; null si la base n'a pas de position, si le point tombe hors des
 * contours simplifiés, ou si les fonds de carte ne sont pas installés (`regions_available` faux).
 * Fonds analysés une fois et positions localisées une fois, gardés en mémoire (bases_lieux.h).
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "alti_hub.h"
#include "bases_hauteur.h"
#include "bases_journal.h"
#include "bases_lieux.h"
#include "bases_situation.h"
#include "gnss_codec/gc_geo.h"
#include "comptes.h"
#include "db.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "statics_carte.h"

#include "mh_common.h"

/* Texte de la colonne, ou null JSON. */
static json_t *texte(PGresult *r, int i, int j)
{
	if (PQgetisnull(r, i, j))
		return json_null();
	return json_stringn(PQgetvalue(r, i, j), (size_t)PQgetlength(r, i, j));
}

/* GET /api/v1/bases-extras */
void mh_h_c_seul_bases_extras(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { Q_ORIGIN, Q_SIT, Q_AMIN, Q_AMAX, Q_REG, Q_FICHE, NQ };
	mh_qfield q[NQ] = {[Q_ORIGIN] = {.name = "origin", .type = MH_Q_STR},
			   [Q_SIT] = {.name = "situation", .type = MH_Q_STR},
			   [Q_AMIN] = {.name = "alt_min", .type = MH_Q_F64},
			   [Q_AMAX] = {.name = "alt_max", .type = MH_Q_F64},
			   [Q_REG] = {.name = "region", .type = MH_Q_STR},
			   [Q_FICHE] = {.name = "mountpoints", .type = MH_Q_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, NQ) != 0)
		goto done;
	if ((q[Q_AMIN].present && !isfinite(q[Q_AMIN].f)) || (q[Q_AMAX].present && !isfinite(q[Q_AMAX].f))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "hauteur illisible", 0);
		goto done;
	}
	if (q[0].present && mh_nul_500(c, q[0].s, q[0].len))
		goto done;
	bool sans = q[1].present && q[1].len == 5 && !memcmp(q[1].s, "unset", 5);
	if (q[1].present && !sans && mh_situation_code(q[1].s, q[1].len) < 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "situation inconnue", 0);
		goto done;
	}
	char owner[32];
	if (u.role == MH_ROLE_OWNER)
		mh_i64s(u.id, owner);
	const char *v[2] = {u.role == MH_ROLE_OWNER ? owner : nullptr, q[0].present ? q[0].s : nullptr};
	static const unsigned t[2] = {MH_OID_INT8, MH_OID_TEXT};
	PGresult *r = mh_qt(db,
			    "SELECT b.mountpoint, s.situation, to_json(s.updated_at) #>> '{}', b.ref_x, b.ref_y, b.ref_z,\n"
			    "       b.lat, b.lon\n"
			    "  FROM bases b LEFT JOIN base_situation s ON s.mountpoint = b.mountpoint\n"
			    " WHERE b.state <> 'archived' AND ($1::bigint IS NULL OR b.owner_id = $1)\n"
			    "   AND ($2::text IS NULL OR b.origin = $2)\n"
			    " ORDER BY b.mountpoint",
			    2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	mh_alt_reglages ra;
	(void)mh_alti_reglages(db, &ra); /* base en échec : réglage par défaut, géoïde éteint */
	json_t *doc = json_object(), *items = json_array(), *par = json_object();
	long n[MH_SITUATIONS_N + 1] = {0};
	bool ok = doc && items && par;
	for (int i = 0; ok && i < PQntuples(r); i++) {
		int k = PQgetisnull(r, i, 1) ? -1
					     : mh_situation_code(PQgetvalue(r, i, 1), (size_t)PQgetlength(r, i, 1));
		n[k < 0 ? MH_SITUATIONS_N : k]++;
		if (q[1].present && (sans ? k >= 0 : k != mh_situation_code(q[1].s, q[1].len)))
			continue;
		double h = NAN;
		bool haut = !PQgetisnull(r, i, 3) && !PQgetisnull(r, i, 4) && !PQgetisnull(r, i, 5) &&
			    mh_base_hauteur(strtod(PQgetvalue(r, i, 3), nullptr), strtod(PQgetvalue(r, i, 4), nullptr),
					    strtod(PQgetvalue(r, i, 5), nullptr), &h);
		if ((q[Q_AMIN].present && !(haut && h >= q[Q_AMIN].f)) ||
		    (q[Q_AMAX].present && !(haut && h <= q[Q_AMAX].f)))
			continue;
		json_t *pays = nullptr, *reg = nullptr, *dep = nullptr;
		char rid[16] = "";
		if (!PQgetisnull(r, i, 6) && !PQgetisnull(r, i, 7))
			mh_lieux_localiser(strtod(PQgetvalue(r, i, 6), nullptr), strtod(PQgetvalue(r, i, 7), nullptr),
					   &pays, &reg, &dep, rid);
		if (q[Q_REG].present && (q[Q_REG].len != strlen(rid) || memcmp(q[Q_REG].s, rid, q[Q_REG].len))) {
			json_decref(pays);
			json_decref(reg);
			json_decref(dep);
			continue;
		}
		mh_alti_base ab = {.raison = "eteint", .modele = -1};
		if (ra.geoide_actif) {
			if (!haut)
				ab.raison = "position";
			else {
				gc_llh p = gc_ecef_to_llh((gc_ecef){strtod(PQgetvalue(r, i, 3), nullptr),
								    strtod(PQgetvalue(r, i, 4), nullptr),
								    strtod(PQgetvalue(r, i, 5), nullptr)});
				mh_alti_base_calc(c->app, &ra, p.lat, p.lon, h, &ab);
			}
		}
		json_t *it = json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o}", "mountpoint", texte(r, i, 0),
				       "situation", texte(r, i, 1), "situation_at", texte(r, i, 2), "ellipsoidal_height_m",
				       haut ? json_real(h) : json_null(), "orthometric_height_m",
				       ab.ok ? json_real(ab.h) : json_null(), "geoid_model",
				       ab.modele >= 0 ? json_string(mh_gd_modeles[ab.modele].id) : json_null(),
				       "orthometric_reason", ab.raison ? json_string(ab.raison) : json_null(), "country",
				       pays ? pays : json_null(), "region", reg ? reg : json_null(), "department",
				       dep ? dep : json_null());
		/* La fiche de la base demande déjà son seul point par son nom.
		 * Ne pas recalculer la marge des frontières sur la liste entière. */
		if (it && q[Q_FICHE].present && q[Q_FICHE].len == (size_t)PQgetlength(r, i, 0) &&
		    !memcmp(q[Q_FICHE].s, PQgetvalue(r, i, 0), q[Q_FICHE].len)) {
			char code[4] = "";
			if (!PQgetisnull(r, i, 6) && !PQgetisnull(r, i, 7))
				mh_lieux_pays(strtod(PQgetvalue(r, i, 6), nullptr), strtod(PQgetvalue(r, i, 7), nullptr), code);
			if (json_object_set_new(it, "country_suggestion", *code ? json_string(code) : json_null()) != 0) {
				json_decref(it);
				ok = false;
				break;
			}
		}
		ok = it && json_array_append_new(items, it) == 0;
	}
	PQclear(r);
	for (int k = 0; ok && k <= MH_SITUATIONS_N; k++)
		ok = json_object_set_new(par, k < MH_SITUATIONS_N ? mh_situations[k] : "unset", json_integer(n[k])) == 0;
	if (ok) {
		ok = json_object_set_new(doc, "regions_available", json_boolean(mh_carte_count(MH_CARTE_GEO) > 0)) == 0;
		ok = json_object_set_new(doc, "geoid_enabled", json_boolean(ra.geoide_actif)) == 0 && ok;
		ok = json_object_set_new(doc, "by_situation", par) == 0 && ok;
		par = nullptr;
		ok = ok && json_object_set_new(doc, "items", items) == 0;
		items = nullptr;
	}
	json_decref(par);
	json_decref(items);
	if (ok)
		mh_resp_json(c, 200, doc);
	else {
		json_decref(doc);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	}
done:
	mh_qfields_free(q, NQ);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/bases/{mp}/situation */
void mh_h_c_seul_bases_situation(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "situation", .type = MH_T_VALUE}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_body_deny(c, "BaseSituation", f, 1) != 0)
		goto done;
	if (mh_nul_500(c, mp, mpl))
		goto fields;
	const char *code = nullptr;
	if (!json_is_null(f[0].j)) {
		int k = json_is_string(f[0].j)
				? mh_situation_code(json_string_value(f[0].j), json_string_length(f[0].j))
				: -1;
		if (k < 0) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "situation inconnue", 0);
			goto fields;
		}
		code = mh_situations[k];
	}
	/* Propriétaire d'abord, comme PATCH /bases/{mp} : un propriétaire n'apprend pas qu'une base
	 * d'un autre existe. */
	if (mh_bases_check_owner(c, db, &u, mp, mpl) != 0)
		goto fields;
	const char *v[2] = {mp, code};
	PGresult *r = mh_q(db, "SELECT 1 FROM bases WHERE mountpoint = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	bool connue = PQntuples(r) == 1;
	PQclear(r);
	if (!connue) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto fields;
	}
	r = code ? mh_q(db,
			"INSERT INTO base_situation (mountpoint, situation) VALUES ($1, $2)"
			" ON CONFLICT (mountpoint) DO UPDATE SET situation = EXCLUDED.situation, updated_at = now()"
			" RETURNING to_json(updated_at) #>> '{}'",
			2, v, nullptr)
		 : mh_q(db, "DELETE FROM base_situation WHERE mountpoint = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	json_t *doc = json_pack("{s:s%, s:o, s:o}", "mountpoint", mp, mpl, "situation",
				code ? json_string(code) : json_null(), "situation_at",
				code && PQntuples(r) == 1 ? texte(r, 0, 0) : json_null());
	PQclear(r);
	if (!doc) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	mh_resp_json(c, 200, doc);
	mh_base_journal_noter(db, mp, mpl, "situation_set", u.id,
			      code ? "situation de l'antenne renseignée" : "situation de l'antenne effacée",
			      json_pack("{s:o}", "situation", code ? json_string(code) : json_null()));
fields:
	mh_fields_free(f, 1);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/bases/{mp}/receivers : récepteurs de la Station de la base, depuis ce
 * que le hub garde déjà, rien de nouveau n'est collecté. Groupe : les bases créées ensemble par une
 * même demande d'appairage acceptée (pairing_requests.links, ordre des récepteurs de la Station) ;
 * la demande close est purgée au plafond de conservation (182 jours au plus), la base est alors
 * seule (grouped_by null). Pour chaque base du groupe : récepteur déclaré (station_metadata),
 * dernière télémétrie de la chaîne (entrées, entrée active, bascules), dernier ciel (satellites et
 * C/N0 moyen de la dernière minute, stream_sky). Un propriétaire ne voit que ses bases. */
void mh_h_c_seul_bases_receivers(mh_ctx *c)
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
	if (u.role == MH_ROLE_OWNER && mh_bases_check_owner(c, db, &u, mp, mpl) != 0)
		goto done;
	const char *v1[1] = {mp};
	PGresult *r = mh_q(db, "SELECT 1 FROM bases WHERE mountpoint = $1", 1, v1, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool connue = PQntuples(r) == 1;
	PQclear(r);
	if (!connue) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	mh_qfield suivi = {.name = "continuity", .type = MH_Q_BOOL};
	if (mh_query(c, &suivi, 1) != 0)
		goto done;
	if (suivi.present && suivi.b) {
		if (!mh_require(c, &u, MH_ROLE_OWNER))
			goto done;
		/* Extension facultative, sans lecture des secrets ou des journaux bruts. */
		PGresult *dispo = mh_q(db, "SELECT to_regprocedure('vigie_continuite(text,boolean,bigint)') IS NOT NULL",
				       0, nullptr, nullptr);
		if (!mh_db_ok(dispo)) {
			mh_db_error(c, dispo);
			PQclear(dispo);
			goto done;
		}
		bool installe = PQntuples(dispo) == 1 && mh_db_bool(dispo, 0, 0);
		PQclear(dispo);
		if (!installe) {
			mh_resp_json(c, 200, json_pack("{s:b}", "installed", false));
			goto done;
		}
		char id[32];
		mh_i64s(u.id, id);
		struct timespec maintenant;
		bool demarre = c->app->lancement_s && clock_gettime(CLOCK_MONOTONIC, &maintenant) == 0 &&
				maintenant.tv_sec - c->app->lancement_s < 180;
		const char *p[] = {mp, u.role >= MH_ROLE_OPERATOR ? "true" : "false", id, demarre ? "true" : "false"};
		PGresult *trajet = mh_q(db, "SELECT vigie_continuite($1,$2::boolean,$3::bigint)"
					" || jsonb_build_object('starting',$4::boolean)", 4, p, nullptr);
		if (mh_db_ok(trajet) && (!PQntuples(trajet) || PQgetisnull(trajet, 0, 0))) {
			PQclear(trajet);
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		} else {
			mh_json_reply(c, trajet);
		}
		goto done;
	}
	char owner[32];
	if (u.role == MH_ROLE_OWNER)
		mh_i64s(u.id, owner);
	const char *v[2] = {mp, u.role == MH_ROLE_OWNER ? owner : nullptr};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_INT8};
	mh_json_reply(
	    c,
	    mh_qt(db,
		  "WITH g AS (SELECT p.links FROM pairing_requests p\n"
		  "            WHERE p.state IN ('accepted', 'done') AND jsonb_typeof(p.links) = 'array'\n"
		  "              AND p.links @> jsonb_build_array(jsonb_build_object('mountpoint', $1::text))\n"
		  "            ORDER BY p.updated_at DESC LIMIT 1),\n"
		  "m AS (SELECT l.ord AS slot, l.e->>'mountpoint' AS mountpoint, l.e->>'pipeline' AS pipeline\n"
		  "        FROM g, jsonb_array_elements(g.links) WITH ORDINALITY l(e, ord)\n"
		  "       WHERE jsonb_typeof(l.e->'mountpoint') = 'string'\n"
		  "      UNION ALL SELECT 1, $1::text, NULL WHERE NOT EXISTS (SELECT 1 FROM g)),\n"
		  "r AS (SELECT m.slot, m.mountpoint, m.pipeline, b.state,\n"
		  "             CASE WHEN jsonb_typeof(md.doc->'receiver') = 'object' THEN md.doc->'receiver' END AS decl,\n"
		  "             t.at AS t_at,\n"
		  "             CASE WHEN jsonb_typeof(t.data->'receiver') = 'object' THEN t.data->'receiver' END AS tel,\n"
		  "             s.at AS s_at, CASE WHEN jsonb_typeof(s.sats) = 'array' THEN s.sats END AS sats\n"
		  "        FROM m JOIN bases b ON b.mountpoint = m.mountpoint\n"
		  "        LEFT JOIN station_metadata md ON md.mountpoint = m.mountpoint\n"
		  "        LEFT JOIN LATERAL (SELECT at, data FROM telemetry WHERE mountpoint = m.mountpoint\n"
		  "                            ORDER BY at DESC LIMIT 1) t ON true\n"
		  "        LEFT JOIN LATERAL (SELECT at, sats FROM stream_sky WHERE mountpoint = m.mountpoint\n"
		  "                            ORDER BY at DESC LIMIT 1) s ON true\n"
		  "       WHERE m.mountpoint = $1 OR $2::bigint IS NULL OR b.owner_id = $2)\n"
		  "SELECT json_build_object('mountpoint', $1::text,\n"
		  "  'grouped_by', CASE WHEN EXISTS (SELECT 1 FROM g) THEN 'pairing' END,\n"
		  "  'receivers', COALESCE(json_agg(json_build_object(\n"
		  "    'slot', slot, 'mountpoint', mountpoint, 'pipeline', pipeline, 'state', state,\n"
		  "    'model', decl->>'model', 'firmware', decl->>'firmware', 'serial', decl->>'serial',\n"
		  "    'telemetry_at', t_at, 'inputs', tel->'inputs', 'active_input', tel->'active_input',\n"
		  "    'active_kind', tel->'active_kind', 'switches', tel->'switches',\n"
		  "    'switches_last_hour', tel->'switches_last_hour', 'last_byte_age_s', tel->'last_byte_age_s',\n"
		  "    'signal_at', s_at, 'satellites', jsonb_array_length(sats),\n"
		  "    'cn0_mean_dbhz', (SELECT round(avg((kv.v)::text::float8)::numeric, 1)\n"
		  "                        FROM jsonb_array_elements(COALESCE(sats, '[]'::jsonb)) e,\n"
		  "                             jsonb_each(CASE WHEN jsonb_typeof(e->'cnr') = 'object' THEN e->'cnr'\n"
		  "                                             ELSE '{}'::jsonb END) kv(k, v)\n"
		  "                       WHERE jsonb_typeof(kv.v) = 'number'))\n"
		  "    ORDER BY slot), '[]'::json))\n"
		  "FROM r",
		  2, v, nullptr, t));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
