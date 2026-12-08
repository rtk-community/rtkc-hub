/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôle croisé avec une station de référence EPN, partie pure. Voir tro_epn.h.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "gnss_codec/gc_geo.h"
#include "tro_epn.h"

#include "mh_common.h"

/* Début du temps GPS (06/01/1980) en secondes Unix. */
#define GPS_T0 315964800LL

bool mh_epn_station_ok(const char *s)
{
	size_t n = s ? strlen(s) : 0;
	if (n != 4 && n != 9)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!((s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9')))
			return false;
	return true;
}

/* Expansion ; out nul : vérification seule. */
static bool developper(const char *m, int64_t jour, const char *site, char *out, size_t n)
{
	size_t lm = m ? strlen(m) : 0;
	if (lm == 0 || lm > MH_EPN_MODELE_MAX)
		return false;
	int32_t an, doy, sec;
	mh_tro_jour(jour, &an, &doy, &sec);
	int64_t jg = (jour - GPS_T0) / 86400;
	if (jour < GPS_T0)
		return false;
	size_t k = 0;
	char tmp[16];
	for (size_t i = 0; i < lm;) {
		const char *rep = nullptr;
		char c = m[i];
		if (c == '}')
			return false;
		if (c != '{') {
			if (out) {
				if (k + 1 >= n)
					return false;
				out[k] = c;
			}
			k++;
			i++;
			continue;
		}
		const char *f = strchr(m + i, '}');
		if (!f)
			return false;
		size_t l = (size_t)(f - (m + i)) + 1;
		const char *cle = m + i;
#define EST(s) (l == sizeof(s) - 1 && !memcmp(cle, s, l))
		if (EST("{YYYY}")) {
			snprintf(tmp, sizeof tmp, "%04d", an);
			rep = tmp;
		} else if (EST("{YY}")) {
			snprintf(tmp, sizeof tmp, "%02d", an % 100);
			rep = tmp;
		} else if (EST("{DOY}")) {
			snprintf(tmp, sizeof tmp, "%03d", doy);
			rep = tmp;
		} else if (EST("{WWWW}")) {
			snprintf(tmp, sizeof tmp, "%04lld", (long long)(jg / 7));
			rep = tmp;
		} else if (EST("{D}")) {
			snprintf(tmp, sizeof tmp, "%lld", (long long)(jg % 7));
			rep = tmp;
		} else if (EST("{SITE}") || EST("{SITE4}") || EST("{site4}")) {
			if (out && !mh_epn_station_ok(site))
				return false;
			bool quatre = !EST("{SITE}"), min = EST("{site4}");
			size_t ls = out ? (quatre ? 4 : strlen(site)) : 0;
			for (size_t j = 0; j < ls && j < sizeof tmp - 1; j++)
				tmp[j] = min && site[j] >= 'A' && site[j] <= 'Z' ? (char)(site[j] - 'A' + 'a') : site[j];
			tmp[out ? ls : 0] = 0;
			rep = tmp;
		} else {
			return false;
		}
#undef EST
		size_t lr = strlen(rep);
		if (out) {
			if (k + lr >= n)
				return false;
			memcpy(out + k, rep, lr);
		}
		k += lr;
		i += l;
	}
	if (out) {
		if (k >= n)
			return false;
		out[k] = 0;
	}
	return true;
}

bool mh_epn_modele_ok(const char *modele)
{
	if (!modele)
		return false;
	for (const char *p = modele; *p; p++)
		if (*p <= ' ' || *p >= 0x7f)
			return false;
	return developper(modele, GPS_T0 + 86400 * 365, nullptr, nullptr, 0);
}

bool mh_epn_url(const char *modele, int64_t jour, const char *site, char *out, size_t n)
{
	if (!out || n == 0 || !mh_epn_modele_ok(modele))
		return false;
	return developper(modele, jour, site, out, n);
}

int mh_epn_gunzip(const unsigned char *in, size_t n, mh_buf *out)
{
	if (n >= 2 && in[0] == 0x1f && in[1] == 0x9d)
		return -2;
	if (n < 2 || in[0] != 0x1f || in[1] != 0x8b) {
		mh_buf_put(out, in, n);
		return mh_buf_failed(out) ? -1 : 0;
	}
	z_stream z = {0};
	if (inflateInit2(&z, 16 + MAX_WBITS) != Z_OK)
		return -1;
	unsigned char tampon[16384];
	size_t lu = 0;
	int rc = -1;
	for (;;) {
		size_t reste = n - lu;
		z.next_in = (unsigned char *)(uintptr_t)(in + lu);
		z.avail_in = reste > (size_t)UINT32_MAX / 2 ? UINT32_MAX / 2 : (unsigned)reste;
		unsigned avant = z.avail_in;
		z.next_out = tampon;
		z.avail_out = sizeof tampon;
		int zr = inflate(&z, Z_NO_FLUSH);
		lu += avant - z.avail_in;
		size_t produit = sizeof tampon - z.avail_out;
		if (produit) {
			mh_buf_put(out, tampon, produit);
			if (mh_buf_failed(out))
				break;
		}
		if (zr == Z_STREAM_END) {
			/* membres gzip mis bout à bout : on continue s'il en reste un */
			if (lu == n) {
				rc = 1;
				break;
			}
			if (n - lu < 2 || in[lu] != 0x1f || in[lu + 1] != 0x8b || inflateReset(&z) != Z_OK)
				break;
			continue;
		}
		if (zr != Z_OK || (produit == 0 && avant == z.avail_in))
			break;
	}
	inflateEnd(&z);
	return rc;
}

static void stats(const mh_epn_ligne *l, size_t n, bool reduit, mh_epn_stats *s)
{
	*s = (mh_epn_stats){.moyenne = NAN, .ecart_type = NAN, .min = NAN, .max = NAN, .rms = NAN};
	double somme = 0, carres = 0;
	for (size_t i = 0; i < n; i++) {
		double e = reduit ? l[i].ecart_reduit : l[i].ecart;
		if (l[i].nbase == 0 || !isfinite(e))
			continue;
		if (s->n == 0 || e < s->min)
			s->min = e;
		if (s->n == 0 || e > s->max)
			s->max = e;
		somme += e;
		carres += e * e;
		s->n++;
	}
	if (s->n == 0)
		return;
	double nn = (double)s->n;
	s->moyenne = somme / nn;
	s->rms = sqrt(carres / nn);
	double v = 0;
	for (size_t i = 0; i < n; i++) {
		double e = reduit ? l[i].ecart_reduit : l[i].ecart;
		if (l[i].nbase && isfinite(e))
			v += (e - s->moyenne) * (e - s->moyenne);
	}
	s->ecart_type = s->n > 1 ? sqrt(v / (nn - 1)) : 0.0;
}

int mh_epn_comparer(const mh_tro_point *b, size_t nb, const double base_xyz[3], const mh_tro_fichier *f,
		    size_t isite, int64_t debut, int64_t fin, mh_epn_comparaison *c)
{
	*c = (mh_epn_comparaison){.reduction = NAN, .distance_km = NAN, .dh_m = NAN};
	c->demi_fenetre_s = f->echantillon_s >= 2 ? f->echantillon_s / 2 : 1800;
	if (isite >= f->nsites)
		return 0;
	const mh_tro_site *s = &f->sites[isite];
	bool base_pos = isfinite(base_xyz[0]) && isfinite(base_xyz[1]) && isfinite(base_xyz[2]);
	double zb, zr;
	if (base_pos && s->a_xyz && mh_tro_zhd(base_xyz, &zb) && mh_tro_zhd(s->xyz, &zr)) {
		c->a_reduction = true;
		c->reduction = zb - zr;
		gc_ecef pb = {base_xyz[0], base_xyz[1], base_xyz[2]}, pr = {s->xyz[0], s->xyz[1], s->xyz[2]};
		c->distance_km = gc_ecef_distance(pb, pr) / 1000.0;
		c->dh_m = gc_ecef_to_llh(pb).h - gc_ecef_to_llh(pr).h;
	}
	size_t cap = 0;
	for (size_t i = 0; i < f->nlignes; i++) {
		const mh_tro_ligne *l = &f->lignes[i];
		if (l->site != isite || !l->a_ztd || !isfinite(l->ztd) || l->t < debut || l->t >= fin)
			continue;
		if (c->n >= MH_EPN_LIGNES_MAX) {
			c->tronquees++;
			continue;
		}
		if (c->n == cap) {
			size_t nc = cap ? cap * 2 : 64;
			mh_epn_ligne *p = realloc(c->lignes, nc * sizeof *p);
			if (!p) {
				mh_epn_liberer(c);
				return -1;
			}
			c->lignes = p;
			cap = nc;
		}
		mh_epn_ligne *o = &c->lignes[c->n++];
		*o = (mh_epn_ligne){.t = l->t, .ref = l->ztd, .a_sigma = l->a_sigma, .sigma = l->a_sigma ? l->sigma : NAN,
				    .base = NAN, .ecart = NAN, .ecart_reduit = NAN};
		/* points de la base dans [t − demi, t + demi) : recherche dichotomique du premier */
		int64_t a = l->t - c->demi_fenetre_s, z = l->t + c->demi_fenetre_s;
		size_t lo = 0, hi = nb;
		while (lo < hi) {
			size_t mi = lo + (hi - lo) / 2;
			if (b[mi].t < a)
				lo = mi + 1;
			else
				hi = mi;
		}
		double somme = 0;
		for (size_t k = lo; k < nb && b[k].t < z; k++)
			if (isfinite(b[k].ztd)) {
				somme += b[k].ztd;
				o->nbase++;
			}
		if (o->nbase == 0) {
			c->sans_base++;
			continue;
		}
		o->base = somme / (double)o->nbase;
		o->ecart = o->base - o->ref;
		if (c->a_reduction)
			o->ecart_reduit = o->base - (o->ref + c->reduction);
	}
	stats(c->lignes, c->n, false, &c->brut);
	stats(c->lignes, c->n, true, &c->reduit);
	return 0;
}

void mh_epn_liberer(mh_epn_comparaison *c)
{
	free(c->lignes);
	c->lignes = nullptr;
	c->n = 0;
}
