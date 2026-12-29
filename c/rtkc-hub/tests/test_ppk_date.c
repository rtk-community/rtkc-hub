/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Date d'un journal de rover (src/ppk_date.c) : trames fabriquées ici, sans réseau ni base. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_bits.h"
#include "gnss_codec/gc_frame.h"
#include "ppk_date.h"

static int echecs, controles;

static void verifier(bool ok, const char *quoi)
{
	controles++;
	if (!ok) {
		echecs++;
		printf("ÉCHEC %s\n", quoi);
	}
}

typedef struct {
	uint8_t b[65536];
	size_t n;
} journal;

static void trame(journal *j, const uint8_t *p, size_t n)
{
	size_t k = 0;
	if (gc_encode_frame(p, n, j->b + j->n, sizeof j->b - j->n, &k) != GC_OK)
		abort();
	j->n += k;
}

static void poser(uint8_t *p, size_t pos, size_t len, uint64_t v)
{
	for (size_t i = 0; i < len; i++) {
		size_t o = pos + i;
		uint8_t m = (uint8_t)(0x80u >> (o % 8));
		p[o / 8] = (uint8_t)((v >> (len - 1 - i)) & 1 ? p[o / 8] | m : p[o / 8] & ~m);
	}
}

/* En-tête MSM : numéro, station, heure ; le reste ne sert pas à dater. */
static void msm(journal *j, unsigned type, double s)
{
	uint8_t p[24] = {0};
	poser(p, 0, 12, type);
	poser(p, 24, 30, (uint64_t)llround(s * 1000.0));
	trame(j, p, sizeof p);
}

/* Éphéméride dont le champ « semaine » vaut `sem` (semaine entière GPS), heure de référence toe. */
static void eph(journal *j, unsigned type, unsigned prn, int64_t sem, double toe)
{
	uint8_t p[64] = {0};
	poser(p, 0, 12, type);
	poser(p, 12, type == 1044 ? 4 : 6, prn);
	switch (type) {
	case 1019: poser(p, 18, 10, (uint64_t)sem % 1024), poser(p, 288, 16, (uint64_t)(toe / 16.0)); break;
	case 1044: poser(p, 446, 10, (uint64_t)sem % 1024), poser(p, 246, 16, (uint64_t)(toe / 16.0)); break;
	case 1042: poser(p, 18, 13, (uint64_t)(sem - 1356)), poser(p, 299, 17, (uint64_t)(toe / 8.0)); break;
	default: poser(p, 18, 12, (uint64_t)(sem - 1024)), poser(p, 294, 14, (uint64_t)(toe / 60.0)); break;
	}
	ge_ephemeris e;
	if (ge_eph_from_rtcm(p, 64, ge_epoch_from_gps(sem, toe), &e) != GC_OK)
		abort();
	double t;
	ge_epoch_to_gps(ge_eph_toe(&e), nullptr, &t);
	if (fabs(t - toe) > 60.0) {
		printf("toe mal placé dans l'essai : %u %f %f\n", type, t, toe);
		abort();
	}
	trame(j, p, 64);
}

static void date(journal *j, unsigned type, int64_t sem, double s)
{
	uint8_t p[24] = {0};
	poser(p, 0, 12, type);
	int64_t t = sem * 604800 + (int64_t)s;
	poser(p, 24, 16, (uint64_t)(t / 86400 + 44244));
	poser(p, 40, 17, (uint64_t)(t % 86400));
	trame(j, p, sizeof p);
}

static double a(int64_t sem, double s)
{
	return ge_epoch_to_unix_utc(ge_epoch_from_gps(sem, s), nullptr);
}

/* Journal daté sans demande : semaine, source et doute attendus. */
static void attendu(const journal *j, double now, int64_t sem, double s, mh_ppk_source src, bool deux, const char *quoi)
{
	mh_ppk_date d;
	char err[400] = "";
	int rc = mh_ppk_dater(j->b, j->n, now, false, 0.0, &d, err, sizeof err);
	bool ok = rc == 0 && fabs(d.debut_unix - a(sem, s)) < 0.01 && d.source == src && d.deux_semaines == deux;
	if (!ok)
		printf("  %s : rc %d, écart %.1f s, source %s, deux %d %s\n", quoi, rc, d.debut_unix - a(sem, s),
		       mh_ppk_source_nom(d.source), d.deux_semaines, err);
	verifier(ok, quoi);
}

#define W 2450
#define MERC 300000.0 /* mercredi */

