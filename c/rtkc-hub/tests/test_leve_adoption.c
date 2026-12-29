/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Règle N (src/leve_controle.c) : chaque ligne à ses bornes exactes, lecture d'un résultat, codes et textes. Valeurs
 * fabriquées. Les seuils attendus sont écrits ici en clair, d'après la documentation. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "leve_adoption_texte.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static mh_leve_jours jours(const char *s)
{
	mh_leve_jours j;
	CHECK(mh_leve_jours_lire(s, &j));
	return j;
}

/* Levé sans reproche, vu de la Station : toutes les valeurs sont connues. */
static mh_leve_mesures bon(void)
{
	mh_leve_mesures m = mh_leve_mesures_vides();
	m.antenne = "ESSAIUNE        NONE";
	m.antenne_dans_table = m.satellites_dans_table = m.radome_exact = m.etalonnage_l1 = m.etalonnage_l2 = MH_LEVE_OUI;
	m.changement = m.reglage_differe = m.antenne_confirmee = m.voisine = MH_LEVE_NON;
	m.jour = m.jour_orbites = m.jour_horloges = m.jour_biais = jours("2026-348");
	m.famille_orbites = m.famille_horloges = m.famille_biais = MH_LEVE_FINAL;
	m.duree_h = m.duree_calcul_h = 24;
	m.trou_h = m.trou_calcul_h = 0;
	m.part_calculee = 1;
	m.part_5gps = m.part_4gal = m.part_4gal_calcul = 1;
	m.satellites_ecartes = 0;
	m.ecart_plan_m = 0.002;
	m.ecart_haut_m = 0.004;
	m.moyenne_retenue = MH_LEVE_OUI;
	m.moyenne_plan_m = 0.001;
	m.moyenne_haut_m = 0.002;
	m.moities_plan_m = 0.003;
	m.moities_haut_m = 0.005;
	m.fin_plan_m = 0.004;
	m.fin_haut_m = 0.006;
	m.sigma_plan_m = 0.001;
	m.sigma_haut_m = 0.003;
	m.autonome_plan_m = 1.5;
	return m;
}

/* Verdict attendu, et la seule raison attendue (MH_LEVE_N_RAISONS : aucune). */
static bool rend(mh_leve_mesures m, mh_leve_verdict v, mh_leve_raison r)
{
	mh_leve_decision d = mh_leve_controler(&m);
	bool ok = d.verdict == v && (r == MH_LEVE_N_RAISONS ? d.n == 0 : d.n == 1 && d.raisons[0] == r);
	if (!ok) {
		fprintf(stderr, "verdict %s :", mh_leve_verdict_code(d.verdict));
		for (size_t i = 0; i < d.n; i++)
			fprintf(stderr, " %s", mh_leve_raison_code(d.raisons[i]));
		fputc('\n', stderr);
	}
	return ok;
}

/* Levé bon, modifié par les affectations données. */
#define CAS(v, r, ...)                                                                             \
	do {                                                                                       \
		mh_leve_mesures q = bon();                                                         \
		__VA_ARGS__;                                                                       \
		CHECK(rend(q, v, r));                                                              \
	} while (0)
#define ACCEPTE(...)	  CAS(MH_LEVE_ACCEPTE, MH_LEVE_N_RAISONS, __VA_ARGS__)
#define CONFIRMER(r, ...) CAS(MH_LEVE_A_CONFIRMER, r, __VA_ARGS__)
#define REFUSER(r, ...)	  CAS(MH_LEVE_REFUSE, r, __VA_ARGS__)

static double apres(double v)
{
	return nextafter(v, INFINITY);
}
static double avant(double v)
{
	return nextafter(v, -INFINITY);
}

/* « Plus de 1 cm / 2 cm » puis « plus de 5 cm », pour un couple plan, hauteur. */
#define SEUILS(plan, haut, s_plan, s_haut, confirme, refuse)                                       \
	do {                                                                                       \
		ACCEPTE(q.plan = s_plan); \
		CONFIRMER(confirme, q.plan = apres(s_plan)); \
		ACCEPTE(q.haut = s_haut); \
		CONFIRMER(confirme, q.haut = apres(s_haut)); \
		CONFIRMER(confirme, q.plan = 0.05); \
		REFUSER(refuse, q.plan = apres(0.05)); \
		CONFIRMER(confirme, q.haut = 0.05); \
		REFUSER(refuse, q.haut = apres(0.05)); \
		REFUSER(refuse, q.plan = INFINITY); \
		REFUSER(refuse, q.haut = INFINITY); \
	} while (0)
/* Valeur absente ou absurde d'un tel couple. */
#define ABSENTS(plan, haut, VERDICT, raison)                                                       \
	do {                                                                                       \
		VERDICT(raison, q.plan = (double)NAN); \
		VERDICT(raison, q.haut = (double)NAN); \
		VERDICT(raison, q.plan = -0.001); \
		VERDICT(raison, q.haut = -40.0); \
		VERDICT(raison, q.haut = -INFINITY); \
	} while (0)

