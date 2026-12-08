/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Décodeur GRIB2, partie « enveloppe » : découpage du tampon en messages et en sections, description
 * de chaque champ (identification, produit, grille), recherche d'un champ, lecture en un point et
 * conversions d'unités. Le décodage des valeurs est dans src/grib2_donnees.c.
 *
 * Numéros d'octets : ceux du manuel de l'OMM, à partir de 1 ; dans le code, l'octet N est p[N - 1].
 */
#include <math.h>
#include <stdarg.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "grib2_interne.h"

#define G2_ABSENT32 0xFFFFFFFFu
/* Tolérance sur une position de grille, en fraction de pas : un point « sur » un nœud ou un bord
 * malgré l'arrondi des doubles. */
#define G2_TOLERANCE 1e-9

int g2_erreur(char *err, size_t n, int code, const char *fmt, ...)
{
	if (err && n) {
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(err, n, fmt, ap);
		va_end(ap);
	}
	return code;
}

const char *mh_grib2_code_texte(int code)
{
	switch (code) {
	case MH_GRIB2_OK:
		return "succès";
	case MH_GRIB2_E_ARGUMENT:
		return "argument invalide";
	case MH_GRIB2_E_TRONQUE:
		return "données tronquées";
	case MH_GRIB2_E_FORMAT:
		return "structure GRIB2 invalide";
	case MH_GRIB2_E_EDITION:
		return "édition de GRIB non prise en charge";
	case MH_GRIB2_E_LIMITE:
		return "plafond dépassé";
	case MH_GRIB2_E_MEMOIRE:
		return "mémoire insuffisante";
	case MH_GRIB2_E_GRILLE:
		return "grille non prise en charge";
	case MH_GRIB2_E_PRODUIT:
		return "définition de produit non prise en charge";
	case MH_GRIB2_E_DONNEES:
		return "représentation des données non prise en charge";
	case MH_GRIB2_E_BITMAP:
		return "bitmap prédéfini non pris en charge";
	case MH_GRIB2_E_HORS_GRILLE:
		return "point hors de la grille";
	case MH_GRIB2_E_MANQUANT:
		return "valeur manquante";
	case MH_GRIB2_E_INTROUVABLE:
		return "champ introuvable";
	case MH_GRIB2_E_VALEUR:
		return "valeur non finie ou hors domaine";
	case MH_GRIB2_E_BZ2:
		return "enveloppe bzip2 invalide";
	default:
		return "code inconnu";
	}
}

/* ---- Temps --------------------------------------------------------------------------------- */

static int g2_bissextile(int64_t a)
{
	return (a % 4 == 0 && a % 100 != 0) || a % 400 == 0;
}

/* Années bissextiles strictement avant l'année a (a >= 1). */
static int64_t g2_bissextiles_avant(int64_t a)
{
	a--;
	return a / 4 - a / 100 + a / 400;
}

