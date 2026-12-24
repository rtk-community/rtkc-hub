/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Météo GNSS, fonction 3 : surveillance de l'ionosphère, PROPRE AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Décision du propriétaire du 14/12/2026 ; calcul :
 * iono.h (ROTI fait par mh-qc à partir des phases des bases, indice Kp lu ici).
 *
 * ÉTEINT PAR DÉFAUT : réglage de l'administrateur (settings « meteo:iono ») :
 *   {"enabled": bool, "elevation_mask_deg": 0..60 (30 par défaut),
 *    "kp_enabled": bool, "kp_url": "adresse du produit JSON de la NOAA SWPC" (aucune par défaut)}
 * Chaque changement est noté dans moderation_log (meteo_iono). Éteindre efface ce qui est gardé
 * (« meteo:roti:<MP> » écrits par mh-qc ; « meteo:kp:cache »).
 *
 *   GET /api/v1/meteo/iono/settings       personnel : réglage
 *   PUT /api/v1/meteo/iono/settings       administrateur
 *   GET /api/v1/bases/{mp}/iono?hours=N   personnel : blocs ROTI de 5 min des N dernières heures (1 à 24) ;
 *                                         &detail=false : sans le détail par satellite
 *   GET /api/v1/meteo/iono/bases          personnel : dernier bloc mesuré de chaque base, résumé du réseau
 *   GET /api/v1/meteo/kp                  personnel : dernier Kp et série (72 h), échelle G de la NOAA
 *
 * Le Kp est relu au plus tous les quarts d'heure, à la première lecture qui le demande (un seul
 * téléchargement à la fois, borné : 8 Mio, 20 s), et gardé en cache. AUCUN SEUIL INVENTÉ : ROTI
 * brut ; pour le Kp, seule l'échelle G publiée par la NOAA. Aucune donnée personnelle.
 */
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "db.h"
#include "iono.h"
#include "log.h"
#include "meteo_http.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"

#include "mh_common.h"

#define CLE "meteo:iono"
#define CLE_ROTI "meteo:roti:"
#define CLE_KP "meteo:kp:cache"
#define MASQUE_DEFAUT 30.0
/* Résumé du réseau : seules les bases dont le dernier bloc mesuré a commencé depuis moins d'une heure. mh-qc
 * n'efface pas les blocs d'une base qui s'est tue : sans cette borne, ils pèseraient encore sur
 * l'agitation « du moment ». Fenêtre d'affichage, pas un seuil sur le ROTI. */
#define RESEAU_FENETRE_S 3600
/* Blocs relus par base pour ce résumé, à partir de la fin : une heure en compte 13 au plus. */
#define RESEAU_BLOCS "$[last - 12 to last]"
#define KP_RELIRE_S 900
#define KP_GARDE_S (72 * 3600)
#define KP_DELAI_S 20
#define NOTE_ROTI                                                                                                      \
	"ROTI brut (TECU/min, Pi et al. 1997 : écart-type du taux de variation du TEC sur 5 min, échantillons "    \
	"de 30 s) ; aucun seuil n'est appliqué."
#define NOTE_RESEAU                                                                                                    \
	"ROTI brut (TECU/min) du dernier bloc de 5 min mesuré de chaque base, s'il a moins d'une heure ; median : " \
	"médiane des médianes des bases ; max : plus grand ROTI d'un satellite ; worst : base dont la médiane "    \
	"est la plus haute ; aucun seuil n'est appliqué."
#define NOTE_KP                                                                                                        \
	"Indice Kp planétaire de la NOAA SWPC (produit public) ; échelle G de la NOAA : G1 Kp 5, G2 Kp 6, "        \
	"G3 Kp 7, G4 Kp 8 (9− compris), G5 Kp 9."

typedef struct {
	bool actif, kp_actif, illisible;
	double masque;
	char kp_url[1025];
} reglage_iono;

static mh_db *entree(mh_ctx *c, bool admin, int64_t *id)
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

