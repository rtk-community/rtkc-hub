/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Moteur de décision de la correction automatique de la position de référence
 * Voir position_auto.h.
 *
 * Chaque calcul suit un ordre fixé, opération par opération (celui du moteur Rust retiré, avec
 * lequel la parité au bit près a été prouvée) : additions,
 * soustractions, multiplications, divisions, racines carrées, comparaisons et tris de réels finis
 * (Makefile : -ffp-contract=off, aucune multiplication-addition fusionnée).
 */
#include <inttypes.h>
#include <math.h>
#include <stdckdint.h>
#include <stdio.h>
#include <string.h>

#include "gnss_codec/gc_geo.h"
#include "position_auto.h"

#include "mh_common.h"

const char *mh_pa_action_str(mh_pa_action a)
{
	switch (a) {
	case MH_PA_RIEN: return "rien";
	case MH_PA_OBSERVER: return "observer";
	case MH_PA_CORRIGER: return "corriger";
	}
	return "observer";
}

const char *mh_pa_cause_str(mh_pa_cause c)
{
	switch (c) {
	case MH_PA_C_AUCUNE: return "aucune";
	case MH_PA_C_SAUT: return "saut";
	case MH_PA_C_DERIVE: return "derive";
	case MH_PA_C_DEPART: return "depart";
	case MH_PA_C_RETOUR: return "retour";
	case MH_PA_C_INDETERMINEE: return "indeterminee";
	}
	return "aucune";
}

const char *mh_pa_motif_str(mh_pa_motif m)
{
	switch (m) {
	case MH_PA_M_VERIFIEE: return "verifiee";
	case MH_PA_M_STABLE: return "stable";
	case MH_PA_M_REGLAGES_INVALIDES: return "reglages_invalides";
	case MH_PA_M_DONNEES_INSUFFISANTES: return "donnees_insuffisantes";
	case MH_PA_M_CHANGEMENT_RECENT: return "changement_recent";
	case MH_PA_M_MESURE_BRUITEE: return "mesure_bruitee";
	case MH_PA_M_PAS_ENCORE_STABLE: return "pas_encore_stable";
	case MH_PA_M_DERIVE_EN_COURS: return "derive_en_cours";
	case MH_PA_M_BASE_ISOLEE: return "base_isolee";
	case MH_PA_M_METHODES_EN_DESACCORD: return "methodes_en_desaccord";
	case MH_PA_M_MODE_COMMUN: return "mode_commun";
	case MH_PA_M_QUALITE_DEGRADEE: return "qualite_degradee";
	case MH_PA_M_PLAFOND: return "plafond";
	case MH_PA_M_REPERE_DOUTEUX: return "repere_douteux";
	case MH_PA_M_ANTENNE_CHANGEE: return "antenne_changee";
	case MH_PA_M_CHANGEMENT_DECLARE: return "changement_declare";
	case MH_PA_M_DELAI: return "delai";
	case MH_PA_M_TROP_DE_CORRECTIONS: return "trop_de_corrections";
	case MH_PA_M_SUSPENDU: return "suspendu";
	}
	return "donnees_insuffisantes";
}

const char *mh_pa_controle_str(mh_pa_controle k)
{
	switch (k) {
	case MH_PA_K_ABSENT: return "absent";
	case MH_PA_K_ACCORD: return "accord";
	case MH_PA_K_DESACCORD: return "desaccord";
	}
	return "absent";
}

bool mh_pa_motif_demande_une_personne(mh_pa_motif m)
{
	switch (m) {
	case MH_PA_M_REGLAGES_INVALIDES:
	case MH_PA_M_BASE_ISOLEE:
	case MH_PA_M_METHODES_EN_DESACCORD:
	case MH_PA_M_QUALITE_DEGRADEE:
	case MH_PA_M_PLAFOND:
	case MH_PA_M_REPERE_DOUTEUX:
	case MH_PA_M_ANTENNE_CHANGEE:
	case MH_PA_M_TROP_DE_CORRECTIONS:
	case MH_PA_M_SUSPENDU:
		return true;
	default:
		return false;
	}
}

