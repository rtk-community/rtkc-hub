/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Correction d'altitude des valeurs météo : voir meteo_alt.h et docs/guides/meteo-altitude-ign.md. */
#include "meteo_alt.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static const char *const k_etats[MH_MALT_ETATS] = {
    [MH_MALT_OK] = "ok",
    [MH_MALT_E_ENTREE] = "entree",
    [MH_MALT_E_ALTITUDE] = "altitude",
    [MH_MALT_E_TEMPERATURE] = "temperature",
    [MH_MALT_E_ECART] = "ecart_trop_grand",
    [MH_MALT_E_RESULTAT] = "resultat",
    [MH_MALT_E_RELIEF_NON_INSTALLE] = "relief_non_installe",
    [MH_MALT_E_RELIEF_HORS] = "relief_hors_couverture",
    [MH_MALT_E_RELIEF] = "relief",
    [MH_MALT_E_GEOIDE] = "geoide",
};

const char *mh_malt_raison(mh_malt_etat e)
{
	return (unsigned)e < MH_MALT_ETATS ? k_etats[e] : "inconnu";
}

static const char *const k_methodes[MH_MALT_METHODES] = {"auto", "standard", "temperature"};

const char *mh_malt_methode_str(mh_malt_methode m)
{
	return (unsigned)m < MH_MALT_METHODES ? k_methodes[m] : "inconnu";
}

const char *mh_malt_origine_str(mh_malt_origine o)
{
	return o == MH_MALT_ORIG_RELIEF_IGN ? "relief_ign" : "source";
}

/* ---- Réglage ------------------------------------------------------------------------------------ */

void mh_malt_reglage_defaut(mh_malt_reglage *g)
{
	g->ecart_max_m = 0.0;
	g->methode = MH_MALT_AUTO;
}

bool mh_malt_reglage_ok(const mh_malt_reglage *g, char *err, size_t el)
{
	if (!isfinite(g->ecart_max_m) || g->ecart_max_m < 0.0 || g->ecart_max_m > MH_MALT_PLAFOND_MAX) {
		if (err && el)
			snprintf(err, el, "plafond d'écart d'altitude hors de 0 à %.0f m", MH_MALT_PLAFOND_MAX);
		return false;
	}
	if ((unsigned)g->methode >= MH_MALT_METHODES) {
		if (err && el)
			snprintf(err, el, "méthode inconnue");
		return false;
	}
	return true;
}

bool mh_malt_reglage_de_json(const json_t *j, mh_malt_reglage *g)
{
	mh_malt_reglage_defaut(g);
	if (!j)
		return true;
	if (!json_is_object(j))
		return false;
	const char *k;
	json_t *v;
	json_object_foreach((json_t *)j, k, v)
	{
		if (!strcmp(k, "ecart_max_m")) {
			if (!json_is_number(v))
				goto mauvais;
			g->ecart_max_m = json_number_value(v);
		} else if (!strcmp(k, "methode")) {
			if (!json_is_string(v))
				goto mauvais;
			const char *s = json_string_value(v);
			int m = -1;
			for (int i = 0; i < MH_MALT_METHODES; i++)
				if (!strcmp(s, k_methodes[i]))
					m = i;
			if (m < 0)
				goto mauvais;
			g->methode = (mh_malt_methode)m;
		} else {
			goto mauvais;
		}
	}
	if (!mh_malt_reglage_ok(g, nullptr, 0))
		goto mauvais;
	return true;
mauvais:
	mh_malt_reglage_defaut(g);
	return false;
}

json_t *mh_malt_reglage_vers_json(const mh_malt_reglage *g)
{
	return json_pack("{s:f, s:s}", "ecart_max_m", g->ecart_max_m, "methode", mh_malt_methode_str(g->methode));
}

/* ---- Formules ----------------------------------------------------------------------------------- */

static bool alt_ok(double h)
{
	return isfinite(h) && h >= MH_MALT_H_MIN && h <= MH_MALT_H_MAX;
}

static bool p_ok(double p)
{
	return isfinite(p) && p >= MH_METEO_P_MIN && p <= MH_METEO_P_MAX;
}

static bool t_ok(double t)
{
	return isfinite(t) && t >= MH_METEO_T_MIN && t <= MH_METEO_T_MAX;
}

