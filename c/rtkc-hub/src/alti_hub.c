/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Altimétrie dans le hub : voir alti_hub.h. */
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "alti_hub.h"
#include "meteo_alt.h"
#include "bases_region.h"
#include "statics_carte.h"

/* ------------------------------------------------------------------ réglages */

int mh_alti_reglages(mh_db *db, mh_alt_reglages *r)
{
	mh_alt_defaut(r);
	const char *v[1] = {MH_ALTI_CLE};
	PGresult *q = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(q)) {
		out = 0;
		if (PQntuples(q) > 0 && !PQgetisnull(q, 0, 0)) {
			const char *s = PQgetvalue(q, 0, 0);
			out = mh_alt_lire(s, (size_t)PQgetlength(q, 0, 0), r) == 0 ? 1 : -3;
		}
	}
	PQclear(q);
	return out;
}

/* ------------------------------------------------------------------ grilles ouvertes */

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static bool pret;
static mh_alt_reglages courant;
static mh_gd_cache gd;
static mh_rel_cache rel;
/* Fond de carte des pays (monde.json), lu une fois. */
static bool monde_lu;
static json_t *monde;

static int64_t secondes(void)
{
	struct timespec t;
	return clock_gettime(CLOCK_MONOTONIC, &t) == 0 ? (int64_t)t.tv_sec : 0;
}

static bool joindre(char *out, size_t n, const char *racine, const char *sous)
{
	if (!racine)
		return false;
	int k = snprintf(out, n, "%s/%s", racine, sous);
	return k > 0 && (size_t)k < n;
}

/* Dossier de chaque source : racine + sous-dossier (SRTM : MH_SRTM_DIR d'abord). */
static void dossiers(const mh_app *app, const mh_alt_reglages *r, char geo[MH_GD_DOSSIER_MAX],
		     char d[MH_REL_N][MH_REL_DOSSIER_MAX])
{
	const char *racine = app->cfg.alti_dir;
	if (!joindre(geo, MH_GD_DOSSIER_MAX, racine, r->dossiers[MH_ALT_D_GEOIDE]))
		geo[0] = '\0';
	static const int src[MH_REL_N] = {[MH_REL_IGN] = MH_ALT_D_IGN, [MH_REL_GLO30] = MH_ALT_D_GLO30,
					  [MH_REL_GLO90] = MH_ALT_D_GLO90, [MH_REL_SRTM] = MH_ALT_D_SRTM};
	d[MH_REL_AUTO][0] = '\0';
	for (int s = 1; s < MH_REL_N; s++)
		if (!joindre(d[s], MH_REL_DOSSIER_MAX, racine, r->dossiers[src[s]]))
			d[s][0] = '\0';
	if (app->cfg.srtm_dir)
		snprintf(d[MH_REL_SRTM], MH_REL_DOSSIER_MAX, "%s", app->cfg.srtm_dir);
}

/* Verrou tenu. */
static void preparer(const mh_app *app, const mh_alt_reglages *r)
{
	if (pret && mh_alt_egal(&courant, r))
		return;
	if (pret) {
		mh_gd_vider(&gd);
		mh_rel_vider(&rel);
	}
	char geo[MH_GD_DOSSIER_MAX], d[MH_REL_N][MH_REL_DOSSIER_MAX];
	dossiers(app, r, geo, d);
	mh_gd_init(&gd, geo[0] ? geo : nullptr, r->perso[0] ? r->perso : nullptr);
	const char *p[MH_REL_N];
	for (int s = 0; s < MH_REL_N; s++)
		p[s] = d[s][0] ? d[s] : nullptr;
	mh_rel_init(&rel, p);
	courant = *r;
	pret = true;
}

void mh_alti_vider(void)
{
	pthread_mutex_lock(&mu);
	if (pret) {
		mh_gd_vider(&gd);
		mh_rel_vider(&rel);
	}
	pthread_mutex_unlock(&mu);
}

