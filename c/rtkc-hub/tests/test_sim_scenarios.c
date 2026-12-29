/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de src/sim_scenarios.c, repris un à un de crates/hub/src/sim_scenarios.rs (module tests).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim_scenarios.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

typedef struct {
	mh_sc_echantillon e;
	mh_sc_phase ph;
} ech_t;

typedef struct {
	mh_trajectoire t;
	ech_t *ech;
	size_t n;
	mh_sc_evenements ev;
} parcours;

static void parcours_free(parcours *p)
{
	free(p->ech);
	mh_sc_evenements_free(&p->ev);
}

/* parcourir : pas fixe, échantillons et évènements. */
static parcours parcourir(mh_scenario s, uint64_t graine, double duree, double dt)
{
	parcours p = {0};
	mh_trajectoire_new(&p.t, s, graine, 100.0);
	size_t cap = (size_t)(duree / dt) + 2;
	p.ech = malloc(cap * sizeof *p.ech);
	if (!p.ech)
		abort();
	p.ech[p.n++] = (ech_t){mh_trajectoire_echantillon(&p.t), p.t.phase};
	double temps = 0.0;
	while (temps < duree && !p.t.fini) {
		mh_trajectoire_avancer(&p.t, dt, &p.ev);
		temps += dt;
		if (p.n == cap)
			abort();
		p.ech[p.n++] = (ech_t){mh_trajectoire_echantillon(&p.t), p.t.phase};
	}
	return p;
}

static double vitesse_max_observee(const parcours *p)
{
	double m = 0.0;
	for (size_t i = 1; i < p->n; i++) {
		const mh_sc_echantillon *a = &p->ech[i - 1].e, *b = &p->ech[i].e;
		double de = b->est_m - a->est_m, dn = b->nord_m - a->nord_m;
		double d = sqrt(de * de + dn * dn);
		m = fmax(m, d / fmax(b->t_s - a->t_s, 1e-9));
	}
	return m;
}

static bool compteurs_eq(const mh_sc_compteurs *a, const mh_sc_compteurs *b)
{
	return a->masques == b->masques && a->coupures == b->coupures && a->coupures_reseau == b->coupures_reseau &&
	       a->reconnexions == b->reconnexions && a->arrets == b->arrets && a->demi_tours == b->demi_tours &&
	       a->changements_canne == b->changements_canne && a->distance_m == b->distance_m;
}

static bool ech_eq(const ech_t *a, const ech_t *b, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		const mh_sc_echantillon *x = &a[i].e, *y = &b[i].e;
		if (a[i].ph != b[i].ph || x->t_s != y->t_s || x->est_m != y->est_m || x->nord_m != y->nord_m ||
		    x->alt_m != y->alt_m || x->vitesse_m_s != y->vitesse_m_s || x->qualite != y->qualite ||
		    x->nsats != y->nsats || x->hdop != y->hdop)
			return false;
	}
	return true;
}

static bool ev_eq(const mh_sc_evenements *a, const mh_sc_evenements *b)
{
	if (a->n != b->n)
		return false;
	for (size_t i = 0; i < a->n; i++)
		if (a->v[i].kind != b->v[i].kind || a->v[i].duree_s != b->v[i].duree_s)
			return false;
	return true;
}

static void noms_et_parametres_coherents(void)
{
	for (int s = 0; s < MH_SC_NB; s++) {
		const char *nom = mh_scenario_nom((mh_scenario)s);
		CHECK(mh_scenario_parse(nom, strlen(nom)) == s);
		mh_sc_parametres p = mh_scenario_parametres((mh_scenario)s);
		mh_iv v[] = {p.vitesse_m_s, p.espacement_m, p.longueur_m, p.session_s, p.gga_periode_s,
			     p.masque_s,    p.coupure_s,    p.arret_s,    p.hauteur_m};
		for (size_t i = 0; i < sizeof v / sizeof *v; i++)
			CHECK(v[i].a <= v[i].b && v[i].a >= 0.0);
		CHECK(p.coupure_reseau_proba >= 0.0 && p.coupure_reseau_proba <= 1.0);
	}
	/* « Géomètre » : to_ascii_lowercase laisse « é » et « è », seul « G » descend */
	CHECK(mh_scenario_parse("G\xc3\xa9om\xc3\xa8tre", strlen("G\xc3\xa9om\xc3\xa8tre")) == MH_SC_GEOMETRE);
	CHECK(mh_scenario_parse("inconnu", 7) == -1);
}

