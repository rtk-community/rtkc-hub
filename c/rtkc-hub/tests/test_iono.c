/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Surveillance de l'ionosphère (iono.c, iono_flux.c) : STEC et ROTI sur des séries faites à la main
 * (valeurs calculées à la main : ROTI = √0,8 / 9 pour une suite 0,2 / 0,4 TECU/min…), règles des
 * arcs (saut, trou, masque d'élévation, grille de 30 s, flux à 5 Hz, retard), bornes ; indice Kp
 * (deux formes publiées par la NOAA, refus, doublons, échelle G) ; puis le flux RTCM complet :
 * époques simulées (c_port, ge_sim) encodées en MSM7, décodées par mh_iono_flux, comparées au ROTI
 * calculé sur le STEC VRAI du simulateur.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_frame.h"
#include "gnss_engine/ge_sim.h"
#include "iono_flux.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                                  \
	} while (0)

#define PRES(a, b, e) (fabs((a) - (b)) <= (e))
#define T0 1797206400.0 /* 14/12/2026 00:00 UTC, multiple de 300 s */

static const gc_sat G01 = {GC_GPS, 1}, G02 = {GC_GPS, 2}, G03 = {GC_GPS, 3}, E11 = {GC_GALILEO, 11};

static void stec(void)
{
	double f1 = 1575.42e6, f2 = 1227.60e6, s;
	/* L1 − L2 = 1 m : 1 / (40,3e16 × (1/f2² − 1/f1²)) = 9,519643288… TECU */
	CHECK(mh_roti_stec(f1 / GC_C, f1, 0.0, f2, &s) && PRES(s, 9.519643288304653, 1e-9));
	CHECK(mh_roti_stec(0.0, f1, -f2 / GC_C, f2, &s) && PRES(s, 9.519643288304653, 1e-9));
	CHECK(!mh_roti_stec(1, f1, 1, f1, &s) && !mh_roti_stec(1, 0, 1, f2, &s) && !mh_roti_stec(NAN, f1, 1, f2, &s) &&
	      !mh_roti_stec(1, f1, 1, -f2, &s) && !mh_roti_stec(1, INFINITY, 1, f2, &s));
}

/* Suite d'échantillons toutes les 30 s depuis T0 : STEC cumulé des incréments. */
static void serie(mh_roti *r, gc_sat s, const double *inc, size_t n, double depart)
{
	double v = depart;
	for (size_t k = 0; k <= n; k++) {
		mh_roti_obs(r, s, T0 + 30.0 * (double)k, v, false, 45.0);
		if (k < n)
			v += inc[k];
	}
}

