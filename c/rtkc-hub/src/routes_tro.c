/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Export SINEX-TRO des délais troposphériques des bases, PROPRE AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Décision du propriétaire du 14/12/2026 ; format
 * et calcul : tro.h. ÉTEINT PAR DÉFAUT : réglage de l'administrateur (table `settings`, clé
 * « meteo:sinex_tro », {"enabled": bool, "agency": "AAA"}), chaque changement noté dans
 * moderation_log (meteo_sinex_tro).
 *
 *   GET /api/v1/meteo/sinex-tro/settings      personnel : réglage
 *   PUT /api/v1/meteo/sinex-tro/settings      administrateur : {enabled, agency?}
 *   GET /api/v1/bases/{mp}/tropo?days=N       personnel : jours disponibles (1 à 31, 7 par défaut)
 *   GET /api/v1/bases/{mp}/tropo/sinex-tro?date=AAAA-MM-JJ
 *                                             personnel : fichier SINEX-TRO du jour UTC
 *
 * Source : base_ppp (une ligne toutes les ppp_log_interval_s, écrite par gnss-ppp) ; rien n'est
 * gardé de plus. Aucune donnée personnelle : positions de bases, aucun compte dans le fichier.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "db.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "routes_tro.h"
#include "tro.h"

#include "mh_common.h"

#define CLE "meteo:sinex_tro"
#define AGENCE_DEFAUT "MLP"
/* Une solution par seconde au plus : 86 400 lignes par jour, et de la marge. */
#define LIGNES_MAX 200000

/* Compte du personnel (ou administrateur) ; connexion à rendre par l'appelant, ou nul. */
mh_db *mh_tro_entree(mh_ctx *c, bool admin, int64_t *id)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	bool ok = admin ? mh_require(c, &u, MH_ROLE_ADMIN) : mh_staff(c, &u);
	if (id)
		*id = u.id;
	mh_user_free(&u);
	if (!ok) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