static void meme_graine_meme_trajectoire_et_memes_coupures(void)
{
	for (int s = 0; s < MH_SC_NB; s++) {
		parcours a = parcourir((mh_scenario)s, 7, 4.0 * 3600.0, 1.0);
		parcours b = parcourir((mh_scenario)s, 7, 4.0 * 3600.0, 1.0);
		CHECK(a.n == b.n && ech_eq(a.ech, b.ech, a.n));
		CHECK(ev_eq(&a.ev, &b.ev));
		CHECK(compteurs_eq(&a.t.compteurs, &b.t.compteurs));
		parcours_free(&a);
		parcours_free(&b);
	}
	parcours a = parcourir(MH_SC_VOITURE, 1, 3600.0, 1.0);
	parcours b = parcourir(MH_SC_VOITURE, 2, 3600.0, 1.0);
	CHECK(!compteurs_eq(&a.t.compteurs, &b.t.compteurs));
	parcours_free(&a);
	parcours_free(&b);
}

static void positions_finies_pour_toutes_les_graines(void)
{
	for (int s = 0; s < MH_SC_NB; s++)
		for (uint64_t g = 0; g < 5; g++) {
			parcours p = parcourir((mh_scenario)s, g, 3.0 * 3600.0, 1.0);
			bool ok = true;
			for (size_t i = 0; i < p.n; i++) {
				const mh_sc_echantillon *e = &p.ech[i].e;
				ok &= isfinite(e->est_m) && isfinite(e->nord_m) && isfinite(e->alt_m);
				ok &= e->qualite == 0 || e->qualite == 1 || e->qualite == 4 || e->qualite == 5;
			}
			CHECK(ok);
			double lat, lon;
			mh_trajectoire_position(&p.t, 45.0, 3.0, &lat, &lon);
			CHECK(isfinite(lat) && isfinite(lon));
			parcours_free(&p);
		}
}

static void vitesses_dans_les_bornes(void)
{
	for (int s = 0; s < MH_SC_NB; s++) {
		mh_sc_parametres p = mh_scenario_parametres((mh_scenario)s);
		for (uint64_t g = 0; g < 3; g++) {
			parcours r = parcourir((mh_scenario)s, g, 2.0 * 3600.0, 1.0);
			CHECK(vitesse_max_observee(&r) <= p.vitesse_m_s.b * 1.01 + 0.01);
			bool ok = true;
			for (size_t i = 0; i < r.n; i++)
				ok &= r.ech[i].e.vitesse_m_s <= p.vitesse_m_s.b + 1e-9 && r.ech[i].e.vitesse_m_s >= 0.0;
			CHECK(ok);
			parcours_free(&r);
		}
	}
}

static void geometre_stationne_et_reste_sur_le_chantier(void)
{
	parcours p = parcourir(MH_SC_GEOMETRE, 3, 4.0 * 3600.0, 1.0);
	CHECK(p.t.compteurs.arrets >= 20);
	CHECK(p.t.compteurs.masques >= 1);
	mh_sc_parametres pp = mh_scenario_parametres(MH_SC_GEOMETRE);
	bool ok = true;
	for (size_t i = 0; i < p.n; i++)
		ok &= sqrt(p.ech[i].e.est_m * p.ech[i].e.est_m + p.ech[i].e.nord_m * p.ech[i].e.nord_m) <=
		      pp.longueur_m.b + pp.espacement_m.b;
	CHECK(ok);
	int immobile = 0, plus_long = 0;
	for (size_t i = 1; i < p.n; i++) {
		if (p.ech[i].ph == MH_PH_STATION && p.ech[i - 1].e.est_m == p.ech[i].e.est_m) {
			immobile++;
			if (immobile > plus_long)
				plus_long = immobile;
		} else {
			immobile = 0;
		}
	}
	CHECK(plus_long >= 29 && plus_long <= 181);
	bool retombe = false, revient = false;
	for (size_t i = 1; i < p.n; i++) {
		uint8_t a = p.ech[i - 1].e.qualite, b = p.ech[i].e.qualite;
		retombe |= a == 4 && (b == 5 || b == 1);
		revient |= a == 5 && b == 4;
	}
	CHECK(retombe);
	CHECK(revient);
	parcours_free(&p);
}