static void n1_a_n6(void)
{
	ACCEPTE((void)0);
	/* N1 */
	REFUSER(MH_LEVE_ANTENNE_ABSENTE, q.antenne = nullptr);
	REFUSER(MH_LEVE_ANTENNE_ABSENTE, q.antenne = "");
	REFUSER(MH_LEVE_ANTENNE_ABSENTE, q.antenne = "   ");
	REFUSER(MH_LEVE_ANTENNE_ABSENTE, q.antenne = "ADVNULLANTENNA");
	REFUSER(MH_LEVE_ANTENNE_ABSENTE, q.antenne = "ADVNULLANTENNA  NONE"; q.antenne_dans_table = MH_LEVE_NON);
	REFUSER(MH_LEVE_ANTENNE_ABSENTE, q.antenne = "advnullantenna"; q.antenne_dans_table = MH_LEVE_OUI);
	REFUSER(MH_LEVE_ANTENNE_INCONNUE, q.antenne_dans_table = MH_LEVE_NON);
	REFUSER(MH_LEVE_ANTENNE_INCONNUE, q.antenne_dans_table = MH_LEVE_INCONNU);
	REFUSER(MH_LEVE_ANTENNE_INCONNUE, q.antenne_dans_table = q.radome_exact = q.etalonnage_l1 = q.etalonnage_l2 = MH_LEVE_NON);
	REFUSER(MH_LEVE_SANS_SATELLITES, q.satellites_dans_table = MH_LEVE_NON);
	REFUSER(MH_LEVE_SANS_SATELLITES, q.satellites_dans_table = MH_LEVE_INCONNU);
	ACCEPTE(q.satellites_dans_table = MH_LEVE_SANS_OBJET);
	ACCEPTE(q.satellites_ecartes = 3);
	CONFIRMER(MH_LEVE_ECARTES, q.satellites_ecartes = 4);
	CONFIRMER(MH_LEVE_ECARTES, q.satellites_ecartes = (double)NAN);
	/* N2 */
	REFUSER(MH_LEVE_MATERIEL_CHANGE, q.changement = MH_LEVE_OUI);
	REFUSER(MH_LEVE_MATERIEL_CHANGE, q.changement = MH_LEVE_OUI; q.antenne_confirmee = MH_LEVE_OUI);
	REFUSER(MH_LEVE_MATERIEL_CHANGE, q.changement = MH_LEVE_INCONNU);
	REFUSER(MH_LEVE_REGLAGE_DIFFERENT, q.reglage_differe = MH_LEVE_OUI);
	REFUSER(MH_LEVE_REGLAGE_DIFFERENT, q.reglage_differe = MH_LEVE_INCONNU);
	REFUSER(MH_LEVE_REGLAGE_DIFFERENT, q.reglage_differe = MH_LEVE_OUI; q.antenne_confirmee = MH_LEVE_INCONNU);
	ACCEPTE(q.reglage_differe = MH_LEVE_OUI; q.antenne_confirmee = MH_LEVE_OUI);
	ACCEPTE(q.reglage_differe = MH_LEVE_SANS_OBJET);
	/* N3 */
	REFUSER(MH_LEVE_PRODUITS_JOUR, q.jour_orbites = jours("2026-349"));
	REFUSER(MH_LEVE_PRODUITS_JOUR, q.jour_horloges = jours("2025-348"));
	REFUSER(MH_LEVE_PRODUITS_JOUR, q.jour_biais = jours("2026-348,2026-349"));
	REFUSER(MH_LEVE_PRODUITS_JOUR, q.jour_orbites = jours("inconnu"));
	REFUSER(MH_LEVE_PRODUITS_JOUR, q.jour_horloges = (mh_leve_jours){0});
	REFUSER(MH_LEVE_PRODUITS_JOUR, q.jour = (mh_leve_jours){0});
	REFUSER(MH_LEVE_PRODUITS_JOUR, q.jour = q.jour_orbites = q.jour_horloges = q.jour_biais = (mh_leve_jours){0});
	ACCEPTE(q.jour = q.jour_orbites = q.jour_horloges = jours("2026-365,2027-001"); q.jour_biais = jours("2027-001,2026-365"));
	REFUSER(MH_LEVE_PRODUITS_JOUR, q.jour = jours("2026-365,2027-001"); q.jour_orbites = q.jour_horloges = q.jour_biais = jours("2026-365"));
	ACCEPTE(q.jour_biais = jours("sans_objet")); /* produits sans biais : la part de Galileo le dira */
	REFUSER(MH_LEVE_PRODUITS_FAMILLES, q.famille_biais = MH_LEVE_RAPIDE);
	REFUSER(MH_LEVE_PRODUITS_FAMILLES, q.famille_orbites = MH_LEVE_RAPIDE; q.famille_horloges = MH_LEVE_FAMILLE_INCONNUE);
	REFUSER(MH_LEVE_PRODUITS_FAMILLES, q.famille_horloges = MH_LEVE_MELANGE);
	ACCEPTE(q.famille_orbites = q.famille_horloges = q.famille_biais = MH_LEVE_RAPIDE);
	ACCEPTE(q.famille_horloges = MH_LEVE_FAMILLE_INCONNUE);
	/* N4 */
	ACCEPTE(q.duree_h = 23);
	CONFIRMER(MH_LEVE_DUREE, q.duree_h = avant(23));
	CONFIRMER(MH_LEVE_DUREE, q.duree_h = 12);
	REFUSER(MH_LEVE_DUREE_REFUS, q.duree_h = avant(12));
	REFUSER(MH_LEVE_DUREE_REFUS, q.duree_h = 0);
	REFUSER(MH_LEVE_DUREE_REFUS, q.duree_h = -1);
	REFUSER(MH_LEVE_DUREE_REFUS, q.duree_h = (double)NAN);
	REFUSER(MH_LEVE_DUREE_REFUS, q.duree_h = INFINITY);
	/* N5 */
	ACCEPTE(q.trou_h = 2);
	CONFIRMER(MH_LEVE_TROU, q.trou_h = apres(2));
	CONFIRMER(MH_LEVE_TROU, q.trou_h = INFINITY);
	CONFIRMER(MH_LEVE_TROU, q.trou_h = (double)NAN);
	CONFIRMER(MH_LEVE_TROU, q.trou_h = -1);
	/* N4 et N5 : le pire des mesures et du calcul, et ce qui manque au calcul. */
	ACCEPTE(q.duree_calcul_h = 23);
	CONFIRMER(MH_LEVE_DUREE, q.duree_calcul_h = avant(23));
	REFUSER(MH_LEVE_DUREE_REFUS, q.duree_calcul_h = avant(12));
	REFUSER(MH_LEVE_DUREE_REFUS, q.duree_calcul_h = (double)NAN);
	REFUSER(MH_LEVE_DUREE_REFUS, q.duree_calcul_h = -1);
	ACCEPTE(q.trou_calcul_h = 2);
	CONFIRMER(MH_LEVE_TROU, q.trou_calcul_h = apres(2));
	CONFIRMER(MH_LEVE_TROU, q.trou_calcul_h = (double)NAN);
	ACCEPTE(q.part_calculee = 0.95);
	REFUSER(MH_LEVE_INCOMPLET, q.part_calculee = avant(0.95));
	REFUSER(MH_LEVE_INCOMPLET, q.part_calculee = 0);
	REFUSER(MH_LEVE_INCOMPLET, q.part_calculee = (double)NAN);
	REFUSER(MH_LEVE_INCOMPLET, q.part_calculee = apres(1));
	/* Cadence : un calcul à 60 s convient, à 90 s non ; irrégulière ou inconnue, sans effet. */
	ACCEPTE(q.pas_calcul_s = 60);
	REFUSER(MH_LEVE_CADENCE, q.pas_calcul_s = 90);
	ACCEPTE(q.pas_calcul_s = (double)NAN);
	/* Levé qui ne dit rien de son calcul : le reste est jugé, et il n'est jamais accepté sans accord. */
	CONFIRMER(MH_LEVE_ANCIEN, q.ancien_calcul = true; q.part_calculee = q.duree_calcul_h = q.trou_calcul_h = q.fin_plan_m = q.fin_haut_m =
						q.part_4gal_calcul = (double)NAN);
	mh_leve_mesures c = bon();
	mh_leve_calcul_bilan(371, 30, 0, 2880, &c);
	CHECK(fabs(c.duree_calcul_h - 371.0 / 120) < 1e-12 && c.trou_calcul_h <= 0.0 && fabs(c.part_calculee - 371.0 / 2880) < 1e-12);
	mh_leve_calcul_bilan(700, 7200.4, 60, 720, &c);
	CHECK(fabs(c.duree_calcul_h - 700.0 / 60) < 1e-12 && fabs(c.trou_calcul_h - 119.0 / 60) < 1e-12);
	mh_leve_calcul_bilan(2881, 0, 30, 2880, &c);
	CHECK(c.part_calculee <= 1.0 && c.part_calculee >= 1.0 && c.trou_calcul_h <= 0.0);
	mh_leve_calcul_bilan((double)NAN, (double)NAN, 30, 2880, &c);
	CHECK(isnan(c.duree_calcul_h) && isnan(c.trou_calcul_h) && isnan(c.part_calculee));
	mh_leve_calcul_bilan(10, 30, 30, (double)NAN, &c);
	CHECK(isnan(c.part_calculee));
	/* N6 */
	ACCEPTE(q.part_5gps = 0.95);
	CONFIRMER(MH_LEVE_GPS, q.part_5gps = avant(0.95));
	CONFIRMER(MH_LEVE_GPS, q.part_5gps = 0.80);
	REFUSER(MH_LEVE_GPS_REFUS, q.part_5gps = avant(0.80));
	REFUSER(MH_LEVE_GPS_REFUS, q.part_5gps = 0);
	REFUSER(MH_LEVE_GPS_REFUS, q.part_5gps = (double)NAN);
	REFUSER(MH_LEVE_GPS_REFUS, q.part_5gps = apres(1));
	REFUSER(MH_LEVE_GPS_REFUS, q.part_5gps = INFINITY);
}

