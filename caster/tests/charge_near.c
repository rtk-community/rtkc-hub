// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Mesure de charge locale du choix de base (hors CI : `make charge-near`). 1 000 bases (moitié
// serrées sur la France, moitié sur la Terre), 10 000 rovers simulés qui envoient chacun une GGA
// par seconde pendant 60 s (600 000 GGA). Mesure, sur la même suite de GGA :
//   - lecture des GGA seule (gga_lire, near_position_gga) ;
//   - choix par l'index (arbre k-d) et par le parcours de toute la table, pour chaque GGA (le
//     pire, si chaque GGA déclenchait un recalcul) puis seulement quand la règle de recalcul le
//     demande (10 s et 10 m) ;
//   - construction de l'index (refaite à chaque arrivée ou départ d'une base).
// Vérifie au passage que l'index et le parcours rendent les mêmes bases.

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "commun/gga.h"
#include "near/near.h"

enum { BASES = 1000, ROVERS = 10000, SECONDES = 60 };

static uint64_t graine = 0x9E3779B97F4A7C15ULL;
[[nodiscard]] static double hasard(double bas, double haut)
{
	graine ^= graine << 13;
	graine ^= graine >> 7;
	graine ^= graine << 17;
	return bas + (haut - bas) * (double)(graine >> 11) / 9007199254740992.0;
}