void mh_pa_reglages_defaut(mh_pa_reglages *r)
{
	*r = (mh_pa_reglages){
		.seuil_plan_m = 0.02,
		.seuil_haut_m = 0.03,
		.seuil_saut_m = 0.03,
		.niveau_plan_m = 0.01,
		.niveau_haut_m = 0.02,
		.dispersion_plan_m = 0.01,
		.dispersion_haut_m = 0.02,
		.glissement_plan_m = 0.005,
		.glissement_haut_m = 0.01,
		.accord_plan_m = 0.03,
		.accord_haut_m = 0.06,
		.plafond_m = 0.30,
		.plafond_depart_m = 2.0,
		.points_jour0 = 18,
		.points_jour = 12,
		.trou_max_h = 6,
		.jours_saut = 1,
		.jours_depart = 2,
		.jours_derive = 3,
		.delai_h = 168,
		.max_corrections_90j = 2,
		.points_controle = 12,
	};
}

static bool entre(uint32_t v, uint32_t bas, uint32_t haut)
{
	return v >= bas && v <= haut;
}

bool mh_pa_reglages_valides(const mh_pa_reglages *r)
{
	const double reels[13] = {
		r->seuil_plan_m, r->seuil_haut_m, r->seuil_saut_m, r->niveau_plan_m, r->niveau_haut_m,
		r->dispersion_plan_m, r->dispersion_haut_m, r->glissement_plan_m, r->glissement_haut_m,
		r->accord_plan_m, r->accord_haut_m, r->plafond_m, r->plafond_depart_m,
	};
	for (size_t i = 0; i < 13; i++)
		if (!isfinite(reels[i]) || !(reels[i] > 0.0))
			return false;
	return r->plafond_m >= r->seuil_plan_m && r->plafond_depart_m >= r->plafond_m && entre(r->points_jour0, 1, 24) &&
	       entre(r->points_jour, 1, 24) && r->trou_max_h <= 24 && entre(r->jours_saut, 1, MH_PA_JOURS) &&
	       entre(r->jours_depart, 1, MH_PA_JOURS) && entre(r->jours_derive, 1, MH_PA_JOURS) && r->delai_h >= 0 &&
	       r->delai_h <= 8760 && r->max_corrections_90j >= 1 && entre(r->points_controle, 1, 24);
}

/* ---- calcul ---- */

static double plan(double e, double n)
{
	return sqrt(e * e + n * n);
}