static void roti_main(void)
{
	mh_roti r;
	mh_roti_init(&r, 30.0);
	/* G01 : incréments 0,1 / 0,2 TECU par 30 s → ROT 0,2 / 0,4 TECU/min ; 9 ROT dans le bloc */
	double a[10] = {0.1, 0.2, 0.1, 0.2, 0.1, 0.2, 0.1, 0.2, 0.1, 0.2};
	double b[10] = {0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3};
	mh_roti_bloc bl;
	CHECK(!mh_roti_prendre(&r, &bl));
	/* entrelacés comme dans un flux : époque par époque */
	double va = 10, vb = 20, vc = 5;
	for (size_t k = 0; k < 10; k++) {
		double t = T0 + 30.0 * (double)k;
		mh_roti_obs(&r, G01, t, va, false, 45.0);
		mh_roti_obs(&r, G02, t, vb, false, 60.0);
		if (k < 5)
			mh_roti_obs(&r, G03, t, vc, false, 50.0); /* 4 ROT seulement : écarté */
		va += a[k];
		vb += b[k];
		vc += 0.5;
	}
	CHECK(!mh_roti_prendre(&r, &bl));
	/* le premier échantillon du bloc suivant ferme le bloc */
	mh_roti_obs(&r, G01, T0 + 300, va, false, 45.0);
	CHECK(mh_roti_prendre(&r, &bl));
	CHECK(!mh_roti_prendre(&r, &bl));
	CHECK(bl.debut == (int64_t)T0 && bl.n == 2);
	CHECK(bl.v[0].sat.prn == 1 && bl.v[0].n == 9 && PRES(bl.v[0].roti, sqrt(0.8) / 9.0, 1e-12));
	CHECK(bl.v[1].sat.prn == 2 && bl.v[1].n == 9 && PRES(bl.v[1].roti, 0.0, 1e-6));
	CHECK(PRES(bl.max, sqrt(0.8) / 9.0, 1e-12) && bl.sat_max.prn == 1);
	CHECK(PRES(bl.mediane, (sqrt(0.8) / 9.0 + bl.v[1].roti) / 2.0, 1e-12));

	/* bloc suivant : G01 seul continue (ROT 270 → 300 compté dans ce bloc) */
	for (size_t k = 11; k <= 20; k++) {
		va += 0.15;
		mh_roti_obs(&r, G01, T0 + 30.0 * (double)k, va, false, 45.0);
	}
	CHECK(mh_roti_prendre(&r, &bl));
	/* ROT : (va(300) − va(270)) = 0,2 → 0,4 TECU/min, puis 9 fois 0,3 TECU/min → n = 10 */
	CHECK(bl.debut == (int64_t)T0 + 300 && bl.n == 1 && bl.v[0].n == 10);
	double m = (0.4 + 9 * 0.3) / 10, q = (0.16 + 9 * 0.09) / 10;
	CHECK(PRES(bl.v[0].roti, sqrt(q - m * m), 1e-9) && PRES(bl.mediane, bl.v[0].roti, 0));
}