/* Date civile UTC → secondes Unix. 0 si la date n'existe pas. */
static int g2_date(const uint8_t *p, int64_t *t)
{
	static const int cumul[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
	static const int duree[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	const int64_t a = g2_u16(p);
	const int m = p[2], j = p[3], h = p[4], mi = p[5], s = p[6];
	if (a < 1 || a > 9999 || m < 1 || m > 12 || j < 1 || h > 23 || mi > 59 || s > 59)
		return 0;
	const int bis = g2_bissextile(a);
	if (j > duree[m - 1] + (m == 2 && bis))
		return 0;
	int64_t jours = (a - 1970) * 365 + g2_bissextiles_avant(a) - g2_bissextiles_avant(1970) + cumul[m - 1] +
			(m > 2 && bis) + (j - 1);
	*t = jours * 86400 + h * 3600 + mi * 60 + s;
	return 1;
}

/* Secondes d'une unité de la table 4.4 ; 0 si elle n'a pas de durée fixe (mois, année…). */
static int64_t g2_unite_secondes(unsigned u)
{
	switch (u) {
	case 0:
		return 60;
	case 1:
		return 3600;
	case 2:
		return 86400;
	case 10:
		return 3 * 3600;
	case 11:
		return 6 * 3600;
	case 12:
		return 12 * 3600;
	case 13:
		return 1;
	default:
		return 0;
	}
}

/* ---- Section 3 : grille -------------------------------------------------------------------- */

/* Écart d'angle replié dans [-180, 180]. */
static double g2_ecart(double a)
{
	a = fmod(a, 360.0);
	if (a > 180.0)
		a -= 360.0;
	else if (a < -180.0)
		a += 360.0;
	return a;
}

static double g2_mod360(double a)
{
	a = fmod(a, 360.0);
	if (a < 0)
		a += 360.0;
	return a >= 360.0 ? 0.0 : a;
}

/* Grille 3.0 (latitude/longitude régulière), p = section entière, l >= 72 vérifié. */
static int g2_grille_latlon(const uint8_t *p, mh_grib2_grille *g, char *err, size_t en)
{
	const uint32_t ni = g2_u32(p + 30), nj = g2_u32(p + 34);
	const uint32_t base = g2_u32(p + 38), sub = g2_u32(p + 42);
	const uint8_t drapeaux = p[54], bal = p[71];
	if (ni == 0 || nj == 0 || ni == G2_ABSENT32 || nj == G2_ABSENT32)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "grille : Ni ou Nj nul ou absent");
	uint64_t total;
	if (ckd_mul(&total, (uint64_t)ni, (uint64_t)nj) || total != g->points)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "grille : Ni × Nj (%u × %u) diffère du nombre de points (%u)",
				 ni, nj, g->points);
	double unite = 1e-6;
	if (base != 0 && base != G2_ABSENT32) {
		if (sub == 0 || sub == G2_ABSENT32)
			return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "grille : angle de base sans subdivisions");
		unite = (double)base / (double)sub;
	}
	const double la1 = (double)g2_s32(p + 46) * unite, lo1 = (double)g2_s32(p + 50) * unite;
	const double la2 = (double)g2_s32(p + 55) * unite, lo2 = (double)g2_s32(p + 59) * unite;
	if (!(fabs(la1) <= 90.0) || !(fabs(la2) <= 90.0) || !(fabs(lo1) <= 360.0) || !(fabs(lo2) <= 360.0))
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "grille : latitude ou longitude hors bornes");
	const uint32_t di = g2_u32(p + 63), dj = g2_u32(p + 67);
	const double si = (bal & MH_GRIB2_BAL_I_NEGATIF) ? -1.0 : 1.0;
	const double sj = (bal & MH_GRIB2_BAL_J_POSITIF) ? 1.0 : -1.0;

	double pi = 0.0, pj = 0.0;
	if (ni > 1) {
		if ((drapeaux & 0x20u) && di != G2_ABSENT32) {
			pi = (double)di * unite;
			if (!(pi > 0.0) || !((double)(ni - 1) * pi <= 360.0))
				return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "grille : pas en longitude invalide");
			if (fabs(g2_ecart(lo1 + si * (double)(ni - 1) * pi - lo2)) > pi / 2)
				return g2_erreur(err, en, MH_GRIB2_E_FORMAT,
						 "grille : dernière longitude incohérente avec le pas");
		} else {
			pi = g2_mod360(si * (lo2 - lo1)) / (double)(ni - 1);
			if (!(pi > 0.0))
				return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "grille : étendue en longitude nulle");
		}
	}
	if (nj > 1) {
		if ((drapeaux & 0x10u) && dj != G2_ABSENT32) {
			pj = (double)dj * unite;
			if (!(pj > 0.0))
				return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "grille : pas en latitude invalide");
			if (fabs(la1 + sj * (double)(nj - 1) * pj - la2) > pj / 2)
				return g2_erreur(err, en, MH_GRIB2_E_FORMAT,
						 "grille : dernière latitude incohérente avec le pas et le balayage");
		} else {
			pj = sj * (la2 - la1) / (double)(nj - 1);
			if (!(pj > 0.0))
				return g2_erreur(err, en, MH_GRIB2_E_FORMAT,
						 "grille : latitudes incohérentes avec le sens de balayage");
		}
	}
	/* Grille décalée d'un demi-pas : prise en charge seulement si TOUS les points le sont. */
	const unsigned dec_i = bal & (MH_GRIB2_BAL_DECAL_I_IMPAIR | MH_GRIB2_BAL_DECAL_I_PAIR);
	if (dec_i && dec_i != (MH_GRIB2_BAL_DECAL_I_IMPAIR | MH_GRIB2_BAL_DECAL_I_PAIR)) {
		g->etat = MH_GRIB2_E_GRILLE; /* lignes en quinconce */
		return MH_GRIB2_OK;
	}
	if (dec_i && (bal & MH_GRIB2_BAL_NI_REDUIT)) {
		g->etat = MH_GRIB2_E_GRILLE; /* lignes décalées plus courtes d'un point */
		return MH_GRIB2_OK;
	}
	double lat0 = la1, lon0 = lo1;
	if (dec_i)
		lon0 += si * pi / 2;
	if (bal & MH_GRIB2_BAL_DECAL_J)
		lat0 += sj * pj / 2;
	const double lat_fin = lat0 + sj * (double)(nj - 1) * pj;
	if (fabs(lat0) > 90.0 + 1e-9 || fabs(lat_fin) > 90.0 + 1e-9)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "grille : latitudes au-delà des pôles");
	g->ni = ni;
	g->nj = nj;
	g->balayage = bal;
	g->lat0 = lat0;
	g->lon0 = g2_mod360(lon0);
	g->pas_i = si * pi;
	g->pas_j = sj * pj;
	g->periodique = ni > 1 && fabs((double)ni * pi - 360.0) < pi * 0.01;
	g->etat = MH_GRIB2_OK;
	return MH_GRIB2_OK;
}