[[nodiscard]] static double maintenant(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static void phrase(double lat, double lon, char *t, size_t n)
{
	char corps[160];
	double a = fabs(lat);
	double o = fabs(lon);
	int da = (int)a;
	int dob = (int)o;
	(void)snprintf(corps, sizeof corps, "GPGGA,120000.00,%02d%010.7f,%c,%03d%010.7f,%c,4,12,0.9,100.0,M,47.0,M,,", da,
		       (a - da) * 60, lat >= 0 ? 'N' : 'S', dob, (o - dob) * 60, lon >= 0 ? 'E' : 'W');
	unsigned int s = 0;
	for (const char *p = corps; *p != '\0'; p++) {
		s ^= (unsigned char)*p;
	}
	(void)snprintf(t, n, "$%s*%02X", corps, s);
}

struct rover {
	double lat, lon;          // position vraie (déplacement de 0 à 30 m/s)
	double vlat, vlon;
	struct near_position calcul;
	int64_t calcul_ms;
	bool calcule;    // premier calcul fait (il l'est toujours à la première GGA)
	void *base;
};

int main(void) // nodiscard: non, point d'entrée du programme
{
	struct near_candidat *c = calloc(BASES, sizeof *c);
	struct rover *r = calloc(ROVERS, sizeof *r);
	if (c == nullptr || r == nullptr) {
		free(c);
		free(r);
		return 1;
	}
	for (size_t k = 0; k < BASES; k++) {
		c[k].pos = k % 2 == 0 ? (struct near_position){(float)hasard(42, 51), (float)hasard(-5, 8)}
				      : (struct near_position){(float)hasard(-60, 70), (float)hasard(-180, 180)};
		c[k].nom = "B";
		c[k].base = &c[k];
	}
	for (size_t k = 0; k < ROVERS; k++) {
		r[k].lat = k % 4 != 0 ? hasard(42, 51) : hasard(-60, 70);
		r[k].lon = k % 4 != 0 ? hasard(-5, 8) : hasard(-180, 180);
		r[k].vlat = hasard(-0.00027, 0.00027); // jusqu'à 30 m/s
		r[k].vlon = hasard(-0.00027, 0.00027);
	}
	// Construction de l'index.
	struct near_table t = {};
	double t0 = maintenant();
	enum { CONSTRUCTIONS = 1000 };
	for (int k = 0; k < CONSTRUCTIONS; k++) {
		near_table_liberer(&t);
		if (!near_table_construire(&t, c, BASES)) {
			free(r);
			free(c);
			return 1;
		}
	}
	double construction = (maintenant() - t0) / (double)CONSTRUCTIONS;

	// Les GGA (texte), comme reçues.
	size_t nb = (size_t)ROVERS * SECONDES;
	char (*gga)[192] = malloc(nb * sizeof *gga);
	struct near_position *p = malloc(nb * sizeof *p);
	if (gga == nullptr || p == nullptr) {
		free(gga);
		free(p);
		near_table_liberer(&t);
		free(r);
		free(c);
		return 1;
	}
	for (size_t s = 0; s < SECONDES; s++) {
		for (size_t k = 0; k < ROVERS; k++) {
			r[k].lat += r[k].vlat;
			r[k].lon += r[k].vlon;
			phrase(r[k].lat, r[k].lon, gga[s * ROVERS + k], sizeof gga[0]);
		}
	}
	t0 = maintenant();
	size_t illisibles = 0;
	for (size_t k = 0; k < nb; k++) {
		struct gga g;
		if (!gga_lire(gga[k], strlen(gga[k]), &g) || !near_position_gga(&g, &p[k])) {
			p[k] = (struct near_position){0.0f, 0.0f};
			illisibles++;
		}
	}
	double lecture = maintenant() - t0;

	// Pire cas : un recalcul à chaque GGA.
	size_t differents = 0;
	double index = 0;
	double lineaire = 0;
	for (size_t k = 0; k < nb; k++) {
		struct near_resultat a;
		struct near_resultat b;
		double u = maintenant();
		near_chercher(&t, p[k], &a);
		double v = maintenant();
		near_chercher_lineaire(c, BASES, p[k], &b);
		double w = maintenant();
		index += v - u;
		lineaire += w - v;
		differents += a.c[0] != b.c[0] || a.c[1] != b.c[1];
	}

	// Avec la règle de recalcul (10 s, 10 m) : combien de recherches, et leur coût.
	size_t recalculs = 0;
	t0 = maintenant();
	for (size_t s = 0; s < SECONDES; s++) {
		for (size_t k = 0; k < ROVERS; k++) {
			struct near_position q = p[s * ROVERS + k];
			int64_t ms = (int64_t)s * 1000;
			if (r[k].calcule &&
			    !near_recalcul_du(r[k].base != nullptr, true, false, ms, r[k].calcul_ms, r[k].calcul, q)) {
				continue;
			}
			recalculs++;
			struct near_resultat a;
			near_chercher(&t, q, &a);
			float d = r[k].base != nullptr ? near_distance(q, ((struct near_candidat *)r[k].base)->pos) : 0.0f;
			r[k].base = near_decider(&a, r[k].base, r[k].base != nullptr, d, NEAR_HYSTERESIS_M);
			r[k].calcul = q;
			r[k].calcul_ms = ms;
			r[k].calcule = true;
		}
	}
	double regle = maintenant() - t0;

	printf("bases : %d, rovers : %d, GGA : %zu (%d s à une GGA par seconde)\n", BASES, ROVERS, nb, SECONDES);
	printf("construction de l'index : %.1f µs\n", construction * 1e6);
	printf("lecture des GGA : %.2f µs par GGA\n", lecture / (double)nb * 1e6);
	printf("recherche par l'index : %.2f µs ; parcours de toute la table : %.2f µs (x %.0f)\n",
	       index / (double)nb * 1e6, lineaire / (double)nb * 1e6, lineaire / index);
	printf("pire cas (recalcul à chaque GGA, 10 000 GGA/s) : index %.1f %% d'un cœur, parcours %.1f %%\n",
	       index / (double)SECONDES * 100, lineaire / (double)SECONDES * 100);
	printf("règle de recalcul : %zu recherches sur %zu GGA ; %.2f %% d'un cœur (index)\n", recalculs, nb,
	       regle / (double)SECONDES * 100);
	printf("index et parcours : %zu différence(s) ; GGA illisibles : %zu\n", differents, illisibles);
	near_table_liberer(&t);
	free(p);
	free(gga);
	free(r);
	free(c);
	return differents == 0 && illisibles == 0 ? 0 : 1;
}
