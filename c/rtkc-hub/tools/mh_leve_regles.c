/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Règle N du protocole du levé absolu, en ligne de commande, pour les scripts de l'épreuve. Même code C que le hub
 * et la Station (src/leve_controle.c) ; rien n'est décidé ici. Interface : scripts/leve-absolu/regles.py.
 *
 *   mh-leve-regles N cle=valeur ...
 *   mh-leve-regles MESURES obs=F jour=AAAA-JJJ orbites=F horloges=F biais=F antex=F [antenne=NOM]
 *   mh-leve-regles ECARTS [survey=F] [ge=F] [g=F] [ge_1=F] [ge_2=F] [g_1=F] [g_2=F] hauteur=H [autonome=X,Y,Z]
 *
 * Réponse sur une ligne, code 0. Une clé inconnue, en double ou illisible est une erreur (code 2) : jamais une valeur
 * devinée. Fichier illisible, ou aucune solution pour ECARTS : code 1. Outil d'essai, jamais livré.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chrono.h"
#include "json.h"
#include "leve_adoption_texte.h"
#include "leve_calcul.h"
#include "leve_outils.h"
#include "ppp_cli.h"

static int dire(json_t *o)
{
	char *s = o ? json_dumps(o, JSON_COMPACT | JSON_REAL_PRECISION(17)) : nullptr;
	int rc = s && puts(s) >= 0 && fflush(stdout) == 0 ? 0 : 1;
	free(s);
	json_decref(o);
	return rc;
}

/* « cle=valeur » : range la valeur à la place de la clé dans `noms`. */
static bool ranger(int argc, char **argv, const char *const *noms, size_t n, const char **v)
{
	for (int i = 0; i < argc; i++) {
		const char *egal = strchr(argv[i], '=');
		size_t l = egal ? (size_t)(egal - argv[i]) : 0, k = 0;
		while (k < n && (strlen(noms[k]) != l || strncmp(noms[k], argv[i], l) != 0))
			k++;
		if (!egal || k == n || v[k]) {
			fprintf(stderr, "clé inconnue ou en double : %s\n", argv[i]);
			return false;
		}
		v[k] = egal + 1;
	}
	return true;
}

static int regle_n(int argc, char **argv)
{
	mh_leve_mesures m = mh_leve_mesures_vides();
	/* regles.py ne connaît pas encore cette clé : non donnée, la question ne se pose pas. */
	m.satellites_dans_table = MH_LEVE_SANS_OBJET;
	bool vues[64] = {false};
	for (int i = 0; i < argc; i++) {
		const char *egal = strchr(argv[i], '=');
		int k = egal ? mh_leve_cle(argv[i], (size_t)(egal - argv[i]), MH_LEVE_CLES_N) : -1;
		if (k < 0 || k >= 64 || vues[k]) {
			fprintf(stderr, "clé inconnue ou en double : %s\n", argv[i]);
			return 2;
		}
		vues[k] = true;
		if (!mh_leve_poser(&m, k, egal + 1)) {
			fprintf(stderr, "valeur illisible : %s\n", argv[i]);
			return 2;
		}
	}
	/* Un seuil hors des bornes du protocole est une erreur de commande, pas une mesure. */
	if ((!isnan(m.c_plan_m) && !(m.c_plan_m >= MH_LEVE_PLAN_M && m.c_plan_m <= MH_LEVE_C_PLAN_MAX_M)) ||
	    (!isnan(m.c_haut_m) && !(m.c_haut_m >= MH_LEVE_HAUT_M && m.c_haut_m <= MH_LEVE_C_HAUT_MAX_M))) {
		fputs("seuil c hors des bornes du protocole (1 à 2 cm en plan, 2 à 3 cm en hauteur)\n", stderr);
		return 2;
	}
	mh_leve_decision d = mh_leve_controler(&m);
	json_t *codes = json_array();
	for (size_t i = 0; i < d.n; i++)
		json_array_append_new(codes, json_string(mh_leve_raison_code(d.raisons[i])));
	return dire(json_pack("{s:s,s:s,s:o}", "regle", "N", "verdict", mh_leve_verdict_code(d.verdict), "raisons", codes));
}

static int regle(const char *nom, const mh_leve_mesures *m, unsigned groupe)
{
	json_t *o = json_pack("{s:s}", "regle", nom), *v = mh_leve_mesures_json(m, groupe);
	if (!o || !v || json_object_update(o, v) != 0) {
		json_decref(o);
		o = nullptr;
	}
	json_decref(v);
	return dire(o);
}

static int mesures(int argc, char **argv)
{
	enum { OBS, JOUR, ORBITES, HORLOGES, BIAIS, ANTEX, ANTENNE, NB };
	static const char *const NOMS[NB] = {"obs", "jour", "orbites", "horloges", "biais", "antex", "antenne"};
	const char *v[NB] = {nullptr};
	if (!ranger(argc, argv, NOMS, NB, v))
		return 2;
	for (int i = 0; i < ANTENNE; i++)
		if (!v[i] || !*v[i]) {
			fprintf(stderr, "clé absente : %s\n", NOMS[i]);
			return 2;
		}
	mh_leve_jours jour;
	if (!mh_leve_jours_lire(v[JOUR], &jour) || jour.n != 1) {
		fprintf(stderr, "valeur illisible : jour=%s\n", v[JOUR]);
		return 2;
	}
	/* 0 h GPS du jour ; secondes depuis 1970, puis depuis le 6 janvier 1980. */
	int64_t s = (mh_days_from_civil(jour.j[0] / 1000, 1, 1) + jour.j[0] % 1000 - 1) * 86400 - GE_GPS_EPOCH_UNIX;
	mh_paths l[4] = {0};
	char err[MH_CLI_ERR] = "";
	int rc = 1;
	bool ok = true;
	for (int i = 0; i < 4; i++)
		ok = ok && mh_paths_push(&l[i], v[ORBITES + i]) == 0;
	mh_leve_entrees e = {.obs = &v[OBS],
			     .n_obs = 1,
			     .sp3 = &l[0],
			     .clk = &l[1],
			     .bia = &l[2],
			     .atx = &l[3],
			     .antenne = v[ANTENNE],
			     .has_debut = true,
			     .debut = ge_epoch_new(s, 0.0),
			     .max = 2880};
	mh_leve_mesures m = mh_leve_mesures_vides();
	if (ok && mh_leve_mesurer(&e, &m, err, sizeof err) == 0)
		rc = regle("MESURES", &m, MH_LEVE_CLES_MESURES);
	else
		fprintf(stderr, "%s\n", err);
	for (int i = 0; i < 4; i++)
		mh_paths_free(&l[i]);
	return rc;
}