/* Hub : la base d'aujourd'hui. Question non posée (`connue` faux) : aucun effet. */
static void base_d_aujourdhui(void)
{
#define B(...) q.base.connue = true; __VA_ARGS__
	ACCEPTE(q.base.archivee = q.base.antenne_autre = true; q.base.deplacee_le = "2026-12-20"; q.base.reference_m = 1e6);
	ACCEPTE(B((void)0));
	REFUSER(MH_LEVE_BASE_ARCHIVEE, B(q.base.archivee = true));
	REFUSER(MH_LEVE_ANTENNE_AUTRE, B(q.base.antenne_autre = true));
	CONFIRMER(MH_LEVE_DEPLACEE, B(q.base.deplacee_le = "2026-12-20"));
	CONFIRMER(MH_LEVE_HAUTEUR, B(q.base.hauteur_changee = true; q.base.hauteur_leve_m = 2; q.base.hauteur_base_m = 3));
	REFUSER(MH_LEVE_REPERE_HAUTEUR, B(q.base.repere = q.base.hauteur_changee = true; q.base.hauteur_leve_m = 2));
	ACCEPTE(B(q.base.hauteur_changee = true; q.base.hauteur_base_m = 3)); /* levé fait sans hauteur */
	ACCEPTE(B(q.base.reference_m = q.base.annoncee_m = 10));
	CONFIRMER(MH_LEVE_LOIN, B(q.base.reference_m = apres(10)));
	CONFIRMER(MH_LEVE_LOIN, B(q.base.annoncee_m = apres(10); q.base.reference_m = 0));
	CONFIRMER(MH_LEVE_LOIN, B(q.base.reference_m = 50000));
	REFUSER(MH_LEVE_TRES_LOIN, B(q.base.reference_m = apres(50000)));
	REFUSER(MH_LEVE_TRES_LOIN, B(q.base.reference_m = 6e5; q.base.annoncee_m = 5.1e4));
	CONFIRMER(MH_LEVE_LOIN, B(q.base.reference_m = 6e5; q.base.annoncee_m = 1));
}