static void arcs(void)
{
	mh_roti r;
	mh_roti_bloc bl;
	double inc[10] = {0.1, 0.2, 0.1, 0.2, 0.1, 0.2, 0.1, 0.2, 0.1, 0.2};

	/* saut de cycle entre 120 et 150 s (époque hors grille à 137 s) : le ROT 120 → 150 disparaît */
	mh_roti_init(&r, 0.0);
	double v = 0;
	for (size_t k = 0; k <= 10; k++) {
		if (k == 5)
			mh_roti_obs(&r, G01, T0 + 137, 999.0, true, NAN);
		mh_roti_obs(&r, G01, T0 + 30.0 * (double)k, v, false, NAN);
		if (k < 10)
			v += inc[k];
	}
	CHECK(mh_roti_prendre(&r, &bl) && bl.n == 1 && bl.v[0].n == 8 && r.ruptures == 1);
	/* ROT restants : 0,2 0,4 0,2 0,4 | (0,2 perdu) | 0,4 0,2 0,4 0,2 → 4 × 0,2 et 4 × 0,4 */
	CHECK(PRES(bl.v[0].roti, 0.1, 1e-12));

	/* trou de 60 s (échantillon de 150 s absent) : deux ROT perdus */
	mh_roti_init(&r, 0.0);
	v = 0;
	for (size_t k = 0; k <= 10; k++) {
		if (k != 5)
			mh_roti_obs(&r, G01, T0 + 30.0 * (double)k, v, false, NAN);
		if (k < 10)
			v += inc[k];
	}
	CHECK(mh_roti_prendre(&r, &bl) && bl.v[0].n == 7);

	/* masque de 30° : un échantillon à 29° coupe l'arc ; élévation inconnue : écartée aussi */
	mh_roti_init(&r, 30.0);
	v = 0;
	for (size_t k = 0; k <= 10; k++) {
		double el = k == 3 ? 29.0 : k == 7 ? NAN : 31.0;
		mh_roti_obs(&r, G01, T0 + 30.0 * (double)k, v, false, el);
		if (k < 10)
			v += inc[k];
	}
	CHECK(mh_roti_prendre(&r, &bl) && bl.v[0].n == 5 && r.ecartes_elev == 2);
	/* masque 0 : élévation inconnue acceptée */
	mh_roti_init(&r, 0.0);
	serie(&r, G01, inc, 10, 0);
	CHECK(mh_roti_prendre(&r, &bl) && bl.v[0].n == 9 && r.ecartes_elev == 0);
	mh_roti_init(&r, -5.0);
	CHECK(r.masque_deg == 0.0);
	mh_roti_init(&r, NAN);
	CHECK(r.masque_deg == 0.0);

	/* flux à 5 Hz : 29,8 / 30,0 / 30,2 s tombent sur le même point de grille, le premier compte ;
	 * les époques hors grille (ici 1 s sur 2) ne coupent rien */
	mh_roti_init(&r, 0.0);
	v = 0;
	for (size_t k = 0; k <= 10; k++) {
		double t = T0 + 30.0 * (double)k;
		mh_roti_obs(&r, G01, t - 0.2, v, false, NAN);
		mh_roti_obs(&r, G01, t, v + 50, false, NAN);
		mh_roti_obs(&r, G01, t + 0.2, v + 50, false, NAN);
		mh_roti_obs(&r, G01, t + 1, v + 50, false, NAN);
		mh_roti_obs(&r, G01, t + 15, v + 50, false, NAN);
		if (k < 10)
			v += inc[k];
	}
	CHECK(mh_roti_prendre(&r, &bl) && bl.v[0].n == 9 && PRES(bl.v[0].roti, sqrt(0.8) / 9.0, 1e-9));
	CHECK(r.hors_grille == 22);

	/* observation en retard (bloc déjà fermé) : ignorée ; instants absurdes ignorés */
	mh_roti_init(&r, 0.0);
	serie(&r, G01, inc, 10, 0);
	mh_roti_obs(&r, G01, T0 + 60, 1e6, false, NAN);
	mh_roti_obs(&r, G01, NAN, 1, false, NAN);
	mh_roti_obs(&r, G01, -30, 1, false, NAN);
	mh_roti_obs(&r, G01, 1e12, 1, false, NAN);
	CHECK(mh_roti_prendre(&r, &bl) && bl.v[0].n == 9);
	for (size_t k = 11; k <= 20; k++)
		mh_roti_obs(&r, G01, T0 + 30.0 * (double)k, 1.0 * (double)k, false, NAN);
	/* ROT : 0,4 (270 → 300), 19 (saut de 1,5 à 11), puis 8 × 2 TECU/min */
	CHECK(mh_roti_prendre(&r, &bl) && bl.v[0].n == 10 && PRES(bl.v[0].roti, sqrt(39.316 - 3.54 * 3.54), 1e-9));

	/* bloc sans satellite valable : médiane et maximum inconnus */
	mh_roti_init(&r, 0.0);
	mh_roti_obs(&r, E11, T0, 1, false, NAN);
	mh_roti_obs(&r, E11, T0 + 300, 1, false, NAN);
	CHECK(mh_roti_prendre(&r, &bl) && bl.n == 0 && isnan(bl.mediane) && isnan(bl.max));

	/* bornes : au-delà de MH_ROTI_SATS_MAX satellites, les suivants sont ignorés */
	mh_roti_init(&r, 0.0);
	for (int s = 0; s < MH_ROTI_SATS_MAX + 20; s++)
		mh_roti_obs(&r, (gc_sat){(gc_constellation)(s % 6), (uint8_t)(s / 6 + 1)}, T0, 1, false, NAN);
	CHECK(r.ns == MH_ROTI_SATS_MAX);
}

