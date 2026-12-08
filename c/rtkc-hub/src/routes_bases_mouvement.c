/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mouvement des bases, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond
 * 404). Décision D7 du propriétaire du 16/12/2026 ; protocole gelé
 * docs/hub-c/mouvement-bases-protocole.md.
 *
 *   GET /api/v1/bases-motion[?mountpoint=CODE]   tout compte connecté (un propriétaire : ses bases)
 *
 * Source : positions journalières des bases (base_position_daily : médiane par base et par jour UTC
 * terminé, 12 lignes au moins, résumée de base_ppp par la purge horaire, gardée de 120 à 3 650
 * jours, 1 095 par défaut ; décision du propriétaire du 16/12/2026), complétées par les jours de
 * base_ppp pas encore résumés, chacun une seule fois. Rien n'est écrit ici. Le calcul (mouvement.h) porte sur toutes les bases non archivées (les voisines d'une base
 * peuvent appartenir à d'autres) ; il est gardé en mémoire une heure au plus, et refait dès que le
 * jour UTC, la liste des bases, leur situation ou les positions journalières résumées changent. Plaque : pays de la position médiane
 * d'après les fonds de carte du hub (geo/monde.json).
 */
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bases_region.h"
#include "comptes.h"
#include "conservation_db.h"
#include "db.h"
#include "mouvement.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases_regles.h"
#include "statics_carte.h"

#include "mh_common.h"

enum { CACHE_S = 3600 };

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static json_t *cache;      /* {mp: item} */
static char *cache_cle;    /* jour UTC et liste des bases (code, situation) */
static time_t cache_at;
static char cache_quand[32];

/* Fonds de carte : monde.json, lu une fois (contenu fixé pour la vie du programme). */
static json_t *monde;
static bool monde_lu;

static const char *pays_de(double lat, double lon)
{
	if (!monde_lu) {
		monde_lu = true;
		const mh_carte_file *f = mh_carte_find(MH_CARTE_GEO, "monde.json", strlen("monde.json"));
		monde = f ? mh_geo_lire(f->data, f->len) : nullptr;
	}
	const json_t *p = monde ? mh_geo_trouver(monde, lon, lat) : nullptr;
	return p ? json_string_value(json_object_get(p, "id")) : nullptr;
}

static void date_jour(double jour, char out[16])
{
	time_t t = (time_t)(jour * 86400.0);
	struct tm tm;
	if (!isfinite(jour) || !gmtime_r(&t, &tm) || strftime(out, 16, "%Y-%m-%d", &tm) == 0)
		out[0] = 0;
}

static json_t *reel(double v, int dec)
{
	if (!isfinite(v))
		return json_null();
	double k = pow(10.0, dec);
	return json_real(round(v * k) / k);
}

static json_t *verdict(const mh_mv_verdict *r)
{
	return json_pack("{s:s, s:o, s:o, s:o, s:o, s:o, s:o, s:o}", "status", mh_mv_etat_texte(r->etat), "reason",
			 r->raison ? json_string(r->raison) : json_null(), "deviation_mm_yr", reel(r->ecart, 2),
			 "sigma_mm_yr", reel(r->sigma, 2), "de_mm_yr", reel(r->de, 2), "dn_mm_yr", reel(r->dn, 2),
			 "reference_ve_mm_yr", reel(r->ref_e, 2), "reference_vn_mm_yr", reel(r->ref_n, 2));
}