static void n7_a_n13(void)
{
	/* N7 */
	SEUILS(ecart_plan_m, ecart_haut_m, 0.01, 0.02, MH_LEVE_ECART, MH_LEVE_ECART_REFUS);
	ABSENTS(ecart_plan_m, ecart_haut_m, CONFIRMER, MH_LEVE_SANS_CONTROLE);
	ACCEPTE(q.part_4gal = 0.80);
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.part_4gal = avant(0.80));
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.part_4gal = 0);
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.part_4gal = (double)NAN);
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.part_4gal = INFINITY);
	/* Galileo observé mais pas employé : pas un second avis. */
	ACCEPTE(q.part_4gal_calcul = 0.80);
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.part_4gal_calcul = avant(0.80));
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.part_4gal_calcul = 0);
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.part_4gal_calcul = (double)NAN);
	mh_leve_mesures g = bon();
	mh_leve_galileo_bilan(720, 2880, &g);
	CHECK(fabs(g.part_4gal_calcul - 0.25) < 1e-12);
	mh_leve_galileo_bilan((double)NAN, 2880, &g);
	CHECK(isnan(g.part_4gal_calcul));
	/* Écart nul sur les deux axes : le même calcul fait deux fois. Un seul axe nul reste un contrôle. */
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.ecart_plan_m = 0; q.ecart_haut_m = 0);
	ACCEPTE(q.ecart_plan_m = 0);
	ACCEPTE(q.ecart_haut_m = 0);
	/* Un écart trop grand se dit, que Galileo serve ou non ; et « pas de second avis » reste dit. */
	mh_leve_mesures m = bon();
	m.part_4gal = 0;
	m.ecart_plan_m = 1;
	mh_leve_decision d = mh_leve_controler(&m);
	CHECK(d.verdict == MH_LEVE_REFUSE && d.n == 2 && d.raisons[0] == MH_LEVE_ECART_REFUS && d.raisons[1] == MH_LEVE_SANS_CONTROLE);
	/* N8 : seulement si la moyenne est la position retenue. */
	SEUILS(moyenne_plan_m, moyenne_haut_m, 0.01, 0.02, MH_LEVE_MOYENNE, MH_LEVE_MOYENNE_REFUS);
	ABSENTS(moyenne_plan_m, moyenne_haut_m, REFUSER, MH_LEVE_MOYENNE_REFUS);
	ACCEPTE(q.moyenne_retenue = MH_LEVE_NON; q.moyenne_plan_m = 1);
	ACCEPTE(q.moyenne_retenue = MH_LEVE_NON; q.moyenne_plan_m = q.moyenne_haut_m = (double)NAN);
	REFUSER(MH_LEVE_MOYENNE_REFUS, q.moyenne_retenue = MH_LEVE_INCONNU; q.moyenne_plan_m = 1);
	/* N9 : seuil c provisoire, puis réglé ; hors de ses bornes, la plus sévère. */
	SEUILS(moities_plan_m, moities_haut_m, 0.01, 0.02, MH_LEVE_MOITIES, MH_LEVE_MOITIES_REFUS);
	ABSENTS(moities_plan_m, moities_haut_m, CONFIRMER, MH_LEVE_SANS_MOITIE);
	ACCEPTE(q.c_plan_m = 0.015; q.moities_plan_m = 0.015);
	CONFIRMER(MH_LEVE_MOITIES, q.c_plan_m = 0.015; q.moities_plan_m = apres(0.015));
	ACCEPTE(q.c_haut_m = 0.03; q.moities_haut_m = 0.03);
	CONFIRMER(MH_LEVE_MOITIES, q.c_haut_m = 0.03; q.moities_haut_m = apres(0.03));
	CONFIRMER(MH_LEVE_MOITIES, q.c_plan_m = apres(0.02); q.moities_plan_m = 0.015);
	CONFIRMER(MH_LEVE_MOITIES, q.c_haut_m = INFINITY; q.moities_haut_m = 0.021);
	ACCEPTE(q.c_plan_m = 0.001; q.moities_plan_m = 0.01);
	ACCEPTE(q.c_haut_m = 0.001; q.moities_haut_m = 0.02);
	/* N9, dernières heures : le même seuil en plan et en hauteur, jamais un refus. */
	ACCEPTE(q.fin_plan_m = q.fin_haut_m = MH_LEVE_FIN_M);
	CONFIRMER(MH_LEVE_FIN, q.fin_plan_m = apres(MH_LEVE_FIN_M));
	CONFIRMER(MH_LEVE_FIN, q.fin_haut_m = apres(MH_LEVE_FIN_M));
	CONFIRMER(MH_LEVE_FIN, q.fin_haut_m = INFINITY);
	ABSENTS(fin_plan_m, fin_haut_m, CONFIRMER, MH_LEVE_SANS_FIN);
	CHECK(MH_LEVE_FIN_M >= 0.01 && MH_LEVE_FIN_M < 0.05);
	/* N10 */
	SEUILS(sigma_plan_m, sigma_haut_m, 0.01, 0.02, MH_LEVE_SIGMA, MH_LEVE_SIGMA_REFUS);
	ABSENTS(sigma_plan_m, sigma_haut_m, CONFIRMER, MH_LEVE_SANS_SIGMA);
	/* N11 */
	CONFIRMER(MH_LEVE_SANS_RADOME, q.radome_exact = MH_LEVE_NON);
	CONFIRMER(MH_LEVE_SANS_RADOME, q.radome_exact = MH_LEVE_INCONNU);
	CONFIRMER(MH_LEVE_SANS_BANDE, q.etalonnage_l1 = MH_LEVE_NON);
	CONFIRMER(MH_LEVE_SANS_BANDE, q.etalonnage_l2 = MH_LEVE_NON);
	CONFIRMER(MH_LEVE_SANS_BANDE, q.etalonnage_l2 = MH_LEVE_INCONNU);
	/* N12 */
	REFUSER(MH_LEVE_VOISINE, q.voisine = MH_LEVE_OUI);
	REFUSER(MH_LEVE_VOISINE, q.voisine = MH_LEVE_INCONNU);
	ACCEPTE(q.voisine = MH_LEVE_SANS_OBJET);
	/* N13 */
	ACCEPTE(q.autonome_plan_m = 10);
	REFUSER(MH_LEVE_AUTONOME, q.autonome_plan_m = apres(10));
	REFUSER(MH_LEVE_AUTONOME, q.autonome_plan_m = INFINITY);
	CONFIRMER(MH_LEVE_AUTONOME_INCONNUE, q.autonome_plan_m = (double)NAN);
	CONFIRMER(MH_LEVE_AUTONOME_INCONNUE, q.autonome_plan_m = -1);
	ACCEPTE(q.autonome = MH_LEVE_SANS_OBJET; q.autonome_plan_m = (double)NAN);
	/* La part d'époques fixées n'est jamais une raison. */
	ACCEPTE(q.fixees = 0; q.total = 2880);
	ACCEPTE(q.fixees = 107; q.total = 2880);
}

/* Rien de connu : chaque contrôle parle, et le verdict est un refus. */
static void inconnu(void)
{
	mh_leve_mesures m = mh_leve_mesures_vides();
	mh_leve_decision d = mh_leve_controler(&m);
	CHECK(d.verdict == MH_LEVE_REFUSE);
	static const char *const N[] = {"N1", "N2", "N3", "N4", "N5", "N6", "N7", "N8", "N9", "N10", "N12", "N13"};
	for (size_t i = 0; i < sizeof N / sizeof *N; i++) {
		bool vu = false;
		for (size_t k = 0; k < d.n; k++)
			vu = vu || !strcmp(mh_leve_raison_controle(d.raisons[k]), N[i]);
		if (!vu)
			fprintf(stderr, "%s ne dit rien\n", N[i]);
		CHECK(vu);
	}
	for (size_t k = 1; k < d.n; k++)
		CHECK(d.raisons[k] > d.raisons[k - 1]);
}

