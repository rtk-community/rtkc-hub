/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Le rover simulé « agricole » (profil de gnss-sim, src/gnss_sim_net.c) doit être classé
 * « agricole » par le hub (src/rovers.c) quel que soit le moment où le hub relève ses positions.
 *
 * Ce que voit le hub (src/poller.c) : gnss-sim envoie une GGA toutes les 2 s environ (2,0 s plus
 * le temps d'une lecture, jusqu'à 0,5 s) ; le poller relève les sessions du caster toutes les 5 s
 * et ne garde que la dernière GGA reçue (date de la GGA), puis reclasse la piste. Selon le décalage
 * entre ces deux horloges, les positions retenues ne sont pas les mêmes. L'essai de bout en bout
 * (scripts/e2e.sh, « rovers (GGA du caster patché) ») lit la classe au moins 85 s après le départ
 * des rovers, qui vivent 110 s.
 *
 * L'essai rejoue ce relevé pour tous les décalages (pas de 0,01 s sur les 5 s du poller) et toutes
 * les cadences de GGA de 2,00 à 2,60 s (pas de 0,01 s), et demande la classe « agricole » à chaque
 * relevé entre 80 s et 110 s (61 cadences × 500 décalages = 30 500 cas).
 *
 * Avec l'ancien profil (passes de 50 m en 20 s, 6 m entre passes), 2 801 cas sur 30 500 avaient
 * au moins un relevé « piéton » (13 311 relevés), par exemple GGA toutes les 2,00 s et relevé à
 * +4,00 s : les passes ne duraient que 4 relevés, les points retenus pour les demi-tours (espacés
 * d'au moins 15 m) passaient tous d'une passe à l'autre, chaque segment penché de 17° par le
 * décalage de 6 m, et le changement de cap d'un demi-tour tombait à 147°, sous le seuil de 150° :
 * un seul demi-tour compté au lieu de deux, vitesse médiane sur 30 s autour de 0,9 m/s, donc
 * « piéton ». La période du profil (40 s) étant un multiple des 5 s du poller et des 2 s des GGA,
 * les mêmes positions revenaient à chaque passe : le défaut ne se rattrapait pas avec le temps.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "gnss_sim_net.h"
#include "rovers.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

#define LAT 43.92
#define LON 4.80
#define POLL_S 5.0
#define FIN_S 110.0
#define LECTURE_S 80.0 /* l'essai de bout en bout lit la classe à 85 s au plus tôt */

/* Échantillon comme rover_gga (gnss_sim_net.c) puis poller.c : position du profil à l'instant
 * de la GGA, date de la GGA. */
static mh_rv_sample echantillon(double t)
{
	double e, n, alt;
	mh_sim_profil_at(MH_PROFIL_AGRICOLE, t, &e, &n, &alt);
	return (mh_rv_sample){.t_ms = 1'700'000'000'000 + (int64_t)llround(t * 1000.0),
			      .lat = LAT + n / 111'195.0,
			      .lon = LON + e / (111'195.0 * cos(LAT * 3.14159265358979323846 / 180.0)),
			      .has_alt = true,
			      .alt = alt,
			      .quality = mh_sim_profil_quality(MH_PROFIL_AGRICOLE, t)};
}

/* Nombre de relevés entre LECTURE_S et FIN_S où la classe n'est pas « agricole » ; -1 si la
 * mémoire manque. */
static int releves_mal_classes(double cadence_gga, double decalage, mh_rv_class *mauvaise,
			       uint32_t *demi_tours)
{
	mh_rv_track t;
	mh_rv_track_init(&t, 1'700'000'000'000);
	int64_t derniere = -1, n = 0;
	int mal = 0;
	for (double p = decalage; p <= FIN_S; p += POLL_S) {
		int64_t k = (int64_t)floor(p / cadence_gga); /* dernière GGA reçue à l'instant p */
		if (k > derniere) {
			derniere = k;
			mh_rv_sample s = echantillon((double)k * cadence_gga);
			double v;
			(void)mh_rv_push(&t, &s, &v);
			n++;
		}
		mh_rv_class c;
		double conf;
		if (mh_rv_classify(&t, 1'700'000'000'000 + (int64_t)llround(p * 1000.0), MH_RV_INCONNU, &c,
				   &conf) != 0) {
			mal = -1;
			break;
		}
		if (p >= LECTURE_S && c != MH_RV_AGRICOLE) {
			mal++;
			*mauvaise = c;
			mh_rv_motion m;
			if (mh_rv_motion_of(&t, &m) == 0)
				*demi_tours = m.u_turns;
		}
	}
	mh_rv_track_free(&t);
	return n > 0 ? mal : -1;
}

/* Rover à l’arrêt au bord d’une parcelle, puis en marche. La même piste doit
 * donner la même dispersion à Greenwich et de part et d’autre de 180°. */
static void verifier_piste(double origine, double sens, bool marche)
{
	mh_rv_track t;
	mh_rv_track_init(&t, 0);
	for (int i = 0; i < 12; i++) {
		double est = marche ? (i - 5.5) * 5.0 : (i % 2 ? 0.2 : -0.2);
		double lon = remainder(origine + sens * est / 111'195.0, 360.0);
		mh_rv_sample s = {.t_ms = i * 5000, .lat = 0.0, .lon = lon, .quality = 4};
		double v;
		CHECK(!mh_rv_push(&t, &s, &v));
	}
	mh_rv_motion m;
	CHECK(mh_rv_motion_of(&t, &m) == 0 && fabs(m.spread_m - (marche ? 27.5 : 0.2)) < 0.01);
	mh_rv_class c;
	double conf;
	CHECK(mh_rv_classify(&t, 55000, MH_RV_INCONNU, &c, &conf) == 0 &&
	      c == (marche ? MH_RV_PIETON : MH_RV_STATIQUE));
	mh_rv_track_free(&t);
}

int main(void)
{
	for (int i = 0; i < 2; i++) {
		verifier_piste(0.0, 1.0, i != 0);
		verifier_piste(180.0, 1.0, i != 0);
		verifier_piste(-180.0, -1.0, i != 0);
	}
	int mal = 0, cas = 0, cas_mal = 0, montres = 0;
	for (int g = 200; g <= 260; g++)
		for (int d = 0; d < 500; d++) {
			mh_rv_class c = MH_RV_AGRICOLE;
			uint32_t u = 0;
			int r = releves_mal_classes(g / 100.0, d / 100.0, &c, &u);
			CHECK(r >= 0);
			cas++;
			if (r > 0) {
				mal += r;
				cas_mal++;
				if (montres++ < 5)
					fprintf(stderr, "GGA toutes les %.2f s, relevé à +%.2f s : %d relevés « %s » (%u demi-tour(s))\n",
						g / 100.0, d / 100.0, r, mh_rv_class_str(c), u);
			}
		}
	CHECK(mal == 0);
	if (mal)
		fprintf(stderr, "%d relevés mal classés entre %.0f et %.0f s, dans %d cas sur %d\n", mal, LECTURE_S,
			FIN_S, cas_mal, cas);
	printf("profil agricole : %d cas (cadence × décalage), %d contrôles, %d échec(s)\n", cas, checks, failures);
	return failures ? 1 : 0;
}