static void kp(void)
{
	mh_kp_serie s;
	char err[160];
	int64_t t;
	/* temps */
	CHECK(mh_kp_temps("2026-12-14 00:00:00.000", 23, &t) && t == 1797206400);
	CHECK(mh_kp_temps("2026-12-14T03:00:00", 19, &t) && t == 1797206400 + 10800);
	CHECK(mh_kp_temps("2026-12-14T03:00:00Z", 20, &t) && t == 1797206400 + 10800);
	CHECK(mh_kp_temps("2024-02-29 23:59:59", 19, &t) && t == 1709251199);
	const char *mauvais[] = {"2026-12-14", "2026-13-01 00:00:00", "2026-02-29 00:00:00", "2026-12-14 24:00:00",
				 "2026-12-14 00:00:00.", "2026-12-14 00:00:00ZZ", "2026/12/14 00:00:00", "2026-12-14x00:00:00",
				 "1800-01-01 00:00:00", "2026-12-14 00:00:00+01:00", "2O26-12-14 00:00:00"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++)
		CHECK(!mh_kp_temps(mauvais[i], strlen(mauvais[i]), &t));

	/* forme 1 : tableau de tableaux, en-tête, valeurs en texte (produit des Kp sur 3 h) */
	const char *f1 = "[[\"time_tag\",\"Kp\",\"a_running\",\"station_count\"],"
			 "[\"2026-12-14 03:00:00.000\",\"4.67\",\"39\",\"8\"],"
			 "[\"2026-12-14 00:00:00.000\",\"2.33\",\"9\",\"8\"],"
			 "[\"2026-12-14 06:00:00.000\",\"9.5\",\"9\",\"8\"],"
			 "[\"2026-12-14 06:00:00.000\",\"x\",\"9\",\"8\"],"
			 "[\"pas une date\",\"1\",\"9\",\"8\"],"
			 "[\"2026-12-14 09:00:00.000\",5.33,\"9\",\"8\"],"
			 "[\"2026-12-14 03:00:00.000\",\"5.00\",\"39\",\"8\"]]";
	CHECK(mh_kp_lire(f1, strlen(f1), &s, err, sizeof err) == 0);
	CHECK(s.n == 3 && s.rejetes == 3);
	CHECK(s.p[0].t == 1797206400 && s.p[0].kp == 2.33);
	CHECK(s.p[1].t == 1797206400 + 10800 && s.p[1].kp == 5.0); /* même instant : la dernière ligne */
	CHECK(s.p[2].t == 1797206400 + 32400 && s.p[2].kp == 5.33);
	mh_kp_liberer(&s);
	/* forme 2 : tableau d'objets (produit à la minute), estimated_kp préféré à kp_index */
	const char *f2 = "[{\"time_tag\":\"2026-12-14T00:01:00\",\"kp_index\":4,\"estimated_kp\":4.33,\"kp\":\"4P\"},"
			 "{\"time_tag\":\"2026-12-14T00:00:00\",\"kp_index\":3,\"kp\":\"3o\"},"
			 "{\"time_tag\":\"2026-12-14T00:02:00\",\"Kp\":\"6.0\",\"estimated_kp\":1},"
			 "{\"time_tag\":\"2026-12-14T00:03:00\",\"kp\":\"5\"},"
			 "{\"time_tag\":\"2026-12-14T00:04:00\",\"estimated_kp\":-1},"
			 "{\"time_tag\":\"2026-12-14T00:05:00\",\"estimated_kp\":null},"
			 "7]";
	CHECK(mh_kp_lire(f2, strlen(f2), &s, err, sizeof err) == 0);
	CHECK(s.n == 3 && s.rejetes == 4 && s.p[0].kp == 3 && s.p[1].kp == 4.33 && s.p[2].kp == 6.0);
	mh_kp_liberer(&s);
	/* vide : accepté ; refus */
	CHECK(mh_kp_lire("[]", 2, &s, err, sizeof err) == 0 && s.n == 0);
	mh_kp_liberer(&s);
	const char *refus[] = {"", "{}", "[1,2]", "[[\"time\",\"Kp\"],[\"2026-12-14 00:00:00\",\"1\"]]",
			       "[[\"time_tag\",\"a\"],[\"2026-12-14 00:00:00\",\"1\"]]",
			       "[{\"time_tag\":\"x\",\"Kp\":1}]", "[[\"time_tag\",\"Kp\"],[\"2026-12-14 00:00:00\",\"10\"]]",
			       "[{\"time_tag\":\"2026-12-14T00:00:00\",\"Kp\":1,\"Kp\":2}]", "[[\"time_tag\",\"Kp\"]"};
	for (size_t i = 0; i < sizeof refus / sizeof *refus; i++) {
		CHECK(mh_kp_lire(refus[i], strlen(refus[i]), &s, err, sizeof err) == -1 && s.p == nullptr && s.n == 0);
		CHECK(err[0] != 0);
	}
	/* en-tête seul : accepté, vide */
	CHECK(mh_kp_lire("[[\"time_tag\",\"Kp\"]]", 19, &s, err, sizeof err) == 0 && s.n == 0);
	mh_kp_liberer(&s);
	/* bornes : produit trop gros ; trop de lignes */
	CHECK(mh_kp_lire("[", MH_KP_ENTREE_MAX + 1, &s, err, sizeof err) == -1);
	size_t nb = (size_t)MH_KP_POINTS_MAX + 2;
	char *gros = malloc(nb * 2 + 2);
	CHECK(gros != nullptr);
	if (gros) {
		size_t k = 0;
		gros[k++] = '[';
		for (size_t i = 0; i < nb; i++) {
			gros[k++] = '0';
			gros[k++] = i + 1 < nb ? ',' : ']';
		}
		CHECK(mh_kp_lire(gros, k, &s, err, sizeof err) == -1 && strstr(err, "lignes"));
		free(gros);
	}

	/* échelle G de la NOAA : G1 Kp 5 … G4 Kp 8 y compris 9−, G5 Kp 9 */
	const double v[] = {0, 4.67, 4.999, 5.0, 5.33, 5.67, 6.0, 7.0, 7.67, 8.0, 8.33, 8.67, 9.0, NAN};
	const int g[] = {0, 0, 0, 1, 1, 1, 2, 3, 3, 4, 4, 4, 5, 0};
	for (size_t i = 0; i < sizeof v / sizeof *v; i++)
		CHECK(mh_kp_echelle_g(v[i]) == g[i]);
}

