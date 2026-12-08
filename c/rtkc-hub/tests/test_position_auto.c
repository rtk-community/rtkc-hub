/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du moteur de correction automatique de la position de référence (src/position_auto.c) :
 * la batterie de séries simulées (tests/donnees/position_auto_cas.json ; l'empreinte de chaque cas
 * prouve que les séries fabriquées ici sont celles de l'outil Python), puis des essais ciblés.
 * Les attendus de la batterie ont été écrits par le moteur Rust, retiré après la preuve de parité
 * au bit près (20 005 et 100 005 séries aléatoires, 0 écart, commit 3948dc24) ; ils sont figés.
 *
 *   test-position-auto [fichier de la batterie]
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "gnss_codec/gc_geo.h"
#include "position_auto.h"

#include "mh_common.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

#define CHECK_CAS(c, nom, ...)                                                    \
	do {                                                                      \
		checks++;                                                         \
		if (!(c)) {                                                       \
			failures++;                                               \
			fprintf(stderr, "ÉCHEC %s:%d : %s : ", __FILE__, __LINE__, nom); \
			fprintf(stderr, __VA_ARGS__);                             \
			fputc('\n', stderr);                                      \
		}                                                                 \
	} while (0)

/* ---- générateur de séries (tools/position_auto_cas.py) ---- */

/* Réel de [0, 1) tiré de (graine, âge, composante) : splitmix64. */
static double tirage(uint64_t graine, uint64_t g, uint64_t k)
{
	uint64_t z = graine * 1000003u + g * 7919u + k * 104729u + 0x9E3779B97F4A7C15u;
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9u;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBu;
	z ^= z >> 31;
	return (double)(z >> 11) / 9007199254740992.0;
}

static void trois(const json_t *v, double out[3])
{
	for (size_t k = 0; k < 3; k++)
		out[k] = json_is_array(v) ? json_number_value(json_array_get(v, k)) : 0.0;
}

/* Série décrite par `spec` ; rend le nombre de points écrits dans `pts` (2 * MH_PA_HEURES au plus). */
static size_t serie(const json_t *spec, int64_t maintenant_h, mh_pa_point *pts)
{
	size_t n = 0;
	if (!json_is_object(spec))
		return 0;
	double bruit[3];
	trois(json_object_get(spec, "bruit_mm"), bruit);
	uint64_t graine = (uint64_t)json_integer_value(json_object_get(spec, "graine"));
	const json_t *segments = json_object_get(spec, "segments"), *trous = json_object_get(spec, "trous"),
		     *aberrants = json_object_get(spec, "aberrants");
	for (int64_t g = MH_PA_HEURES - 1; g >= 0; g--) {
		const json_t *seg = nullptr, *x;
		size_t i;
		json_array_foreach (segments, i, x)
			if (json_integer_value(json_object_get(x, "a")) <= g && g < json_integer_value(json_object_get(x, "de")))
				seg = x;
		if (!seg)
			continue;
		bool trou = false;
		json_array_foreach (trous, i, x)
			if (json_integer_value(json_array_get(x, 1)) <= g && g < json_integer_value(json_array_get(x, 0)))
				trou = true;
		if (trou)
			continue;
		double mm[3], pente[3], v[3];
		trois(json_object_get(seg, "mm"), mm);
		trois(json_object_get(seg, "pente_mm_j"), pente);
		int64_t de = json_integer_value(json_object_get(seg, "de"));
		for (size_t k = 0; k < 3; k++) {
			double niveau = mm[k] + pente[k] * ((double)(de - g) / 24.0);
			double b = ((tirage(graine, (uint64_t)g, k) - 0.5) * 3.4641016151377544) * bruit[k];
			v[k] = (niveau + b) / 1000.0;
		}
		json_array_foreach (aberrants, i, x)
			if (json_integer_value(json_object_get(x, "age")) == g) {
				double m[3];
				trois(json_object_get(x, "mm"), m);
				for (size_t k = 0; k < 3; k++)
					v[k] = m[k] / 1000.0;
			}
		int64_t h = maintenant_h - g;
		if (json_is_true(json_object_get(spec, "doublons")))
			pts[n++] = (mh_pa_point){h, v[0] + 1.0, v[1] + 1.0, v[2] + 1.0};
		pts[n++] = (mh_pa_point){h, v[0], v[1], v[2]};
	}
	if (json_is_true(json_object_get(spec, "desordre")))
		for (size_t i = 0; i < n / 2; i++) {
			mh_pa_point t = pts[i];
			pts[i] = pts[n - 1 - i];
			pts[n - 1 - i] = t;
		}
	return n;
}

/* FNV-1a 64 bits sur les points du réseau, l'octet 0xFF, puis ceux du contrôle (petit-boutiste). */
static uint64_t fnv(uint64_t h, const unsigned char *b, size_t n)
{
	for (size_t i = 0; i < n; i++)
		h = (h ^ b[i]) * 0x100000001B3u;
	return h;
}

static uint64_t fnv_points(uint64_t h, const mh_pa_point *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char b[32];
		uint64_t w[4] = {(uint64_t)p[i].h, 0, 0, 0};
		memcpy(&w[1], &p[i].e, 8);
		memcpy(&w[2], &p[i].n, 8);
		memcpy(&w[3], &p[i].u, 8);
		for (size_t k = 0; k < 4; k++)
			for (size_t o = 0; o < 8; o++)
				b[k * 8 + o] = (unsigned char)(w[k] >> (8 * o));
		h = fnv(h, b, sizeof b);
	}
	return h;
}