static int reglage(mh_db *db, reglage_iono *g)
{
	*g = (reglage_iono){.masque = MASQUE_DEFAUT};
	const char *v[1] = {CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
		json_t *j = json_loads(PQgetvalue(r, 0, 0), 0, nullptr);
		json_t *e = json_object_get(j, "enabled"), *m = json_object_get(j, "elevation_mask_deg"),
		       *ke = json_object_get(j, "kp_enabled"), *ku = json_object_get(j, "kp_url");
		bool ok = json_is_object(j) && json_is_boolean(e) && json_is_number(m) && json_number_value(m) >= 0 &&
			  json_number_value(m) <= 60 && json_is_boolean(ke) && json_is_string(ku) &&
			  json_string_length(ku) < sizeof g->kp_url &&
			  (json_string_length(ku) == 0 || mh_meteo_url_ok(json_string_value(ku)));
		if (ok) {
			g->actif = json_is_true(e);
			g->masque = json_number_value(m);
			g->kp_actif = json_is_true(ke) && json_string_length(ku) > 0;
			snprintf(g->kp_url, sizeof g->kp_url, "%s", json_string_value(ku));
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
	reglage_iono g;
	if (reglage(db, &g) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:b, s:f, s:f, s:b, s:s, s:b}", "enabled", g.actif, "elevation_mask_deg", g.masque,
				"default_elevation_mask_deg", MASQUE_DEFAUT, "kp_enabled", g.kp_actif, "kp_url", g.kp_url,
				"setting_unreadable", g.illisible);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/meteo/iono/settings */
void mh_h_c_seul_meteo_iono_reglage_lire(mh_ctx *c)
{
	mh_db *db = entree(c, false, nullptr);
	if (!db)
		return;
	repondre_reglage(c, db);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/meteo/iono/settings : {enabled, elevation_mask_deg?, kp_enabled?, kp_url?} */
void mh_h_c_seul_meteo_iono_reglage_regler(mh_ctx *c)
{
	int64_t id = 0;
	mh_db *db = entree(c, true, &id);
	if (!db)
		return;
	enum { ENABLED, MASK, KPE, KPU, NF };
	mh_field f[NF] = {[ENABLED] = {.name = "enabled", .type = MH_T_BOOL},
			  [MASK] = {.name = "elevation_mask_deg", .type = MH_T_OPT_F64},
			  [KPE] = {.name = "kp_enabled", .type = MH_T_OPT_BOOL},
			  [KPU] = {.name = "kp_url", .type = MH_T_OPT_STR}};
	if (mh_body_deny(c, "IonoSettings", f, NF) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	reglage_iono g;
	if (reglage(db, &g) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (f[MASK].present) {
		if (!isfinite(f[MASK].d) || f[MASK].d < 0 || f[MASK].d > 60) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "elevation_mask_deg : de 0 à 60 degrés", 0);
			goto out;
		}
		g.masque = f[MASK].d;
	}
	if (f[KPU].present) {
		if (f[KPU].len >= sizeof g.kp_url || memchr(f[KPU].s, 0, f[KPU].len) ||
		    (f[KPU].len > 0 && !mh_meteo_url_ok(f[KPU].s))) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "kp_url : adresse http:// ou https:// complète, sans identifiants ni fragment", 0);
			goto out;
		}
		snprintf(g.kp_url, sizeof g.kp_url, "%.*s", (int)f[KPU].len, f[KPU].s);
	}
	bool kp = f[KPE].present ? f[KPE].b : g.kp_actif;
	if (kp && !g.kp_url[0]) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "kp_url : à donner avant d'allumer l'indice Kp", 0);
		goto out;
	}
	char ids[32], ms[40];
	snprintf(ids, sizeof ids, "%" PRId64, id);
	snprintf(ms, sizeof ms, "%.17g", g.masque);
	const char *v[6] = {CLE, f[ENABLED].b ? "true" : "false", ms, kp ? "true" : "false", g.kp_url, ids};
	PGresult *r = mh_q(db,
			   "WITH n AS (SELECT jsonb_build_object('enabled', $2::bool, 'elevation_mask_deg', $3::float8,"
			   "       'kp_enabled', $4::bool, 'kp_url', $5::text) AS v),"
			   " o AS (SELECT value FROM settings WHERE key = $1),"
			   " w AS (INSERT INTO settings (key, value, updated_at) SELECT $1, v, now() FROM n"
			   "       ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()"
			   "       RETURNING 1)"
			   " INSERT INTO moderation_log (actor, action, target, details)"
			   " SELECT NULLIF($6::bigint, 0), 'meteo_iono', 'iono', n.v FROM n, w"
			   " WHERE (SELECT value FROM o) IS DISTINCT FROM n.v",
			   6, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	/* éteint : rien de gardé (ROTI des bases, cache du Kp) */
	if (ok && !f[ENABLED].b) {
		const char *vd[1] = {CLE_ROTI};
		r = mh_q(db, "DELETE FROM settings WHERE starts_with(key, $1)", 1, vd, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (ok && (!f[ENABLED].b || !kp)) {
		const char *vk[1] = {CLE_KP};
		r = mh_q(db, "DELETE FROM settings WHERE key = $1", 1, vk, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_info("météo : surveillance de l'ionosphère %s (Kp %s)", f[ENABLED].b ? "allumée" : "éteinte",
		f[ENABLED].b && kp ? "allumé" : "éteint");
	repondre_reglage(c, db);
out:
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/bases/{mp}/iono?hours=N */
void mh_h_c_seul_bases_iono(mh_ctx *c)
{
	mh_db *db = entree(c, false, nullptr);
	if (!db)
		return;
	mh_qfield q[2] = {{.name = "hours", .type = MH_Q_I64}, {.name = "detail", .type = MH_Q_BOOL}};
	size_t mpl;
	PGresult *r = nullptr;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_query(c, q, 2) != 0 || mh_nul_500(c, mp, mpl))
		goto out;
	int64_t heures = q[0].present ? q[0].i : 6;
	if (heures < 1 || heures > 24) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "hours : de 1 à 24", 0);
		goto out;
	}
	const char *vb[1] = {mp};
	r = mh_q(db, "SELECT 1 FROM bases WHERE mountpoint = $1", 1, vb, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		goto out;
	}
	if (PQntuples(r) != 1) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	PQclear(r);
	r = nullptr;
	reglage_iono g;
	if (reglage(db, &g) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	json_t *blocs = json_array();
	if (g.actif && blocs) {
		char hs[24];
		snprintf(hs, sizeof hs, "%" PRId64, heures);
		const char *v[4] = {CLE_ROTI, mp, hs, q[1].present && !q[1].b ? "false" : "true"};
		r = mh_q(db,
			 "SELECT (CASE WHEN $4::bool THEN e ELSE e - 'sats' END)::text"
			 " FROM settings, jsonb_array_elements(CASE WHEN jsonb_typeof(value) = 'array'"
			 " THEN value ELSE '[]'::jsonb END) WITH ORDINALITY AS x(e, o)"
			 " WHERE key = $1 || $2 AND jsonb_typeof(e) = 'object'"
			 " AND (e->>'t') ~ '^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z$'"
			 " AND (e->>'t')::timestamptz >= now() - make_interval(hours => $3::int)"
			 " ORDER BY o",
			 4, v, nullptr);
		if (!mh_db_ok(r)) {
			json_decref(blocs);
			mh_db_error(c, r);
			goto out;
		}
		for (int i = 0; i < PQntuples(r); i++) {
			json_t *e = json_loads(PQgetvalue(r, i, 0), 0, nullptr);
			if (json_is_object(e))
				(void)json_array_append_new(blocs, e);
			else
				json_decref(e);
		}
	}
	size_t nb = json_array_size(blocs);
	json_t *dernier = nb ? json_incref(json_array_get(blocs, nb - 1)) : json_null();
	json_t *doc = blocs ? json_pack("{s:b, s:f, s:s, s:I, s:s, s:o, s:o, s:s}", "enabled", g.actif,
					"elevation_mask_deg", g.masque, "mountpoint", mp, "hours", (json_int_t)heures, "unit",
					"TECU/min", "latest", dernier, "blocks", blocs, "note", NOTE_ROTI)
			    : nullptr;
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	PQclear(r);
	mh_qfields_free(q, 2);
	mh_db_release(c->app->db, db);
}

static int par_valeur(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

/* Base comptée dans le résumé : ni archivée ni en quarantaine (comme « qc_monitored », routes_bases.c). */
#define BASE_SUIVIE "b.state NOT IN ('archived', 'quarantine')"
/* Bloc « x.e » mesuré et lisible. Mode strict : un champ absent ou d'un autre type ne correspond pas. */
#define BLOC_MESURE                                                                                                    \
	"jsonb_path_exists(x.e, 'strict $ ? (@.n >= 1 && @.n <= 1000 && @.median >= 0 && @.max >= 0)')"            \
	" AND (x.e->>'t') ~ '^[0-9]{4}-(0[1-9]|1[0-2])-(0[1-9]|[12][0-9]|3[01])T([01][0-9]|2[0-3])(:[0-5][0-9]){2}Z$'"
#define FORMAT_T "'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'"

/* Heure du dernier bloc mesuré, toutes bases suivies, sur ce qui est gardé (24 h) : sert à ne pas dire
 * « aucune mesure encore » quand les mesures se sont arrêtées. Demandée seulement si le résumé est vide.
 * Rend -1 si la base de données refuse ; chaîne vide s'il n'y a jamais eu de mesure. */
static int derniere_mesure(mh_db *db, char out[24])
{
	const char *v[1] = {CLE_ROTI};
	PGresult *r = mh_q(db,
			   "WITH d AS MATERIALIZED (SELECT key, CASE WHEN jsonb_typeof(value) = 'array'"
			   "   THEN value ELSE '[]'::jsonb END AS v FROM settings WHERE starts_with(key, $1))"
			   " SELECT max((x.e->>'t') COLLATE \"C\") FROM d JOIN bases b ON d.key = $1 || b.mountpoint"
			   " CROSS JOIN LATERAL jsonb_array_elements(d.v) AS x(e)"
			   " WHERE " BASE_SUIVIE " AND " BLOC_MESURE
			   " AND (x.e->>'t') COLLATE \"C\" <= to_char(now() AT TIME ZONE 'UTC', " FORMAT_T ")",
			   1, v, nullptr);
	bool ok = mh_db_ok(r) && PQntuples(r) == 1;
	snprintf(out, 24, "%s", ok && !PQgetisnull(r, 0, 0) ? PQgetvalue(r, 0, 0) : "");
	PQclear(r);
	return ok ? 0 : -1;
}

/* GET /api/v1/meteo/iono/bases : lecture pure de « meteo:roti:<MP> », aucune requête sortante. Une base
 * sans mesure récente (ou dont les blocs gardés sont illisibles) est absente de la liste. */
void mh_h_c_seul_meteo_iono_bases(mh_ctx *c)
{
	mh_db *db = entree(c, false, nullptr);
	if (!db)
		return;
	PGresult *r = nullptr;
	double *med = nullptr;
	json_t *bases = nullptr;
	reglage_iono g;
	if (reglage(db, &g) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	bases = json_array();
	size_t nb = 0;
	double max = 0, pire_med = 0, pire_max = 0;
	const char *pire = nullptr;
	char dern[24] = "";
	if (g.actif) {
		char fs[16];
		snprintf(fs, sizeof fs, "%d", RESEAU_FENETRE_S);
		const char *v[2] = {CLE_ROTI, fs};
		/* AS MATERIALIZED : l'enregistrement de 24 h de chaque base est décompressé dans « d » seulement ;
		 * fondu dans la requête, il le serait de nouveau à chaque champ lu.
		 * Dernier bloc mesuré : un bloc sans satellite (valeurs nulles) ne cache pas le précédent.
		 * Heures comparées en texte (format fixe, UTC) : une date impossible ne fait pas échouer la lecture. */
		r = mh_q(db,
			 "WITH d AS MATERIALIZED (SELECT key, CASE WHEN jsonb_typeof(value) = 'array'"
			 "   THEN jsonb_path_query_array(value, '" RESEAU_BLOCS "') ELSE '[]'::jsonb END AS fin"
			 "   FROM settings WHERE starts_with(key, $1))"
			 " SELECT DISTINCT ON (b.mountpoint COLLATE \"C\")"
			 "  b.mountpoint, x.e->>'t', x.e->>'median', x.e->>'max', x.e->>'n'"
			 " FROM d JOIN bases b ON d.key = $1 || b.mountpoint"
			 " CROSS JOIN LATERAL jsonb_array_elements(d.fin) WITH ORDINALITY AS x(e, o)"
			 " WHERE " BASE_SUIVIE " AND " BLOC_MESURE
			 " AND (x.e->>'t') COLLATE \"C\" BETWEEN"
			 "  to_char((now() - make_interval(secs => $2::int)) AT TIME ZONE 'UTC', " FORMAT_T ")"
			 "  AND to_char(now() AT TIME ZONE 'UTC', " FORMAT_T ")"
			 " ORDER BY b.mountpoint COLLATE \"C\", x.o DESC",
			 2, v, nullptr);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			goto out;
		}
		int lignes = PQntuples(r);
		med = calloc((size_t)lignes + 1, sizeof *med);
		if (!med || !bases) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
		for (int i = 0; i < lignes; i++) {
			double m = strtod(PQgetvalue(r, i, 2), nullptr), x = strtod(PQgetvalue(r, i, 3), nullptr);
			double n = strtod(PQgetvalue(r, i, 4), nullptr);
			if (!isfinite(m) || m < 0 || !isfinite(x) || x < 0 || !(n >= 1 && n <= 1000))
				continue;
			const char *mp = PQgetvalue(r, i, 0);
			if (json_array_append_new(bases, json_pack("{s:s, s:s, s:f, s:f, s:I}", "mountpoint", mp, "last_block_utc",
								   PQgetvalue(r, i, 1), "median", m, "max", x, "n_sat",
								   (json_int_t)n)) != 0) {
				mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
				goto out;
			}
			med[nb++] = m;
			if (strcmp(PQgetvalue(r, i, 1), dern) > 0)
				snprintf(dern, sizeof dern, "%s", PQgetvalue(r, i, 1));
			if (x > max)
				max = x;
			if (!pire || m > pire_med || (m == pire_med && x > pire_max)) {
				pire = mp;
				pire_med = m;
				pire_max = x;
			}
		}
		qsort(med, nb, sizeof *med, par_valeur);
		if (!nb && derniere_mesure(db, dern) != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
	}
	json_t *reseau = nb ? json_pack("{s:f, s:f, s:s}", "median",
					nb % 2 ? med[nb / 2] : (med[nb / 2 - 1] + med[nb / 2]) / 2, "max", max, "worst", pire)
			    : json_pack("{s:n, s:n, s:n}", "median", "max", "worst");
	json_t *doc = json_pack("{s:b, s:f, s:s, s:i, s:O, s:o, s:o, s:s}", "enabled", g.actif, "mask_deg", g.masque, "unit",
				"TECU/min", "window_s", RESEAU_FENETRE_S, "bases", bases, "network", reseau,
				"last_measured_utc", dern[0] ? json_string(dern) : json_null(), "note", NOTE_RESEAU);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	json_decref(bases);
	free(med);
	PQclear(r);
	mh_db_release(c->app->db, db);
}

static void iso(int64_t t, char out[24])
{
	time_t tt = (time_t)t;
	struct tm tm;
	if (!gmtime_r(&tt, &tm) || !strftime(out, 24, "%Y-%m-%dT%H:%M:%SZ", &tm))
		snprintf(out, 24, "?");
}

/* Télécharge, lit et range le Kp (un seul à la fois ; les autres lecteurs servent le cache). */
static pthread_mutex_t kp_mu = PTHREAD_MUTEX_INITIALIZER;

static void kp_rafraichir(mh_db *db, const char *url)
{
	if (pthread_mutex_trylock(&kp_mu) != 0)
		return;
	/* relu sous le verrou : un autre fil vient peut-être de le faire */
	const char *vk[1] = {CLE_KP};
	PGresult *r = mh_q(db,
			   "SELECT 1 FROM settings WHERE key = $1 AND updated_at > now() - interval '900 seconds'",
			   1, vk, nullptr);
	bool frais = mh_db_ok(r) && PQntuples(r) == 1;
	PQclear(r);
	if (frais) {
		pthread_mutex_unlock(&kp_mu);
		return;
	}
	mh_buf corps;
	mh_buf_init(&corps, MH_KP_ENTREE_MAX);
	int status = 0;
	char err[200] = "";
	mh_kp_serie s = {0};
	if (mh_meteo_get(url, KP_DELAI_S, MH_KP_ENTREE_MAX, &status, &corps) != 0)
		snprintf(err, sizeof err, "produit injoignable (délai, adresse, ou plus de 8 Mio)");
	else if (status != 200)
		snprintf(err, sizeof err, "le serveur du produit a répondu %d", status);
	else if (mh_kp_lire(corps.data ? corps.data : "", corps.len, &s, err, sizeof err) != 0 && !err[0])
		snprintf(err, sizeof err, "produit illisible");
	mh_buf_free(&corps);
	json_t *serie = json_array();
	if (!err[0] && serie && s.n) {
		int64_t depuis = s.p[s.n - 1].t - KP_GARDE_S;
		for (size_t i = 0; i < s.n; i++)
			if (s.p[i].t >= depuis)
				(void)json_array_append_new(serie, json_pack("[I, f]", (json_int_t)s.p[i].t, s.p[i].kp));
	}
	mh_kp_liberer(&s);
	/* en cas d'échec, la série précédente est gardée avec le motif */
	json_t *doc = json_pack("{s:I, s:o, s:o}", "fetched_at", (json_int_t)time(nullptr), "error",
				err[0] ? json_string(err) : json_null(), "series", serie ? serie : json_array());
	char *txt = doc ? json_dumps(doc, JSON_COMPACT) : nullptr;
	json_decref(doc);
	if (txt) {
		const char *v[3] = {CLE_KP, txt, err[0] ? "1" : "0"};
		r = mh_q(db,
			 "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())"
			 " ON CONFLICT (key) DO UPDATE SET updated_at = now(), value = CASE WHEN $3 = '1'"
			 "   THEN jsonb_set(EXCLUDED.value, '{series}', COALESCE(settings.value->'series', '[]'::jsonb))"
			 "   ELSE EXCLUDED.value END",
			 3, v, nullptr);
		if (!mh_db_ok(r))
			mh_warn("météo : cache du Kp non rangé");
		PQclear(r);
		free(txt);
	}
	if (err[0])
		mh_warn("météo : indice Kp non relu (%s)", err);
	pthread_mutex_unlock(&kp_mu);
}

/* GET /api/v1/meteo/kp */
void mh_h_c_seul_meteo_kp(mh_ctx *c)
{
	mh_db *db = entree(c, false, nullptr);
	if (!db)
		return;
	reglage_iono g;
	if (reglage(db, &g) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	bool actif = g.actif && g.kp_actif;
	json_t *doc = json_pack("{s:b, s:s, s:s, s:n, s:n, s:n, s:[], s:s}", "enabled", actif, "source", "NOAA SWPC",
				"unit", "Kp", "latest", "fetched_at", "error", "series", "note", NOTE_KP);
	if (!doc) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (actif) {
		const char *vk[1] = {CLE_KP};
		PGresult *r = mh_q(db,
				   "SELECT 1 FROM settings WHERE key = $1 AND updated_at > now() - interval '900 seconds'",
				   1, vk, nullptr);
		bool frais = mh_db_ok(r) && PQntuples(r) == 1;
		PQclear(r);
		if (!frais)
			kp_rafraichir(db, g.kp_url);
		r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, vk, nullptr);
		json_t *cache = mh_db_ok(r) && PQntuples(r) == 1 ? json_loads(PQgetvalue(r, 0, 0), 0, nullptr) : nullptr;
		PQclear(r);
		json_t *se = json_object_get(cache, "series"), *fa = json_object_get(cache, "fetched_at"),
		       *er = json_object_get(cache, "error");
		if (json_is_integer(fa)) {
			char t[24];
			iso(json_integer_value(fa), t);
			(void)json_object_set_new(doc, "fetched_at", json_string(t));
		}
		if (json_is_string(er))
			(void)json_object_set(doc, "error", er);
		json_t *out = json_object_get(doc, "series");
		size_t i;
		json_t *p;
		json_array_foreach(se, i, p)
		{
			json_t *pt = json_array_get(p, 0), *pk = json_array_get(p, 1);
			if (!json_is_integer(pt) || !json_is_number(pk))
				continue;
			char t[24];
			iso(json_integer_value(pt), t);
			double kp = json_number_value(pk);
			(void)json_array_append_new(out, json_pack("{s:s, s:f, s:i}", "t", t, "kp", kp, "g_scale",
								 mh_kp_echelle_g(kp)));
		}
		size_t n = json_array_size(out);
		if (n)
			(void)json_object_set(doc, "latest", json_array_get(out, n - 1));
		json_decref(cache);
	}
	mh_resp_json(c, 200, doc);
out:
	mh_db_release(c->app->db, db);
}