/* p_a / p_s pour une couche partant de ts_k à h_s, au gradient l (K/m, ≥ 0). */
static bool rapport(double ts_k, double h_s, double h_a, double l, double *r)
{
	double dh = h_a - h_s;
	if (l < 1e-12) { /* couche isotherme : formule hypsométrique exp(−g Δh / (R T)) */
		*r = exp(-MH_MALT_G * dh / (MH_MALT_R_AIR * ts_k));
		return isfinite(*r);
	}
	double ta = ts_k - l * dh;
	if (!(ta > 0.0))
		return false;
	*r = pow(ta / ts_k, MH_MALT_G / (MH_MALT_R_AIR * l));
	return isfinite(*r);
}

bool mh_malt_p_gradient(double p_s, double t_s_c, double h_s, double h_a, double gradient, double *p_a)
{
	if (!p_ok(p_s) || !t_ok(t_s_c) || !alt_ok(h_s) || !alt_ok(h_a) || !isfinite(gradient) || gradient < 0.0 ||
	    gradient > MH_MALT_GRADIENT_MAX)
		return false;
	double r;
	if (!rapport(t_s_c + MH_MALT_ZERO_C, h_s, h_a, gradient, &r))
		return false;
	*p_a = p_s * r;
	return isfinite(*p_a);
}

bool mh_malt_p_temperature(double p_s, double t_s_c, double h_s, double h_a, double *p_a)
{
	return mh_malt_p_gradient(p_s, t_s_c, h_s, h_a, MH_MALT_GRADIENT, p_a);
}

bool mh_malt_p_standard(double p_s, double h_s, double h_a, double *p_a)
{
	if (!p_ok(p_s) || !alt_ok(h_s) || !alt_ok(h_a))
		return false;
	/* T(h) de l'atmosphère standard : positive sur toute la troposphère admise (≥ 229 K à 9 000 m). */
	double ts = MH_MALT_T0_K - MH_MALT_GRADIENT * h_s;
	double r;
	if (!rapport(ts, h_s, h_a, MH_MALT_GRADIENT, &r))
		return false;
	*p_a = p_s * r;
	return isfinite(*p_a);
}

bool mh_malt_t_gradient(double t_s_c, double h_s, double h_a, double gradient, double *t_a)
{
	if (!t_ok(t_s_c) || !alt_ok(h_s) || !alt_ok(h_a) || !isfinite(gradient) || gradient < 0.0 ||
	    gradient > MH_MALT_GRADIENT_MAX)
		return false;
	*t_a = t_s_c - gradient * (h_a - h_s);
	return isfinite(*t_a);
}

bool mh_malt_incertitude_p(double p_s, double t_s_c, double h_s, double h_a, double *u_hpa)
{
	double c, bas, haut;
	if (!mh_malt_p_gradient(p_s, t_s_c, h_s, h_a, MH_MALT_GRADIENT, &c) ||
	    !mh_malt_p_gradient(p_s, t_s_c, h_s, h_a, 0.0, &bas) ||
	    !mh_malt_p_gradient(p_s, t_s_c, h_s, h_a, MH_MALT_GRADIENT_MAX, &haut))
		return false;
	double a = fabs(c - bas), b = fabs(c - haut);
	*u_hpa = a > b ? a : b;
	return true;
}

/* ---- Valeur corrigée ------------------------------------------------------------------------------ */

static void corr_init(mh_malt_corr *q)
{
	memset(q, 0, sizeof *q);
}

/* Contrôles communs : altitudes, plafond ; remplit les champs de qualité. */
static mh_malt_etat entree_commune(const mh_malt_reglage *g, double h_s, mh_malt_origine o, double h_a,
				   mh_malt_corr *q)
{
	if (!g || !mh_malt_reglage_ok(g, nullptr, 0))
		return MH_MALT_E_ENTREE;
	if (!alt_ok(h_s) || !alt_ok(h_a))
		return MH_MALT_E_ALTITUDE;
	q->h_source_m = h_s;
	q->h_antenne_m = h_a;
	q->ecart_m = h_a - h_s;
	q->plafond_m = g->ecart_max_m;
	q->origine_h_source = o;
	if (fabs(q->ecart_m) > g->ecart_max_m)
		return MH_MALT_E_ECART;
	return MH_MALT_OK;
}

static mh_malt_etat fin_refus(mh_malt_corr *q, mh_malt_etat e)
{
	/* Un refus ne laisse que sa raison et ce qui a été constaté (altitudes, écart, plafond). */
	q->corrigee = false;
	q->etat = e;
	q->avant = q->apres = 0.0;
	q->incertitude = 0.0;
	q->incertitude_complete = false;
	q->methode = MH_MALT_AUTO;
	return e;
}

