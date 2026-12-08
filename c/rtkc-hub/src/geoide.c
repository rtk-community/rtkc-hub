/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ondulation du géoïde : voir geoide.h. Écrit pour le hub. Emprises des grilles françaises
 * relevées dans les fichiers de PROJ-data (fr_ign_*.tif, décembre 2026) ; l'essai
 * tests/test_altimetrie.c les confronte aux fichiers quand ils sont donnés.
 */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "geoide.h"

#define ETALAB "Licence Ouverte Etalab 2.0"
#define CREDIT_IGN(n) "IGN – grille " n " (géodésie, conversion PROJ-data) – Licence Ouverte Etalab 2.0"

const mh_gd_modele mh_gd_modeles[MH_GD_N] = {
    [MH_GD_RAF20] = {"raf20", "RAF20", "fr_ign_RAF20.tif", "France continentale", "NGF-IGN69", ETALAB,
		     CREDIT_IGN("RAF20"), 42.0, 51.5, -5.5, 8.5, true},
    [MH_GD_RAC23] = {"rac23", "RAC23", "fr_ign_RAC23.tif", "Corse", "NGF-IGN78", ETALAB, CREDIT_IGN("RAC23"),
		     41.2, 43.25, 8.383333, 9.75, true},
    [MH_GD_RAF18B] = {"raf18b", "RAF18b", "fr_ign_RAF18b.tif", "France continentale (grille de 2018)",
		      "NGF-IGN69", ETALAB, CREDIT_IGN("RAF18b"), 1.0, 0.0, 0.0, 0.0, true},
    [MH_GD_RAGTBT2016] = {"ragtbt2016", "RAGTBT2016", "fr_ign_RAGTBT2016.tif", "Guadeloupe", "IGN 1988", ETALAB,
			  CREDIT_IGN("RAGTBT2016"), 15.875, 16.589, -61.9, -61.072, true},
    [MH_GD_RAMART2016] = {"ramart2016", "RAMART2016", "fr_ign_RAMART2016.tif", "Martinique", "IGN 1987", ETALAB,
			  CREDIT_IGN("RAMART2016"), 14.298, 15.0, -61.3, -60.724, true},
    [MH_GD_RAR07] = {"rar07", "RAR07", "fr_ign_RAR07_bl.tif", "La Réunion", "IGN 1989", ETALAB, CREDIT_IGN("RAR07"),
		     -21.5, -20.75, 55.14, 55.94, true},
    [MH_GD_GGGUY15] = {"ggguy15", "GGGUY15", "fr_ign_ggguy15.tif", "Guyane", "NGG 1977", ETALAB,
		       CREDIT_IGN("GGGUY15"), 2.0, 6.0, -55.0, -51.0, true},
    [MH_GD_GGM23V2] = {"ggm23v2", "GGM23v2", "fr_ign_ggm23v2.tif", "Mayotte", "IGN 2023 Mayotte", ETALAB,
		       CREDIT_IGN("GGM23v2"), -13.2, -12.5, 44.8, 45.54, true},
    [MH_GD_RASPM2018] = {"raspm2018", "RASPM2018", "fr_ign_RASPM2018.tif", "Saint-Pierre-et-Miquelon", "Danger 1950",
			 ETALAB, CREDIT_IGN("RASPM2018"), 46.48, 47.29, -56.52, -56.0, true},
    [MH_GD_EGM2008] = {"egm2008", "EGM2008", "us_nga_egm08_25.tif", "Monde (grille de 2,5′)", "EGM2008",
		       "domaine public", "NGA – EGM2008, domaine public (grille PROJ-data us_nga_egm08_25)", -90.0,
		       90.0, -180.0, 180.0, false},
    [MH_GD_EGM96] = {"egm96", "EGM96", "us_nga_egm96_15.tif", "Monde (grille de 15′)", "EGM96", "domaine public",
		     "NGA – EGM96, domaine public (grille PROJ-data us_nga_egm96_15)", 1.0, 0.0, 0.0, 0.0, false},
    [MH_GD_PERSO] = {"custom", "Grille de l'administrateur", nullptr, "celle de la grille",
		     "celui de la grille de l'administrateur", "celle de la grille de l'administrateur",
		     "grille fournie par l'administrateur du hub (source et licence : voir sa documentation)", 1.0,
		     0.0, 0.0, 0.0, false},
};

