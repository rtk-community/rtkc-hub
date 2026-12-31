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

/* Valeur d'une clé de premier niveau (`cle`, « : » compris), sans blancs ni commentaire. */
static bool valeur(const char *yaml, size_t n, const char *cle, char t[32])
{
	size_t l = strlen(cle);
	for (size_t a = 0; a < n;) {
		const char *nl = memchr(yaml + a, '\n', n - a);
		size_t e = nl ? (size_t)(nl - yaml) : n;
		if (e - a >= l && !memcmp(yaml + a, cle, l)) {
			size_t k = 0, i = a + l;
			while (i < e && (yaml[i] == ' ' || yaml[i] == '\t'))
				i++;
			for (; i < e && yaml[i] != '#' && k < 31; i++)
				t[k++] = yaml[i];
			while (k && (t[k - 1] == ' ' || t[k - 1] == '\t' || t[k - 1] == '\r'))
				k--;
			t[k] = 0;
			return true;
		}
		a = e + 1;
	}
	return false;
}

double mh_near_avance(const char *yaml, size_t n)
{
	char t[32], *fin = nullptr;
	if (!valeur(yaml, n, "hysteresis_m:", t))
		return MH_NEAR_AVANCE_M;
	double v = strtod(t, &fin);
	return fin != t && !*fin && v > 0.0 && v <= 1e7 ? v : MH_NEAR_AVANCE_M;
}

bool mh_near_droits(const char *yaml, size_t n)
{
	char t[32];
	return valeur(yaml, n, "near_respect_rights:", t) && !strcmp(t, "true");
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

double mh_near_ecart_m(double lat1, double lon1, double lat2, double lon2)
{
	vec a = unitaire(lat1, lon1), b = unitaire(lat2, lon2);
	double x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
	return arc_m(x * x + y * y + z * z);
}

/* Base donnée au rover : la plus proche, sauf si la base servie `cur` reste à moins de l'avance. */
static int choisir(int proche, double proche_m, int cur, bool cur_ok, double cur_m, double avance_m)
{
	if (proche < 0)
		return -1;
	return cur >= 0 && cur_ok && !(cur_m - proche_m > avance_m) ? cur : proche;
}

static int par_rang(const void *a, const void *b)
{
	int x = *(const int *)a, y = *(const int *)b;
	return (x > y) - (x < y);
}

int mh_near_simuler(const mh_near_base *b, size_t nb, const mh_near_rover *r, size_t nr, double avance_m, double suite_m,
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
		bool permise = false; /* la base servie est permise au compte */
		for (size_t j = 0; j < k; j++) {
			double x = p.x - v[j].x, y = p.y - v[j].y, z = p.z - v[j].z, d = x * x + y * y + z * z;
			const mh_near_base *q = &b[rang[j]];
			if (r[i].limite && (!r[i].np || !bsearch(&rang[j], r[i].permises, r[i].np, sizeof(int), par_rang)))
				continue;
			if (q->avant && d < av) {
				av = d;
				iav = rang[j];
			}
			if (q->apres && d < ap) {
				ap = d;
				iap = rang[j];
			}
			if (rang[j] == base) {
				cur = d;
				permise = true;
			}
		}
		double cur_m = arc_m(cur);
		int prevu = choisir(iav, arc_m(av), base, permise && b[base].avant, cur_m, avance_m);
		if (iav < 0)
			prevu = base; /* plus aucune base : relevé pris juste avant que le caster cesse l'envoi */
		/* Un rover sans base alors qu'il y en a, ou servi par une autre que celle calculée. */
		if (prevu != base) {
			out->inconnus++;
			out->non_retrouves++;
			continue;
		}
		int suite = choisir(iap, arc_m(ap), base, permise && b[base].apres, cur_m, suite_m);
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
		if (base >= 0 && permise)
			out->supplement_km = fmax(out->supplement_km, km - cur_m / 1000.0);
	}
	free(v);
	free(rang);
	return 0;
}

bool mh_near_valide(double v, bool avance, double origine)
{
	return avance ? v == 500 || v == 1000 || v == 2000 || v == 5000
		      : v > 0 && (v == 20 || v == 50 || v == 100 || v == origine);
}

/* Balises uniques, une seule clé au premier niveau, aucune autre directive sacrifiée. */
int mh_near_bloc(const char *s, size_t n, double avance, mh_buf *out)
{
	size_t debut = 0, fin = 0, cles = 0;
	if (!n || memchr(s, 0, n) || s[n - 1] != '\n')
		return 1;
	for (size_t a = 0; a < n;) {
		const char *nl = memchr(s + a, '\n', n - a);
		size_t b = (size_t)(nl - s), len = b - a;
		if (len && s[b - 1] == '\r')
			len--;
		if (len == strlen(MH_NEAR_DEBUT) && !memcmp(s + a, MH_NEAR_DEBUT, len)) {
			if (debut)
				return 1;
			debut = b + 1;
		} else if (len == strlen(MH_NEAR_FIN) && !memcmp(s + a, MH_NEAR_FIN, len)) {
			if (!debut || fin)
				return 1;
			fin = a;
		} else if (len >= 13 && !memcmp(s + a, "hysteresis_m:", 13)) {
			if (!debut || fin || ++cles != 1)
				return 1;
		} else if (debut && !fin && len)
			return 1;
		a = b + 1;
	}
	if (!fin || cles != 1)
		return 1;
	if (out) {
		mh_buf_put(out, s, debut);
		mh_buf_putf(out, "hysteresis_m:     %.0f.0\n", avance);
		mh_buf_put(out, s + fin, n - fin);
		return mh_buf_failed(out) ? -1 : 0;
	}
	return 0;
}

void mh_near_entete(const char *s, size_t n, bool actif, mh_buf *out)
{
	for (size_t a = 0; a < n;) {
		const char *nl = memchr(s + a, '\n', n - a);
		size_t b = nl ? (size_t)(nl - s) + 1 : n;
		if (actif || b - a < 9 || memcmp(s + a, "STR;NEAR;", 9))
			mh_buf_put(out, s + a, b - a);
		a = b;
	}
}