/* Pays du point d'après monde.json (verrou tenu). */
static const char *pays(double lat, double lon, void *arg)
{
	(void)arg;
	if (!monde_lu) {
		monde_lu = true;
		const mh_carte_file *f = mh_carte_find(MH_CARTE_GEO, "monde.json", strlen("monde.json"));
		monde = f ? mh_geo_lire(f->data, f->len) : nullptr;
	}
	const json_t *p = monde ? mh_geo_trouver(monde, lon, lat) : nullptr;
	return p ? json_string_value(json_object_get(p, "id")) : nullptr;
}

/* ------------------------------------------------------------------ altitude d'une base */

void mh_alti_base_calc(const mh_app *app, const mh_alt_reglages *r, double lat, double lon, double h,
		       mh_alti_base *out)
{
	*out = (mh_alti_base){.raison = "eteint", .modele = -1};
	if (!r->geoide_actif)
		return;
	if (!isfinite(lat) || !isfinite(lon) || !isfinite(h)) {
		out->raison = "position";
		return;
	}
	pthread_mutex_lock(&mu);
	preparer(app, r);
	double n = 0.0;
	mh_gd_id id = r->geoide == MH_GD_AUTO ? MH_GD_EGM2008 : (mh_gd_id)r->geoide;
	mh_gd_etat e = r->geoide == MH_GD_AUTO ? mh_gd_auto(&gd, lat, lon, pays, nullptr, secondes(), &n, &id)
					       : mh_gd_ondulation(&gd, id, lat, lon, secondes(), &n);
	pthread_mutex_unlock(&mu);
	out->modele = (int)id;
	if (e != MH_GD_OK) {
		out->raison = mh_gd_raison(e);
		return;
	}
	out->ok = true;
	out->raison = nullptr;
	out->n = n;
	out->h = round((h - n) * 1000.0) / 1000.0;
}

/* ------------------------------------------------------------------ correction d'altitude des valeurs météo */

void mh_alti_meteo(const mh_app *app, const mh_alt_reglages *r, const mh_malt_reglage *g, const mh_meteo_obs *in,
		   double lat_cell, double lon_cell, double lat, double lon, double h_ell, mh_meteo_obs *out,
		   mh_malt_corr *qp, mh_malt_corr *qt)
{
	*out = *in;
	*qp = (mh_malt_corr){.etat = MH_MALT_E_GEOIDE};
	*qt = *qp;
	if (!r->geoide_actif || !isfinite(h_ell))
		return;
	pthread_mutex_lock(&mu);
	preparer(app, r);
	int64_t t = secondes();
	double ha = 0.0, hs = 0.0;
	mh_gd_id id = MH_GD_EGM2008;
	mh_malt_origine orig = MH_MALT_ORIG_SOURCE;
	mh_malt_etat e = mh_malt_antenne(&gd, r->geoide, pays, nullptr, lat, lon, h_ell, t, &ha, &id, nullptr);
	mh_malt_etat es = e == MH_MALT_OK ? mh_malt_h_source(in, &rel, lat_cell, lon_cell, t, &hs, &orig, nullptr) : e;
	pthread_mutex_unlock(&mu);
	if (e != MH_MALT_OK || es != MH_MALT_OK) {
		qp->etat = qt->etat = e != MH_MALT_OK ? e : es;
		return;
	}
	(void)mh_malt_corriger_obs(g, in, hs, orig, ha, out, qp, qt);
	if (id >= 0 && id < MH_GD_N) {
		snprintf(qp->geoide, sizeof qp->geoide, "%s", mh_gd_modeles[id].id);
		snprintf(qt->geoide, sizeof qt->geoide, "%s", mh_gd_modeles[id].id);
	}
}

/* ------------------------------------------------------------------ hauteur d'un rover */