/* Ordre du mode automatique : la Corse avant le continent (les emprises se recouvrent à l'ouest
 * de la Corse), puis l'outre-mer, puis le monde. */
static const mh_gd_id ordre_auto[] = {MH_GD_RAC23,   MH_GD_RAF20,   MH_GD_RAGTBT2016, MH_GD_RAMART2016, MH_GD_RAR07,
				      MH_GD_GGGUY15, MH_GD_GGM23V2, MH_GD_RASPM2018,  MH_GD_EGM2008};

int mh_gd_id_lire(const char *s, size_t n)
{
	if (n == 4 && !memcmp(s, "auto", 4))
		return MH_GD_AUTO;
	for (int i = 0; i < MH_GD_N; i++)
		if (strlen(mh_gd_modeles[i].id) == n && !memcmp(s, mh_gd_modeles[i].id, n))
			return i;
	return -2;
}

const char *mh_gd_raison(mh_gd_etat e)
{
	switch (e) {
	case MH_GD_OK:
		return "";
	case MH_GD_E_POSITION:
		return "position";
	case MH_GD_E_DOSSIER:
		return "dossier_absent";
	case MH_GD_E_ABSENTE:
		return "grille_absente";
	case MH_GD_E_ILLISIBLE:
		return "grille_illisible";
	case MH_GD_E_HORS:
		return "hors_grille";
	case MH_GD_E_VIDE:
		return "point_vide";
	}
	return "grille_illisible";
}

bool mh_gd_nom_ok(const char *s, size_t n)
{
	if (!s || n == 0 || n >= MH_GD_PERSO_MAX || s[0] == '.')
		return false;
	for (size_t i = 0; i < n; i++) {
		char x = s[i];
		if (!((x >= 'a' && x <= 'z') || (x >= 'A' && x <= 'Z') || (x >= '0' && x <= '9') || x == '.' || x == '_' ||
		      x == '-'))
			return false;
	}
	return (n > 4 && (!memcmp(s + n - 4, ".tif", 4) || !memcmp(s + n - 4, ".gtx", 4))) ||
	       (n > 5 && !memcmp(s + n - 5, ".tiff", 5));
}

void mh_gd_init(mh_gd_cache *c, const char *dossier, const char *perso)
{
	memset(c, 0, sizeof *c);
	size_t n = dossier ? strlen(dossier) : 0;
	if (n > 0 && dossier[0] == '/' && n < MH_GD_DOSSIER_MAX - MH_GD_PERSO_MAX - 2) {
		memcpy(c->dossier, dossier, n + 1);
		c->a_dossier = true;
	}
	size_t p = perso ? strlen(perso) : 0;
	if (p && mh_gd_nom_ok(perso, p))
		memcpy(c->perso, perso, p + 1);
}

void mh_gd_vider(mh_gd_cache *c)
{
	for (int i = 0; i < MH_GD_N; i++) {
		mh_rst_fermer(c->g[i]);
		c->g[i] = nullptr;
		c->vu[i] = false;
	}
}

static const char *fichier(const mh_gd_cache *c, mh_gd_id id)
{
	if (id == MH_GD_PERSO)
		return c->perso[0] ? c->perso : nullptr;
	return mh_gd_modeles[id].fichier;
}

static bool chemin(const mh_gd_cache *c, mh_gd_id id, char *out, size_t n)
{
	const char *f = fichier(c, id);
	if (!f)
		return false;
	int k = snprintf(out, n, "%s/%s", c->dossier, f);
	return k > 0 && (size_t)k < n;
}

bool mh_gd_present(const mh_gd_cache *c, mh_gd_id id, int64_t *taille)
{
	char p[MH_GD_DOSSIER_MAX + MH_GD_PERSO_MAX + 2];
	struct stat st;
	if (!c->a_dossier || !chemin(c, id, p, sizeof p) || stat(p, &st) != 0 || !S_ISREG(st.st_mode))
		return false;
	if (taille)
		*taille = (int64_t)st.st_size;
	return true;
}