/* Flux complet : époques simulées (sans bruit de phase ni enroulement), encodées en MSM7 et
 * décodées ; ROTI comparé à celui du STEC vrai du simulateur, satellite par satellite. */
static void flux(int pas)
{
	ge_sim_config c;
	ge_sim_config_default(&c);
	c.duration_s = 700.0;
	c.interval_s = 1.0;
	c.noise_phase = 0.0;
	c.noise_code = 0.0;
	c.windup = false;
	ge_sim_world w;
	if (ge_sim_world_new(&w, &c) != GC_OK) {
		CHECK(false);
		return;
	}
	double pos[3];
	ge_sim_truth_position(&w, c.start, pos);
	mh_shared_nav sh;
	mh_shared_nav_init(&sh);
	CHECK(ge_nav_store_merge(&sh.nav, &w.nav) == GC_OK);
	mh_iono_flux fx;
	mh_iono_flux_init(&fx, 30.0);
	mh_iono_flux_station(&fx, pos);
	mh_iono_flux_partage(&fx, &sh);
	mh_roti vrai;
	mh_roti_init(&vrai, 30.0);
	/* À la date du jeu simulé, GPS est en avance de 18 s sur UTC. */
	vrai.phase_s = 12.0;
	mh_roti_bloc bf[3], bv[3];
	size_t nbf = 0, nbv = 0;
	for (int i = 0; i < 640; i++) {
		ge_epoch t = ge_epoch_add_secs(c.start, (double)i);
		int64_t semaine;
		double seconde;
		ge_epoch_to_gps(t, &semaine, &seconde);
		if ((int64_t)llround(seconde) % pas != 0)
			continue;
		ge_epoch_obs e;
		ge_epoch_truth tr = {0};
		if (ge_sim_next_epoch(&w, t, &e, &tr) != GC_OK) {
			CHECK(false);
			break;
		}
		double tu = ge_epoch_to_unix_utc(t, nullptr);
		for (size_t k = 0; k < tr.n_sats; k++)
			mh_roti_obs(&vrai, tr.sats[k].sat, tu, tr.sats[k].stec, false, tr.sats[k].el * 180.0 / 3.14159265358979323846);
		ge_payloads p = {0};
		CHECK(ge_encode_msm7(&e, 1, &p) == GC_OK);
		int64_t ms = (int64_t)(tu * 1000.0) + 300;
		for (size_t k = 0; k < p.n; k++) {
			uint8_t f[GE_RTCM_MAX_PAYLOAD + 6];
			size_t n = 0;
			if (gc_encode_frame(p.items[k].data, p.items[k].len, f, sizeof f, &n) == GC_OK)
				mh_iono_flux_push(&fx, f, n, ms);
		}
		ge_payloads_free(&p);
		ge_epoch_obs_free(&e);
		ge_epoch_truth_free(&tr);
		if (nbf < 3 && mh_roti_prendre(&fx.roti, &bf[nbf]))
			nbf++;
		if (nbv < 3 && mh_roti_prendre(&vrai, &bv[nbv]))
			nbv++;
	}
	CHECK(!fx.oom);
	/* 10:00 → 10:10:39 : blocs 10:00 et 10:05 fermés */
	CHECK(nbf == 2 && nbv == 2);
	size_t compares = 0;
	double pire = 0;
	for (size_t b = 0; b < nbf && b < nbv; b++) {
		CHECK(bf[b].debut == bv[b].debut && bf[b].n > 3);
		for (size_t i = 0; i < bf[b].n; i++)
			for (size_t j = 0; j < bv[b].n; j++)
				if (bf[b].v[i].sat.sys == bv[b].v[j].sat.sys && bf[b].v[i].sat.prn == bv[b].v[j].sat.prn &&
				    bf[b].v[i].n == bv[b].v[j].n) {
					compares++;
					double d = fabs(bf[b].v[i].roti - bv[b].v[j].roti);
					if (d > pire)
						pire = d;
				}
	}
	printf("flux simulé : %zu ROTI comparés au STEC vrai, écart maximal %.2e TECU/min\n", compares, pire);
	CHECK(compares >= 8 && pire < 0.01);
	/* aucun saut simulé : aucun arc rompu */
	CHECK(fx.roti.ruptures == 0);
	mh_iono_flux_free(&fx);
	mh_shared_nav_free(&sh);
	ge_sim_world_free(&w);
}