static int g2_section3(const uint8_t *p, size_t l, mh_grib2_grille *g, char *err, size_t en)
{
	memset(g, 0, sizeof *g);
	g->etat = MH_GRIB2_E_GRILLE;
	if (l < 14)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "section 3 trop courte (%zu octets)", l);
	g->points = g2_u32(p + 6);
	g->modele = (uint16_t)g2_u16(p + 12);
	if (p[5] != 0 || p[10] != 0 || g->modele != 0)
		return MH_GRIB2_OK; /* grille prédéfinie, réduite, ou autre template : refus à la lecture */
	if (l < 72)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "grille 3.0 trop courte (%zu octets)", l);
	return g2_grille_latlon(p, g, err, en);
}

/* ---- Section 4 : produit ------------------------------------------------------------------- */

static void g2_niveau(const uint8_t *p, uint8_t *type, int *connu, double *valeur)
{
	*type = p[0];
	*connu = 0;
	*valeur = 0.0;
	if (p[0] == 255 || p[1] == 255 || g2_u32(p + 2) == G2_ABSENT32)
		return;
	const int echelle = (p[1] & 0x80u) ? -(int)(p[1] & 0x7Fu) : (int)p[1];
	*valeur = (double)g2_s32(p + 2) * pow(10.0, -echelle);
	*connu = 1;
}

static int g2_section4(const uint8_t *p, size_t l, mh_grib2_champ *c, char *err, size_t en)
{
	if (l < 11)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "section 4 trop courte (%zu octets)", l);
	const size_t coord = (size_t)g2_u16(p + 5) * 4u;
	c->modele_produit = (uint16_t)g2_u16(p + 7);
	c->categorie = p[9];
	c->numero = p[10];
	c->etat_produit = MH_GRIB2_E_PRODUIT;
	c->niveau_type = 255;
	c->niveau2_type = 255;
	c->niveau_connu = c->niveau2_connu = 0;
	c->niveau = c->niveau2 = 0.0;
	c->unite_temps = 255;
	c->echeance = 0;
	c->echeance_connue = c->validite_connue = c->intervalle = 0;
	c->echeance_s = c->validite = 0;
	c->statistique = 255;
	c->duree = 0;
	c->duree_unite = 255;
	if (c->modele_produit != 0 && c->modele_produit != 8)
		return MH_GRIB2_OK;
	size_t fixe = 34;
	if (c->modele_produit == 8) {
		if (l < 58 || p[41] < 1)
			return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "produit 4.8 trop court ou sans intervalle");
		fixe = 46u + 12u * (size_t)p[41];
	}
	if (l < fixe || l - fixe < coord)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "section 4 trop courte pour son template (%zu octets)", l);
	c->unite_temps = p[17];
	const int64_t ech = g2_s32(p + 18);
	c->echeance = (int32_t)ech;
	const int64_t us = g2_unite_secondes(p[17]);
	if (us) {
		c->echeance_connue = 1;
		c->echeance_s = ech * us;
		c->validite = c->reference + c->echeance_s;
		c->validite_connue = 1;
	}
	g2_niveau(p + 22, &c->niveau_type, &c->niveau_connu, &c->niveau);
	g2_niveau(p + 28, &c->niveau2_type, &c->niveau2_connu, &c->niveau2);
	if (c->modele_produit == 8) {
		c->intervalle = 1;
		c->statistique = p[46];
		c->duree_unite = p[48];
		c->duree = g2_u32(p + 49);
		int64_t fin;
		c->validite_connue = g2_date(p + 34, &fin);
		c->validite = c->validite_connue ? fin : 0;
	}
	c->etat_produit = MH_GRIB2_OK;
	return MH_GRIB2_OK;
}