/* Les codes sont le contrat de l'API : ils ne changent pas. */
static void codes(void)
{
	static const char *const ATTENDUS[MH_LEVE_N_RAISONS] = {
	    "antenna_missing", "antenna_not_in_table", "satellite_antennas_missing", "equipment_changed", "antenna_differs_from_file", "products_other_day",
	    "products_mixed", "interval_not_supported", "incomplete_solution", "too_short", "too_few_dual_gps", "solutions_disagree", "mean_disagrees", "halves_disagree",
	    "sigma_too_high", "neighbour_data", "far_from_autonomous", "short_session", "long_gap", "few_dual_gps",
	    "satellites_excluded", "solutions_differ", "no_second_opinion", "mean_differs", "halves_differ", "half_missing", "end_differs", "end_missing", "sigma_high",
	    "sigma_missing", "radome_not_calibrated", "calibration_incomplete", "autonomous_unknown", "older_version",
	    "base_archived", "antenna_changed_since", "marker_height_changed", "too_far_from_base", "antenna_moved_since",
	    "antenna_height_changed", "far_from_base"};
	for (int r = 0; r < MH_LEVE_N_RAISONS; r++) {
		CHECK(!strcmp(mh_leve_raison_code((mh_leve_raison)r), ATTENDUS[r]));
		CHECK(mh_leve_raison_verdict((mh_leve_raison)r) == (r <= MH_LEVE_AUTONOME || (r >= MH_LEVE_BASE_ARCHIVEE && r <= MH_LEVE_TRES_LOIN)
									     ? MH_LEVE_REFUSE : MH_LEVE_A_CONFIRMER));
	}
	CHECK(!strcmp(mh_leve_raison_code(MH_LEVE_N_RAISONS), "unknown"));
	CHECK(mh_leve_raison_verdict(MH_LEVE_N_RAISONS) == MH_LEVE_REFUSE);
	CHECK(!strcmp(mh_leve_raison_controle(MH_LEVE_ANCIEN), "") && !strcmp(mh_leve_raison_controle(MH_LEVE_SANS_CONTROLE), "N7"));
	CHECK(!strcmp(mh_leve_verdict_code(MH_LEVE_ACCEPTE), "ok"));
	CHECK(!strcmp(mh_leve_verdict_code(MH_LEVE_A_CONFIRMER), "confirm"));
	CHECK(!strcmp(mh_leve_verdict_code(MH_LEVE_REFUSE), "refused"));
}

/* Un objet « mesures_n » se relit à l'identique, et donne la même décision. */
static void aller_retour(void)
{
	mh_leve_mesures m = bon();
	m.voisine = m.autonome = MH_LEVE_SANS_OBJET;
	m.jour = m.jour_orbites = m.jour_horloges = m.jour_biais = jours("2026-365,2027-001");
	m.moities_haut_m = 0.021;
	m.moyenne_plan_m = m.moyenne_haut_m = (double)NAN;
	m.moyenne_retenue = MH_LEVE_NON;
	json_t *o = mh_leve_mesures_json(&m, MH_LEVE_CLES_TOUTES);
	mh_leve_mesures r = mh_leve_mesures_vides();
	mh_leve_mesures_relire(o, &r);
	json_t *o2 = mh_leve_mesures_json(&r, MH_LEVE_CLES_TOUTES);
	CHECK(o && json_equal(o, o2));
	CHECK(!strcmp(json_string_value(json_object_get(o, "autonome_plan_m")), "sans_objet"));
	CHECK(json_is_null(json_object_get(o, "moyenne_plan_m")) && json_is_false(json_object_get(o, "moyenne_retenue")));
	CHECK(rend(r, MH_LEVE_A_CONFIRMER, MH_LEVE_MOITIES));
	/* Valeurs d'une autre forme : inconnues, donc jamais acceptées. */
	json_object_set_new(o, "duree_h", json_string("24"));
	mh_leve_mesures x = mh_leve_mesures_vides();
	mh_leve_mesures_relire(o, &x);
	CHECK(mh_leve_controler(&x).verdict == MH_LEVE_REFUSE);
	json_object_set_new(o, "duree_h", json_integer(24));
	json_object_set_new(o, "jour_biais", json_string("2026-365,2027-00x"));
	x = mh_leve_mesures_vides();
	mh_leve_mesures_relire(o, &x);
	CHECK(x.duree_h == 24 && x.jour_biais.n == 0);
	json_object_set_new(o, "changement", json_integer(0));
	json_object_set_new(o, "famille_biais", json_string("autre"));
	x = mh_leve_mesures_vides();
	mh_leve_mesures_relire(o, &x);
	CHECK(x.changement == MH_LEVE_INCONNU && x.famille_biais == MH_LEVE_FAMILLE_INCONNUE);
	json_decref(o2);
	/* Résultat enregistré sans ces clés : ancien, jamais accepté, jamais refusé pour ce seul manque. Clé nulle : refusé. */
	m.moities_haut_m = 0.005;
	json_decref(o);
	o = json_pack("{s:o}", "mesures_n", mh_leve_mesures_json(&m, MH_LEVE_CLES_TOUTES));
	json_t *mn = json_object_get(o, "mesures_n");
	r = mh_leve_lire(o);
	CHECK(rend(r, MH_LEVE_ACCEPTE, MH_LEVE_N_RAISONS));
	json_object_set_new(mn, "part_calculee", json_null());
	r = mh_leve_lire(o);
	CHECK(rend(r, MH_LEVE_REFUSE, MH_LEVE_INCOMPLET));
	static const char *const NOUVELLES[] = {"part_calculee", "duree_calcul_h", "trou_calcul_h", "fin_plan_m", "fin_haut_m", "part_4gal_calcul"};
	for (size_t i = 0; i < sizeof NOUVELLES / sizeof *NOUVELLES; i++)
		json_object_del(mn, NOUVELLES[i]);
	r = mh_leve_lire(o);
	CHECK(rend(r, MH_LEVE_A_CONFIRMER, MH_LEVE_ANCIEN));
	json_decref(o);
	/* Texte « cle=valeur ». */
	mh_leve_mesures t = mh_leve_mesures_vides();
#define POSER(cle, v) mh_leve_poser(&t, mh_leve_cle(cle, strlen(cle), MH_LEVE_CLES_N), v)
	CHECK(POSER("duree_h", "24.0") && t.duree_h == 24 && !POSER("duree_h", "24h") && !POSER("duree_h", "") && !POSER("duree_h", "sans_objet"));
	CHECK(POSER("trou_h", "nan") && isnan(t.trou_h) && POSER("ecart_plan_m", "inf") && isinf(t.ecart_plan_m));
	CHECK(POSER("changement", "1") && t.changement == MH_LEVE_OUI && !POSER("changement", "true"));
	CHECK(!POSER("jour", "2026-000") && !POSER("jour", "2026-367") && !POSER("jour", "2026-3") && !POSER("jour", "2026-348,") && !POSER("jour", ""));
	CHECK(!POSER("epoques", "1") && !POSER("autre", "1") && mh_leve_cle("epoques", 7, MH_LEVE_CLES_MESURES) >= 0);
	/* Trop de jours : jamais égal à une autre liste, même à elle-même. */
	mh_leve_jours l = {0};
	for (int32_t j = 1; j <= MH_LEVE_JOURS_MAX + 5; j++)
		mh_leve_jours_ajouter(&l, 2026000 + j);
	REFUSER(MH_LEVE_PRODUITS_JOUR, q.jour = q.jour_orbites = q.jour_horloges = q.jour_biais = l);
}