/* Bloc écrit en JSON pour le back-office : heure ISO, trois décimales, bloc vide. */
static void bloc_json(void)
{
	mh_roti_bloc b = {.debut = (int64_t)T0 + 300, .n = 2, .mediane = 0.12345, .max = 0.2, .sat_max = E11};
	b.v[0] = (mh_roti_val){.sat = G01, .roti = 0.0449, .n = 9};
	b.v[1] = (mh_roti_val){.sat = E11, .roti = 0.2, .n = 5};
	mh_buf j;
	mh_buf_init(&j, 4096);
	CHECK(mh_roti_bloc_json(&b, &j) == 0);
	mh_buf_putc(&j, 0);
	CHECK(!strcmp(j.data, "{\"t\":\"2026-12-14T00:05:00Z\",\"n\":2,\"median\":0.123,\"max\":0.200,"
			      "\"max_sat\":\"E11\",\"sats\":{\"G01\":0.045,\"E11\":0.200}}"));
	mh_buf_free(&j);
	mh_roti_bloc v = {.debut = (int64_t)T0, .n = 0, .mediane = NAN, .max = NAN};
	mh_buf_init(&j, 4096);
	CHECK(mh_roti_bloc_json(&v, &j) == 0);
	mh_buf_putc(&j, 0);
	CHECK(!strcmp(j.data, "{\"t\":\"2026-12-14T00:00:00Z\",\"n\":0,\"median\":null,\"max\":null,"
			      "\"max_sat\":null,\"sats\":{}}"));
	mh_buf_free(&j);
	/* tampon plafonné : échec rendu, pas de débordement */
	mh_buf_init(&j, 16);
	CHECK(mh_roti_bloc_json(&b, &j) == -1);
	mh_buf_free(&j);
}