/* ---- Section 5 : représentation des données ------------------------------------------------ */

static int g2_section5(const uint8_t *p, size_t l, mh_grib2_champ *c, char *err, size_t en)
{
	if (l < 11)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "section 5 trop courte (%zu octets)", l);
	c->valeurs = g2_u32(p + 5);
	c->modele_donnees = (uint16_t)g2_u16(p + 9);
	c->bits = 0;
	c->etat_donnees = MH_GRIB2_E_DONNEES;
	size_t mini;
	switch (c->modele_donnees) {
	case 0:
		mini = 21;
		break;
	case 2:
		mini = 47;
		break;
	case 3:
		mini = 49;
		break;
	case 42:
		mini = 25;
		break;
	default:
		return MH_GRIB2_OK;
	}
	if (l < mini)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "section 5 trop courte pour le template 5.%u (%zu octets)",
				 (unsigned)c->modele_donnees, l);
	c->bits = p[19];
	if (c->bits > 32)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "%u bits par valeur (32 au plus)", (unsigned)c->bits);
	c->etat_donnees = MH_GRIB2_OK;
	return MH_GRIB2_OK;
}

/* ---- Ouverture ----------------------------------------------------------------------------- */

static int g2_ajouter(mh_grib2 *f, const g2_champ *c, char *err, size_t en)
{
	if (f->nc >= f->lim.champs_max)
		return g2_erreur(err, en, MH_GRIB2_E_LIMITE, "plus de %zu champs dans le fichier", f->lim.champs_max);
	if (f->nc == f->cap) {
		size_t cap = f->cap ? f->cap * 2 : 16, octets;
		if (cap > f->lim.champs_max)
			cap = f->lim.champs_max;
		if (ckd_mul(&octets, cap, sizeof *f->c))
			return g2_erreur(err, en, MH_GRIB2_E_LIMITE, "trop de champs");
		g2_champ *p = realloc(f->c, octets);
		if (!p)
			return g2_erreur(err, en, MH_GRIB2_E_MEMOIRE, "mémoire insuffisante pour la liste des champs");
		f->c = p;
		f->cap = cap;
	}
	f->c[f->nc++] = *c;
	return MH_GRIB2_OK;
}

