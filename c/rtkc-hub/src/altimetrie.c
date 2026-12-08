/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Réglages de l'altimétrie et calcul de la hauteur au-dessus du sol : voir altimetrie.h. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "altimetrie.h"

const char *const mh_alt_dossier_cles[MH_ALT_DOSSIERS] = {"geoid", "ign", "glo30", "glo90", "srtm"};
static const char *const dossiers_defaut[MH_ALT_DOSSIERS] = {"geoide", "ign", "glo30", "glo90", "srtm"};
const char *const mh_rover_geoide_ids[MH_RG_N] = {"relief", "egm96", "egm2008", "ellipsoide"};

void mh_alt_defaut(mh_alt_reglages *r)
{
	memset(r, 0, sizeof *r);
	r->geoide_actif = false;
	r->geoide = MH_GD_AUTO;
	r->relief = MH_REL_AUTO;
	r->rover = MH_RG_RELIEF;
	for (int i = 0; i < MH_ALT_DOSSIERS; i++)
		snprintf(r->dossiers[i], sizeof r->dossiers[i], "%s", dossiers_defaut[i]);
}

bool mh_alt_dossier_ok(const char *s, size_t n)
{
	if (!s || n == 0 || n >= MH_ALT_DOSSIER_MAX || s[0] == '/' || s[n - 1] == '/')
		return false;
	size_t debut = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i == n || s[i] == '/') {
			size_t l = i - debut;
			/* Segment vide (« // »), « . » ou « .. » : refusé. */
			if (l == 0 || (l == 1 && s[debut] == '.') || (l == 2 && s[debut] == '.' && s[debut + 1] == '.'))
				return false;
			debut = i + 1;
			continue;
		}
		char x = s[i];
		if (!((x >= 'a' && x <= 'z') || (x >= 'A' && x <= 'Z') || (x >= '0' && x <= '9') || x == '.' || x == '_' ||
		      x == '-'))
			return false;
	}
	return true;
}

static int faux(char *err, size_t n, const char *m)
{
	snprintf(err, n, "%s", m);
	return -1;
}

static bool texte(const json_t *v, const char **s, size_t *n)
{
	if (!json_is_string(v))
		return false;
	*s = json_string_value(v);
	*n = json_string_length(v);
	return memchr(*s, '\0', *n) == nullptr;
}

int mh_alt_appliquer(const json_t *o, mh_alt_reglages *r, char *err, size_t n)
{
	if (!json_is_object(o))
		return faux(err, n, "objet JSON attendu");
	mh_alt_reglages t = *r;
	const char *k;
	const json_t *v;
	json_object_foreach((json_t *)o, k, v)
	{
		const char *s;
		size_t l;
		if (!strcmp(k, "geoid_enabled")) {
			if (!json_is_boolean(v))
				return faux(err, n, "geoid_enabled : vrai ou faux attendu");
			t.geoide_actif = json_is_true(v);
		} else if (!strcmp(k, "geoid_model")) {
			int id = texte(v, &s, &l) ? mh_gd_id_lire(s, l) : -2;
			if (id < MH_GD_AUTO)
				return faux(err, n, "geoid_model : modèle inconnu");
			t.geoide = id;
		} else if (!strcmp(k, "geoid_custom_file")) {
			if (json_is_null(v) || (json_is_string(v) && json_string_length(v) == 0)) {
				t.perso[0] = '\0';
				continue;
			}
			if (!texte(v, &s, &l) || !mh_gd_nom_ok(s, l))
				return faux(err, n, "geoid_custom_file : nom de fichier .tif, .tiff ou .gtx attendu (lettres,"
						    " chiffres, « . », « _ », « - »)");
			memcpy(t.perso, s, l + 1);
		} else if (!strcmp(k, "relief_source")) {
			int id = texte(v, &s, &l) ? mh_rel_lire(s, l) : -1;
			if (id < 0)
				return faux(err, n, "relief_source : source inconnue");
			t.relief = id;
		} else if (!strcmp(k, "rover_geoid")) {
			int id = -1;
			if (texte(v, &s, &l))
				for (int i = 0; i < MH_RG_N; i++)
					if (strlen(mh_rover_geoide_ids[i]) == l && !memcmp(s, mh_rover_geoide_ids[i], l))
						id = i;
			if (id < 0)
				return faux(err, n, "rover_geoid : relief, egm96, egm2008 ou ellipsoide attendu");
			t.rover = id;
		} else if (!strcmp(k, "dirs")) {
			if (!json_is_object(v))
				return faux(err, n, "dirs : objet attendu");
			const char *dk;
			const json_t *dv;
			json_object_foreach((json_t *)v, dk, dv)
			{
				int i = -1;
				for (int j = 0; j < MH_ALT_DOSSIERS; j++)
					if (!strcmp(dk, mh_alt_dossier_cles[j]))
						i = j;
				if (i < 0)
					return faux(err, n, "dirs : dossier inconnu");
				if (!texte(dv, &s, &l) || !mh_alt_dossier_ok(s, l))
					return faux(err, n, "dirs : chemin relatif au dossier racine attendu (sans « .. »)");
				memcpy(t.dossiers[i], s, l + 1);
			}
		} else {
			return faux(err, n, "réglage inconnu");
		}
	}
	if (t.geoide == MH_GD_PERSO && !t.perso[0])
		return faux(err, n, "geoid_model custom : geoid_custom_file manque");
	*r = t;
	return 0;
}