static void tracteur_passes_paralleles_bien_espacees(void)
{
	for (uint64_t g = 0; g < 4; g++) {
		parcours p = parcourir(MH_SC_TRACTEUR, g, 3.0 * 3600.0, 0.5);
		double w = p.t.largeur;
		CHECK(w >= 3.0 && w <= 6.0);
		CHECK(p.t.compteurs.demi_tours >= 10);
		long long passes[4096];
		size_t np = 0;
		mh_trajectoire tr;
		mh_trajectoire_new(&tr, MH_SC_TRACTEUR, g, 100.0);
		mh_sc_evenements ev = {0};
		bool ok = true;
		for (int i = 0; i < 2 * 3600; i++) {
			mh_trajectoire_avancer(&tr, 0.5, &ev);
			if (tr.phase == MH_PH_PASSE) {
				double k = mh_trajectoire_ecart_ab_m(&tr) / w;
				ok &= fabs(k - round(k)) < 1e-6;
				long long kr = (long long)round(k);
				bool vu = false;
				for (size_t q = 0; q < np; q++)
					vu |= passes[q] == kr;
				if (!vu && np < 4096)
					passes[np++] = kr;
			}
		}
		mh_sc_evenements_free(&ev);
		CHECK(ok);
		CHECK(np >= 5);
		ok = true;
		for (size_t i = 1; i < p.n; i++)
			if (p.ech[i - 1].ph == MH_PH_PASSE && p.ech[i].ph == MH_PH_PASSE)
				ok &= p.ech[i].e.vitesse_m_s >= 2.2 && p.ech[i].e.vitesse_m_s <= 3.5;
		CHECK(ok);
		parcours_free(&p);
	}
}

static void moissonneuse_vidange_toutes_les_dix_minutes(void)
{
	parcours p = parcourir(MH_SC_MOISSONNEUSE, 5, 3.0 * 3600.0, 1.0);
	CHECK(p.t.largeur >= 9.0 && p.t.largeur <= 12.0);
	CHECK(p.t.compteurs.arrets >= 10 && p.t.compteurs.arrets <= 23);
	parcours_free(&p);
}

static void voiture_coupures_et_longue_distance(void)
{
	uint32_t coupures = 0, reseau = 0;
	for (uint64_t g = 0; g < 6; g++) {
		parcours p = parcourir(MH_SC_VOITURE, g, 2.0 * 3600.0, 1.0);
		coupures += p.t.compteurs.coupures;
		uint32_t r = 0;
		for (size_t i = 0; i < p.ev.n; i++)
			r += p.ev.v[i].kind == MH_EV_COUPURE_RESEAU;
		reseau += r;
		CHECK(p.t.compteurs.coupures_reseau == r);
		bool ok = true;
		for (size_t i = 0; i < p.n; i++)
			ok &= p.ech[i].e.qualite != 0 || p.ech[i].e.nsats == 0;
		CHECK(ok);
		if (p.t.session >= 3600.0)
			CHECK(p.t.compteurs.distance_m > 20000.0);
		parcours_free(&p);
	}
	CHECK(coupures >= 5 && reseau >= 1);
}

static void drone_enveloppe_altitude_et_atterrissage(void)
{
	for (uint64_t g = 0; g < 4; g++) {
		parcours p = parcourir(MH_SC_DRONE, g, 3600.0, 0.2);
		CHECK(p.t.fini);
		CHECK(p.ev.n > 0 && p.ev.v[p.ev.n - 1].kind == MH_EV_FIN_SESSION);
		double hmax = 0.0;
		bool ok = true;
		for (size_t i = 0; i < p.n; i++) {
			hmax = fmax(hmax, p.ech[i].e.alt_m - 100.0);
			ok &= p.ech[i].e.alt_m >= 100.0 - 1e-6;
		}
		CHECK(hmax >= 100.0 && hmax <= 120.0 + 1e-6);
		CHECK(ok);
		CHECK(fabs(p.ech[p.n - 1].e.alt_m - 100.0) < 1e-6);
		CHECK(p.t.t >= 900.0 && p.t.t <= 1800.0 + 600.0);
		CHECK(fabs(p.t.gga_periode - 0.2) < 1e-9);
		CHECK(p.t.p.mavlink);
		ok = true;
		for (size_t i = 1; i < p.n; i++)
			if (p.ech[i - 1].ph == MH_PH_PASSE && p.ech[i].ph == MH_PH_PASSE)
				ok &= p.ech[i].e.vitesse_m_s >= 8.0 && p.ech[i].e.vitesse_m_s <= 15.0;
		CHECK(ok);
		parcours_free(&p);
	}
}