/* {verdict, raisons, fr, en} du résultat `texte` : ils se comparent d'un bloc. */
static bool avis(const char *texte, const char *attendu)
{
	json_t *r = json_loads(texte, JSON_DECODE_ANY, nullptr);
	mh_leve_mesures q = mh_leve_lire(r);
	mh_leve_decision d = mh_leve_controler(&q);
	json_t *a = mh_leve_avis(&q, &d);
	char *s = json_dumps(a, JSON_COMPACT);
	bool ok = r && s && !strcmp(s, attendu);
	if (!ok)
		fprintf(stderr, "obtenu : %s\n", s ? s : "rien");
	free(s);
	json_decref(a);
	json_decref(r);
	return ok;
}

/* Levé d'une version plus ancienne, sans « mesures_n » : jugé sur ce qu'il porte, jamais accepté sans accord. */
static void anciens(void)
{
#define ANT "\"antenna\": {\"name\": \"ESSAI\", \"calibration\": \"exact\", \"pco_neu\": {\"G1\": [0,0,0], \"G2\": [0,0,0]}}"
	CHECK(avis("{\"check_retained_enu\": [-0.0006, 0.0002, -0.0012], \"check_retained_minus_last_enu\": [0.001, 0, 0.002], " ANT
		   ", \"fixed\": 1502.0, \"solutions\": 1561.0, \"sigma_enu\": [0.0003, 0.0002, 0.0011]}",
		   "{\"verdict\":\"confirm\",\"reasons\":[\"no_second_opinion\",\"older_version\"],\"fr\":\"aucun second calcul n'a pu "
		   "contrôler la position ; ce levé vient d'une version plus ancienne, qui ne faisait pas tous les contrôles\","
		   "\"en\":\"no second computation could check the position; this survey comes from an older version, which did not run "
		   "all the checks\"}"));
	CHECK(avis("{\"check_ge_minus_g_enu\": [-3.9, -0.3, -40.273], " ANT ", \"fixed\": 1589.0, \"solutions\": 2881.0,"
		   " \"sigma_enu\": [null, null, null]}",
		   "{\"verdict\":\"refused\",\"reasons\":[\"solutions_disagree\",\"no_second_opinion\",\"sigma_missing\",\"older_version\"],"
		   "\"fr\":\"les deux calculs (GPS + Galileo, et GPS seul) s'écartent de 3,91 m en plan et de 40,27 m en hauteur"
		   " (limite : 5 cm) ; aucun second calcul n'a pu contrôler la position ; la précision estimée n'est pas"
		   " connue ; ce levé vient d'une version plus ancienne, qui ne faisait pas tous les contrôles\",\"en\":\"the two "
		   "computations (GPS + Galileo, and GPS only) differ by 3.91 m horizontally and 40.27 m"
		   " in height (limit: 5 cm); no second computation could check the position; the estimated precision is"
		   " unknown; this survey comes from an older version, which did not run all the checks\"}"));
	/* Sans modèle d'antenne : refusé, comme un levé d'aujourd'hui. Rien sur l'antenne : à confirmer. */
	static const char *const VIDES[] = {"{\"antenna\": null}", "{\"mesures_n\": 3, \"antenna\": null, \"sigma_enu\": [0, -1, 0]}",
					    "{\"antenna\": {\"name\": \"\"}, \"sigma_enu\": [0.001, \"x\", 0.001]}",
					    "{}", "null", "[1, 2]", "{\"check_ge_minus_g_enu\": [0.001, 0.001], \"sigma_enu\": 1}"};
	for (size_t i = 0; i < sizeof VIDES / sizeof *VIDES; i++) {
		json_t *r = json_loads(VIDES[i], JSON_DECODE_ANY, nullptr);
		mh_leve_mesures q = mh_leve_lire(r);
		mh_leve_decision d = mh_leve_controler(&q);
		size_t k = i < 3;
		CHECK(r && d.verdict == (k ? MH_LEVE_REFUSE : MH_LEVE_A_CONFIRMER) && d.n == 3 + k && (!k || d.raisons[0] == MH_LEVE_ANTENNE_ABSENTE) &&
		      d.raisons[k] == MH_LEVE_SANS_CONTROLE && d.raisons[1 + k] == MH_LEVE_SANS_SIGMA && d.raisons[2 + k] == MH_LEVE_ANCIEN);
		json_decref(r);
	}
}

/* Code de la première raison autre que « ancien » et « pas de second avis » d'un ancien levé, ou « rien ». */
static const char *raison(const char *champs)
{
	static char s[700];
	snprintf(s, sizeof s, "{\"sigma_enu\": [0, 0, 0.003], %s}", champs);
	json_t *r = json_loads(s, 0, nullptr);
	CHECK(r != nullptr);
	mh_leve_mesures q = mh_leve_lire(r);
	mh_leve_decision d = mh_leve_controler(&q);
	json_decref(r);
	CHECK(d.n > 0 && d.raisons[d.n - 1] == MH_LEVE_ANCIEN);
	for (size_t i = 0; i < d.n; i++)
		if (d.raisons[i] != MH_LEVE_ANCIEN && d.raisons[i] != MH_LEVE_SANS_CONTROLE)
			return mh_leve_raison_code(d.raisons[i]);
	return "rien";
}