static void empreinte(const mh_pa_point *reseau, size_t nr, const mh_pa_point *controle, size_t nc, char out[17])
{
	uint64_t h = fnv_points(0xCBF29CE484222325u, reseau, nr);
	h = fnv(h, (const unsigned char[]){0xFF}, 1);
	h = fnv_points(h, controle, nc);
	snprintf(out, 17, "%016" PRIx64, h);
}

static bool vrai(const json_t *o, const char *k)
{
	return json_is_true(json_object_get(o, k));
}

static void contexte(const json_t *c, int64_t maintenant_h, mh_pa_contexte *ctx)
{
	*ctx = (mh_pa_contexte){.maintenant_h = maintenant_h};
	const json_t *age = json_object_get(c, "derniere_correction_age_h"), *prec = json_object_get(c, "precedent_mm");
	if (json_is_integer(age)) {
		ctx->a_derniere_correction = true;
		ctx->derniere_correction_h = maintenant_h - json_integer_value(age);
	}
	ctx->corrections_90j = (uint32_t)json_integer_value(json_object_get(c, "corrections_90j"));
	if (json_is_array(prec)) {
		double m[3];
		trois(prec, m);
		ctx->a_precedent = true;
		for (size_t k = 0; k < 3; k++)
			ctx->precedent[k] = m[k] / 1000.0;
	}
	ctx->suspendu = vrai(c, "suspendu");
	ctx->changement_declare = vrai(c, "changement_declare");
	ctx->antenne_changee = vrai(c, "antenne_changee");
	ctx->repere_douteux = vrai(c, "repere_douteux");
	ctx->qualite_degradee = vrai(c, "qualite_degradee");
	ctx->base_isolee = vrai(c, "base_isolee");
	ctx->mode_commun = vrai(c, "mode_commun");
	ctx->mise_en_service = vrai(c, "mise_en_service");
}