static const char *raison_geoide(mh_gd_etat e)
{
	switch (e) {
	case MH_GD_E_POSITION:
		return "geoide_position";
	case MH_GD_E_DOSSIER:
		return "geoide_dossier_absent";
	case MH_GD_E_ABSENTE:
		return "geoide_grille_absente";
	case MH_GD_E_HORS:
		return "geoide_hors_grille";
	case MH_GD_E_VIDE:
		return "geoide_point_vide";
	default:
		return "geoide_grille_illisible";
	}
}

void mh_alti_agl_calc(const mh_app *app, const mh_alt_reglages *r, double lat, double lon, bool mer, double alt,
		      bool a_sep, double sep, mh_alti_agl *out)
{
	*out = (mh_alti_agl){.manque = -1};
	pthread_mutex_lock(&mu);
	preparer(app, r);
	int64_t t = secondes();
	mh_rel_sol s;
	mh_rel_etat e = mh_rel_altitude(&rel, (mh_rel_source)r->relief, lat, lon, mer, t, &s);
	if (e != MH_REL_OK) {
		pthread_mutex_unlock(&mu);
		out->raison = mh_rel_raison(e);
		return;
	}
	out->source = s.source;
	out->datum = s.datum;
	out->negatif = s.negatif;
	out->sol = s.h;
	mh_alt_plan p;
	mh_alt_planifier(r->rover, a_sep, sep, s.datum, &p);
	out->base = p.base;
	out->note = p.note;
	double ns = 0.0, nr = 0.0;
	mh_gd_etat g = MH_GD_OK;
	if (p.geoide_sol) {
		g = mh_gd_ondulation(&gd, p.modele_sol, lat, lon, t, &ns);
		if (g != MH_GD_OK)
			out->manque = (int)p.modele_sol;
	}
	if (g == MH_GD_OK && p.geoide_rover) {
		g = mh_gd_ondulation(&gd, p.modele_rover, lat, lon, t, &nr);
		if (g != MH_GD_OK)
			out->manque = (int)p.modele_rover;
	}
	pthread_mutex_unlock(&mu);
	if (g != MH_GD_OK) {
		out->raison = raison_geoide(g);
		return;
	}
	out->a_n_sol = p.geoide_sol;
	out->n_sol = ns;
	out->agl = mh_alt_hauteur(&p, alt, sep, s.h, ns, nr);
	out->ok = isfinite(out->agl);
	out->raison = out->ok ? nullptr : "position";
}

/* ------------------------------------------------------------------ état pour le back-office */

static bool ajouter_credit(json_t *credits, const char *c)
{
	size_t i;
	json_t *v;
	json_array_foreach(credits, i, v)
	if (!strcmp(json_string_value(v), c))
		return true;
	return json_array_append_new(credits, json_string(c)) == 0;
}