static json_t *lire_json(const char *f)
{
	char err[MH_CLI_ERR];
	mh_buf t;
	mh_buf_init(&t, SIZE_MAX / 4);
	json_t *o = mh_cli_read(f, &t, err, sizeof err) == 0 ? mh_json_parse_serde(t.data ? t.data : "", t.len) : nullptr;
	mh_buf_free(&t);
	if (!json_is_object(o)) {
		fprintf(stderr, "%s : résultat illisible\n", f);
		json_decref(o);
		return nullptr;
	}
	return o;
}

static bool trois(const json_t *a, double v[3])
{
	for (size_t i = 0; i < 3; i++) {
		const json_t *x = json_array_get(a, i);
		if (!json_is_number(x))
			return false;
		v[i] = json_number_value(x);
	}
	return json_array_size(a) == 3;
}

static int ecarts(int argc, char **argv)
{
	enum { SURVEY, GE, G, GE_1, GE_2, G_1, G_2, HAUTEUR, AUTONOME, NB };
	static const char *const NOMS[NB] = {"survey", "ge", "g", "ge_1", "ge_2", "g_1", "g_2", "hauteur", "autonome"};
	const char *v[NB] = {nullptr};
	double h = 0.0, aut[3], arp[3];
	char err[MH_CLI_ERR] = "";
	if (!ranger(argc, argv, NOMS, NB, v))
		return 2;
	if (!v[HAUTEUR] || mh_cli_f64(v[HAUTEUR], &h, err, sizeof err) != 0 || !isfinite(h) ||
	    (v[AUTONOME] && (mh_cli_xyz(v[AUTONOME], aut, err, sizeof err) != 0 ||
			     !(isfinite(aut[0]) && isfinite(aut[1]) && isfinite(aut[2]))))) {
		fprintf(stderr, "hauteur ou position autonome absente ou illisible %s\n", err);
		return 2;
	}
	json_t *survey = nullptr;
	mh_leve_position p[G_2 + 1] = {0};
	if (v[SURVEY] && !(survey = lire_json(v[SURVEY])))
		return 1;
	for (int i = GE; i <= G_2; i++) {
		json_t *o = v[i] ? lire_json(v[i]) : nullptr;
		if (v[i] && !o) {
			json_decref(survey);
			return 1;
		}
		p[i] = mh_leve_position_lire(json_object_get(o, "summary"));
		json_decref(o);
	}
	mh_leve_mesures m = mh_leve_mesures_vides();
	int rc = 1;
	/* Le calcul retenu : ce que dit survey ; à défaut, le seul qui a une solution (§ 12.21). */
	const char *s = json_string_value(json_object_get(survey, "systems"));
	bool gps = s && !strcmp(s, "GPS"), dit = gps || (s && !strcmp(s, "GPS + Galileo"));
	if (!dit) {
		if (p[GE].solution == p[G].solution) {
			fputs("on ne sait pas quel calcul est retenu\n", stderr);
			goto fin;
		}
		gps = p[G].solution;
	}
	if (survey) {
		if (!trois(json_object_get(json_object_get(survey, "itrf2020"), "arp"), arp)) {
			fputs("survey sans ARP lisible\n", stderr);
			goto fin;
		}
		double e[3];
		if (trois(json_object_get(survey, "sigma_enu"), e)) {
			m.sigma_plan_m = hypot(e[0], e[1]);
			m.sigma_haut_m = e[2];
		}
	} else {
		bool moyenne;
		double pos[3], up[3] = {0.0, 0.0, h}, d[3];
		if (!mh_leve_position_retenue(gps ? &p[G] : &p[GE], pos, &moyenne))
			goto fin;
		ge_geodetic g = ge_geodetic_from_ecef(pos);
		ge_geodetic_from_enu(&g, up, d);
		for (int k = 0; k < 3; k++)
			arp[k] = pos[k] + d[k];
	}
	mh_leve_ecarts(&p[GE], &p[G], gps, gps ? &p[G_1] : &p[GE_1], gps ? &p[G_2] : &p[GE_2], &m);
	double haut;
	if (v[AUTONOME])
		mh_leve_ecart(aut, arp, &m.autonome_plan_m, &haut);
	rc = regle("ECARTS", &m, MH_LEVE_CLES_ECARTS);
fin:
	json_decref(survey);
	return rc;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "N"))
		return regle_n(argc - 2, argv + 2);
	if (argc >= 2 && !strcmp(argv[1], "MESURES"))
		return mesures(argc - 2, argv + 2);
	if (argc >= 2 && !strcmp(argv[1], "ECARTS"))
		return ecarts(argc - 2, argv + 2);
	fputs("usage : mh-leve-regles N|MESURES|ECARTS cle=valeur ...\n", stderr);
	return 2;
}