/* Pose un réglage par son nom (ceux de Reglages) ; faux si le nom est inconnu. */
static bool regler(mh_pa_reglages *r, const char *k, double v)
{
#define REEL(nom)                      \
	if (!strcmp(k, #nom)) {        \
		r->nom = v;            \
		return true;           \
	}
#define ENTIER(nom, type)              \
	if (!strcmp(k, #nom)) {        \
		r->nom = (type)v;      \
		return true;           \
	}
	REEL(seuil_plan_m)
	REEL(seuil_haut_m)
	REEL(seuil_saut_m)
	REEL(niveau_plan_m)
	REEL(niveau_haut_m)
	REEL(dispersion_plan_m)
	REEL(dispersion_haut_m)
	REEL(glissement_plan_m)
	REEL(glissement_haut_m)
	REEL(accord_plan_m)
	REEL(accord_haut_m)
	REEL(plafond_m)
	REEL(plafond_depart_m)
	ENTIER(points_jour0, uint32_t)
	ENTIER(points_jour, uint32_t)
	ENTIER(trou_max_h, uint32_t)
	ENTIER(jours_saut, uint32_t)
	ENTIER(jours_depart, uint32_t)
	ENTIER(jours_derive, uint32_t)
	ENTIER(delai_h, int64_t)
	ENTIER(max_corrections_90j, uint32_t)
	ENTIER(points_controle, uint32_t)
#undef REEL
#undef ENTIER
	return false;
}

static const char *const REGLAGES[] = {
	"seuil_plan_m",	     "seuil_haut_m",	  "seuil_saut_m",	 "niveau_plan_m",      "niveau_haut_m",
	"dispersion_plan_m", "dispersion_haut_m", "glissement_plan_m",	 "glissement_haut_m",  "accord_plan_m",
	"accord_haut_m",     "plafond_m",	  "plafond_depart_m",	 "points_jour0",       "points_jour",
	"trou_max_h",	     "jours_saut",	  "jours_depart",	 "jours_derive",       "delai_h",
	"max_corrections_90j", "points_controle",
};

static void batterie_commune(const char *fichier)
{
	json_error_t err;
	json_t *doc = json_load_file(fichier, 0, &err);
	if (!doc) {
		fprintf(stderr, "ÉCHEC : %s illisible : %s\n", fichier, err.text);
		failures++;
		return;
	}
	int64_t maintenant_h = json_integer_value(json_object_get(doc, "maintenant_h"));
	const json_t *cas = json_object_get(doc, "cas"), *c;
	CHECK(json_array_size(cas) >= 50);
	static mh_pa_point reseau[2 * MH_PA_HEURES], controle[2 * MH_PA_HEURES];
	int actions[3] = {0};
	size_t i;
	json_array_foreach (cas, i, c) {
		const char *nom = json_string_value(json_object_get(c, "nom"));
		if (!nom)
			nom = "?";
		size_t nr = serie(json_object_get(c, "reseau"), maintenant_h, reseau);
		size_t nc = serie(json_object_get(c, "controle"), maintenant_h, controle);
		char e[17];
		empreinte(reseau, nr, controle, nc, e);
		const char *attendue = json_string_value(json_object_get(c, "empreinte"));
		CHECK_CAS(attendue && !strcmp(e, attendue), nom, "série différente de celle de l'outil Python (%s)", e);

		mh_pa_contexte ctx;
		contexte(json_object_get(c, "contexte"), maintenant_h, &ctx);
		mh_pa_reglages r;
		mh_pa_reglages_defaut(&r);
		const char *cle;
		json_t *val;
		json_object_foreach (json_object_get(c, "reglages"), cle, val)
			CHECK_CAS(regler(&r, cle, json_number_value(val)), nom, "réglage inconnu : %s", cle);

		mh_pa_decision d;
		mh_pa_decider(reseau, nr, controle, nc, &ctx, &r, &d);
		const json_t *a = json_object_get(c, "attendu");
		const char *action = json_string_value(json_object_get(a, "action")),
			   *cause = json_string_value(json_object_get(a, "cause")),
			   *motif = json_string_value(json_object_get(a, "motif"));
		CHECK_CAS(action && cause && motif && !strcmp(mh_pa_action_str(d.action), action) &&
				  !strcmp(mh_pa_cause_str(d.cause), cause) && !strcmp(mh_pa_motif_str(d.motif), motif),
			  nom, "%s / %s / %s", mh_pa_action_str(d.action), mh_pa_cause_str(d.cause), mh_pa_motif_str(d.motif));
		CHECK_CAS(d.a_correction == (d.action == MH_PA_CORRIGER), nom, "correction sans action « corriger »");
		const json_t *corr = json_object_get(a, "correction_mm");
		if (json_is_array(corr)) {
			double m[3], tol = json_number_value(json_object_get(a, "tolerance_mm"));
			trois(corr, m);
			for (size_t k = 0; k < 3; k++)
				CHECK_CAS(d.a_correction && fabs(d.correction[k] * 1000.0 - m[k]) <= tol, nom,
					  "correction[%zu] = %.4f mm, attendue %.1f mm à %.1f mm près", k,
					  d.correction[k] * 1000.0, m[k], tol);
		} else {
			CHECK_CAS(d.action != MH_PA_CORRIGER, nom, "correction sans valeur attendue");
		}
		const json_t *x;
		if (json_is_integer(x = json_object_get(a, "palier_j")))
			CHECK_CAS(d.palier_j == (uint32_t)json_integer_value(x), nom, "palier de %" PRIu32 " jours", d.palier_j);
		if (json_is_integer(x = json_object_get(a, "n_points")))
			CHECK_CAS(d.n_points == (uint32_t)json_integer_value(x), nom, "%" PRIu32 " points", d.n_points);
		if (json_is_string(x = json_object_get(a, "controle")))
			CHECK_CAS(!strcmp(mh_pa_controle_str(d.controle), json_string_value(x)), nom, "contrôle %s",
				  mh_pa_controle_str(d.controle));
		/* La ligne d'état attendue, à l'octet près. */
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_pa_resume(&d, &ctx, &r, &b);
		mh_buf_putc(&b, 0);
		const char *ligne = json_string_value(json_object_get(a, "resume"));
		CHECK_CAS(ligne && b.data && !strcmp(b.data, ligne), nom, "ligne d'état : %s", b.data ? b.data : "(vide)");
		mh_buf_free(&b);
		actions[d.action]++;
	}
	/* Les trois décisions sont toutes éprouvées. */
	CHECK(actions[MH_PA_RIEN] >= 5 && actions[MH_PA_OBSERVER] >= 20 && actions[MH_PA_CORRIGER] >= 15);
	json_decref(doc);
}

/* ---- essais ciblés ---- */

static size_t saut_stable(mh_pa_point *p)
{
	for (int64_t g = 0; g < 336; g++)
		p[g] = (mh_pa_point){1000 - g, g < 30 ? 0.05 : 0.0, 0.0, 0.0};
	return 336;
}

static bool memes_decisions(const mh_pa_decision *a, const mh_pa_decision *b)
{
	return a->action == b->action && a->cause == b->cause && a->motif == b->motif &&
	       !memcmp(a->ecart, b->ecart, sizeof a->ecart) && a->a_correction == b->a_correction &&
	       !memcmp(a->correction, b->correction, sizeof a->correction) && a->n_points == b->n_points &&
	       a->trou_h == b->trou_h && !memcmp(a->dispersion, b->dispersion, sizeof a->dispersion) &&
	       a->palier_j == b->palier_j && a->jours_requis == b->jours_requis && !memcmp(a->pas, b->pas, sizeof a->pas) &&
	       a->controle == b->controle && !memcmp(a->ecart_controle, b->ecart_controle, sizeof a->ecart_controle);
}

static void points_non_finis_futurs_ou_trop_anciens_ignores(void)
{
	mh_pa_point p[350];
	size_t n = saut_stable(p);
	mh_pa_reglages r;
	mh_pa_reglages_defaut(&r);
	mh_pa_contexte ctx = {.maintenant_h = 1000};
	mh_pa_decision net, d;
	mh_pa_decider(p, n, nullptr, 0, &ctx, &r, &net);
	CHECK(net.action == MH_PA_CORRIGER);
	const mh_pa_point parasites[] = {
		{1000, NAN, 0.0, 0.0},	    {999, INFINITY, 0.0, 0.0}, {1001, 9.0, 0.0, 0.0},
		{1000 - 336, 9.0, 0.0, 0.0}, {INT64_MIN, 9.0, 0.0, 0.0}, {INT64_MAX, 9.0, 0.0, 0.0},
	};
	for (size_t i = 0; i < 6; i++)
		p[n++] = parasites[i];
	mh_pa_decider(p, n, nullptr, 0, &ctx, &r, &d);
	CHECK(memes_decisions(&d, &net));
	/* Heures extrêmes : aucun débordement. */
	const int64_t extremes[] = {INT64_MIN, INT64_MAX, 0};
	for (size_t i = 0; i < 3; i++) {
		mh_pa_contexte c = {.maintenant_h = extremes[i]};
		mh_pa_decider(p, n, p, n, &c, &r, &d);
		CHECK(d.action != MH_PA_CORRIGER);
	}
	ctx.a_derniere_correction = true;
	ctx.derniere_correction_h = INT64_MAX;
	mh_pa_decider(p, n, nullptr, 0, &ctx, &r, &d);
	CHECK(d.motif == MH_PA_M_DELAI);
	ctx.derniere_correction_h = INT64_MIN;
	mh_pa_decider(p, n, nullptr, 0, &ctx, &r, &d);
	CHECK(d.motif == MH_PA_M_STABLE);
	ctx.maintenant_h = INT64_MIN + 5;
	ctx.derniere_correction_h = INT64_MAX;
	mh_pa_decider(p, n, nullptr, 0, &ctx, &r, &d);
	CHECK(d.action != MH_PA_CORRIGER);
}

static void reglages_invalides_ne_corrigent_jamais(void)
{
	mh_pa_point p[336];
	size_t n = saut_stable(p);
	mh_pa_contexte ctx = {.maintenant_h = 1000};
	mh_pa_reglages r;
	mh_pa_reglages_defaut(&r);
	CHECK(mh_pa_reglages_valides(&r));
	const double mauvais[] = {0.0, -1.0, 1000000.0, NAN, INFINITY};
	int invalides = 0;
	for (size_t i = 0; i < sizeof REGLAGES / sizeof *REGLAGES; i++)
		for (size_t m = 0; m < 5; m++) {
			bool entier = i >= 13;
			/* (type)v d'un réel négatif ou non fini vers un entier non signé est indéfini en C :
			 * ces valeurs ne sont posées que sur les réels. */
			if (entier && (m == 1 || m >= 3) && strcmp(REGLAGES[i], "delai_h"))
				continue;
			if (entier && m >= 3)
				continue;
			mh_pa_reglages_defaut(&r);
			CHECK(regler(&r, REGLAGES[i], mauvais[m]));
			if (mh_pa_reglages_valides(&r))
				continue;
			invalides++;
			mh_pa_decision d;
			mh_pa_decider(p, n, nullptr, 0, &ctx, &r, &d);
			CHECK(d.motif == MH_PA_M_REGLAGES_INVALIDES && d.action == MH_PA_OBSERVER && !d.a_correction);
		}
	CHECK(invalides >= 40);
}

static void ligne(const mh_pa_decision *d, const mh_pa_contexte *ctx, const mh_pa_reglages *r, const char *attendue)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_pa_resume(d, ctx, r, &b);
	mh_buf_putc(&b, 0);
	checks++;
	if (!b.data || strcmp(b.data, attendue)) {
		failures++;
		fprintf(stderr, "ÉCHEC ligne d'état : « %s », attendue « %s »\n", b.data ? b.data : "", attendue);
	}
	mh_buf_free(&b);
}

static void lignes_d_etat(void)
{
	mh_pa_point p[336];
	size_t n = saut_stable(p);
	mh_pa_reglages r;
	mh_pa_reglages_defaut(&r);
	mh_pa_contexte ctx = {.maintenant_h = 1000};
	mh_pa_decision d;
	mh_pa_decider(p, n, nullptr, 0, &ctx, &r, &d);
	ligne(&d, &ctx, &r,
	      "Correction décidée : 5,0 cm en plan, +0,0 cm en hauteur. Antenne probablement heurtée ou déplacée (saut de 5,0 cm en plan, +0,0 cm en hauteur).");
	for (int64_t g = 0; g < 336; g++)
		p[g] = (mh_pa_point){1000 - g, 0.003, 0.004, -0.002};
	mh_pa_decider(p, n, nullptr, 0, &ctx, &r, &d);
	ligne(&d, &ctx, &r, "Position vérifiée par le hub : écart de 5 mm en plan, -2 mm en hauteur.");
	mh_pa_decider(nullptr, 0, nullptr, 0, &ctx, &r, &d);
	ligne(&d, &ctx, &r, "En cours d'observation : aucune mesure sur les dernières 24 heures.");
	CHECK(mh_pa_motif_demande_une_personne(MH_PA_M_PLAFOND));
	CHECK(mh_pa_motif_demande_une_personne(MH_PA_M_BASE_ISOLEE));
	CHECK(!mh_pa_motif_demande_une_personne(MH_PA_M_PAS_ENCORE_STABLE));
	CHECK(!mh_pa_motif_demande_une_personne(MH_PA_M_DELAI));
}

static void nouvelle_position_deplacee_de_la_correction(void)
{
	/* Un point en France (ECEF, m). */
	const double reference[3] = {4433469.9, 362672.7, 4556211.6}, correction[3] = {0.05, -0.02, 0.031}, zero[3] = {0};
	double p[3], e, n, u;
	mh_pa_nouvelle_position(reference, correction, p);
	gc_enu_delta((gc_ecef){reference[0], reference[1], reference[2]}, (gc_ecef){p[0], p[1], p[2]}, &e, &n, &u);
	CHECK(fabs(e - correction[0]) < 1e-9 && fabs(n - correction[1]) < 1e-9 && fabs(u - correction[2]) < 1e-9);
	mh_pa_nouvelle_position(reference, zero, p);
	CHECK(!memcmp(p, reference, sizeof p));
}

int main(int argc, char **argv)
{
	batterie_commune(argc > 1 ? argv[1] : "tests/donnees/position_auto_cas.json");
	points_non_finis_futurs_ou_trop_anciens_ignores();
	reglages_invalides_ne_corrigent_jamais();
	lignes_d_etat();
	nouvelle_position_deplacee_de_la_correction();
	printf("test_position_auto : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