static void avion_longues_branches_en_altitude(void)
{
	for (uint64_t g = 0; g < 3; g++) {
		parcours p = parcourir(MH_SC_AVION, g, 4.0 * 3600.0, 1.0);
		CHECK(p.t.fini);
		double hmax = 0.0;
		bool ok = true;
		for (size_t i = 0; i < p.n; i++) {
			hmax = fmax(hmax, p.ech[i].e.alt_m - 100.0);
			if (p.ech[i].ph == MH_PH_CROISIERE)
				ok &= p.ech[i].e.vitesse_m_s >= 30.0 && p.ech[i].e.vitesse_m_s <= 70.0;
		}
		CHECK(hmax >= 300.0 && hmax <= 3000.0 + 1e-6);
		CHECK(p.t.compteurs.distance_m >= 100000.0);
		CHECK(ok);
		parcours_free(&p);
	}
}

static void bateau_et_train_restent_plausibles(void)
{
	parcours p = parcourir(MH_SC_BATEAU, 1, 3.0 * 3600.0, 1.0);
	bool ok = true;
	for (size_t i = 0; i < p.n; i++)
		ok &= fabs(p.ech[i].e.alt_m - 100.0) < 8.0;
	CHECK(ok);
	CHECK(p.t.compteurs.distance_m > 10000.0);
	parcours_free(&p);
	p = parcourir(MH_SC_TRAIN, 1, 3.0 * 3600.0, 1.0);
	CHECK(p.t.compteurs.arrets >= 1);
	parcours_free(&p);
}

static void rang_des_anciens_metiers_inchange(void)
{
	/* Le banc et les références figées désignent un métier par son rang. */
	CHECK(MH_SC_AVION == 10 && MH_SC_NAVIRE == 11);
	CHECK(mh_scenario_parse("H\xc3\xa9licopt\xc3\xa8re", strlen("H\xc3\xa9licopt\xc3\xa8re")) == MH_SC_HELICOPTERE);
}

static void navire_route_longue_et_houle(void)
{
	for (uint64_t g = 0; g < 4; g++) {
		parcours p = parcourir(MH_SC_NAVIRE, g, 4.0 * 3600.0, 1.0);
		CHECK(p.t.compteurs.distance_m > 4.0 * 3600.0 * 4.0);
		bool houle = true;
		double bas = INFINITY, haut = -INFINITY;
		for (size_t i = 0; i < p.n; i++) {
			houle &= fabs(p.ech[i].e.alt_m - 100.0 - p.t.hauteur) <= 1.0 + 1e-9;
			bas = fmin(bas, p.ech[i].e.alt_m);
			haut = fmax(haut, p.ech[i].e.alt_m);
		}
		CHECK(houle && haut - bas > 1.5);
		parcours_free(&p);
	}
}

static void drone_marin_lignes_au_ras_de_l_eau(void)
{
	for (uint64_t g = 0; g < 4; g++) {
		parcours p = parcourir(MH_SC_DRONE_MARIN, g, 3.0 * 3600.0, 1.0);
		CHECK(p.t.compteurs.demi_tours >= 3);
		bool ras = true, reste = true;
		for (size_t i = 0; i < p.n; i++) {
			ras &= p.ech[i].e.alt_m > 100.0 && p.ech[i].e.alt_m < 102.0;
			reste &= hypot(p.ech[i].e.est_m, p.ech[i].e.nord_m) < 1300.0;
		}
		CHECK(ras && reste);
		parcours_free(&p);
	}
}

