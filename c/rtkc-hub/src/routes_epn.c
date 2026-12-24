/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Météo GNSS, fonction 2 : contrôle croisé des délais troposphériques d'une base avec une
 * station de référence voisine de l'EPN, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ;
 * le hub Rust répond 404). Décision du propriétaire du 14/12/2026 ; calcul : tro_epn.h.
 *
 * ÉTEINT PAR DÉFAUT, aucun téléchargement tant qu'un administrateur ne l'a pas allumé ET n'a pas
 * donné l'adresse des produits (modèle réglable, aucune adresse écrite dans le code) :
 *   settings « meteo:epn »                  {"enabled": bool, "url": "modèle"}
 *   settings « meteo:epn:station:<MP> »     {"station": "ZIMM00CHE"}  (station de référence)
 *   settings « meteo:epn:dernier:<MP> »     dernière comparaison (rendue telle quelle)
 * Chaque changement de réglage ou de station est noté dans moderation_log (meteo_epn,
 * meteo_epn_station). Éteindre efface les comparaisons gardées.
 *
 *   GET  /api/v1/meteo/epn/settings              personnel : réglage
 *   PUT  /api/v1/meteo/epn/settings              administrateur : {enabled, url?}
 *   GET  /api/v1/bases/{mp}/tropo/epn            personnel : station et dernière comparaison
 *   PUT  /api/v1/bases/{mp}/tropo/epn            administrateur : {station} (null : aucune)
 *   POST /api/v1/bases/{mp}/tropo/epn/check?date=AAAA-MM-JJ
 *                                                administrateur : télécharge et compare
 *
 * Le téléchargement est fait à la demande d'un administrateur (aucune tâche de fond), borné
 * (32 Mio téléchargés, 128 Mio décompressés, 60 s d'inactivité), sans redirection. Un seul contrôle à
 * la fois par base (409 pour le second) ; si la station est changée ou le contrôle éteint pendant le
 * téléchargement, le résultat n'est ni gardé ni rendu (409). AUCUN VERDICT :
 * les écarts sont rendus bruts (AGENTS.md § 4 ter : seuil à fixer par un protocole commité).
 * Aucune donnée personnelle : positions de bases et de stations publiques.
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
#include "meteo_http.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "routes_tro.h"
#include "tro_epn.h"

#include "mh_common.h"

#define CLE "meteo:epn"
#define CLE_STATION "meteo:epn:station:"
#define CLE_DERNIER "meteo:epn:dernier:"
#define CLE_VERROU "meteo:epn:controle:"
#define DELAI_S 60
#define NOTE_SEUIL                                                                                                     \
	"Aucun seuil ni verdict : un seuil se fixe par un protocole de mesure commité avant la mesure "             \
	"(AGENTS.md § 4 ter). Écarts bruts seulement."

typedef struct {
	bool actif;
	bool illisible;
	char url[MH_EPN_MODELE_MAX + 1];
} reglage_epn;

/* Réglage lu en base : 0 (éteint, sans adresse, si absent ou illisible), ou -1 (base). */
static int reglage(mh_db *db, reglage_epn *g)
{
	*g = (reglage_epn){0};
	const char *v[1] = {CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
		json_t *j = json_loads(PQgetvalue(r, 0, 0), 0, nullptr);
		json_t *e = json_object_get(j, "enabled"), *u = json_object_get(j, "url");
		if (json_is_object(j) && json_is_boolean(e) && json_is_string(u) &&
		    (json_string_length(u) == 0 || mh_epn_modele_ok(json_string_value(u)))) {
			g->actif = json_is_true(e);
			snprintf(g->url, sizeof g->url, "%s", json_string_value(u));
		} else {
			g->illisible = true;
		}
		json_decref(j);
	}
	PQclear(r);
	return 0;
}

static void repondre_reglage(mh_ctx *c, mh_db *db)
{
	reglage_epn g;
	if (reglage(db, &g) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:b, s:s, s:b, s:[s,s,s,s,s,s,s,s]}", "enabled", g.actif, "url", g.url,
				"setting_unreadable", g.illisible, "placeholders", "{YYYY}", "{YY}", "{DOY}", "{WWWW}",
				"{D}", "{SITE}", "{SITE4}", "{site4}");
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/meteo/epn/settings */
void mh_h_c_seul_meteo_epn_reglage_lire(mh_ctx *c)
{
	mh_db *db = mh_tro_entree(c, false, nullptr);
	if (!db)
		return;
	repondre_reglage(c, db);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/meteo/epn/settings : {enabled, url?} */
void mh_h_c_seul_meteo_epn_reglage_regler(mh_ctx *c)
{
	int64_t id = 0;
	mh_db *db = mh_tro_entree(c, true, &id);
	if (!db)
		return;
	enum { ENABLED, URL, NF };
	mh_field f[NF] = {[ENABLED] = {.name = "enabled", .type = MH_T_BOOL}, [URL] = {.name = "url", .type = MH_T_OPT_STR}};
	if (mh_body_deny(c, "EpnSettings", f, NF) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	reglage_epn g;
	if (reglage(db, &g) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (f[URL].present) {
		if (f[URL].len > MH_EPN_MODELE_MAX || memchr(f[URL].s, 0, f[URL].len) ||
		    (f[URL].len > 0 && !mh_epn_modele_ok(f[URL].s))) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "url : modèle d'adresse http(s) de 512 caractères au plus ; accolades permises : {YYYY} "
				     "{YY} {DOY} {WWWW} {D} {SITE} {SITE4} {site4}",
				     0);
			goto out;
		}
		snprintf(g.url, sizeof g.url, "%.*s", (int)f[URL].len, f[URL].s);
	}
	if (g.url[0]) {
		/* l'adresse développée doit être acceptée par le client (schéma, hôte, sans identifiants) */
		char essai[2048];
		if (!mh_epn_url(g.url, 1797206400LL, "ZIMM00CHE", essai, sizeof essai) || !mh_meteo_url_ok(essai)) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "url : adresse http:// ou https:// complète, sans identifiants ni fragment", 0);
			goto out;
		}
	}
	if (f[ENABLED].b && !g.url[0]) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "url : à donner avant d'allumer le contrôle EPN", 0);
		goto out;
	}
	char ids[32];
	snprintf(ids, sizeof ids, "%" PRId64, id);
	const char *v[4] = {CLE, f[ENABLED].b ? "true" : "false", g.url, ids};
	PGresult *r = mh_q(db,
			   "WITH n AS (SELECT jsonb_build_object('enabled', $2::bool, 'url', $3::text) AS v),"
			   " o AS (SELECT value FROM settings WHERE key = $1),"
			   " w AS (INSERT INTO settings (key, value, updated_at) SELECT $1, v, now() FROM n"
			   "       ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()"
			   "       RETURNING 1)"
			   " INSERT INTO moderation_log (actor, action, target, details)"
			   " SELECT NULLIF($4::bigint, 0), 'meteo_epn', 'epn', n.v FROM n, w"
			   " WHERE (SELECT value FROM o) IS DISTINCT FROM n.v",
			   4, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok && !f[ENABLED].b) {
		/* éteint : rien de gardé */
		const char *vd[1] = {CLE_DERNIER};
		r = mh_q(db, "DELETE FROM settings WHERE starts_with(key, $1)", 1, vd, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_info("météo : contrôle EPN %s", f[ENABLED].b ? "allumé" : "éteint");
	repondre_reglage(c, db);
out:
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* Station de référence de la base (code vide si aucune) : 0, ou -1 (base). */
static int station(mh_db *db, const char *mp, char out[10])
{
	out[0] = 0;
	const char *v[2] = {CLE_STATION, mp};
	PGresult *r = mh_q(db, "SELECT value->>'station' FROM settings WHERE key = $1 || $2", 2, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) && mh_epn_station_ok(PQgetvalue(r, 0, 0)))
		snprintf(out, 10, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	return 0;
}

static void repondre_base(mh_ctx *c, mh_db *db, const char *mp)
{
	reglage_epn g;
	char st[10];
	if (reglage(db, &g) != 0 || station(db, mp, st) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *der = json_null();
	if (g.actif) {
		const char *v[2] = {CLE_DERNIER, mp};
		PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1 || $2", 2, v, nullptr);
		if (!mh_db_ok(r)) {
			PQclear(r);
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			return;
		}
		if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
			json_t *j = json_loads(PQgetvalue(r, 0, 0), 0, nullptr);
			if (json_is_object(j))
				der = j;
			else
				json_decref(j);
		}
		PQclear(r);
	}
	json_t *doc = json_pack("{s:b, s:b, s:s, s:o, s:o}", "enabled", g.actif, "url_set", g.url[0] != 0, "mountpoint",
				mp, "station", st[0] ? json_string(st) : json_null(), "last", der);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/bases/{mp}/tropo/epn */
void mh_h_c_seul_bases_tropo_epn(mh_ctx *c)
{
	mh_db *db = mh_tro_entree(c, false, nullptr);
	if (!db)
		return;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (mp && !mh_nul_500(c, mp, mpl) && mh_tro_base_connue(c, db, mp) == 1)
		repondre_base(c, db, mp);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/bases/{mp}/tropo/epn : {station} */
void mh_h_c_seul_bases_tropo_epn_station(mh_ctx *c)
{
	int64_t id = 0;
	mh_db *db = mh_tro_entree(c, true, &id);
	if (!db)
		return;
	enum { STATION, NF };
	mh_field f[NF] = {[STATION] = {.name = "station", .type = MH_T_OPT_STR, .dflt = true}};
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_body_deny(c, "EpnStation", f, NF) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	if (mh_nul_500(c, mp, mpl) || mh_tro_base_connue(c, db, mp) != 1)
		goto out;
	char st[10] = "";
	if (f[STATION].present) {
		if (f[STATION].len != 4 && f[STATION].len != 9) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "station : code EPN de 4 ou 9 lettres capitales ou chiffres (ex. ZIMM00CHE)", 0);
			goto out;
		}
		memcpy(st, f[STATION].s, f[STATION].len);
		st[f[STATION].len] = 0;
		if (!mh_epn_station_ok(st)) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "station : code EPN de 4 ou 9 lettres capitales ou chiffres (ex. ZIMM00CHE)", 0);
			goto out;
		}
	}
	char ids[32];
	snprintf(ids, sizeof ids, "%" PRId64, id);
	const char *v[5] = {CLE_STATION, mp, st, ids, CLE_DERNIER};
	/* une autre station : l'ancienne comparaison n'a plus de sens, elle est effacée */
	PGresult *r = mh_q(db,
			   "WITH o AS (SELECT value->>'station' AS s FROM settings WHERE key = $1 || $2),"
			   " d AS (DELETE FROM settings WHERE key = $1 || $2 AND $3 = '' RETURNING 1),"
			   " w AS (INSERT INTO settings (key, value, updated_at)"
			   "       SELECT $1 || $2, jsonb_build_object('station', $3::text), now() WHERE $3 <> ''"
			   "       ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now() RETURNING 1),"
			   " x AS (DELETE FROM settings WHERE key = $5 || $2"
			   "       AND (SELECT s FROM o) IS DISTINCT FROM NULLIF($3, '') RETURNING 1)"
			   " INSERT INTO moderation_log (actor, action, target, details)"
			   " SELECT NULLIF($4::bigint, 0), 'meteo_epn_station', $2,"
			   "        jsonb_build_object('station', NULLIF($3, ''))"
			   " WHERE (SELECT s FROM o) IS DISTINCT FROM NULLIF($3, '')",
			   5, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (!ok) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	repondre_base(c, db, mp);
out:
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* Réponse « produit amont indisponible » (502), sans rien garder. */
static void echec_amont(mh_ctx *c, const char *msg)
{
	json_t *b = json_pack("{s:s, s:s, s:b}", "error", msg, "code", "upstream_unavailable", "retryable", true);
	if (b)
		mh_resp_json(c, 502, b);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* m → mm à 0,1 mm, ou null. */
static json_t *mm(double v)
{
	return isfinite(v) ? json_real(round(v * 1e4) / 10.0) : json_null();
}

static json_t *stats_json(const mh_epn_stats *s)
{
	if (s->n == 0)
		return json_null();
	return json_pack("{s:I, s:o, s:o, s:o, s:o, s:o}", "n", (json_int_t)s->n, "mean_mm", mm(s->moyenne), "std_mm",
			 mm(s->ecart_type), "min_mm", mm(s->min), "max_mm", mm(s->max), "rms_mm", mm(s->rms));
}

static void iso(int64_t t, char out[24])
{
	time_t tt = (time_t)t;
	struct tm tm;
	if (!gmtime_r(&tt, &tm) || !strftime(out, 24, "%Y-%m-%dT%H:%M:%SZ", &tm))
		snprintf(out, 24, "?");
}

static json_t *comparaison_json(const char *date, const char *st, const char *url, const mh_tro_fichier *f,
				size_t nbase, const mh_epn_comparaison *k)
{
	json_t *ep = json_array();
	for (size_t i = 0; ep && i < k->n; i++) {
		const mh_epn_ligne *l = &k->lignes[i];
		char t[24];
		iso(l->t, t);
		if (json_array_append_new(ep, json_pack("{s:s, s:o, s:o, s:o, s:I, s:o, s:o}", "t", t, "ref_mm", mm(l->ref),
							"sigma_mm", l->a_sigma ? mm(l->sigma) : json_null(), "base_mm",
							mm(l->base), "n_base", (json_int_t)l->nbase, "gap_mm", mm(l->ecart),
							"gap_reduced_mm", mm(l->ecart_reduit)))) {
			json_decref(ep);
			return nullptr;
		}
	}
	char maintenant[24];
	iso((int64_t)time(nullptr), maintenant);
	return json_pack("{s:s, s:s, s:s, s:s, s:{s:s, s:I, s:s, s:I}, s:I, s:I, s:b, s:o, s:o, s:o, s:o, s:o, s:o,"
			 " s:I, s:I, s:n, s:n, s:s}",
			 "date", date, "station", st, "url", url, "fetched_at", maintenant, "file", "agency", f->agence,
			 "sampling_s", (json_int_t)f->echantillon_s, "time_system", f->temps_gnss ? "GPS" : "UTC",
			 "rejected_rows", (json_int_t)f->rejetees, "window_half_s", (json_int_t)k->demi_fenetre_s,
			 "base_epochs", (json_int_t)nbase, "height_reduction", k->a_reduction, "distance_km",
			 isfinite(k->distance_km) ? json_real(round(k->distance_km * 100) / 100) : json_null(),
			 "height_diff_m", isfinite(k->dh_m) ? json_real(round(k->dh_m * 100) / 100) : json_null(),
			 "hydrostatic_reduction_mm", mm(k->reduction), "epochs", ep ? ep : json_array(), "raw",
			 stats_json(&k->brut), "reduced", stats_json(&k->reduit), "without_base", (json_int_t)k->sans_base,
			 "truncated", (json_int_t)k->tronquees, "threshold", "verdict", "note", NOTE_SEUIL);
}

/* Verrou « un seul contrôle à la fois » de la base, tenu par la connexion : 1 pris, 0 déjà tenu ailleurs, -1 (base). */
static int verrou_prendre(mh_db *db, const char *mp)
{
	const char *v[2] = {CLE_VERROU, mp};
	PGresult *r = mh_q(db, "SELECT pg_try_advisory_lock(hashtextextended($1 || $2, 0))", 2, v, nullptr);
	int pris = mh_db_ok(r) && PQntuples(r) == 1 ? (PQgetvalue(r, 0, 0)[0] == 't' ? 1 : 0) : -1;
	PQclear(r);
	return pris;
}

static void verrou_rendre(mh_db *db, const char *mp)
{
	const char *v[2] = {CLE_VERROU, mp};
	PQclear(mh_q(db, "SELECT pg_advisory_unlock(hashtextextended($1 || $2, 0))", 2, v, nullptr));
}

/* POST /api/v1/bases/{mp}/tropo/epn/check?date=AAAA-MM-JJ */
void mh_h_c_seul_bases_tropo_epn_controle(mh_ctx *c)
{
	mh_db *db = mh_tro_entree(c, true, nullptr);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "date", .type = MH_Q_STR}};
	size_t mpl, npts = 0;
	mh_tro_point *pts = nullptr;
	mh_buf brut = {0}, texte = {0};
	mh_tro_fichier f = {0};
	mh_epn_comparaison k = {0};
	PGresult *r = nullptr;
	int verrou = 0;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_query(c, q, 1) != 0 || mh_nul_500(c, mp, mpl) || mh_tro_base_connue(c, db, mp) != 1)
		goto out;
	reglage_epn g;
	char st[10];
	if (reglage(db, &g) != 0 || station(db, mp, st) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (!g.actif || !g.url[0]) {
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "contrôle EPN éteint : un administrateur peut l'allumer (Réseau › Météo et ionosphère)", 0);
		goto out;
	}
	if (!st[0]) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "aucune station de référence choisie pour cette base", 0);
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
	double moy[3];
	if (mh_tro_points_jour(c, db, mp, q[0].s, &pts, &npts, moy) != 0)
		goto out;
	if (npts == 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr,
			     "aucun délai troposphérique de la base ce jour-là (suivi PPP éteint, ou aucune solution)", 0);
		goto out;
	}
	const char *vb[1] = {mp};
	r = mh_q(db, "SELECT ref_x, ref_y, ref_z FROM bases WHERE mountpoint = $1", 1, vb, nullptr);
	double bxyz[3] = {moy[0], moy[1], moy[2]};
	if (mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) && !PQgetisnull(r, 0, 1) && !PQgetisnull(r, 0, 2))
		for (int i = 0; i < 3; i++)
			bxyz[i] = strtod(PQgetvalue(r, 0, i), nullptr);
	PQclear(r);
	r = nullptr;
	char url[2048];
	if (!mh_epn_url(g.url, jour, st, url, sizeof url) || !mh_meteo_url_ok(url)) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "modèle d'adresse inutilisable : à corriger dans le réglage", 0);
		goto out;
	}
	verrou = verrou_prendre(db, mp);
	if (verrou < 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (verrou == 0) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "un contrôle est déjà en cours pour cette base : attendez sa fin", 0);
		goto out;
	}
	int status = 0;
	mh_buf_init(&brut, MH_EPN_BRUT_MAX);
	if (mh_meteo_get(url, DELAI_S, MH_EPN_BRUT_MAX, &status, &brut) != 0) {
		echec_amont(c, "produit injoignable (délai, adresse, ou fichier de plus de 32 Mio)");
		goto out;
	}
	if (status != 200) {
		char m[96];
		snprintf(m, sizeof m, "le serveur du produit a répondu %d", status);
		echec_amont(c, m);
		goto out;
	}
	mh_buf_init(&texte, MH_EPN_TEXTE_MAX);
	int gz = mh_epn_gunzip((const unsigned char *)brut.data, brut.len, &texte);
	if (gz < 0) {
		echec_amont(c, gz == -2 ? "produit compressé en « .Z » : format non pris en charge (donner l'adresse du .gz)"
					: "produit gzip abîmé ou de plus de 128 Mio décompressé");
		goto out;
	}
	mh_buf_free(&brut);
	char err[200];
	if (mh_tro_lire(texte.data ? texte.data : "", texte.len, st, &f, err, sizeof err) != 0) {
		char m[260];
		snprintf(m, sizeof m, "produit illisible : %s", err);
		echec_amont(c, m);
		goto out;
	}
	size_t isite = SIZE_MAX;
	for (size_t i = 0; i < f.nsites; i++)
		if (!strncmp(f.sites[i].code, st, strlen(st)))
			isite = i;
	if (isite == SIZE_MAX || f.nlignes == 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, "station absente du produit téléchargé", 0);
		goto out;
	}
	if (mh_epn_comparer(pts, npts, bxyz, &f, isite, jour, jour + 86400, &k) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (k.n == 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, "aucune époque de la station ce jour-là dans le produit", 0);
		goto out;
	}
	json_t *doc = comparaison_json(q[0].s, f.sites[isite].code, url, &f, npts, &k);
	char *txt = doc ? json_dumps(doc, JSON_COMPACT) : nullptr;
	if (!txt) {
		json_decref(doc);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	/* Le téléchargement a pu durer : rien n'est gardé si la station a changé ou si le contrôle est éteint. */
	const char *v[6] = {CLE_DERNIER, mp, txt, CLE_STATION, st, CLE};
	r = mh_q(db,
		 "INSERT INTO settings (key, value, updated_at) SELECT $1 || $2, $3::jsonb, now()"
		 " WHERE EXISTS (SELECT 1 FROM settings WHERE key = $4 || $2 AND value->>'station' = $5)"
		 " AND EXISTS (SELECT 1 FROM settings WHERE key = $6 AND value->'enabled' = 'true'::jsonb)"
		 " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now() RETURNING 1",
		 6, v, nullptr);
	free(txt);
	if (!mh_db_ok(r)) {
		json_decref(doc);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (PQntuples(r) == 0) {
		json_decref(doc);
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "station changée ou contrôle éteint pendant le téléchargement : résultat non gardé", 0);
		goto out;
	}
	mh_info("météo : contrôle EPN d'une base (%zu époques comparées)", k.brut.n);
	mh_resp_json(c, 200, doc);
out:
	PQclear(r);
	if (verrou == 1)
		verrou_rendre(db, mp);
	mh_epn_liberer(&k);
	mh_tro_liberer(&f);
	mh_buf_free(&brut);
	mh_buf_free(&texte);
	free(pts);
	mh_qfields_free(q, 1);
	mh_db_release(c->app->db, db);
}