static mh_gd_etat de_rst(mh_rst_etat e)
{
	switch (e) {
	case MH_RST_OK:
		return MH_GD_OK;
	case MH_RST_E_ABSENT:
		return MH_GD_E_ABSENTE;
	case MH_RST_E_HORS:
		return MH_GD_E_HORS;
	case MH_RST_E_VIDE:
		return MH_GD_E_VIDE;
	default:
		return MH_GD_E_ILLISIBLE;
	}
}

mh_gd_etat mh_gd_ondulation(mh_gd_cache *c, mh_gd_id id, double lat, double lon, int64_t maintenant_s, double *n)
{
	if ((int)id < 0 || id >= MH_GD_N)
		return MH_GD_E_ABSENTE;
	if (!isfinite(lat) || !isfinite(lon) || lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 360.0)
		return MH_GD_E_POSITION;
	if (!c->a_dossier)
		return MH_GD_E_DOSSIER;
	if (c->vu[id]) {
		int64_t age = maintenant_s - c->ouverte_s[id];
		int64_t vie = c->g[id] ? MH_GD_CACHE_S : MH_GD_ABSENT_S;
		if (age < 0 || age >= vie) {
			mh_rst_fermer(c->g[id]);
			c->g[id] = nullptr;
			c->vu[id] = false;
		}
	}
	if (!c->vu[id]) {
		char p[MH_GD_DOSSIER_MAX + MH_GD_PERSO_MAX + 2];
		c->vu[id] = true;
		c->ouverte_s[id] = maintenant_s;
		c->ouvertures++;
		c->etat[id] = chemin(c, id, p, sizeof p) ? mh_rst_ouvrir(p, &c->g[id]) : MH_RST_E_ABSENT;
	}
	if (!c->g[id])
		return de_rst(c->etat[id]);
	mh_rst_etat e = mh_rst_bilineaire(c->g[id], lon, lat, true, n);
	if (e == MH_RST_E_ILLISIBLE) {
		/* Grille tronquée ou disque en erreur : fermée, rouverte plus tard. */
		mh_rst_fermer(c->g[id]);
		c->g[id] = nullptr;
		c->etat[id] = e;
	}
	return de_rst(e);
}

static bool dans(const mh_gd_modele *m, double lat, double lon)
{
	return lat >= m->lat_min && lat <= m->lat_max && lon >= m->lon_min && lon <= m->lon_max;
}

int mh_gd_auto_choix(double lat, double lon, mh_gd_pays_fn pays, void *arg, int k)
{
	if (!isfinite(lat) || !isfinite(lon))
		return -1;
	int vus = 0;
	bool pays_lu = false;
	const char *p = nullptr;
	for (size_t i = 0; i < sizeof ordre_auto / sizeof ordre_auto[0]; i++) {
		const mh_gd_modele *m = &mh_gd_modeles[ordre_auto[i]];
		if (!dans(m, lat, lon))
			continue;
		if (m->france) {
			if (!pays_lu && pays) {
				p = pays(lat, lon, arg);
				pays_lu = true;
			}
			/* Pays connu et autre que la France (Suisse, Belgique, Sardaigne…) : grille écartée. */
			if (p && strcmp(p, "FRA") != 0)
				continue;
		}
		if (vus++ == k)
			return (int)ordre_auto[i];
	}
	return -1;
}

mh_gd_etat mh_gd_auto(mh_gd_cache *c, double lat, double lon, mh_gd_pays_fn pays, void *arg, int64_t maintenant_s,
		      double *n, mh_gd_id *utilise)
{
	if (!isfinite(lat) || !isfinite(lon) || lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) {
		*utilise = MH_GD_EGM2008;
		return MH_GD_E_POSITION;
	}
	mh_gd_etat e = MH_GD_E_HORS;
	for (int k = 0;; k++) {
		int id = mh_gd_auto_choix(lat, lon, pays, arg, k);
		if (id < 0)
			return e;
		*utilise = (mh_gd_id)id;
		e = mh_gd_ondulation(c, (mh_gd_id)id, lat, lon, maintenant_s, n);
		/* Hors de la grille ou valeur absente (mer d'une grille d'outre-mer) : modèle suivant.
		 * Grille absente ou illisible : pas de chiffre, la raison et le modèle qui manque. */
		if (e != MH_GD_E_HORS && e != MH_GD_E_VIDE)
			return e;
	}
}