int mh_alt_lire(const char *s, size_t n, mh_alt_reglages *r)
{
	mh_alt_defaut(r);
	json_error_t e;
	json_t *o = json_loadb(s, n, JSON_REJECT_DUPLICATES, &e);
	char err[160];
	int k = o ? mh_alt_appliquer(o, r, err, sizeof err) : -1;
	json_decref(o);
	if (k != 0)
		mh_alt_defaut(r);
	return k;
}

json_t *mh_alt_json(const mh_alt_reglages *r)
{
	json_t *d = json_object();
	for (int i = 0; d && i < MH_ALT_DOSSIERS; i++)
		if (json_object_set_new(d, mh_alt_dossier_cles[i], json_string(r->dossiers[i])) != 0) {
			json_decref(d);
			d = nullptr;
		}
	if (!d)
		return nullptr;
	const char *g = r->geoide == MH_GD_AUTO ? "auto" : mh_gd_modeles[r->geoide].id;
	return json_pack("{s:b, s:s, s:o, s:s, s:s, s:o}", "geoid_enabled", r->geoide_actif, "geoid_model", g,
			 "geoid_custom_file", r->perso[0] ? json_string(r->perso) : json_null(), "relief_source",
			 mh_rel_infos[r->relief].id, "rover_geoid", mh_rover_geoide_ids[r->rover], "dirs", d);
}

bool mh_alt_egal(const mh_alt_reglages *a, const mh_alt_reglages *b)
{
	if (a->geoide_actif != b->geoide_actif || a->geoide != b->geoide || a->relief != b->relief ||
	    a->rover != b->rover || strcmp(a->perso, b->perso))
		return false;
	for (int i = 0; i < MH_ALT_DOSSIERS; i++)
		if (strcmp(a->dossiers[i], b->dossiers[i]))
			return false;
	return true;
}

/* ------------------------------------------------------------------ hauteur au-dessus du sol */

mh_gd_id mh_alt_geoide_du_relief(mh_alt_datum d)
{
	switch (d) {
	case MH_ALT_EGM96:
		return MH_GD_EGM96;
	case MH_ALT_EGM2008:
		return MH_GD_EGM2008;
	case MH_ALT_NGF_IGN69:
		return MH_GD_RAF20;
	case MH_ALT_NGF_IGN78:
		return MH_GD_RAC23;
	}
	return MH_GD_EGM96;
}

void mh_alt_planifier(int rover, bool a_sep, double sep, mh_alt_datum d, mh_alt_plan *p)
{
	*p = (mh_alt_plan){.modele_sol = mh_alt_geoide_du_relief(d), .modele_rover = MH_GD_EGM96};
	if (a_sep && isfinite(sep) && sep != 0.0) {
		p->sep = true;
		p->geoide_sol = true;
		p->base = "hauteur_ellipsoidale";
		return;
	}
	p->note = a_sep && isfinite(sep) ? "separation_nulle" : "separation_absente";
	switch (rover) {
	case MH_RG_EGM96:
	case MH_RG_EGM2008: {
		mh_gd_id m = rover == MH_RG_EGM96 ? MH_GD_EGM96 : MH_GD_EGM2008;
		p->base = rover == MH_RG_EGM96 ? "geoide_recepteur_egm96" : "geoide_recepteur_egm2008";
		if (m != p->modele_sol) {
			p->geoide_rover = true;
			p->modele_rover = m;
			p->geoide_sol = true;
		}
		return;
	}
	case MH_RG_ELLIPSOIDE:
		p->base = "altitude_ellipsoidale";
		p->geoide_sol = true;
		return;
	default:
		p->base = "altitude_meme_geoide";
		return;
	}
}

double mh_alt_hauteur(const mh_alt_plan *p, double alt, double sep, double h_sol, double n_sol, double n_rover)
{
	double h = alt; /* hauteur du rover dans la référence du calcul */
	if (p->sep)
		h = alt + sep;
	else if (p->geoide_rover)
		h = alt + n_rover;
	double sol = p->geoide_sol ? h_sol + n_sol : h_sol;
	return h - sol;
}