/* Un message : m pointe sur « GRIB », lm est sa longueur annoncée, déjà bornée par le tampon. */
static int g2_message(mh_grib2 *f, const uint8_t *m, size_t lm, size_t rang, char *err, size_t en)
{
	if (memcmp(m + lm - 4, "7777", 4) != 0)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "message %zu : fin « 7777 » absente à la longueur annoncée",
				 rang);
	g2_champ c;
	memset(&c, 0, sizeof c);
	c.pub.message = rang;
	c.pub.decalage = (size_t)(m - f->d);
	c.pub.discipline = m[6];
	const size_t fin = lm - 4;
	size_t pos = 16;
	unsigned prec = 0; /* numéro de la section précédente */
	int a_bitmap = 0;
	size_t champs = 0;
	const uint8_t *bm = nullptr;
	size_t lbm = 0;
	while (pos < fin) {
		if (fin - pos < 5)
			return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "message %zu : section tronquée à l'octet %zu", rang,
					 pos);
		const uint8_t *p = m + pos;
		const size_t l = g2_u32(p);
		const unsigned num = p[4];
		if (l < 5 || l > fin - pos)
			return g2_erreur(err, en, MH_GRIB2_E_FORMAT,
					 "message %zu : section %u de longueur mensongère (%zu octets, %zu restants)", rang,
					 num, l, fin - pos);
		/* Ordre permis : 1, [2], 3, 4, 5, 6, 7, puis reprise en 2, 3 ou 4. */
		const int ordre = (num == 1 && prec == 0) || (num == 2 && (prec == 1 || prec == 7)) ||
				  (num == 3 && (prec == 1 || prec == 2 || prec == 7)) ||
				  (num == 4 && (prec == 3 || prec == 7)) || (num == 5 && prec == 4) ||
				  (num == 6 && prec == 5) || (num == 7 && prec == 6);
		if (!ordre)
			return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "message %zu : section %u inattendue après la section %u",
					 rang, num, prec);
		int r = MH_GRIB2_OK;
		switch (num) {
		case 1:
			if (l < 21)
				return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "message %zu : section 1 trop courte", rang);
			c.pub.centre = (uint16_t)g2_u16(p + 5);
			c.pub.sous_centre = (uint16_t)g2_u16(p + 7);
			c.pub.tables = p[9];
			c.pub.tables_locales = p[10];
			c.pub.sens_reference = p[11];
			if (!g2_date(p + 12, &c.pub.reference))
				return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "message %zu : date de référence invalide",
						 rang);
			break;
		case 2:
			break; /* usage local : ignorée */
		case 3:
			r = g2_section3(p, l, &c.pub.grille, err, en);
			a_bitmap = 0; /* un bitmap ne vaut que pour sa grille */
			break;
		case 4:
			r = g2_section4(p, l, &c.pub, err, en);
			break;
		case 5:
			r = g2_section5(p, l, &c.pub, err, en);
			c.s5 = p;
			c.l5 = l;
			break;
		case 6:
			if (l < 6)
				return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "message %zu : section 6 trop courte", rang);
			c.pub.bitmap = p[5];
			c.bm = nullptr;
			c.lbm = 0;
			if (p[5] == 0) {
				if ((uint64_t)(l - 6) * 8u < c.pub.grille.points)
					return g2_erreur(err, en, MH_GRIB2_E_TRONQUE,
							 "message %zu : bitmap plus court que la grille", rang);
				bm = p + 6;
				lbm = l - 6;
				a_bitmap = 1;
				c.bm = bm;
				c.lbm = lbm;
			} else if (p[5] == 254) {
				if (!a_bitmap)
					return g2_erreur(err, en, MH_GRIB2_E_FORMAT,
							 "message %zu : bitmap « déjà défini » sans bitmap précédent", rang);
				c.bm = bm;
				c.lbm = lbm;
			} else if (p[5] != 255) {
				if (c.pub.etat_donnees == MH_GRIB2_OK)
					c.pub.etat_donnees = MH_GRIB2_E_BITMAP;
			}
			break;
		case 7:
			c.s7 = p + 5;
			c.l7 = l - 5;
			r = g2_ajouter(f, &c, err, en);
			champs++;
			break;
		default:
			return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "message %zu : section %u inconnue", rang, num);
		}
		if (r != MH_GRIB2_OK)
			return r;
		prec = num;
		pos += l;
	}
	if (prec != 7 || champs == 0)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "message %zu : fini après la section %u, sans données", rang,
				 prec);
	return MH_GRIB2_OK;
}