static json_t *item(const char *mp, const mh_mv_base *b, int plaque)
{
	const mh_mv_vitesse *v = &b->v;
	char d0[16] = "", d1[16] = "";
	if (v->estimee) {
		date_jour(v->premier, d0);
		date_jour(v->dernier, d1);
	}
	json_t *it = json_pack(
	    "{s:s, s:s, s:o, s:o, s:i, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:i, s:i, s:o, s:o, s:o, s:o, s:o}", "mountpoint",
	    mp, "status", mh_mv_etat_texte(b->etat), "reason", b->raison ? json_string(b->raison) : json_null(),
	    "comparison", b->comparaison ? json_string(b->comparaison) : json_null(), "neighbours", b->voisines,
	    "plate", plaque >= 0 ? json_string(mh_mv_plaques[plaque]) : json_null(), "speed_mm_yr",
	    v->estimee ? reel(hypot(v->ve, v->vn), 2) : json_null(), "ve_mm_yr", v->estimee ? reel(v->ve, 2) : json_null(),
	    "vn_mm_yr", v->estimee ? reel(v->vn, 2) : json_null(), "sigma_e_mm_yr",
	    v->estimee ? reel(MH_MV_K_BRUIT * v->sig_e, 2) : json_null(), "sigma_n_mm_yr",
	    v->estimee ? reel(MH_MV_K_BRUIT * v->sig_n, 2) : json_null(), "span_days",
	    v->estimee ? reel(v->duree_j, 0) : json_null(), "days", v->jours, "rejected_days", v->ecartes, "first_day",
	    d0[0] ? json_string(d0) : json_null(), "last_day", d1[0] ? json_string(d1) : json_null(), "result",
	    b->comparaison ? verdict(&b->principal) : json_null(), "plate_result",
	    b->a_plaque ? verdict(&b->plaque_v) : json_null(), "mobile", json_boolean(b->mobile));
	return it;
}

/* Calcule tout : {mp: item}. Rend nul en cas d'erreur (err rempli). */
static json_t *calculer(mh_db *db, PGresult *rb, mh_buf *err)
{
	int nb = PQntuples(rb);
	mh_mv_base *b = calloc((size_t)(nb ? nb : 1), sizeof *b);
	int *plaque = calloc((size_t)(nb ? nb : 1), sizeof *plaque);
	mh_mv_point *pts = nullptr;
	json_t *out = nullptr;
	PGresult *r = nullptr;
	if (!b || !plaque) {
		mh_buf_puts(err, "mémoire");
		goto fin;
	}
	for (int i = 0; i < nb; i++) {
		b[i].plaque = -1;
		b[i].mobile = !PQgetisnull(rb, i, 1) && !strcmp(PQgetvalue(rb, i, 1), "mobile");
		b[i].v.raison = "aucune_position";
	}
	/* Jours résumés (base_position_daily, remplie par la purge horaire avant la purge du détail),
	 * puis jours de base_ppp pas encore résumés : chaque jour une seule fois. Même règle des deux
	 * côtés (conservation_db.c) : le résultat ne dépend pas de ce qui est déjà résumé. */
	r = mh_q(db,
		 "WITH resumes AS (\n"
		 "  SELECT mountpoint, (day - DATE '1970-01-01')::bigint AS jour, x, y, z\n"
		 "    FROM base_position_daily\n"
		 "   WHERE day < (now() AT TIME ZONE 'UTC')::date\n"
		 "), detail AS (\n"
		 "  SELECT mountpoint, floor(extract(epoch FROM at) / 86400)::bigint AS jour,\n"
		 "         percentile_cont(0.5) WITHIN GROUP (ORDER BY x) AS x, percentile_cont(0.5) WITHIN GROUP (ORDER BY y) AS y,\n"
		 "         percentile_cont(0.5) WITHIN GROUP (ORDER BY z) AS z\n"
		 "    FROM base_ppp\n"
		 "   WHERE x IS NOT NULL AND y IS NOT NULL AND z IS NOT NULL\n"
		 "     AND sqrt(x * x + y * y + z * z) BETWEEN 6300000 AND 6400000\n"
		 "     AND at < (date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC')\n"
		 "   GROUP BY 1, 2 HAVING count(*) >= 12\n"
		 ")\n"
		 "SELECT mountpoint, jour, x, y, z FROM resumes\n"
		 "UNION ALL\n"
		 "SELECT d.mountpoint, d.jour, d.x, d.y, d.z FROM detail d\n"
		 " WHERE NOT EXISTS (SELECT 1 FROM resumes s WHERE s.mountpoint = d.mountpoint AND s.jour = d.jour)\n"
		 " ORDER BY 1, 2",
		 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_buf_puts(err, "lecture des positions des bases");
		goto fin;
	}
	int nr = PQntuples(r);
	pts = malloc((size_t)(nr ? nr : 1) * sizeof *pts);
	if (!pts) {
		mh_buf_puts(err, "mémoire");
		goto fin;
	}
	for (int i = 0; i < nr;) {
		int j = i;
		while (j < nr && !strcmp(PQgetvalue(r, j, 0), PQgetvalue(r, i, 0)))
			j++;
		int k = -1;
		for (int q = 0; q < nb && k < 0; q++)
			if (!strcmp(PQgetvalue(rb, q, 0), PQgetvalue(r, i, 0)))
				k = q;
		if (k >= 0) {
			size_t n = 0;
			for (int q = i; q < j; q++)
				pts[n++] = (mh_mv_point){strtod(PQgetvalue(r, q, 1), nullptr), strtod(PQgetvalue(r, q, 2), nullptr),
							 strtod(PQgetvalue(r, q, 3), nullptr), strtod(PQgetvalue(r, q, 4), nullptr)};
			if (mh_mv_estimer(pts, n, &b[k].v) != 0) {
				mh_buf_puts(err, "mémoire");
				goto fin;
			}
			if (b[k].v.estimee) {
				const char *iso = pays_de(b[k].v.lat, b[k].v.lon);
				b[k].plaque = mh_mv_plaque_pays(iso, b[k].v.lat, b[k].v.lon);
			}
		}
		i = j;
	}
	for (int i = 0; i < nb; i++)
		plaque[i] = b[i].plaque;
	if (mh_mv_evaluer(b, (size_t)nb) != 0) {
		mh_buf_puts(err, "mémoire");
		goto fin;
	}
	out = json_object();
	for (int i = 0; out && i < nb; i++) {
		json_t *it = item(PQgetvalue(rb, i, 0), &b[i], plaque[i]);
		if (!it || json_object_set_new(out, PQgetvalue(rb, i, 0), it) != 0) {
			json_decref(out);
			out = nullptr;
		}
	}
	if (!out)
		mh_buf_puts(err, "mémoire");
fin:
	PQclear(r);
	free(pts);
	free(plaque);
	free(b);
	return out;
}