json_t *mh_alti_etat(const mh_app *app, const mh_alt_reglages *r, bool agl, bool admin)
{
	json_t *modeles = json_array(), *sources = json_array(), *credits = json_array();
	if (!modeles || !sources || !credits)
		goto mem;
	pthread_mutex_lock(&mu);
	preparer(app, r);
	int64_t t = secondes();
	bool present[MH_GD_N];
	for (int i = 0; i < MH_GD_N; i++) {
		const mh_gd_modele *m = &mh_gd_modeles[i];
		int64_t taille = 0;
		present[i] = mh_gd_present(&gd, (mh_gd_id)i, &taille);
		const char *f = i == MH_GD_PERSO ? (r->perso[0] ? r->perso : nullptr) : m->fichier;
		json_t *x = json_pack("{s:s, s:s, s:s, s:s, s:s, s:s, s:o, s:b, s:o, s:b}", "id", m->id, "name", m->nom,
				      "zone", m->zone, "height_system", m->altitude, "licence", m->licence, "credit",
				      m->credit, "file", f ? json_string(f) : json_null(), "present", present[i], "size",
				      present[i] ? json_integer((json_int_t)taille) : json_null(), "auto",
				      m->lat_min <= m->lat_max);
		if (!x || json_array_append_new(modeles, x) != 0) {
			pthread_mutex_unlock(&mu);
			goto mem;
		}
	}
	long tuiles[MH_REL_N] = {0};
	for (int s = 1; s < MH_REL_N; s++) {
		const mh_rel_info *ri = &mh_rel_infos[s];
		tuiles[s] = mh_rel_compter(&rel, (mh_rel_source)s, t);
		json_t *x = json_pack("{s:s, s:s, s:s, s:s, s:s, s:b, s:o, s:o}", "id", ri->id, "name", ri->nom, "model",
				      ri->modele, "licence", ri->licence, "credit", ri->credit, "dir_configured",
				      rel.a_dossier[s], "dir",
				      rel.a_dossier[s] && admin ? json_string(rel.dossier[s]) : json_null(), "tiles",
				      tuiles[s] >= 0 ? json_integer(tuiles[s]) : json_null());
		if (!x || json_array_append_new(sources, x) != 0) {
			pthread_mutex_unlock(&mu);
			goto mem;
		}
	}
	size_t ecartees = rel.ign_ecartees;
	json_t *dgeo = gd.a_dossier && admin ? json_string(gd.dossier) : json_null();
	bool a_geo = gd.a_dossier;
	pthread_mutex_unlock(&mu);
	/* Crédits des modèles actifs : géoïde des bases (s'il est allumé), sources du relief qui ont
	 * des dalles (si la hauteur des rovers est allumée), et les géoïdes que le relief demande. */
	bool ok = true;
	if (r->geoide_actif) {
		if (r->geoide == MH_GD_AUTO) {
			for (int i = 0; i < MH_GD_N && ok; i++)
				if (present[i] && mh_gd_modeles[i].lat_min <= mh_gd_modeles[i].lat_max)
					ok = ajouter_credit(credits, mh_gd_modeles[i].credit);
		} else
			ok = ajouter_credit(credits, mh_gd_modeles[r->geoide].credit);
	}
	if (agl)
		for (int s = 1; s < MH_REL_N && ok; s++)
			if ((r->relief == MH_REL_AUTO || r->relief == s) && tuiles[s] > 0) {
				ok = ajouter_credit(credits, mh_rel_infos[s].credit);
				/* Géoïde du relief (RAF20 pour l'IGN, EGM2008 pour Copernicus, EGM96 pour SRTM) : lu
				 * dès que la GGA donne la séparation du géoïde, ou selon rover_geoid. */
				mh_gd_id g = s == MH_REL_IGN ? MH_GD_RAF20 : s == MH_REL_SRTM ? MH_GD_EGM96 : MH_GD_EGM2008;
				if (ok && present[g])
					ok = ajouter_credit(credits, mh_gd_modeles[g].credit);
			}
	if (!ok) {
		json_decref(dgeo);
		goto mem;
	}
	json_t *rg = json_array();
	for (int i = 0; rg && i < MH_RG_N; i++)
		if (json_array_append_new(rg, json_string(mh_rover_geoide_ids[i])) != 0) {
			json_decref(rg);
			rg = nullptr;
		}
	json_t *dossier_racine = app->cfg.alti_dir && admin ? json_string(app->cfg.alti_dir) : json_null();
	return json_pack("{s:o, s:o, s:o, s:b, s:o, s:b, s:b, s:o, s:o, s:I}", "geoid_models", modeles, "relief_sources",
			 sources, "credits", credits, "root_configured", app->cfg.alti_dir != nullptr, "root",
			 dossier_racine, "srtm_dir_from_env", app->cfg.srtm_dir != nullptr, "geoid_dir_configured", a_geo,
			 "geoid_dir", dgeo, "rover_geoid_choices", rg ? rg : json_null(), "ign_tiles_ignored",
			 (json_int_t)ecartees);
mem:
	json_decref(modeles);
	json_decref(sources);
	json_decref(credits);
	return nullptr;
}