mh_malt_etat mh_malt_corriger_p(const mh_malt_reglage *g, double p_hpa, bool a_t, double t_c, double h_source,
				mh_malt_origine orig, double h_antenne, mh_malt_corr *q)
{
	corr_init(q);
	mh_malt_etat e = entree_commune(g, h_source, orig, h_antenne, q);
	if (e != MH_MALT_OK)
		return fin_refus(q, e);
	if (!p_ok(p_hpa))
		return fin_refus(q, MH_MALT_E_ENTREE);
	mh_malt_methode m = g->methode;
	if (m == MH_MALT_AUTO)
		m = a_t ? MH_MALT_TEMPERATURE : MH_MALT_STANDARD;
	double res, u;
	bool ok;
	if (m == MH_MALT_TEMPERATURE) {
		if (!a_t || !t_ok(t_c))
			return fin_refus(q, MH_MALT_E_TEMPERATURE);
		ok = mh_malt_p_temperature(p_hpa, t_c, h_source, h_antenne, &res) &&
		     mh_malt_incertitude_p(p_hpa, t_c, h_source, h_antenne, &u);
		q->incertitude_complete = true;
	} else {
		ok = mh_malt_p_standard(p_hpa, h_source, h_antenne, &res) &&
		     mh_malt_incertitude_p(p_hpa, MH_MALT_T0_K - MH_MALT_GRADIENT * h_source - MH_MALT_ZERO_C, h_source,
					   h_antenne, &u);
		q->incertitude_complete = false;
	}
	if (!ok)
		return fin_refus(q, MH_MALT_E_RESULTAT);
	if (!p_ok(res))
		return fin_refus(q, MH_MALT_E_RESULTAT);
	q->corrigee = true;
	q->etat = MH_MALT_OK;
	q->avant = p_hpa;
	q->apres = res;
	q->methode = m;
	q->incertitude = u;
	return MH_MALT_OK;
}

mh_malt_etat mh_malt_corriger_t(const mh_malt_reglage *g, double t_c, double h_source, mh_malt_origine orig,
				double h_antenne, mh_malt_corr *q)
{
	corr_init(q);
	mh_malt_etat e = entree_commune(g, h_source, orig, h_antenne, q);
	if (e != MH_MALT_OK)
		return fin_refus(q, e);
	if (!t_ok(t_c))
		return fin_refus(q, MH_MALT_E_ENTREE);
	double res, a, b;
	if (!mh_malt_t_gradient(t_c, h_source, h_antenne, MH_MALT_GRADIENT, &res) ||
	    !mh_malt_t_gradient(t_c, h_source, h_antenne, 0.0, &a) ||
	    !mh_malt_t_gradient(t_c, h_source, h_antenne, MH_MALT_GRADIENT_MAX, &b) || !t_ok(res))
		return fin_refus(q, MH_MALT_E_RESULTAT);
	q->corrigee = true;
	q->etat = MH_MALT_OK;
	q->avant = t_c;
	q->apres = res;
	q->methode = MH_MALT_STANDARD; /* gradient standard seul : la température ne dépend pas d'une autre grandeur */
	q->incertitude = fmax(fabs(res - a), fabs(res - b));
	q->incertitude_complete = false;
	return MH_MALT_OK;
}

mh_malt_etat mh_malt_corriger_obs(const mh_malt_reglage *g, const mh_meteo_obs *in, double h_source,
				  mh_malt_origine orig, double h_antenne, mh_meteo_obs *out, mh_malt_corr *qp,
				  mh_malt_corr *qt)
{
	mh_malt_corr lp, lt;
	if (!qp)
		qp = &lp;
	if (!qt)
		qt = &lt;
	corr_init(qp);
	corr_init(qt);
	*out = *in;
	mh_malt_etat ep = MH_MALT_E_ENTREE, et = MH_MALT_E_ENTREE;
	if (in->a_p) {
		ep = mh_malt_corriger_p(g, in->p_hpa, in->a_t, in->t_c, h_source, orig, h_antenne, qp);
		if (ep == MH_MALT_OK)
			out->p_hpa = qp->apres;
		else
			out->a_p = false;
	}
	if (in->a_t) {
		et = mh_malt_corriger_t(g, in->t_c, h_source, orig, h_antenne, qt);
		if (et == MH_MALT_OK)
			out->t_c = qt->apres;
		else
			out->a_t = false;
	}
	bool une = ep == MH_MALT_OK || et == MH_MALT_OK;
	if (une) {
		out->a_rh = false;
		out->rh_pct = 0.0;
		out->a_h = true;
		out->h_ref_m = h_antenne;
		return MH_MALT_OK;
	}
	/* Rien de corrigé : on ne rend rien d'étiqueté « antenne ». */
	out->a_p = out->a_t = out->a_rh = out->a_h = false;
	out->p_hpa = out->t_c = out->rh_pct = out->h_ref_m = 0.0;
	return in->a_p ? ep : et;
}