static void position_retenue(void)
{
#define VIEUX "\"check_ge_minus_g_enu\": [0.001, 0.001, 0.001]"
	/* Les dernières solutions s'accordent à 2 mm, la position retenue en est à 99 cm. */
	CHECK(!strcmp(raison(ANT ", " VIEUX ", \"check_retained_enu\": [0.001, 0, 0.001],"
				 " \"check_retained_minus_last_enu\": [0.7, 0, 0.7]"), "mean_disagrees"));
	CHECK(!strcmp(raison(ANT ", " VIEUX ", \"check_retained_enu\": [0.001, 0, 0.001],"
				 " \"check_retained_minus_last_enu\": [0, 0, -0.03]"), "mean_differs"));
	/* L'écart des positions retenues passe avant celui des dernières solutions. */
	CHECK(!strcmp(raison(ANT ", " VIEUX ", \"check_retained_enu\": [0.3, 0, 0],"
				 " \"check_retained_minus_last_enu\": [0, 0, 0]"), "solutions_disagree"));
	CHECK(!strcmp(raison(ANT ", \"check_ge_minus_g_enu\": [1, 1, 1], \"check_retained_enu\": [0.001, 0, 0.001]"), "rien"));
	CHECK(!strcmp(raison(ANT ", \"check_ge_minus_g_enu\": [1, 1, 1]"), "solutions_disagree"));
	CHECK(!strcmp(raison(ANT ", " VIEUX), "rien"));
	CHECK(!strcmp(raison("\"antenna\": null, " VIEUX), "antenna_missing"));
	CHECK(!strcmp(raison("\"antenna\": {\"name\": \"ESSAI\", \"calibration\": \"no_radome\"}, " VIEUX), "radome_not_calibrated"));
	CHECK(!strcmp(raison("\"antenna\": {\"name\": \"ESSAI\", \"pco_neu\": {\"G1\": [0,0,0]}}, " VIEUX), "calibration_incomplete"));
}

/* Texte de la première raison, français puis anglais. */
static bool dit(mh_leve_mesures q, const char *fr, const char *en)
{
	mh_leve_decision d = mh_leve_controler(&q);
	bool ok = d.n == 1;
	for (int l = 0; l < 2; l++) {
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_leve_texte(&q, &d, l, &b);
		bool bonne = !mh_buf_failed(&b) && b.data && strstr(b.data, l ? en : fr);
		if (!bonne)
			fprintf(stderr, "obtenu : %s\n", b.data ? b.data : "rien");
		ok = ok && bonne;
		mh_buf_free(&b);
	}
	return ok;
}