static bool agence_valide(const char *s, size_t n)
{
	if (n != 3)
		return false;
	for (size_t i = 0; i < 3; i++)
		if (!((s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9')))
			return false;
	return true;
}

/* Réglage lu en base : 0 (éteint et « MLP » si absent ou illisible), ou -1 (base). */
static int reglage(mh_db *db, bool *actif, char agence[4], bool *illisible)
{
	*actif = false;
	*illisible = false;
	snprintf(agence, 4, "%s", AGENCE_DEFAUT);
	const char *v[1] = {CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
		json_t *j = json_loads(PQgetvalue(r, 0, 0), 0, nullptr);
		json_t *e = json_object_get(j, "enabled"), *a = json_object_get(j, "agency");
		if (json_is_object(j) && json_is_boolean(e) && (!a || (json_is_string(a) &&
								  agence_valide(json_string_value(a), json_string_length(a))))) {
			*actif = json_is_true(e);
			if (a)
				snprintf(agence, 4, "%s", json_string_value(a));
		} else {
			*illisible = true;
		}
		json_decref(j);
	}
	PQclear(r);
	return 0;
}

static void repondre_reglage(mh_ctx *c, mh_db *db)
{
	bool actif, illisible;
	char agence[4];
	if (reglage(db, &actif, agence, &illisible) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:b, s:s, s:s, s:b}", "enabled", actif, "agency", agence, "default_agency",
				AGENCE_DEFAUT, "setting_unreadable", illisible);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/meteo/sinex-tro/settings */
void mh_h_c_seul_meteo_tro_reglage_lire(mh_ctx *c)
{
	mh_db *db = mh_tro_entree(c, false, nullptr);
	if (!db)
		return;
	repondre_reglage(c, db);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/meteo/sinex-tro/settings : {enabled, agency?} */
void mh_h_c_seul_meteo_tro_reglage_regler(mh_ctx *c)
{
	int64_t id = 0;
	mh_db *db = mh_tro_entree(c, true, &id);
	if (!db)
		return;
	enum { ENABLED, AGENCY, NF };
	mh_field f[NF] = {[ENABLED] = {.name = "enabled", .type = MH_T_BOOL},
			  [AGENCY] = {.name = "agency", .type = MH_T_OPT_STR}};
	if (mh_body_deny(c, "SinexTroSettings", f, NF) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	bool actif0, illisible;
	char agence[4];
	if (reglage(db, &actif0, agence, &illisible) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (f[AGENCY].present) {
		if (!agence_valide(f[AGENCY].s, f[AGENCY].len)) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "code d'agence : 3 lettres capitales ou chiffres (« MLP » par défaut)", 0);
			goto out;
		}
		memcpy(agence, f[AGENCY].s, 3);
		agence[3] = 0;
	}
	char ids[32];
	snprintf(ids, sizeof ids, "%" PRId64, id);
	const char *v[4] = {CLE, f[ENABLED].b ? "true" : "false", agence, ids};
	PGresult *r = mh_q(db,
			   "WITH n AS (SELECT jsonb_build_object('enabled', $2::bool, 'agency', $3::text) AS v),"
			   " o AS (SELECT value FROM settings WHERE key = $1),"
			   " w AS (INSERT INTO settings (key, value, updated_at) SELECT $1, v, now() FROM n"
			   "       ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()"
			   "       RETURNING 1)"
			   " INSERT INTO moderation_log (actor, action, target, details)"
			   " SELECT NULLIF($4::bigint, 0), 'meteo_sinex_tro', 'sinex_tro', n.v FROM n, w"
			   " WHERE (SELECT value FROM o) IS DISTINCT FROM n.v",
			   4, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (!ok) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	/* Ni compte ni adresse dans le journal du hub. */
	mh_info("météo : export SINEX-TRO %s (agence %s)", f[ENABLED].b ? "allumé" : "éteint", agence);
	repondre_reglage(c, db);
out:
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* Base connue ? 1 oui, 0 non (404 écrite), -1 erreur (réponse écrite). */
int mh_tro_base_connue(mh_ctx *c, mh_db *db, const char *mp)
{
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, "SELECT 1 FROM bases WHERE mountpoint = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	int n = PQntuples(r);
	PQclear(r);
	if (n != 1) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		return 0;
	}
	return 1;
}

/* GET /api/v1/bases/{mp}/tropo?days=N */
void mh_h_c_seul_bases_tropo(mh_ctx *c)
{
	mh_db *db = mh_tro_entree(c, false, nullptr);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "days", .type = MH_Q_I64}};
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_query(c, q, 1) != 0 || mh_nul_500(c, mp, mpl) || mh_tro_base_connue(c, db, mp) != 1)
		goto out;
	bool actif, illisible;
	char agence[4];
	if (reglage(db, &actif, agence, &illisible) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	int64_t jours = q[0].present ? q[0].i : 7;
	if (jours < 1 || jours > 31) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "days : de 1 à 31", 0);
		goto out;
	}
	json_t *doc = json_pack("{s:b, s:s, s:o}", "enabled", actif, "mountpoint", mp, "days", json_array());
	if (!doc) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (actif) {
		char js[24];
		snprintf(js, sizeof js, "%" PRId64, jours);
		const char *v[2] = {mp, js};
		PGresult *r = mh_q(db,
				   "SELECT to_char((at AT TIME ZONE 'UTC')::date, 'YYYY-MM-DD'), count(*)"
				   " FROM base_ppp WHERE mountpoint = $1 AND ztd_wet IS NOT NULL"
				   " AND x IS NOT NULL AND y IS NOT NULL AND z IS NOT NULL"
				   " AND at >= (((now() AT TIME ZONE 'UTC')::date - ($2::int - 1))::timestamp AT TIME ZONE 'UTC')"
				   " GROUP BY 1 ORDER BY 1 DESC",
				   2, v, nullptr);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			json_decref(doc);
			goto out;
		}
		json_t *a = json_object_get(doc, "days");
		for (int i = 0; i < PQntuples(r); i++)
			if (json_array_append_new(a, json_pack("{s:s, s:I}", "date", PQgetvalue(r, i, 0), "epochs",
							       (json_int_t)strtoll(PQgetvalue(r, i, 1), nullptr, 10))))
				mh_warn("météo : jour non ajouté (mémoire)");
		PQclear(r);
		char site[10];
		const char *vb[1] = {mp};
		r = mh_q(db, "SELECT country FROM bases WHERE mountpoint = $1", 1, vb, nullptr);
		mh_tro_code_site(mp, mh_db_ok(r) && PQntuples(r) == 1 ? PQgetvalue(r, 0, 0) : "", site);
		PQclear(r);
		if (json_object_set_new(doc, "site", json_string(site)))
			mh_warn("météo : code de site non ajouté (mémoire)");
	}
	mh_resp_json(c, 200, doc);
out:
	mh_qfields_free(q, 1);
	mh_db_release(c->app->db, db);
}