/* Hauteur atteinte, jamais dépassée, et retour au point de départ. */
static void vol_et_retour(mh_scenario s, double hmin, double hmax, double dt)
{
	for (uint64_t g = 0; g < 4; g++) {
		parcours p = parcourir(s, g, 3.0 * 3600.0, dt);
		double haut = 0.0;
		for (size_t i = 0; i < p.n; i++)
			haut = fmax(haut, p.ech[i].e.alt_m - 100.0);
		CHECK(haut >= hmin && haut <= hmax);
		CHECK(p.t.fini && p.t.agl <= 0.0 && hypot(p.t.e, p.t.n) < 1e-6);
		CHECK(p.t.compteurs.demi_tours >= 1);
		parcours_free(&p);
	}
}

static void engin_reste_sur_le_chantier(void)
{
	for (uint64_t g = 0; g < 4; g++) {
		parcours p = parcourir(MH_SC_ENGIN, g, 3.0 * 3600.0, 1.0);
		CHECK(p.t.compteurs.arrets >= 3 && p.t.compteurs.demi_tours > 20);
		bool reste = true;
		for (size_t i = 0; i < p.n; i++)
			reste &= hypot(p.ech[i].e.est_m, p.ech[i].e.nord_m) < 160.0;
		CHECK(reste);
		parcours_free(&p);
	}
}

static void decoupage_du_temps_sans_effet(void)
{
	for (int s = 0; s < MH_SC_NB; s++) {
		mh_trajectoire a, b;
		mh_trajectoire_new(&a, (mh_scenario)s, 11, 100.0);
		mh_trajectoire_new(&b, (mh_scenario)s, 11, 100.0);
		mh_sc_evenements ea = {0}, eb = {0};
		for (int i = 0; i < 3600; i++)
			mh_trajectoire_avancer(&a, 1.0, &ea);
		mh_alea alea = mh_alea_new(3);
		double cible = 0.0;
		while (cible < a.t) {
			cible = fmin(cible + mh_alea_entre(&alea, 0.01, 3.0), a.t);
			mh_trajectoire_avancer_jusqu_a(&b, cible, &eb);
		}
		CHECK(ev_eq(&ea, &eb));
		CHECK(compteurs_eq(&a.compteurs, &b.compteurs));
		CHECK(fabs(mh_trajectoire_echantillon(&a).est_m - mh_trajectoire_echantillon(&b).est_m) < 1e-6);
		mh_sc_evenements_free(&ea);
		mh_sc_evenements_free(&eb);
	}
}

static void gga_hz_impose(void)
{
	mh_trajectoire t;
	mh_trajectoire_new(&t, MH_SC_TRACTEUR, 1, 0.0);
	CHECK(fabs(t.gga_periode - 1.0) < 1e-9);
	mh_trajectoire_imposer_gga_hz(&t, 10.0);
	CHECK(fabs(t.gga_periode - 0.1) < 1e-9);
	mh_trajectoire_imposer_gga_hz(&t, NAN);
	CHECK(fabs(t.gga_periode - 0.1) < 1e-9);
}

int main(void)
{
	noms_et_parametres_coherents();
	meme_graine_meme_trajectoire_et_memes_coupures();
	positions_finies_pour_toutes_les_graines();
	vitesses_dans_les_bornes();
	geometre_stationne_et_reste_sur_le_chantier();
	tracteur_passes_paralleles_bien_espacees();
	moissonneuse_vidange_toutes_les_dix_minutes();
	rang_des_anciens_metiers_inchange();
	navire_route_longue_et_houle();
	drone_marin_lignes_au_ras_de_l_eau();
	vol_et_retour(MH_SC_DRONE_AGRICOLE, 2.0, 5.0, 0.2);
	vol_et_retour(MH_SC_HELICOPTERE, 50.0, 300.0, 0.5);
	engin_reste_sur_le_chantier();
	voiture_coupures_et_longue_distance();
	drone_enveloppe_altitude_et_atterrissage();
	avion_longues_branches_en_altitude();
	bateau_et_train_restent_plausibles();
	decoupage_du_temps_sans_effet();
	gga_hz_impose();
	printf("test_sim_scenarios : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