static double norme(const double v[3])
{
	return sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

static void diff(const double a[3], const double b[3], double out[3])
{
	for (int k = 0; k < 3; k++)
		out[k] = a[k] - b[k];
}

/* Médiane (tri sur place) ; 0 pour une liste vide. Valeurs finies, sans zéro négatif. */
static double mediane(double *v, size_t n)
{
	for (size_t i = 1; i < n; i++) {
		double x = v[i];
		size_t j = i;
		for (; j > 0 && v[j - 1] > x; j--)
			v[j] = v[j - 1];
		v[j] = x;
	}
	if (n == 0)
		return 0.0;
	if (n % 2 == 1)
		return v[n / 2];
	return (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

/* Un point par heure d'âge (heures avant maintenant). */
typedef struct {
	bool la[MH_PA_HEURES];
	double v[MH_PA_HEURES][3];
} cases_t;

static void ranger(const mh_pa_point *p, size_t n, int64_t maintenant_h, cases_t *c)
{
	memset(c, 0, sizeof *c);
	for (size_t i = 0; i < n; i++) {
		if (!(isfinite(p[i].e) && isfinite(p[i].n) && isfinite(p[i].u)))
			continue;
		int64_t age;
		if (ckd_sub(&age, maintenant_h, p[i].h) || age < 0 || age >= MH_PA_HEURES)
			continue;
		/* « + 0.0 » : un zéro négatif devient positif (ordre de tri sans ambiguïté). */
		size_t a = (size_t)age;
		c->la[a] = true;
		c->v[a][0] = p[i].e + 0.0;
		c->v[a][1] = p[i].n + 0.0;
		c->v[a][2] = p[i].u + 0.0;
	}
}

/* Médiane par composante des points d'âge debut..fin ; rend leur nombre. */
static uint32_t niveau(const cases_t *c, size_t debut, size_t fin, double out[3])
{
	double v[MH_PA_HEURES];
	size_t n = 0;
	for (int k = 0; k < 3; k++) {
		n = 0;
		for (size_t g = debut; g < fin; g++)
			if (c->la[g])
				v[n++] = c->v[g][k];
		out[k] = mediane(v, n);
	}
	return (uint32_t)n;
}

static bool meme_niveau(const double a[3], const double b[3], const mh_pa_reglages *r)
{
	return plan(a[0] - b[0], a[1] - b[1]) <= r->niveau_plan_m && fabs(a[2] - b[2]) <= r->niveau_haut_m;
}

static bool hors(const double v[3], double plan_m, double haut_m)
{
	return plan(v[0], v[1]) >= plan_m || fabs(v[2]) >= haut_m;
}

/* Les niveaux (du plus récent au plus ancien, n >= 1) glissent-ils toujours dans le même sens ?
 * Tableaux à deux dimensions sans « const » : clang 18 refuse encore d'y convertir un tableau
 * modifiable (règle du C23 qu'il ne suit pas) ; rien n'est modifié. */
static void glissement(double niveaux[][3], size_t n, bool *plan_mono, double *plan_d, bool *haut_mono,
		       double *haut_d)
{
	const double *dernier = niveaux[n - 1];
	double d[3];
	diff(niveaux[0], dernier, d);
	*plan_mono = true;
	*haut_mono = true;
	for (size_t i = 0; i + 1 < n; i++) {
		const double *w0 = niveaux[i], *w1 = niveaux[i + 1];
		double s0 = (w0[0] - dernier[0]) * d[0] + (w0[1] - dernier[1]) * d[1];
		double s1 = (w1[0] - dernier[0]) * d[0] + (w1[1] - dernier[1]) * d[1];
		if (s0 < s1)
			*plan_mono = false;
		if ((d[2] >= 0.0 && w0[2] < w1[2]) || (d[2] < 0.0 && w0[2] > w1[2]))
			*haut_mono = false;
	}
	*plan_d = plan(d[0], d[1]);
	*haut_d = fabs(d[2]);
}

/* Cause d'un écart d'après les jours d'avant le palier (du plus récent au plus ancien, 4 au plus). */
static mh_pa_cause classer(double avant[][3], size_t n, const double n0[3], bool coupure,
			   const mh_pa_reglages *r, double pas[3])
{
	pas[0] = pas[1] = pas[2] = 0.0;
	if (n == 0)
		return MH_PA_C_DEPART;
	/* Le jour qui contient le changement peut être à mi-chemin : on le saute. */
	size_t debut = n >= 2 && !meme_niveau(avant[0], avant[1], r) ? 1 : 0;
	double (*reste)[3] = avant + debut;
	size_t nr = n - debut;
	if (nr >= 3) {
		double d[4];
		bool eloigne = true;
		for (size_t i = 0; i < nr; i++) {
			double t[3];
			diff(reste[i], n0, t);
			d[i] = norme(t);
		}
		for (size_t i = 0; i + 1 < nr; i++)
			if (!(d[i] <= d[i + 1]))
				eloigne = false;
		if (eloigne && d[nr - 1] - d[0] >= r->glissement_plan_m)
			return MH_PA_C_DERIVE;
	}
	if (nr >= 2) {
		/* Palier d'avant : médiane des jours d'avant, tous à ce niveau. */
		double ancien[3], p[3];
		for (int k = 0; k < 3; k++) {
			double v[4];
			for (size_t i = 0; i < nr; i++)
				v[i] = reste[i][k];
			ancien[k] = mediane(v, nr);
		}
		diff(n0, ancien, p);
		bool tous = true;
		for (size_t i = 0; i < nr; i++)
			if (!meme_niveau(reste[i], ancien, r))
				tous = false;
		if (tous && !coupure && hors(p, r->seuil_saut_m, r->seuil_saut_m)) {
			memcpy(pas, p, sizeof p);
			return MH_PA_C_SAUT;
		}
	}
	return MH_PA_C_INDETERMINEE;
}

void mh_pa_decider(const mh_pa_point *reseau, size_t n_reseau, const mh_pa_point *controle, size_t n_controle,
		   const mh_pa_contexte *ctx, const mh_pa_reglages *r, mh_pa_decision *d)
{
	*d = (mh_pa_decision){
		.action = MH_PA_OBSERVER,
		.cause = MH_PA_C_AUCUNE,
		.motif = MH_PA_M_DONNEES_INSUFFISANTES,
		.trou_h = 24,
		.controle = MH_PA_K_ABSENT,
	};
	if (!mh_pa_reglages_valides(r)) {
		d->motif = MH_PA_M_REGLAGES_INVALIDES;
		return;
	}
	cases_t cases, cases_c;
	ranger(reseau, n_reseau, ctx->maintenant_h, &cases);

	/* Niveau de chaque jour glissant. */
	double niveaux[MH_PA_JOURS][3];
	bool valide[MH_PA_JOURS];
	for (size_t j = 0; j < MH_PA_JOURS; j++) {
		uint32_t n = niveau(&cases, j * 24, j * 24 + 24, niveaux[j]);
		valide[j] = n >= r->points_jour;
		if (j == 0)
			d->n_points = n;
	}
	const double *n0 = niveaux[0];
	memcpy(d->ecart, n0, sizeof d->ecart);

	/* Les dernières 24 heures : plus long trou, dispersion, moitiés, 3 dernières heures. */
	uint32_t trou = 0, vide = 0;
	for (size_t g = 0; g < 24; g++) {
		vide = cases.la[g] ? 0 : vide + 1;
		if (vide > trou)
			trou = vide;
	}
	d->trou_h = trou;
	if (d->n_points == 0)
		return;
	double sigma[3];
	for (int k = 0; k < 3; k++) {
		double v[24];
		size_t n = 0;
		for (size_t g = 0; g < 24; g++)
			if (cases.la[g])
				v[n++] = fabs(cases.v[g][k] - n0[k]);
		sigma[k] = 1.4826 * mediane(v, n);
	}
	d->dispersion[0] = plan(sigma[0], sigma[1]);
	d->dispersion[1] = sigma[2];
	double recente[3], ancienne[3], derniere[3], t[3];
	uint32_t n_recente = niveau(&cases, 0, 12, recente);
	uint32_t n_ancienne = niveau(&cases, 12, 24, ancienne);
	bool moities = n_recente >= 4 && n_ancienne >= 4 && meme_niveau(recente, ancienne, r);
	uint32_t n_derniere = niveau(&cases, 0, 3, derniere);
	diff(derniere, n0, t);
	bool changement_recent = n_derniere >= 2 && hors(t, r->seuil_plan_m, r->seuil_haut_m);
	bool assez = d->n_points >= r->points_jour0 && d->trou_h <= r->trou_max_h;
	bool bruit = d->dispersion[0] > r->dispersion_plan_m || d->dispersion[1] > r->dispersion_haut_m;

	/* Contrôle par l'autre méthode, sur les mêmes 24 heures. */
	ranger(controle, n_controle, ctx->maintenant_h, &cases_c);
	double niveau_c[3];
	if (niveau(&cases_c, 0, 24, niveau_c) >= r->points_controle) {
		diff(niveau_c, n0, d->ecart_controle);
		d->controle = plan(d->ecart_controle[0], d->ecart_controle[1]) > r->accord_plan_m ||
					      fabs(d->ecart_controle[2]) > r->accord_haut_m
				      ? MH_PA_K_DESACCORD
				      : MH_PA_K_ACCORD;
	}

	if (!valide[0])
		return;

	/* Le palier : jours au même niveau que le jour 0 ; puis les jours d'avant (4 au plus). */
	double palier[MH_PA_JOURS][3], avant[4][3];
	size_t n_palier = 1, n_avant = 0, trou_j = 0;
	bool coupure = false, dans_avant = false;
	memcpy(palier[0], n0, sizeof palier[0]);
	for (size_t j = 1; j < MH_PA_JOURS; j++) {
		if (!valide[j]) {
			trou_j++;
			continue;
		}
		if (!dans_avant && meme_niveau(niveaux[j], n0, r)) {
			memcpy(palier[n_palier++], niveaux[j], sizeof palier[0]);
			trou_j = 0;
		} else {
			if (!dans_avant)
				coupure = trou_j >= 1;
			dans_avant = true;
			if (n_avant < 4)
				memcpy(avant[n_avant++], niveaux[j], sizeof avant[0]);
		}
	}
	d->palier_j = (uint32_t)n_palier;

	/* Le palier glisse-t-il encore ? (4 jours les plus récents, 3 au moins.) */
	bool plan_mono = false, haut_mono = false;
	double plan_d = 0.0, haut_d = 0.0;
	size_t n_recents = n_palier < 4 ? n_palier : 4;
	if (n_recents >= 3)
		glissement(palier, n_recents, &plan_mono, &plan_d, &haut_mono, &haut_d);
	bool glisse = (plan_mono && plan_d >= r->glissement_plan_m) || (haut_mono && haut_d >= r->glissement_haut_m);

	if (!hors(n0, r->seuil_plan_m, r->seuil_haut_m)) {
		/* Écart sous les seuils. */
		if (!assez) {
			d->motif = MH_PA_M_DONNEES_INSUFFISANTES;
		} else if (bruit) {
			d->motif = MH_PA_M_MESURE_BRUITEE;
		} else if (changement_recent) {
			d->motif = MH_PA_M_CHANGEMENT_RECENT;
			d->cause = MH_PA_C_INDETERMINEE;
		} else if (glisse && hors(n0, r->seuil_plan_m / 2.0, r->seuil_haut_m / 2.0)) {
			d->motif = MH_PA_M_DERIVE_EN_COURS;
			d->cause = MH_PA_C_DERIVE;
		} else if (!moities) {
			d->motif = MH_PA_M_PAS_ENCORE_STABLE;
		} else {
			d->motif = MH_PA_M_VERIFIEE;
			d->action = MH_PA_RIEN;
		}
		return;
	}

	/* Écart hors seuil : la cause. */
	double pas[3];
	mh_pa_cause cause = classer(avant, n_avant, n0, coupure, r, pas);
	if (ctx->a_precedent) {
		const double *p = ctx->precedent;
		if (meme_niveau(n0, p, r)) {
			cause = MH_PA_C_RETOUR;
		} else if (cause == MH_PA_C_DEPART || cause == MH_PA_C_INDETERMINEE) {
			/* Nouvelle correction dans le même sens que la précédente : dérive lente. */
			double scal = -(n0[0] * p[0] + n0[1] * p[1] + n0[2] * p[2]);
			if (scal > 0.0 && scal >= 0.7 * (norme(n0) * norme(p)))
				cause = MH_PA_C_DERIVE;
		}
	}
	if (glisse && cause != MH_PA_C_RETOUR)
		cause = MH_PA_C_DERIVE;
	d->cause = cause;
	if (cause == MH_PA_C_SAUT)
		memcpy(d->pas, pas, sizeof d->pas);
	d->jours_requis = cause == MH_PA_C_SAUT || cause == MH_PA_C_RETOUR ? r->jours_saut
			  : cause == MH_PA_C_DEPART			   ? r->jours_depart
									   : r->jours_derive;
	double plafond = ctx->mise_en_service && cause == MH_PA_C_DEPART ? r->plafond_depart_m : r->plafond_m;
	bool trop_tot = false;
	if (ctx->a_derniere_correction) {
		/* i64::saturating_sub */
		int64_t age;
		if (ckd_sub(&age, ctx->maintenant_h, ctx->derniere_correction_h))
			age = ctx->derniere_correction_h < 0 ? INT64_MAX : INT64_MIN;
		trop_tot = age < r->delai_h;
	}

	if (ctx->suspendu)
		d->motif = MH_PA_M_SUSPENDU;
	else if (ctx->changement_declare)
		d->motif = MH_PA_M_CHANGEMENT_DECLARE;
	else if (!assez)
		d->motif = MH_PA_M_DONNEES_INSUFFISANTES;
	else if (norme(n0) > plafond)
		d->motif = MH_PA_M_PLAFOND;
	else if (ctx->repere_douteux)
		d->motif = MH_PA_M_REPERE_DOUTEUX;
	else if (ctx->antenne_changee)
		d->motif = MH_PA_M_ANTENNE_CHANGEE;
	else if (ctx->base_isolee)
		d->motif = MH_PA_M_BASE_ISOLEE;
	else if (ctx->mode_commun)
		d->motif = MH_PA_M_MODE_COMMUN;
	else if (ctx->qualite_degradee)
		d->motif = MH_PA_M_QUALITE_DEGRADEE;
	else if (bruit)
		d->motif = MH_PA_M_MESURE_BRUITEE;
	else if (changement_recent)
		d->motif = MH_PA_M_CHANGEMENT_RECENT;
	else if (!moities)
		d->motif = MH_PA_M_PAS_ENCORE_STABLE;
	else if (glisse && cause == MH_PA_C_DERIVE)
		d->motif = MH_PA_M_DERIVE_EN_COURS;
	else if (d->palier_j < d->jours_requis)
		d->motif = MH_PA_M_PAS_ENCORE_STABLE;
	else if (d->controle == MH_PA_K_DESACCORD)
		d->motif = MH_PA_M_METHODES_EN_DESACCORD;
	else if (trop_tot)
		d->motif = MH_PA_M_DELAI;
	else if (ctx->corrections_90j >= r->max_corrections_90j)
		d->motif = MH_PA_M_TROP_DE_CORRECTIONS;
	else
		d->motif = MH_PA_M_STABLE;
	if (d->motif == MH_PA_M_STABLE) {
		d->action = MH_PA_CORRIGER;
		d->a_correction = true;
		if (ctx->a_precedent && cause == MH_PA_C_RETOUR)
			/* Retour : on rend exactement la position d'avant. */
			memcpy(d->correction, ctx->precedent, sizeof d->correction);
		else
			(void)niveau(&cases, 0, (size_t)d->jours_requis * 24, d->correction);
	}
}

/* f64::to_radians */
static double radians(double x)
{
	return x * (3.14159265358979323846 / 180.0);
}

void mh_pa_nouvelle_position(const double reference[3], const double c[3], double out[3])
{
	/* ppp::shift_enu : axes est, nord, haut de Geodetic::from_ecef(reference).enu_axes(). */
	gc_llh l = gc_ecef_to_llh((gc_ecef){reference[0], reference[1], reference[2]});
	double lat = radians(l.lat), lon = radians(l.lon);
	double sl = sin(lat), cl = cos(lat), so = sin(lon), co = cos(lon);
	const double e[3] = {-so, co, 0.0}, n[3] = {-sl * co, -sl * so, cl}, u[3] = {cl * co, cl * so, sl};
	for (int k = 0; k < 3; k++)
		out[k] = reference[k] + (e[k] * c[0] + n[k] * c[1] + u[k] * c[2]);
}

/* ---- textes ---- */

/* format!("{:.N}") / format!("{:+.N}") d'un f64, virgule décimale si `virgule` ; un zéro arrondi
 * signé s'écrit « +0 » (comme le faisait le Rust). */
static void nombre(mh_buf *b, double v, int prec, bool plus, bool virgule)
{
	char s[400];
	if (isnan(v))
		snprintf(s, sizeof s, "NaN");
	else if (isinf(v))
		snprintf(s, sizeof s, "%s", v < 0 ? "-inf" : plus ? "+inf" : "inf");
	else
		snprintf(s, sizeof s, plus ? "%+.*f" : "%.*f", prec, v);
	if (plus && strspn(s, "-0.") == strlen(s))
		for (char *p = s; *p; p++)
			if (*p == '-')
				*p = '+';
	if (virgule)
		for (char *p = s; *p; p++)
			if (*p == '.')
				*p = ',';
	mh_buf_puts(b, s);
}

/* « X cm en plan, ±Y cm en hauteur » */
static void ecart_texte(mh_buf *b, const double v[3])
{
	nombre(b, plan(v[0], v[1]) * 100.0, 1, false, true);
	mh_buf_puts(b, " cm en plan, ");
	nombre(b, v[2] * 100.0, 1, true, true);
	mh_buf_puts(b, " cm en hauteur");
}

void mh_pa_cause_texte(const mh_pa_decision *d, mh_buf *b)
{
	switch (d->cause) {
	case MH_PA_C_AUCUNE:
		break;
	case MH_PA_C_SAUT:
		mh_buf_puts(b, "Antenne probablement heurtée ou déplacée (saut de ");
		ecart_texte(b, d->pas);
		mh_buf_putc(b, ')');
		break;
	case MH_PA_C_DERIVE:
		mh_buf_puts(b, "Dérive lente : le support ou le sol bouge");
		break;
	case MH_PA_C_DEPART:
		mh_buf_puts(b, "Position de départ imprécise");
		break;
	case MH_PA_C_RETOUR:
		mh_buf_puts(b, "L'antenne est revenue à sa place d'avant la dernière correction");
		break;
	case MH_PA_C_INDETERMINEE:
		mh_buf_puts(b, "Cause non établie");
		break;
	}
}

/* « écart de X cm en plan, ±Y cm en hauteur » */
static void ecart_mesure(mh_buf *b, const mh_pa_decision *d)
{
	mh_buf_puts(b, "écart de ");
	ecart_texte(b, d->ecart);
}

/* « {e}. {cause}. » puis la suite */
static void ecart_cause(mh_buf *b, const mh_pa_decision *d, const char *suite)
{
	ecart_mesure(b, d);
	mh_buf_puts(b, ". ");
	mh_pa_cause_texte(d, b);
	mh_buf_puts(b, ". ");
	mh_buf_puts(b, suite);
}

static void ecart_suite(mh_buf *b, const mh_pa_decision *d, const char *suite)
{
	ecart_mesure(b, d);
	mh_buf_puts(b, suite);
}

void mh_pa_resume(const mh_pa_decision *d, const mh_pa_contexte *ctx, const mh_pa_reglages *r, mh_buf *b)
{
	if (d->action == MH_PA_RIEN) {
		mh_buf_puts(b, "Position vérifiée par le hub : écart de ");
		nombre(b, plan(d->ecart[0], d->ecart[1]) * 1000.0, 0, false, false);
		mh_buf_puts(b, " mm en plan, ");
		nombre(b, d->ecart[2] * 1000.0, 0, true, false);
		mh_buf_puts(b, " mm en hauteur.");
		return;
	}
	if (d->action == MH_PA_CORRIGER) {
		mh_buf_puts(b, "Correction décidée : ");
		ecart_texte(b, d->a_correction ? d->correction : d->ecart);
		mh_buf_puts(b, ". ");
		mh_pa_cause_texte(d, b);
		mh_buf_putc(b, '.');
		return;
	}
	mh_buf_puts(b, "En cours d'observation : ");
	switch (d->motif) {
	case MH_PA_M_REGLAGES_INVALIDES:
		mh_buf_puts(b, "réglages de la correction automatique invalides.");
		break;
	case MH_PA_M_DONNEES_INSUFFISANTES:
		if (d->n_points == 0)
			mh_buf_puts(b, "aucune mesure sur les dernières 24 heures.");
		else if (d->trou_h > r->trou_max_h)
			mh_buf_putf(b, "trou de %" PRIu32 " heures dans les mesures des dernières 24 heures.", d->trou_h);
		else
			mh_buf_putf(b, "%" PRIu32 " points de mesure sur les dernières 24 heures, %" PRIu32 " attendus.",
				    d->n_points, r->points_jour0);
		break;
	case MH_PA_M_CHANGEMENT_RECENT:
		mh_buf_puts(b, "la position vient de changer. Le hub attend des mesures stables.");
		break;
	case MH_PA_M_MESURE_BRUITEE:
		mh_buf_puts(b, "mesures trop dispersées (");
		nombre(b, d->dispersion[0] * 100.0, 1, false, true);
		mh_buf_puts(b, " cm en plan, ");
		nombre(b, d->dispersion[1] * 100.0, 1, false, true);
		mh_buf_puts(b, " cm en hauteur).");
		break;
	case MH_PA_M_PAS_ENCORE_STABLE:
		if (d->cause == MH_PA_C_AUCUNE) {
			mh_buf_puts(b, "la position n'est pas encore stable sur 24 heures.");
		} else {
			ecart_cause(b, d, "Le hub attend ");
			/* u32 * 24 (comme le Rust) : jours_requis <= 14 (réglages valides). */
			mh_buf_putf(b, "%" PRIu32 " heures de mesures stables.", d->jours_requis * 24);
		}
		break;
	case MH_PA_M_DERIVE_EN_COURS:
		ecart_suite(b, d,
			    ". Dérive lente en cours : le support ou le sol bouge. Le hub corrigera quand le mouvement sera arrêté.");
		break;
	case MH_PA_M_BASE_ISOLEE:
		ecart_cause(b, d, "Pas assez de bases voisines pour corriger seul.");
		break;
	case MH_PA_M_METHODES_EN_DESACCORD:
		ecart_mesure(b, d);
		mh_buf_puts(b, ", mais le réseau et le PPP diffèrent de ");
		ecart_texte(b, d->ecart_controle);
		mh_buf_puts(b, " : solution douteuse.");
		break;
	case MH_PA_M_MODE_COMMUN:
		ecart_suite(b, d, ". Plusieurs bases s'écartent en même temps : le hub attend.");
		break;
	case MH_PA_M_QUALITE_DEGRADEE:
		ecart_suite(b, d, ". Signal dégradé sur cette base : mesure douteuse.");
		break;
	case MH_PA_M_PLAFOND:
		ecart_suite(b, d, " : trop grand pour une correction automatique. À vérifier sur place.");
		break;
	case MH_PA_M_REPERE_DOUTEUX:
		ecart_suite(b, d, ". La position semble exprimée dans un autre repère : à vérifier.");
		break;
	case MH_PA_M_ANTENNE_CHANGEE:
		ecart_suite(b, d,
			    ". L'antenne annoncée a changé : déclarer la nouvelle antenne avant toute correction.");
		break;
	case MH_PA_M_CHANGEMENT_DECLARE:
		ecart_suite(b, d,
			    ". Changement de position déclaré par la Station : le hub attend sa nouvelle position.");
		break;
	case MH_PA_M_DELAI:
		ecart_cause(b, d, "Une correction a déjà eu lieu récemment : le hub attend avant la suivante.");
		break;
	case MH_PA_M_TROP_DE_CORRECTIONS:
		ecart_cause(b, d, "Déjà ");
		mh_buf_putf(b,
			    "%" PRIu32
			    " corrections automatiques en 90 jours : le support de l'antenne est à vérifier sur place.",
			    ctx->corrections_90j);
		break;
	case MH_PA_M_SUSPENDU:
		ecart_suite(b, d, ". Corrections automatiques suspendues depuis une annulation.");
		break;
	case MH_PA_M_VERIFIEE:
	case MH_PA_M_STABLE:
		/* Jamais avec l'action « observer ». */
		break;
	}
}