int mh_grib2_ouvrir(const uint8_t *d, size_t n, const mh_grib2_limites *lim, mh_grib2 **fichier, char *err, size_t en)
{
	if (err && en)
		err[0] = '\0';
	if (fichier)
		*fichier = nullptr;
	if (!d || !fichier)
		return g2_erreur(err, en, MH_GRIB2_E_ARGUMENT, "argument invalide");
	mh_grib2 *f = calloc(1, sizeof *f);
	if (!f)
		return g2_erreur(err, en, MH_GRIB2_E_MEMOIRE, "mémoire insuffisante");
	f->d = d;
	f->n = n;
	if (lim)
		f->lim = *lim;
	if (!f->lim.points_max)
		f->lim.points_max = MH_GRIB2_POINTS_DEFAUT;
	if (!f->lim.memoire_max)
		f->lim.memoire_max = MH_GRIB2_MEMOIRE_DEFAUT;
	if (!f->lim.champs_max)
		f->lim.champs_max = MH_GRIB2_CHAMPS_DEFAUT;

	int r = MH_GRIB2_OK;
	size_t pos = 0, rang = 0;
	if (n == 0)
		r = g2_erreur(err, en, MH_GRIB2_E_TRONQUE, "fichier vide");
	while (r == MH_GRIB2_OK && pos < n) {
		const uint8_t *m = d + pos;
		const size_t reste = n - pos;
		if (reste < 16) {
			r = g2_erreur(err, en, MH_GRIB2_E_TRONQUE, "message %zu : en-tête tronqué à l'octet %zu", rang, pos);
			break;
		}
		if (memcmp(m, "GRIB", 4) != 0) {
			r = g2_erreur(err, en, MH_GRIB2_E_FORMAT, "octet %zu : « GRIB » attendu (message %zu)", pos, rang);
			break;
		}
		if (m[7] != 2) {
			r = g2_erreur(err, en, MH_GRIB2_E_EDITION, "message %zu : GRIB édition %u (seule l'édition 2 est lue)",
				      rang, (unsigned)m[7]);
			break;
		}
		const uint64_t lm = g2_u64(m + 8);
		if (lm < 16 + 21 + 4) {
			r = g2_erreur(err, en, MH_GRIB2_E_FORMAT, "message %zu : longueur annoncée trop petite", rang);
			break;
		}
		if (lm > reste) {
			r = g2_erreur(err, en, MH_GRIB2_E_TRONQUE,
				      "message %zu : %llu octets annoncés, %zu présents", rang, (unsigned long long)lm,
				      reste);
			break;
		}
		r = g2_message(f, m, (size_t)lm, rang, err, en);
		pos += (size_t)lm;
		rang++;
	}
	if (r != MH_GRIB2_OK) {
		mh_grib2_fermer(f);
		return r;
	}
	*fichier = f;
	return MH_GRIB2_OK;
}

void mh_grib2_fermer(mh_grib2 *f)
{
	if (!f)
		return;
	free(f->c);
	free(f);
}

size_t mh_grib2_nombre(const mh_grib2 *f)
{
	return f ? f->nc : 0;
}

const mh_grib2_champ *mh_grib2_champ_n(const mh_grib2 *f, size_t rang)
{
	return f && rang < f->nc ? &f->c[rang].pub : nullptr;
}

/* ---- Recherche ----------------------------------------------------------------------------- */

const mh_grib2_id MH_GRIB2_PRESSION_SOL = {0, 3, 0, 1, 0, 0.0};
const mh_grib2_id MH_GRIB2_TEMPERATURE_2M = {0, 0, 0, 103, 1, 2.0};
const mh_grib2_id MH_GRIB2_ROSEE_2M = {0, 0, 6, 103, 1, 2.0};
const mh_grib2_id MH_GRIB2_HUMIDITE_2M = {0, 1, 1, 103, 1, 2.0};
const mh_grib2_id MH_GRIB2_VAPEUR_INTEGREE = {0, 1, 64, -1, 0, 0.0};
const mh_grib2_id MH_GRIB2_ALTITUDE_SOL = {0, 3, 6, 1, 0, 0.0};

int mh_grib2_trouver(const mh_grib2 *f, const mh_grib2_id *id, size_t depuis, size_t *rang)
{
	if (!f || !id || !rang)
		return MH_GRIB2_E_ARGUMENT;
	for (size_t i = depuis; i < f->nc; i++) {
		const mh_grib2_champ *c = &f->c[i].pub;
		if (id->discipline >= 0 && id->discipline != c->discipline)
			continue;
		if (id->categorie >= 0 && id->categorie != c->categorie)
			continue;
		if (id->numero >= 0 && id->numero != c->numero)
			continue;
		if (id->niveau_type >= 0 || id->avec_niveau) {
			/* le niveau n'est connu que pour un produit pris en charge */
			if (c->etat_produit != MH_GRIB2_OK)
				continue;
			if (id->niveau_type >= 0 && id->niveau_type != c->niveau_type)
				continue;
			if (id->avec_niveau && (!c->niveau_connu || fabs(c->niveau - id->niveau) > 1e-6))
				continue;
		}
		*rang = i;
		return MH_GRIB2_OK;
	}
	return MH_GRIB2_E_INTROUVABLE;
}

/* ---- Lecture en un point ------------------------------------------------------------------- */

