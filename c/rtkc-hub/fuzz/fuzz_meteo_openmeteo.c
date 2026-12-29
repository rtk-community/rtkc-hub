/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing des entrées extérieures du socle des sources météo (src/meteo_sources.c,
 * src/meteo_openmeteo.c) :
 *   octet 0 = 0 : réponse d'un serveur Open-Meteo lue par l'analyseur (corps JSON non fiable) ;
 *                 si elle est acceptée, la date, les grandeurs et les bornes sont plausibles ; si elle
 *                 est rejetée ou sans donnée, rien n'est gardé ;
 *   octet 0 = 1 : date « AAAA-MM-JJTHH:MM… » de la réponse ;
 *   octet 0 = 2 : gabarit d'adresse (réglage de l'administrateur) : accepté seulement s'il se remplit en
 *                 une adresse acceptable, sans paramètre ressemblant à une clé ;
 *   octet 0 = 3 : fichier de clé (contenu non fiable) lu par mh_meteo_cle_lire : la clé rendue est de
 *                 8 à 256 caractères permis ;
 *   octet 0 = 6 : fichier meta.json d'un serveur Open-Meteo local (dernière exécution du modèle) : accepté
 *                 seulement avec des heures plausibles (mise à disposition après l'initialisation) ; rejeté,
 *                 rien n'est gardé ; puis seuil et alerte calculés sans débordement ;
 *   autres octets 0 >= 4 : réglage JSON gardé en base, relu strictement, puis réécrit et relu à l'identique.
 * Le gabarit (octet 0 = 2) passe aussi par l'adresse de lecture de l'exécution : si elle est donnée,
 * elle est acceptable, sur le même hôte, et finit par « /static/meta.json ».
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "meteo_http.h"
#include "meteo_sources.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void reponse(const uint8_t *d, size_t n)
{
	const mh_meteo_module *m = mh_meteo_module_trouver("open-meteo");
	if (!m)
		abort();
	mh_meteo_obs o = {.a_p = true, .a_t = true, .a_rh = true, .a_h = true, .t_valid = 7};
	char err[120];
	mh_meteo_an r = m->analyser((const char *)d, n, 1797206400, &o, err, sizeof err);
	if (r == MH_METEO_AN_OK) {
		if (!(o.a_p || o.a_t || o.a_rh) || o.t_valid < 946684800 || o.t_valid > 1797206400 + 600)
			abort();
		char e2[120];
		if (!mh_meteo_bornes_ok(&o, e2, sizeof e2))
			abort();
	} else if (o.a_p || o.a_t || o.a_rh || o.a_h || o.t_valid != 0) {
		abort();
	}
	if (strlen(err) >= sizeof err)
		abort();
}

static void date(const uint8_t *d, size_t n)
{
	int64_t t;
	if (mh_meteo_temps_iso((const char *)d, n, &t) && (t < 946684800 || t > 4102444800))
		abort();
}

static void gabarit(const uint8_t *d, size_t n)
{
	char *g = malloc(n + 1);
	if (!g)
		return;
	memcpy(g, d, n);
	g[n] = 0;
	char err[200];
	if (strlen(g) == n && mh_meteo_gabarit_ok(g, err, sizeof err)) {
		mh_meteo_cellule c = {.lat_cd = -4890, .lon_cd = 18000, .pas_cd = 10};
		char u[1200];
		if (mh_meteo_gabarit_remplir(g, &c, u, sizeof u) == 0 && !mh_meteo_url_ok(u))
			abort();
	}
	const mh_meteo_module *m = mh_meteo_module_trouver("open-meteo");
	char x[1200], mo[80], e2[120];
	if (m && strlen(g) == n && m->exec_adresse(g, x, sizeof x, mo, sizeof mo, e2, sizeof e2)) {
		size_t lx = strlen(x), lm = strlen(mo);
		const char *fin = "/static/meta.json";
		if (lx < strlen(fin) || strcmp(x + lx - strlen(fin), fin) || lm == 0 || lm > 64 || strstr(x, "..") ||
		    strncmp(x, g, (size_t)(strstr(x, "/data/") - x)))
			abort();
		if (mh_meteo_gabarit_ok(g, e2, sizeof e2) && !mh_meteo_url_ok(x))
			abort();
	}
	free(g);
}

static void cle(const uint8_t *d, size_t n)
{
	char chemin[] = "/tmp/fuzz-meteo-cle.XXXXXX";
	int fd = mkstemp(chemin);
	if (fd < 0)
		return;
	size_t k = n > 5000 ? 5000 : n;
	if (write(fd, d, k) != (ssize_t)k) {
		close(fd);
		unlink(chemin);
		return;
	}
	close(fd);
	char out[MH_CLE_LONG_MAX + 1];
	for (int mode = 0; mode < 2; mode++)
		if (mh_meteo_cle_lire(chemin, mode ? "OM_KEY" : "", out, sizeof out) == 0) {
			size_t l = strlen(out);
			if (l < MH_CLE_LONG_MIN || l > MH_CLE_LONG_MAX)
				abort();
			for (size_t i = 0; i < l; i++)
				if (out[i] <= ' ' || out[i] >= 0x7f)
					abort();
			char u[2000];
			if (mh_meteo_url_avec_cle("https://e.invalid/p", "k", out, u, sizeof u) == 0 && strchr(u + 19, ' '))
				abort();
		}
	unlink(chemin);
}

static void meta(const uint8_t *d, size_t n)
{
	const mh_meteo_module *m = mh_meteo_module_trouver("open-meteo");
	if (!m || !m->exec_analyser)
		abort();
	const int64_t now = 1797630000;
	mh_meteo_execution x = {.init = 5};
	char err[120];
	if (m->exec_analyser((const char *)d, n, now, &x, err, sizeof err)) {
		if (x.init < 946684800 || x.init > now + 86400 || x.dispo < x.init || x.dispo > now + 3600 ||
		    (x.intervalle != 0 && (x.intervalle < 60 || x.intervalle > 86400 * 31)))
			abort();
		mh_meteo_etat e = {0};
		mh_meteo_note_exec(&e, now, 200, &x);
		mh_meteo_reglage_module r;
		mh_meteo_reglage_module_defaut(&r);
		r.exec_lire = true;
		int64_t s = mh_meteo_exec_seuil(&r, &e);
		if (s < 0 || (x.intervalle && s != 2 * x.intervalle))
			abort();
		(void)mh_meteo_exec_alerte(&r, &e, now);
		json_t *j = mh_meteo_etat_vers_json(&e);
		mh_meteo_etat f;
		if (!j || !mh_meteo_etat_de_json(j, &f) || f.exec.init != x.init || f.exec.dispo != x.dispo)
			abort();
		json_decref(j);
	} else if (x.init || x.dispo || x.intervalle || strlen(err) >= sizeof err) {
		abort();
	}
}

static void reglage(const uint8_t *d, size_t n)
{
	json_t *j = json_loadb((const char *)d, n, JSON_REJECT_DUPLICATES, nullptr);
	mh_meteo_reglage g;
	if (mh_meteo_reglage_de_json(j, &g)) {
		char err[200];
		if (!mh_meteo_reglage_ok(&g, err, sizeof err))
			abort();
		json_t *w = mh_meteo_reglage_vers_json(&g, j);
		mh_meteo_reglage h;
		if (!w || !mh_meteo_reglage_de_json(w, &h) || h.actif != g.actif || h.grille_cd != g.grille_cd ||
		    strcmp(h.module, g.module) || mh_meteo_source_locale(&h) != mh_meteo_source_locale(&g))
			abort();
		/* accord dispensé : seulement pour l'adresse d'origine, dont l'hôte est relu par l'autre analyseur */
		char hote[MH_METEO_HOTE_MAX + 1];
		if (mh_meteo_source_locale(&g) &&
		    (!mh_meteo_url_hote(g.m[mh_meteo_module_rang(g.module)].url, hote, sizeof hote) ||
		     strcmp(hote, MH_METEO_LOCAL_HOTE)))
			abort();
		json_decref(w);
	} else if (g.actif || g.module[0]) {
		abort(); /* illisible : tout reste éteint */
	}
	mh_meteo_etat e;
	if (mh_meteo_etat_de_json(j, &e)) {
		json_t *w = mh_meteo_etat_vers_json(&e);
		mh_meteo_etat f;
		if (!w || !mh_meteo_etat_de_json(w, &f) || f.appels_jour != e.appels_jour)
			abort();
		json_decref(w);
	}
	json_decref(j);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (!size)
		return 0;
	switch (data[0]) {
	case 0:
		reponse(data + 1, size - 1);
		break;
	case 1:
		date(data + 1, size - 1);
		break;
	case 2:
		gabarit(data + 1, size - 1);
		break;
	case 3:
		cle(data + 1, size - 1);
		break;
	case 6:
		meta(data + 1, size - 1);
		break;
	default:
		reglage(data + 1, size - 1);
		break;
	}
	return 0;
}