json_t *mh_malt_corr_json(const mh_malt_corr *q)
{
	json_t *o = json_pack("{s:b, s:s, s:f, s:f, s:f, s:f, s:f, s:s, s:s}", "corrigee", q->corrigee, "etat",
			      mh_malt_raison(q->etat), "h_source_m", q->h_source_m, "h_antenne_m", q->h_antenne_m,
			      "ecart_m", q->ecart_m, "plafond_m", q->plafond_m, "incertitude", q->incertitude,
			      "origine_h_source", mh_malt_origine_str(q->origine_h_source), "geoide", q->geoide);
	if (!o)
		return nullptr;
	if (q->corrigee) {
		if (json_object_set_new(o, "methode", json_string(mh_malt_methode_str(q->methode))) ||
		    json_object_set_new(o, "avant", json_real(q->avant)) ||
		    json_object_set_new(o, "apres", json_real(q->apres)) ||
		    json_object_set_new(o, "incertitude_complete", json_boolean(q->incertitude_complete))) {
			json_decref(o);
			return nullptr;
		}
	}
	return o;
}

/* ---- Altitudes ------------------------------------------------------------------------------------ */

mh_malt_etat mh_malt_antenne(mh_gd_cache *gd, int modele, mh_gd_pays_fn pays, void *arg, double lat, double lon,
			     double h_ell, int64_t maintenant_s, double *h_antenne, mh_gd_id *utilise,
			     const char **detail)
{
	if (detail)
		*detail = "";
	if (!isfinite(h_ell) || h_ell < -1000.0 || h_ell > 10000.0)
		return MH_MALT_E_ENTREE;
	double n = 0.0;
	mh_gd_id id = MH_GD_EGM2008;
	mh_gd_etat e;
	if (modele == MH_GD_AUTO) {
		e = mh_gd_auto(gd, lat, lon, pays, arg, maintenant_s, &n, &id);
	} else {
		if (modele < 0 || modele >= MH_GD_N)
			return MH_MALT_E_ENTREE;
		id = (mh_gd_id)modele;
		e = mh_gd_ondulation(gd, id, lat, lon, maintenant_s, &n);
	}
	if (utilise)
		*utilise = id;
	if (e != MH_GD_OK) {
		if (detail)
			*detail = mh_gd_raison(e);
		return e == MH_GD_E_POSITION ? MH_MALT_E_ENTREE : MH_MALT_E_GEOIDE;
	}
	double h = h_ell - n;
	if (!alt_ok(h))
		return MH_MALT_E_ALTITUDE;
	*h_antenne = h;
	return MH_MALT_OK;
}

mh_malt_etat mh_malt_terrain(mh_rel_cache *c, double lat, double lon, int64_t maintenant_s, double *h,
			     mh_alt_datum *datum, const char **detail)
{
	mh_rel_sol s;
	mh_rel_etat e = mh_rel_altitude(c, MH_REL_IGN, lat, lon, false, maintenant_s, &s);
	if (detail)
		*detail = mh_rel_raison(e);
	if (e == MH_REL_E_POSITION)
		return MH_MALT_E_ENTREE;
	if (e == MH_REL_E_DOSSIER)
		return MH_MALT_E_RELIEF_NON_INSTALLE;
	if (e == MH_REL_E_ABSENTE)
		return MH_MALT_E_RELIEF_HORS;
	if (e != MH_REL_OK || s.source != MH_REL_IGN || !isfinite(s.h))
		return MH_MALT_E_RELIEF;
	if (!alt_ok(s.h))
		return MH_MALT_E_ALTITUDE;
	*h = s.h;
	if (datum)
		*datum = s.datum;
	return MH_MALT_OK;
}

mh_malt_etat mh_malt_h_source(const mh_meteo_obs *in, mh_rel_cache *c, double lat, double lon,
			      int64_t maintenant_s, double *h, mh_malt_origine *orig, const char **detail)
{
	if (detail)
		*detail = "";
	if (in->a_h) {
		if (!alt_ok(in->h_ref_m))
			return MH_MALT_E_ALTITUDE;
		*h = in->h_ref_m;
		*orig = MH_MALT_ORIG_SOURCE;
		return MH_MALT_OK;
	}
	mh_malt_etat e = mh_malt_terrain(c, lat, lon, maintenant_s, h, nullptr, detail);
	if (e == MH_MALT_OK)
		*orig = MH_MALT_ORIG_RELIEF_IGN;
	return e;
}