/* Bases non archivées (code, situation, propriétaire, jour UTC, résumé des positions journalières). */
static PGresult *requete_bases(mh_db *db)
{
	return mh_q(db,
		    "SELECT b.mountpoint, s.situation, b.owner_id, to_char(now() AT TIME ZONE 'UTC', 'YYYY-MM-DD'),\n"
		    "       (SELECT count(*) || ':' || coalesce(min(day)::text, '') || ':' || coalesce(max(day)::text, '')\n"
		    "          FROM base_position_daily)\n"
		    "  FROM bases b LEFT JOIN base_situation s ON s.mountpoint = b.mountpoint\n"
		    " WHERE b.state <> 'archived' ORDER BY b.mountpoint",
		    0, nullptr, nullptr);
}

/* Refait le calcul s'il est trop vieux ou si ses entrées ont changé ; verrou `mu` tenu. */
static void rafraichir_verrou(mh_db *db, PGresult *rb, mh_buf *err)
{
	int nb = PQntuples(rb);
	mh_buf cle;
	mh_buf_init(&cle, 0);
	mh_buf_puts(&cle, nb ? PQgetvalue(rb, 0, 3) : "-");
	mh_buf_putf(&cle, "|%s", nb ? PQgetvalue(rb, 0, 4) : "-");
	for (int i = 0; i < nb; i++)
		mh_buf_putf(&cle, "|%s:%s", PQgetvalue(rb, i, 0), PQgetisnull(rb, i, 1) ? "" : PQgetvalue(rb, i, 1));
	time_t now = time(nullptr);
	if (!cache || !cache_cle || !cle.data || strcmp(cache_cle, cle.data) || now - cache_at >= CACHE_S || now < cache_at) {
		json_t *nouveau = calculer(db, rb, err);
		if (nouveau) {
			json_decref(cache);
			free(cache_cle);
			cache = nouveau;
			cache_cle = cle.data ? strdup(cle.data) : nullptr;
			cache_at = now;
			struct tm tm;
			if (!gmtime_r(&now, &tm) || strftime(cache_quand, sizeof cache_quand, "%Y-%m-%dT%H:%M:%SZ", &tm) == 0)
				cache_quand[0] = 0;
		}
	}
	mh_buf_free(&cle);
}

json_t *mh_bases_mouvement_copie(mh_db *db, mh_buf *err)
{
	PGresult *rb = requete_bases(db);
	if (!mh_db_ok(rb)) {
		mh_buf_puts(err, rb ? PQresultErrorMessage(rb) : "base injoignable");
		PQclear(rb);
		return nullptr;
	}
	pthread_mutex_lock(&mu);
	rafraichir_verrou(db, rb, err);
	json_t *copie = cache ? json_deep_copy(cache) : nullptr;
	pthread_mutex_unlock(&mu);
	PQclear(rb);
	if (!copie && !err->len)
		mh_buf_puts(err, "mémoire");
	return copie;
}