/* Outil de l'essai de bout en bout (tools/essai_meteo_iono.py) : écrit dans FICHIER le flux MSM7
 * simulé (trames complètes) de DUREE secondes à 1 Hz commençant à DEBUT (secondes Unix UTC), et
 * écrit sur la sortie, une ligne par bloc fermé, les blocs ROTI que ce même flux donne sans masque
 * d'élévation (ce que mh-qc doit ranger). */
static int ecrire_flux(const char *chemin, double debut, double duree)
{
	ge_sim_config c;
	ge_sim_config_default(&c);
	c.start = ge_epoch_from_unix_utc(debut, nullptr);
	c.duration_s = duree;
	c.interval_s = 1.0;
	ge_sim_world w;
	if (ge_sim_world_new(&w, &c) != GC_OK)
		return 1;
	FILE *f = fopen(chemin, "wb");
	int rc = f ? 0 : 1;
	mh_iono_flux *fx = malloc(sizeof *fx);
	if (!fx)
		rc = 1;
	else
		mh_iono_flux_init(fx, 0.0);
	for (int i = 0; !rc && i < (int)duree; i++) {
		ge_epoch t = ge_epoch_add_secs(c.start, (double)i);
		ge_epoch_obs e;
		ge_epoch_truth tr = {0};
		if (ge_sim_next_epoch(&w, t, &e, &tr) != GC_OK) {
			rc = 1;
			break;
		}
		ge_payloads p = {0};
		if (ge_encode_msm7(&e, 1, &p) != GC_OK)
			rc = 1;
		for (size_t k = 0; !rc && k < p.n; k++) {
			uint8_t b[GE_RTCM_MAX_PAYLOAD + 6];
			size_t n = 0;
			if (gc_encode_frame(p.items[k].data, p.items[k].len, b, sizeof b, &n) != GC_OK ||
			    fwrite(b, 1, n, f) != n)
				rc = 1;
			else
				mh_iono_flux_push(fx, b, n, (int64_t)((debut + i) * 1000.0) + 300);
		}
		mh_roti_bloc bl;
		if (!rc && mh_roti_prendre(&fx->roti, &bl)) {
			mh_buf j;
			mh_buf_init(&j, (size_t)1 << 20);
			if (mh_roti_bloc_json(&bl, &j) != 0)
				rc = 1;
			else
				printf("%.*s\n", (int)j.len, j.data);
			mh_buf_free(&j);
		}
		ge_payloads_free(&p);
		ge_epoch_obs_free(&e);
		ge_epoch_truth_free(&tr);
	}
	if (f && fclose(f) != 0)
		rc = 1;
	if (fx) {
		rc = rc || fx->oom;
		mh_iono_flux_free(fx);
		free(fx);
	}
	ge_sim_world_free(&w);
	return rc;
}

int main(int argc, char **argv)
{
	if (argc == 5 && !strcmp(argv[1], "--flux"))
		return ecrire_flux(argv[2], strtod(argv[3], nullptr), strtod(argv[4], nullptr));
	stec();
	roti_main();
	arcs();
	kp();
	bloc_json();
	flux(1);
	flux(5);
	flux(10);
	flux(15);
	flux(30);
	printf("test_iono : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