static double cellule(const PGresult *r, int i, int col)
{
	return PQgetisnull(r, i, col) ? NAN : strtod(PQgetvalue(r, i, col), nullptr);
}

/* Délais totaux d'une base pour un jour UTC (« AAAA-MM-JJ » déjà vérifié), triés, un par seconde
 * au plus (la dernière solution écrite l'emporte), et la moyenne des positions des solutions.
 * 0 (*n peut valoir 0), ou -1 (réponse d'erreur écrite). *pts à libérer par l'appelant. */
int mh_tro_points_jour(mh_ctx *c, mh_db *db, const char *mp, const char *date, mh_tro_point **out, size_t *nout,
		       double moy[3])
{
	*out = nullptr;
	*nout = 0;
	moy[0] = moy[1] = moy[2] = NAN;
	const char *v[2] = {mp, date};
	PGresult *r = mh_q(db,
		 "SELECT floor(extract(epoch FROM at))::bigint, ztd_wet, x, y, z, n_sat FROM base_ppp"
		 " WHERE mountpoint = $1 AND ztd_wet IS NOT NULL AND x IS NOT NULL AND y IS NOT NULL AND z IS NOT NULL"
		 " AND at >= ($2::date::timestamp AT TIME ZONE 'UTC')"
		 " AND at < (($2::date + 1)::timestamp AT TIME ZONE 'UTC')"
		 " ORDER BY at LIMIT 200000",
		 2, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	int nl = PQntuples(r);
	mh_tro_point *pts = nl > 0 ? calloc((size_t)nl, sizeof *pts) : nullptr;
	if (nl > 0 && !pts) {
		PQclear(r);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return -1;
	}
	size_t n = 0, nsomme = 0;
	double somme[3] = {0, 0, 0};
	for (int i = 0; i < nl && i < LIGNES_MAX; i++) {
		double xyz[3] = {cellule(r, i, 2), cellule(r, i, 3), cellule(r, i, 4)}, zhd, zwd = cellule(r, i, 1);
		if (!isfinite(zwd) || !mh_tro_zhd(xyz, &zhd))
			continue;
		mh_tro_point p = {.t = strtoll(PQgetvalue(r, i, 0), nullptr, 10),
				  .ztd = zhd + zwd,
				  .nsat = PQgetisnull(r, i, 5) ? -1 : (int32_t)strtol(PQgetvalue(r, i, 5), nullptr, 10)};
		for (int k = 0; k < 3; k++)
			somme[k] += xyz[k];
		nsomme++;
		/* même seconde : la dernière solution écrite l'emporte */
		if (n > 0 && pts[n - 1].t == p.t)
			n--;
		pts[n++] = p;
	}
	PQclear(r);
	if (nsomme)
		for (int k = 0; k < 3; k++)
			moy[k] = somme[k] / (double)nsomme;
	*out = pts;
	*nout = n;
	return 0;
}

/* GET /api/v1/bases/{mp}/tropo/sinex-tro?date=AAAA-MM-JJ */
void mh_h_c_seul_bases_tropo_sinex(mh_ctx *c)
{
	mh_db *db = mh_tro_entree(c, false, nullptr);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "date", .type = MH_Q_STR}};
	size_t mpl;
	mh_tro_point *pts = nullptr;
	PGresult *r = nullptr;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_query(c, q, 1) != 0 || mh_nul_500(c, mp, mpl) || mh_tro_base_connue(c, db, mp) != 1)
		goto out;
	bool actif, illisible;
	mh_tro_meta m = {0};
	if (reglage(db, &actif, m.agence, &illisible) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (!actif) {
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "export SINEX-TRO éteint : un administrateur peut l'allumer (Système › Serveur › Météo GNSS)", 0);
		goto out;
	}
	int64_t jour;
	if (!q[0].present || !mh_tro_date(q[0].s, q[0].len, &jour)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "date : jour UTC au format AAAA-MM-JJ", 0);
		goto out;
	}
	if (jour > (int64_t)time(nullptr)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "date : jour à venir", 0);
		goto out;
	}
	const char *v[1] = {mp};
	r = mh_q(db,
		 "SELECT country, ref_x, ref_y, ref_z, COALESCE(ref_frame, ''),"
		 " COALESCE(NULLIF(btrim(antenna_real), ''), receiver->>'antenna', ''),"
		 " COALESCE(receiver->>'receiver', ''),"
		 " (SELECT ppp_log_interval_s FROM ssr_config LIMIT 1)"
		 " FROM bases WHERE mountpoint = $1",
		 1, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		goto out;
	}
	mh_tro_code_site(mp, PQgetvalue(r, 0, 0), m.site);
	snprintf(m.description, sizeof m.description, "%s", mp);
	snprintf(m.repere, sizeof m.repere, "%s", PQgetvalue(r, 0, 4));
	snprintf(m.antenne, sizeof m.antenne, "%s", PQgetvalue(r, 0, 5));
	snprintf(m.recepteur, sizeof m.recepteur, "%s", PQgetvalue(r, 0, 6));
	snprintf(m.logiciel, sizeof m.logiciel, "RTK Community hub C %s", MH_VERSION);
	double ref[3] = {cellule(r, 0, 1), cellule(r, 0, 2), cellule(r, 0, 3)};
	double ech = cellule(r, 0, 7);
	m.echantillon_s = isfinite(ech) && ech >= 1 && ech <= 86400 ? (int32_t)lround(ech) : 60;
	m.jour = jour;
	m.cree = (int64_t)time(nullptr);
	PQclear(r);
	r = nullptr;
	size_t n = 0;
	double moy[3];
	if (mh_tro_points_jour(c, db, mp, q[0].s, &pts, &n, moy) != 0)
		goto out;
	if (n == 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr,
			     "aucun délai troposphérique ce jour-là (suivi PPP de la base éteint, ou aucune solution)", 0);
		goto out;
	}
	/* position : la référence de la base, sinon la moyenne des solutions du jour */
	m.a_position = true;
	bool a_ref = isfinite(ref[0]) && isfinite(ref[1]) && isfinite(ref[2]);
	for (int k = 0; k < 3; k++)
		m.xyz[k] = a_ref ? ref[k] : moy[k];
	mh_buf out;
	mh_buf_init(&out, (size_t)64 * 1024 * 1024);
	if (mh_tro_ecrire(&m, pts, n, &out) != 0) {
		mh_buf_free(&out);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	char nom[80], cd[128];
	mh_tro_nom_fichier(&m, nom);
	snprintf(cd, sizeof cd, "attachment; filename=\"%s\"", nom);
	mh_resp_text(c, 200, "text/plain; charset=us-ascii", out.data, out.len);
	mh_resp_header(&c->resp, "content-disposition", cd);
	mh_resp_header(&c->resp, "cache-control", "no-store");
	mh_buf_free(&out);
out:
	PQclear(r);
	free(pts);
	mh_qfields_free(q, 1);
	mh_db_release(c->app->db, db);
}