int mh_grib2_noeud(const mh_grib2_grille *g, uint32_t i, uint32_t j, double *lat, double *lon, size_t *rang)
{
	if (!g)
		return MH_GRIB2_E_ARGUMENT;
	if (g->etat != MH_GRIB2_OK)
		return g->etat;
	if (i >= g->ni || j >= g->nj)
		return MH_GRIB2_E_HORS_GRILLE;
	if (lat)
		*lat = g->lat0 + (double)j * g->pas_j;
	if (lon)
		*lon = g2_mod360(g->lon0 + (double)i * g->pas_i);
	if (rang) {
		const int alterne = (g->balayage & MH_GRIB2_BAL_ALTERNE) != 0;
		if (g->balayage & MH_GRIB2_BAL_J_CONSECUTIF) {
			const uint32_t jj = (alterne && (i & 1u)) ? g->nj - 1 - j : j;
			*rang = (size_t)i * g->nj + jj;
		} else {
			const uint32_t ii = (alterne && (j & 1u)) ? g->ni - 1 - i : i;
			*rang = (size_t)j * g->ni + ii;
		}
	}
	return MH_GRIB2_OK;
}

/* Position fractionnaire x (en pas) → indice bas, fraction. n = nombre de nœuds, x dans [0, n - 1]
 * (ou [0, n[ si la grille fait le tour). 0 si hors grille. */
static int g2_cellule(double x, uint32_t n, int tour, uint32_t *bas, double *frac)
{
	const double dernier = (double)(n - 1);
	if (!(x >= -G2_TOLERANCE))
		return 0;
	if (x < 0)
		x = 0;
	if (!tour && x > dernier) {
		if (x > dernier + G2_TOLERANCE)
			return 0;
		x = dernier;
	}
	double b = floor(x), fr = x - b;
	if (fr < G2_TOLERANCE) {
		fr = 0;
	} else if (fr > 1.0 - G2_TOLERANCE) {
		fr = 0;
		b += 1;
	}
	if (b > dernier) {
		if (!tour || b > dernier + 1)
			return 0;
		b = 0; /* tour complet : retour à la première colonne */
	}
	*bas = (uint32_t)b;
	*frac = fr;
	return 1;
}