int main(void)
{
	static journal j;
	static const unsigned T[] = {1019, 1042, 1044, 1045, 1046};
	char q[640], err[400];
	mh_ppk_date d;

	/* Sans date : la dernière semaine écoulée. */
	j.n = 0;
	msm(&j, 1077, MERC);
	attendu(&j, a(W, MERC) + 3600.0, W, MERC, MH_PPK_SUPPOSEE, false, "sans date, une heure après");
	attendu(&j, a(W, MERC) + 6.5 * 86400.0, W, MERC, MH_PPK_SUPPOSEE, false, "sans date, 6,5 jours après");
	attendu(&j, a(W, MERC) + 10.0 * 86400.0, W + 1, MERC, MH_PPK_SUPPOSEE, false, "sans date, 10 jours après : supposée");
	attendu(&j, a(W, MERC) - 60.0, W, MERC, MH_PPK_SUPPOSEE, false, "horloge du hub en retard d'une minute");
	j.n = 0;
	msm(&j, 1127, MERC - 14.0);
	attendu(&j, a(W, MERC) + 3600.0, W, MERC, MH_PPK_SUPPOSEE, false, "BeiDou seul : heure ramenée au temps GPS");

	/* Éphémérides de chaque système, de 1 à 400 jours. */
	for (size_t t = 0; t < sizeof T / sizeof *T; t++)
		for (int k = 1; k <= 400; k += k < 12 ? 1 : 97) {
			j.n = 0;
			eph(&j, T[t], 3, W, MERC + 3600.0); /* avant la première mesure */
			msm(&j, 1077, MERC);
			eph(&j, T[t], 5, W, MERC - 1200.0);
			snprintf(q, sizeof q, "%u, %d jours", T[t], k);
			attendu(&j, a(W, MERC) + 86400.0 * k, W, MERC, MH_PPK_JOURNAL, false, q);
		}

	/* Un seul élément ne décide pas ; un élément faux ne change rien. */
	double now = a(W, MERC) + 20.0 * 86400.0;
	j.n = 0;
	msm(&j, 1077, MERC);
	eph(&j, 1019, 3, W, MERC);
	attendu(&j, now, W + 2, MERC, MH_PPK_SUPPOSEE, false, "une seule éphéméride ne décide pas");
	eph(&j, 1019, 3, W, MERC);
	attendu(&j, now, W + 2, MERC, MH_PPK_SUPPOSEE, false, "la même relue ne compte pas deux fois");
	eph(&j, 1019, 4, W - 30, MERC);
	attendu(&j, now, W + 2, MERC, MH_PPK_SUPPOSEE, false, "deux qui se contredisent ne décident pas");
	eph(&j, 1046, 7, W, MERC);
	attendu(&j, now, W, MERC, MH_PPK_JOURNAL, false, "deux contre une");
	j.n = 0;
	msm(&j, 1077, MERC);
	for (unsigned p = 1; p < 9; p++)
		eph(&j, 1019, p, 2048, MERC);
	attendu(&j, now, W + 2, MERC, MH_PPK_SUPPOSEE, false, "semaine zéro : récepteur sans date");
	j.n = 0;
	msm(&j, 1077, MERC);
	for (unsigned p = 1; p < 9; p++)
		eph(&j, 1046, p, W + 9, MERC);
	attendu(&j, now, W + 2, MERC, MH_PPK_SUPPOSEE, false, "semaine à venir : non retenue");
	j.n = 0;
	msm(&j, 1077, MERC);
	eph(&j, 1019, 1, W, MERC - 50000.0);
	eph(&j, 1019, 2, W, MERC - 50000.0);
	attendu(&j, now, W + 2, MERC, MH_PPK_SUPPOSEE, false, "éphémérides trop vieilles : non retenues");

	/* Messages datés. */
	for (unsigned t = 1013; t <= 1029; t += 16) {
		j.n = 0;
		msm(&j, 1097, MERC);
		date(&j, t, W, MERC);
		snprintf(q, sizeof q, "un seul %u ne décide pas", t);
		attendu(&j, now, W + 2, MERC, MH_PPK_SUPPOSEE, false, q);
		date(&j, t, W, MERC + 30.0);
		snprintf(q, sizeof q, "deux %u", t);
		attendu(&j, now, W, MERC, MH_PPK_JOURNAL, false, q);
	}

	/* Changement de semaine. Le champ est celui de l'émission, ou celui de l'heure de référence. */
	double fin = 604800.0;
	for (int ref = 0; ref < 2; ref++) {
		const char *c = ref ? "référence" : "émission";
		j.n = 0;
		msm(&j, 1077, fin - 600.0);
		for (unsigned p = 1; p < 6; p++)
			eph(&j, 1019, p, W + ref, 0.0);
		snprintf(q, sizeof q, "dix minutes avant, semaine de %s, GPS seul, frais", c);
		attendu(&j, a(W, fin - 600.0) + 1800.0, W, fin - 600.0, ref ? MH_PPK_JOURNAL : MH_PPK_SUPPOSEE, !ref, q);
		msm(&j, 1077, fin - 1.0);
		/* Juste après, une éphéméride de la semaine passée peut encore sortir : pas avant 15 minutes. */
		msm(&j, 1077, 1000.0);
		for (unsigned p = 1; p < 6; p++)
			eph(&j, 1019, p, W + 1, 7200.0);
		snprintf(q, sizeof q, "journal à cheval, semaine de %s, 15 jours après", c);
		attendu(&j, a(W, fin) + 15.0 * 86400.0, W, fin - 600.0, MH_PPK_JOURNAL, false, q);
		j.n = 0;
		msm(&j, 1077, fin - 600.0);
		for (unsigned p = 1; p < 6; p++)
			eph(&j, 1019, p, W + ref, 0.0);
		eph(&j, 1046, 2, W, fin - 1200.0);
		eph(&j, 1046, 3, W, fin - 1200.0);
		snprintf(q, sizeof q, "avant, semaine de %s, Galileo tranche, 15 jours après", c);
		attendu(&j, a(W, fin) + 15.0 * 86400.0, W, fin - 600.0, MH_PPK_JOURNAL, false, q);
	}
	j.n = 0;
	msm(&j, 1077, 7200.0);
	eph(&j, 1019, 1, W, 14400.0 - 16.0);
	eph(&j, 1019, 2, W, 14400.0);
	attendu(&j, a(W, 0) + 15.0 * 86400.0, W, 7200.0, MH_PPK_JOURNAL, false, "deux heures après le changement");
	j.n = 0;
	msm(&j, 1077, 60.0);
	eph(&j, 1019, 1, W - 1, 0.0);
	eph(&j, 1019, 2, W, 7200.0);
	eph(&j, 1019, 3, W, 7200.0);
	attendu(&j, a(W, 0) + 15.0 * 86400.0, W, 60.0, MH_PPK_JOURNAL, false, "une minute après : émissions des deux semaines");

	/* Date donnée avec la demande. */
	j.n = 0;
	msm(&j, 1077, MERC);
	verifier(mh_ppk_dater(j.b, j.n, now, true, a(W, MERC) + 40000.0, &d, err, sizeof err) == 0 &&
		     fabs(d.debut_unix - a(W, MERC)) < 0.01 && d.source == MH_PPK_DEMANDE,
		 "near seul");
	verifier(mh_ppk_dater(j.b, j.n, a(W, MERC) + 5.0 * 86400.0, true, a(W, MERC) + 5.0 * 86400.0, &d, err, sizeof err) == 0 &&
		     fabs(d.debut_unix - a(W, MERC)) < 0.01,
		 "near : jamais de journal à venir");
	eph(&j, 1019, 1, W, MERC);
	eph(&j, 1019, 2, W, MERC);
	verifier(mh_ppk_dater(j.b, j.n, now, true, a(W, MERC), &d, err, sizeof err) == 0 && d.source == MH_PPK_DEMANDE,
		 "near et journal d'accord");
	verifier(mh_ppk_dater(j.b, j.n, now, true, a(W + 1, MERC), &d, err, sizeof err) == -1 && strstr(err, "near"),
		 "near et journal contraires : refus");
	puts(err);

	/* Lecture du paramètre. */
	double u;
	now = 1798502400.0; /* 29/12/2026 00:00 UTC */
	static const struct {
		const char *v;
		double u; /* < 0 : refusé */
	} N[] = {{"2026-12-24", 1798113600.0}, {"1798113600", 1798113600.0}, {"1798113600.5", 1798113600.5},
		 {"2026-12-29", 1798545600.0}, {"2024-02-29", 1709208000.0}, {"2026-12-31", -1}, {"1798600000", -1},
		 {"2026-02-29", -1}, {"2026-13-01", -1}, {"1979-12-31", -1}, {"0", -1}, {"-5", -1}, {"", -1},
		 {"nan", -1}, {"inf", -1}, {"1e9", -1}, {"1.2.3", -1}, {"24/12/2026", -1}, {"2026-12-24T10:00:00Z", -1},
		 {"2026- 2- 4", -1}, {" 1798113600", -1}, {"hier", -1}, {"99999999999999999999999999999999999999", -1}};
	for (size_t i = 0; i < sizeof N / sizeof *N; i++) {
		int rc = mh_ppk_near(N[i].v, strlen(N[i].v), now, &u, err, sizeof err);
		snprintf(q, sizeof q, "near=%s (%s)", N[i].v, rc ? err : "lu");
		verifier(N[i].u < 0 ? rc == -1 : rc == 0 && fabs(u - N[i].u) < 0.01, q);
	}
	verifier(mh_ppk_near("2026-12-24\0x", 12, now, &u, err, sizeof err) == -1, "near avec un octet nul");

	/* Journaux abîmés ou vides : pas de plantage. */
	verifier(mh_ppk_dater((const uint8_t *)"", 0, now, false, 0.0, &d, err, sizeof err) == 0 && d.source == MH_PPK_SUPPOSEE,
		 "journal vide");
	for (size_t k = 0; k < j.n; k++) {
		journal *c = malloc(sizeof *c);
		if (!c)
			abort();
		*c = j;
		c->b[k] ^= 0x55;
		verifier(mh_ppk_dater(c->b, c->n - k % 7, now, false, 0.0, &d, err, sizeof err) == 0, "journal abîmé");
		free(c);
	}
	printf("test_ppk_date : %d contrôles, %d échecs\n", controles, echecs);
	return echecs != 0;
}
