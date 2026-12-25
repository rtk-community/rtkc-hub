/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* NEAR base par base (near.h) : partie pure. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "near.h"
#include "text.h"

#include "mh_common.h"

int mh_near_motif(const char *s, size_t n, mh_buf *out)
{
	if (!mh_utf8_valid(s, n))
		return -2;
	size_t a, l;
	mh_trim_unicode(s, n, &a, &l);
	for (size_t i = 0; i < l;) {
		uint32_t cp;
		size_t k = mh_utf8_dec((const unsigned char *)s + a + i, l - i, &cp);
		/* Contrôles C0 et C1, séparateurs de ligne, et marques qui retournent le sens du texte. */
		if (!k || cp < 0x20 || (cp >= 0x7F && cp < 0xA0) || cp == 0x2028 || cp == 0x2029 ||
		    (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069))
			return -2;
		i += k;
	}
	if (mh_utf8_chars(s + a, l) > MH_NEAR_MOTIF_MAX)
		return -1;
	mh_buf_put(out, s + a, l);
	return 0;
}

bool mh_near_part_anormale(size_t ensemble, size_t controlees)
{
	return ensemble >= 2 && ensemble > controlees / 4;
}

bool mh_near_viderait(size_t sorties, size_t candidates)
{
	return sorties > candidates / 2;
}

double mh_near_avance(const char *yaml, size_t n)
{
	static const char CLE[] = "hysteresis_m:";
	for (size_t a = 0; a < n;) {
		const char *nl = memchr(yaml + a, '\n', n - a);
		size_t e = nl ? (size_t)(nl - yaml) : n;
		if (e - a >= sizeof CLE - 1 && !memcmp(yaml + a, CLE, sizeof CLE - 1)) {
			char t[32];
			size_t k = 0;
			for (size_t i = a + sizeof CLE - 1; i < e && yaml[i] != '#' && k < sizeof t - 1; i++)
				t[k++] = yaml[i];
			t[k] = 0;
			char *fin = nullptr;
			double v = strtod(t, &fin);
			while (*fin == ' ' || *fin == '\t' || *fin == '\r')
				fin++;
			return fin != t && !*fin && v > 0.0 && v <= 1e7 ? v : MH_NEAR_AVANCE_M;
		}
		a = e + 1;
	}
	return MH_NEAR_AVANCE_M;
}

#define PI 3.14159265358979323846
#define TERRE_M 6371000.0

typedef struct {
	double x, y, z;
} vec;

static vec unitaire(double lat, double lon)
{
	double p = lat * PI / 180.0, l = lon * PI / 180.0;
	return (vec){cos(p) * cos(l), cos(p) * sin(l), sin(p)};
}

/* Mètres au sol pour le carré d'une corde de la sphère unité. */
static double arc_m(double c2)
{
	return 2.0 * TERRE_M * asin(fmin(1.0, sqrt(c2) / 2.0));
}

/* Base donnée au rover : la plus proche, sauf si la base servie `cur` reste à moins de l'avance. */
static int choisir(int proche, double proche_m, int cur, bool cur_ok, double cur_m, double avance_m)
{
	if (proche < 0)
		return -1;
	return cur >= 0 && cur_ok && !(cur_m - proche_m > avance_m) ? cur : proche;
}

int mh_near_simuler(const mh_near_base *b, size_t nb, const mh_near_rover *r, size_t nr, double avance_m,
		    double alerte_km, mh_near_bilan *out)
{
	*out = (mh_near_bilan){.total = nr};
	/* Seules les bases choisies avant ou après comptent : vecteurs serrés, parcourus d'un trait. */
	vec *v = calloc(nb ? nb : 1, sizeof *v);
	int *rang = calloc(nb ? nb : 1, sizeof *rang);
	if (!v || !rang) {
		free(v);
		free(rang);
		return -1;
	}
	size_t k = 0;
	for (size_t i = 0; i < nb; i++)
		if ((b[i].avant || b[i].apres) && isfinite(b[i].lat) && isfinite(b[i].lon)) {
			v[k] = unitaire(b[i].lat, b[i].lon);
			rang[k++] = (int)i;
		}
	for (size_t i = 0; i < nr; i++) {
		if (!r[i].position || !isfinite(r[i].lat) || !isfinite(r[i].lon)) {
			out->inconnus++;
			continue;
		}
		vec p = unitaire(r[i].lat, r[i].lon);
		double av = INFINITY, ap = INFINITY, cur = INFINITY;
		int iav = -1, iap = -1, base = r[i].base < 0 || (size_t)r[i].base >= nb ? -1 : r[i].base;
		for (size_t j = 0; j < k; j++) {
			double x = p.x - v[j].x, y = p.y - v[j].y, z = p.z - v[j].z, d = x * x + y * y + z * z;
			const mh_near_base *q = &b[rang[j]];
			if (q->avant && d < av) {
				av = d;
				iav = rang[j];
			}
			if (q->apres && d < ap) {
				ap = d;
				iap = rang[j];
			}
			if (rang[j] == base)
				cur = d;
		}
		double cur_m = arc_m(cur);
		int prevu = choisir(iav, arc_m(av), base, base >= 0 && b[base].avant, cur_m, avance_m);
		if (iav < 0)
			prevu = base; /* plus aucune base : le caster laisse la sienne au rover déjà servi */
		/* Un rover sans base alors qu'il y en a, ou servi par une autre que celle calculée. */
		if (prevu != base) {
			out->inconnus++;
			out->non_retrouves++;
			continue;
		}
		int suite = choisir(iap, arc_m(ap), base, base >= 0 && b[base].apres, cur_m, avance_m);
		if (suite < 0) {
			out->sans_base++;
			continue;
		}
		if (suite == base)
			continue;
		out->change++;
		double km = arc_m(ap) / 1000.0;
		out->au_dela += km > alerte_km;
		out->plus_loin_km = fmax(out->plus_loin_km, km);
	}
	free(v);
	free(rang);
	return 0;
}