int mh_grib2_point(const mh_grib2_grille *g, const mh_grib2_valeurs *v, double lat, double lon,
		   mh_grib2_interpolation mode, double *valeur)
{
	if (!g || !v || !valeur || !v->v)
		return MH_GRIB2_E_ARGUMENT;
	if (g->etat != MH_GRIB2_OK)
		return g->etat;
	if (v->n != g->points || (uint64_t)g->ni * g->nj != g->points)
		return MH_GRIB2_E_ARGUMENT;
	if (mode != MH_GRIB2_BILINEAIRE && mode != MH_GRIB2_PLUS_PROCHE)
		return MH_GRIB2_E_ARGUMENT;
	if (!isfinite(lat) || !isfinite(lon) || fabs(lon) > 720.0)
		return MH_GRIB2_E_ARGUMENT;
	if (fabs(lat) > 90.0)
		return MH_GRIB2_E_HORS_GRILLE;

	uint32_t i0 = 0, j0 = 0;
	double fx = 0, fy = 0;
	if (g->ni == 1) {
		if (fabs(g2_ecart(lon - g->lon0)) > 1e-9)
			return MH_GRIB2_E_HORS_GRILLE;
	} else {
		const double sens = g->pas_i > 0 ? 1.0 : -1.0;
		double dx = g2_mod360(sens * (lon - g->lon0));
		const double pas = g->periodique ? 360.0 / (double)g->ni : fabs(g->pas_i);
		/* juste à l'ouest du premier point, à l'arrondi près : c'est le premier point */
		if (360.0 - dx < G2_TOLERANCE * pas)
			dx = 0;
		if (!g2_cellule(dx / pas, g->ni, g->periodique, &i0, &fx))
			return MH_GRIB2_E_HORS_GRILLE;
	}
	if (g->nj == 1) {
		if (fabs(lat - g->lat0) > 1e-9)
			return MH_GRIB2_E_HORS_GRILLE;
	} else {
		if (!g2_cellule((lat - g->lat0) / g->pas_j, g->nj, 0, &j0, &fy))
			return MH_GRIB2_E_HORS_GRILLE;
	}
	const uint32_t i1 = fx > 0 ? (i0 + 1 == g->ni ? 0 : i0 + 1) : i0;
	const uint32_t j1 = fy > 0 ? j0 + 1 : j0;
	if (i1 >= g->ni || j1 >= g->nj)
		return MH_GRIB2_E_HORS_GRILLE;
	if (mode == MH_GRIB2_PLUS_PROCHE) {
		size_t r;
		int e = mh_grib2_noeud(g, fx > 0.5 ? i1 : i0, fy > 0.5 ? j1 : j0, nullptr, nullptr, &r);
		if (e != MH_GRIB2_OK)
			return e;
		if (r >= v->n)
			return MH_GRIB2_E_ARGUMENT;
		if (!isfinite(v->v[r]))
			return MH_GRIB2_E_MANQUANT;
		*valeur = v->v[r];
		return MH_GRIB2_OK;
	}
	const uint32_t ci[4] = {i0, i1, i0, i1}, cj[4] = {j0, j0, j1, j1};
	const double poids[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
	double somme = 0;
	for (int k = 0; k < 4; k++) {
		if (poids[k] == 0)
			continue;
		size_t r;
		int e = mh_grib2_noeud(g, ci[k], cj[k], nullptr, nullptr, &r);
		if (e != MH_GRIB2_OK)
			return e;
		if (r >= v->n)
			return MH_GRIB2_E_ARGUMENT;
		if (!isfinite(v->v[r]))
			return MH_GRIB2_E_MANQUANT;
		somme += poids[k] * v->v[r];
	}
	if (!isfinite(somme))
		return MH_GRIB2_E_VALEUR;
	*valeur = somme;
	return MH_GRIB2_OK;
}

/* ---- Unités -------------------------------------------------------------------------------- */

#define G2_ZERO_C 273.15
/* Magnus sur l'eau liquide, Alduchov et Eskridge (1996) : e_s(t) = 6,1094 exp(17,625 t / (243,04 + t)),
 * t en °C. Domaine d'emploi retenu ici : -80 °C à +60 °C. */
#define G2_MAGNUS_A 17.625
#define G2_MAGNUS_B 243.04

int mh_grib2_pa_vers_hpa(double pa, double *hpa)
{
	if (!hpa || !isfinite(pa) || pa < 0)
		return MH_GRIB2_E_VALEUR;
	*hpa = pa / 100.0;
	return MH_GRIB2_OK;
}

int mh_grib2_k_vers_c(double k, double *c)
{
	if (!c || !isfinite(k) || k < 0)
		return MH_GRIB2_E_VALEUR;
	*c = k - G2_ZERO_C;
	return MH_GRIB2_OK;
}

static int g2_celsius_magnus(double k, double *t)
{
	if (!isfinite(k))
		return 0;
	*t = k - G2_ZERO_C;
	return *t >= -80.0 && *t <= 60.0;
}

int mh_grib2_humidite_relative(double t_k, double td_k, double *pourcent)
{
	double t, td;
	if (!pourcent || !g2_celsius_magnus(t_k, &t) || !g2_celsius_magnus(td_k, &td))
		return MH_GRIB2_E_VALEUR;
	/* un point de rosée au-dessus de la température, au-delà de l'arrondi du fichier, est une erreur */
	if (td > t + 0.5)
		return MH_GRIB2_E_VALEUR;
	double h = 100.0 * exp(G2_MAGNUS_A * td / (G2_MAGNUS_B + td) - G2_MAGNUS_A * t / (G2_MAGNUS_B + t));
	if (h > 100.0)
		h = 100.0;
	*pourcent = h;
	return MH_GRIB2_OK;
}

int mh_grib2_point_de_rosee(double t_k, double pourcent, double *td_k)
{
	double t;
	if (!td_k || !g2_celsius_magnus(t_k, &t) || !isfinite(pourcent) || pourcent <= 0.0 || pourcent > 100.5)
		return MH_GRIB2_E_VALEUR;
	if (pourcent > 100.0)
		pourcent = 100.0;
	const double g = log(pourcent / 100.0) + G2_MAGNUS_A * t / (G2_MAGNUS_B + t);
	*td_k = G2_MAGNUS_B * g / (G2_MAGNUS_A - g) + G2_ZERO_C;
	return MH_GRIB2_OK;
}