/* GET /api/v1/bases-motion */
void mh_h_c_seul_bases_motion(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[1] = {{.name = "mountpoint", .type = MH_Q_STR}};
	mh_buf err;
	mh_buf_init(&err, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 1) != 0)
		goto done;
	if (q[0].present && mh_nul_500(c, q[0].s, q[0].len))
		goto done;
	PGresult *rb = requete_bases(db);
	if (!mh_db_ok(rb)) {
		mh_db_error(c, rb);
		PQclear(rb);
		goto done;
	}
	int nb = PQntuples(rb);
	mh_conservation cons = {0};
	int32_t reglage = 0;
	bool illisible = false;
	char cerr[128];
	bool cons_ok = mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reglage, &illisible, cerr, sizeof cerr) == 0;
	int32_t jours_pos = 0;
	bool pos_regle = false, pos_illisible = false;
	bool pos_ok = mh_db_positions_bases(db, &jours_pos, &pos_regle, &pos_illisible, cerr, sizeof cerr) == 0;
	pthread_mutex_lock(&mu);
	rafraichir_verrou(db, rb, &err);
	json_t *doc = nullptr;
	if (cache) {
		json_t *items = json_array();
		long n_comme_v = 0, n_comme_p = 0, n_autre = 0, n_mobile = 0, n_non = 0;
		for (int i = 0; items && i < nb; i++) {
			const char *mp = PQgetvalue(rb, i, 0);
			if (u.role == MH_ROLE_OWNER &&
			    (PQgetisnull(rb, i, 2) || strtoll(PQgetvalue(rb, i, 2), nullptr, 10) != u.id))
				continue;
			if (q[0].present && (strlen(mp) != q[0].len || memcmp(mp, q[0].s, q[0].len)))
				continue;
			json_t *it = json_object_get(cache, mp);
			if (!it)
				continue;
			const char *st = json_string_value(json_object_get(it, "status"));
			const char *cp = json_string_value(json_object_get(it, "comparison"));
			if (json_is_true(json_object_get(it, "mobile")))
				n_mobile++;
			else if (st && !strcmp(st, "autrement"))
				n_autre++;
			else if (st && !strcmp(st, "comme") && cp && !strcmp(cp, "voisines"))
				n_comme_v++;
			else if (st && !strcmp(st, "comme"))
				n_comme_p++;
			else
				n_non++;
			if (json_array_append(items, it) != 0) {
				json_decref(items);
				items = nullptr;
			}
		}
		doc = items ? json_pack("{s:s, s:o, s:o, s:s, s:{s:i, s:i, s:f, s:i, s:f, s:f, s:f, s:f, s:f}, s:{s:i, s:i, s:i, s:i, s:i}, s:o}",
					"computed_at", cache_quand, "series_days",
					cons_ok && cons.series > 0 ? json_integer(cons.series) : json_null(), "daily_positions_days",
					pos_ok ? json_integer(jours_pos) : json_null(), "model",
					"ITRF2014-PMM", "thresholds", "min_span_days", (int)MH_MV_DUREE_MIN_J, "min_days",
					MH_MV_JOURS_MIN, "neighbours_km", MH_MV_VOISINES_KM, "min_neighbours",
					MH_MV_VOISINES_MIN, "sigma_factor", MH_MV_K_BRUIT, "deviation_sigmas",
					MH_MV_SEUIL_SIGMA, "deviation_floor_mm_yr", MH_MV_SEUIL_MM_AN, "sigma_max_mm_yr",
					MH_MV_SIGMA_MAX, "model_sigma_mm_yr", MH_MV_SIGMA_MODELE, "counts", "like_neighbours",
					(int)n_comme_v, "like_plate", (int)n_comme_p, "otherwise", (int)n_autre, "mobile",
					(int)n_mobile, "not_measured", (int)n_non, "items", items)
			    : nullptr;
	}
	pthread_mutex_unlock(&mu);
	PQclear(rb);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, err.data ? err.data : "mémoire", 0);
done:
	mh_qfields_free(q, 1);
	mh_user_free(&u);
out:
	mh_buf_free(&err);
	mh_db_release(c->app->db, db);
}