static void textes(void)
{
#define DIT(fr, en, ...)                                                                           \
	do {                                                                                       \
		mh_leve_mesures q = bon();                                                         \
		__VA_ARGS__;                                                                       \
		CHECK(dit(q, fr, en));                                                             \
	} while (0)
	/* Juste au-dessus d'une limite, l'arrondi ne montre pas la limite elle-même. */
	DIT("s'écartent de plus de 5 cm en plan et de 0,40 cm en hauteur (limite : 5 cm)",
	    "differ by more than 5 cm horizontally and 0.40 cm in height (limit: 5 cm)", q.ecart_plan_m = 0.05004);
	DIT("de plus de 1 cm en plan et de plus de 2 cm en hauteur", "by more than 1 cm horizontally and more than 2 cm in height",
	    q.ecart_plan_m = 0.01004; q.ecart_haut_m = 0.02004);
	DIT("de 1,01 cm en plan et de 2,00 cm en hauteur (attendu : 1 cm et 2 cm)",
	    "by 1.01 cm horizontally and 2.00 cm in height (expected: 1 cm and 2 cm)", q.ecart_plan_m = 0.0101; q.ecart_haut_m = 0.02);
	DIT("est de 0,10 cm en plan et de plus de 5 cm en hauteur", "is 0.10 cm horizontally and more than 5 cm in height",
	    q.sigma_haut_m = 0.05001);
	DIT("s'écarte de la dernière solution de 99,00 cm en plan et de 0,20 cm en hauteur (limite : 5 cm)",
	    "differs from the last solution by 99.00 cm horizontally and 0.20 cm in height (limit: 5 cm)", q.moyenne_plan_m = 0.99);
	DIT("deux moitiés des mesures s'écartent de 1,60 cm en plan et de 0,50 cm en hauteur (attendu : 1,5 cm et 2 cm)",
	    "two halves of the measurements differ by 1.60 cm horizontally and 0.50 cm in height (expected: 1.5 cm and 2 cm)",
	    q.c_plan_m = 0.015; q.moities_plan_m = 0.016);
	DIT("une moitié des mesures ne donne pas de position", "one half of the measurements gives no position", q.moities_plan_m = (double)NAN);
	DIT("les 4 dernières heures, calculées seules, s'écartent de la position de 0,40 cm en plan et de 4,70 cm en hauteur",
	    "the last 4 hours, computed alone, differ from the position by 0.40 cm horizontally and 4.70 cm in height", q.fin_haut_m = 0.047);
	DIT("l'antenne a peut-être bougé vers la fin", "the antenna may have moved near the end", q.fin_plan_m = 0.03);
	DIT("les dernières heures, calculées seules, ne donnent pas de position", "the last hours, computed alone, give no position",
	    q.fin_plan_m = (double)NAN);
	DIT("il y a 22,9 h de mesures (attendu : 23 h)", "there are 22.9 h of measurements (expected: 23 h)", q.duree_h = 22.999);
	DIT("il y a 6,0 h de mesures (limite : 12 h)", "there are 6.0 h of measurements (limit: 12 h)", q.duree_h = 6);
	DIT("seulement 13,0 h de mesures ont été calculées (attendu : 23 h)", "only 13.0 h of measurements were computed (expected: 23 h)",
	    q.duree_calcul_h = 13.09);
	DIT("calcul incomplet : seulement 94,9 % des mesures ont donné une position (limite : 95 %)",
	    "incomplete computation: only 94.9% of the measurements gave a position (limit: 95%)", q.part_calculee = 0.94999);
	DIT("rien ne dit quelle part des mesures", "it is not known how much", q.part_calculee = (double)NAN);
	DIT("il manque 3,0 h", "3.0 h of measurements", q.trou_calcul_h = 3);
	DIT("la durée des mesures n'est pas connue", "duration of the measurements is unknown", q.duree_h = (double)NAN);
	DIT("il manque 2,1 h de mesures à la suite (attendu : 2 h au plus)", "2.1 h of measurements are missing in a row", q.trou_h = 2.001);
	DIT("il manque 5,0 h", "5.0 h of measurements", q.trou_h = 5);
	DIT("seulement 79,9 % des époques ont au moins 5 satellites GPS à deux fréquences (limite : 80 %)",
	    "only 79.9% of the epochs have at least 5 dual-frequency GPS satellites (limit: 80%)", q.part_5gps = 0.79999);
	DIT("seulement 90,0 %", "(expected: 95%)", q.part_5gps = 0.9);
	DIT("aucune antenne étalonnée n'est déclarée", "no calibrated antenna is declared", q.antenne = "ADVNULLANTENNA");
	DIT("l'antenne « ESSAIUNE        NONE » n'est pas dans la table", "“ESSAIUNE        NONE” is not in the IGS antenna table",
	    q.antenne_dans_table = MH_LEVE_NON);
	DIT("aucun des satellites employés", "none of the satellites used", q.satellites_dans_table = MH_LEVE_NON);
	DIT("22 satellites manquent dans la table d'antennes et ont été écartés du calcul (attendu : 3 au plus)",
	    "22 satellites are missing from the antenna table and were left out of the computation (expected: 3 at most)", q.satellites_ecartes = 22);
	DIT("rien ne dit combien de satellites", "it is not known how many satellites", q.satellites_ecartes = (double)NAN);
	DIT("a changé pendant les mesures", "changed during the measurements", q.changement = MH_LEVE_OUI);
	DIT("rien ne dit si l'antenne", "it is not known whether the antenna", q.changement = MH_LEVE_INCONNU);
	DIT("n'est pas celle que la base annonçait", "is not the one the base announced", q.reglage_differe = MH_LEVE_OUI);
	DIT("ne sont pas ceux des jours mesurés", "are not those of the measured days", q.jour_biais = jours("2026-001"));
	DIT("ont été mélangés", "were mixed", q.famille_biais = MH_LEVE_RAPIDE);
	DIT("ne connaît pas son radôme", "does not include its radome", q.radome_exact = MH_LEVE_NON);
	DIT("n'a pas les deux fréquences GPS", "lacks one of the two GPS frequencies", q.etalonnage_l2 = MH_LEVE_NON);
	DIT("vient d'une base voisine", "comes from a neighbouring base", q.voisine = MH_LEVE_OUI);
	DIT("est à plus de 10 m de celle", "is more than 10 m away", q.autonome_plan_m = 10.001);
	DIT("est à 312,40 m de celle", "is 312.40 m away", q.autonome_plan_m = 312.4);
	DIT("le récepteur seul n'est pas connue", "by the receiver alone is unknown", q.autonome_plan_m = (double)NAN);
	DIT("ce levé est à 600,0 km de la position de référence actuelle de la base (limite : 50 km)",
	    "this survey is 600.0 km away from the current reference position of the base (limit: 50 km)", B(q.base.reference_m = 6e5));
	DIT("à 12,30 m de la position que la base annonce (1005) (attendu : 10 m au plus)",
	    "12.30 m away from the position the base announces (1005) (expected: 10 m at most)", B(q.base.annoncee_m = 12.3; q.base.reference_m = 11));
	DIT("a changé depuis ce levé (2,000 m, puis aucune) : si l'antenne", "since this survey (2.000 m, then none): if the antenna",
	    B(q.base.hauteur_changee = true; q.base.hauteur_leve_m = 2));
	/* Le conseil suit la première raison de refus ; aucun refus, aucun conseil. */
	mh_leve_decision c = {.verdict = MH_LEVE_REFUSE, .n = 2, .raisons = {MH_LEVE_DUREE, MH_LEVE_BASE_ARCHIVEE}};
	CHECK(strstr(mh_leve_conseil(&c, false), "Réactiver") && strstr(mh_leve_conseil(&c, true), "Reactivate"));
	c.n = 1;
	CHECK(!*mh_leve_conseil(&c, false));
	for (int i = 0; i < MH_LEVE_N_RAISONS; i++) {
		c.raisons[0] = (mh_leve_raison)i;
		bool refus = mh_leve_raison_verdict((mh_leve_raison)i) == MH_LEVE_REFUSE;
		CHECK(!*mh_leve_conseil(&c, false) == !refus && !*mh_leve_conseil(&c, true) == !refus);
	}
	/* Nom très long : coupé entre deux caractères, et l'avis reste lisible. */
	for (int i = 0; i < 4; i++) {
		char nom[160] = "";
		for (int k = 0; k < i; k++)
			strcat(nom, "x");
		while (strlen(nom) < 120)
			strcat(nom, "é");
		mh_leve_mesures q = bon();
		q.antenne = nom;
		q.antenne_dans_table = MH_LEVE_NON;
		mh_leve_decision d = mh_leve_controler(&q);
		json_t *a = mh_leve_avis(&q, &d);
		CHECK(a && strstr(json_string_value(json_object_get(a, "fr")), "é » n'est pas dans la table"));
		json_decref(a);
	}
	/* Chaque raison a un texte dans chaque langue. */
	mh_leve_mesures m = bon();
	for (int r = 0; r < MH_LEVE_N_RAISONS; r++)
		for (int l = 0; l < 2; l++) {
			mh_leve_decision d = {.n = 1, .raisons = {(mh_leve_raison)r}};
			mh_buf b;
			mh_buf_init(&b, 0);
			mh_leve_texte(&m, &d, l, &b);
			CHECK(!mh_buf_failed(&b) && b.len > 20);
			mh_buf_free(&b);
		}
}

int main(void)
{
	n1_a_n6();
	n7_a_n13();
	base_d_aujourdhui();
	inconnu();
	codes();
	aller_retour();
	anciens();
	position_retenue();
	textes();
	printf("adoption d'un levé : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
