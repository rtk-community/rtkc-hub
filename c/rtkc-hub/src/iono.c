/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Surveillance de l'ionosphère, partie pure : ROTI et indice Kp. Voir iono.h.
 */
#include <jansson.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "iono.h"

#include "mh_common.h"

/* 40,3 m³/s² par électron/m², 1 TECU = 10¹⁶ électrons/m². */
#define K_IONO 40.3e16

void mh_roti_init(mh_roti *r, double masque_deg)
{
	memset(r, 0, sizeof *r);
	r->masque_deg = isfinite(masque_deg) && masque_deg > 0 ? masque_deg : 0.0;
	r->ferme.mediane = r->ferme.max = NAN;
}

bool mh_roti_stec(double phase1, double f1, double phase2, double f2, double *stec)
{
	if (!isfinite(phase1) || !isfinite(phase2) || !isfinite(f1) || !isfinite(f2) || f1 <= 0 || f2 <= 0 || f1 == f2)
		return false;
	double l1 = phase1 * GC_C / f1, l2 = phase2 * GC_C / f2;
	*stec = (l1 - l2) / (K_IONO * (1.0 / (f2 * f2) - 1.0 / (f1 * f1)));
	return isfinite(*stec);
}

static int cmp_double(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

static void fermer(mh_roti *r)
{
	mh_roti_bloc *b = &r->ferme;
	*b = (mh_roti_bloc){.debut = r->bloc, .mediane = NAN, .max = NAN};
	double tri[MH_ROTI_SATS_MAX];
	for (size_t i = 0; i < r->ns; i++) {
		mh_roti_sat *s = &r->s[i];
		if (s->n >= MH_ROTI_MIN_ROT) {
			double nn = (double)s->n, m = s->somme / nn, v = s->carres / nn - m * m;
			double roti = sqrt(v > 0 ? v : 0.0);
			b->v[b->n] = (mh_roti_val){.sat = s->sat, .roti = roti, .n = s->n};
			tri[b->n] = roti;
			if (b->n == 0 || roti > b->max) {
				b->max = roti;
				b->sat_max = s->sat;
			}
			b->n++;
		}
		s->n = 0;
		s->somme = s->carres = 0;
	}
	if (b->n) {
		qsort(tri, b->n, sizeof *tri, cmp_double);
		b->mediane = b->n % 2 ? tri[b->n / 2] : (tri[b->n / 2 - 1] + tri[b->n / 2]) / 2;
	}
	r->pret = true;
}

static mh_roti_sat *sat_de(mh_roti *r, gc_sat sat)
{
	for (size_t i = 0; i < r->ns; i++)
		if (r->s[i].sat.sys == sat.sys && r->s[i].sat.prn == sat.prn)
			return &r->s[i];
	if (r->ns >= MH_ROTI_SATS_MAX)
		return nullptr;
	r->s[r->ns] = (mh_roti_sat){.sat = sat};
	return &r->s[r->ns++];
}

void mh_roti_obs(mh_roti *r, gc_sat sat, double t, double stec, bool rupture, double elev_deg)
{
	if (!isfinite(t) || t < 0 || t > 1e11)
		return;
	mh_roti_sat *s = sat_de(r, sat);
	if (!s)
		return;
	if (rupture || !isfinite(stec)) {
		if (s->a_prec)
			r->ruptures++;
		s->a_prec = false;
		return;
	}
	double k = round((t - r->phase_s) / MH_ROTI_PAS_S);
	double ts = k * MH_ROTI_PAS_S + r->phase_s;
	if (fabs(t - ts) > 0.5) {
		r->hors_grille++;
		return;
	}
	int64_t bloc = (int64_t)floor(ts / MH_ROTI_BLOC_S) * MH_ROTI_BLOC_S;
	if (!r->a_bloc) {
		r->a_bloc = true;
		r->bloc = bloc;
	} else if (bloc < r->bloc) {
		return; /* en retard : ignoré */
	} else if (bloc > r->bloc) {
		fermer(r);
		r->bloc = bloc;
	}
	if (r->masque_deg > 0 && (!isfinite(elev_deg) || elev_deg < r->masque_deg)) {
		r->ecartes_elev++;
		s->a_prec = false;
		return;
	}
	if (s->a_prec && ts == s->t_prec)
		return; /* même point de grille (flux à plus de 1 Hz) : le premier compte */
	if (s->a_prec && fabs(ts - s->t_prec - MH_ROTI_PAS_S) <= 1.0) {
		double rot = (stec - s->stec_prec) / (MH_ROTI_PAS_S / 60.0);
		s->n++;
		s->somme += rot;
		s->carres += rot * rot;
	}
	s->a_prec = true;
	s->t_prec = ts;
	s->stec_prec = stec;
}

bool mh_roti_prendre(mh_roti *r, mh_roti_bloc *out)
{
	if (!r->pret)
		return false;
	*out = r->ferme;
	r->pret = false;
	return true;
}

static void reel3(mh_buf *o, double v)
{
	if (isfinite(v))
		mh_buf_putf(o, "%.3f", round(v * 1000) / 1000 + 0.0);
	else
		mh_buf_puts(o, "null");
}

int mh_roti_bloc_json(const mh_roti_bloc *b, mh_buf *out)
{
	time_t tt = (time_t)b->debut;
	struct tm tm;
	char t[24], sat[16];
	if (!gmtime_r(&tt, &tm) || !strftime(t, sizeof t, "%Y-%m-%dT%H:%M:%SZ", &tm))
		return -1;
	mh_buf_putf(out, "{\"t\":\"%s\",\"n\":%zu,\"median\":", t, b->n);
	reel3(out, b->n ? b->mediane : NAN);
	mh_buf_puts(out, ",\"max\":");
	reel3(out, b->n ? b->max : NAN);
	if (b->n) {
		gc_sat_format(b->sat_max, sat, sizeof sat);
		mh_buf_putf(out, ",\"max_sat\":\"%s\",\"sats\":{", sat);
	} else {
		mh_buf_puts(out, ",\"max_sat\":null,\"sats\":{");
	}
	for (size_t i = 0; i < b->n; i++) {
		gc_sat_format(b->v[i].sat, sat, sizeof sat);
		mh_buf_putf(out, "%s\"%s\":", i ? "," : "", sat);
		reel3(out, b->v[i].roti);
	}
	mh_buf_puts(out, "}}");
	return mh_buf_failed(out) ? -1 : 0;
}

/* ------------------------------------------------------------------ Kp */

static bool chiffres(const char *s, size_t n, int *v)
{
	int x = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		x = x * 10 + (s[i] - '0');
	}
	*v = x;
	return true;
}

static int64_t jours_civils(int64_t y, int m, int d)
{
	y -= m <= 2;
	int64_t era = (y >= 0 ? y : y - 399) / 400;
	int64_t yoe = y - era * 400;
	int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

bool mh_kp_temps(const char *s, size_t n, int64_t *t)
{
	int an, mo, j, h, mi, se;
	if (n < 19 || s[4] != '-' || s[7] != '-' || (s[10] != ' ' && s[10] != 'T') || s[13] != ':' || s[16] != ':' ||
	    !chiffres(s, 4, &an) || !chiffres(s + 5, 2, &mo) || !chiffres(s + 8, 2, &j) || !chiffres(s + 11, 2, &h) ||
	    !chiffres(s + 14, 2, &mi) || !chiffres(s + 17, 2, &se))
		return false;
	size_t k = 19;
	if (k < n && s[k] == '.') {
		k++;
		size_t d = k;
		while (k < n && s[k] >= '0' && s[k] <= '9' && k - d < 9)
			k++;
		if (k == d)
			return false;
	}
	if (k < n && s[k] == 'Z')
		k++;
	if (k != n)
		return false;
	static const int jm[12] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	bool bis = (an % 4 == 0 && an % 100 != 0) || an % 400 == 0;
	if (an < 1900 || an > 2200 || mo < 1 || mo > 12 || j < 1 || j > jm[mo - 1] || (mo == 2 && j == 29 && !bis) ||
	    h > 23 || mi > 59 || se > 60)
		return false;
	*t = jours_civils(an, mo, j) * 86400 + h * 3600 + mi * 60 + se;
	return true;
}

int mh_kp_echelle_g(double kp)
{
	if (!isfinite(kp))
		return 0;
	int e = (int)floor(kp + 1e-9);
	return e >= 9 ? 5 : e >= 5 ? e - 4 : 0;
}

/* Valeur de Kp : nombre, ou texte numérique (« 4.67 ») ; faux sinon ou hors de 0 à 9. */
static bool valeur_kp(const json_t *v, double *kp)
{
	double x;
	if (json_is_number(v)) {
		x = json_number_value(v);
	} else if (json_is_string(v)) {
		const char *s = json_string_value(v);
		size_t n = json_string_length(v);
		if (n == 0 || n > 32)
			return false;
		char b[40];
		memcpy(b, s, n);
		b[n] = 0;
		char *fin;
		x = strtod(b, &fin);
		if (fin != b + n)
			return false;
	} else {
		return false;
	}
	if (!isfinite(x) || x < 0 || x > 9)
		return false;
	*kp = x;
	return true;
}

typedef struct {
	mh_kp_point p;
	size_t i; /* rang de lecture : à instant égal, la dernière ligne lue l'emporte */
} rang_kp;

static int cmp_point(const void *a, const void *b)
{
	const rang_kp *x = a, *y = b;
	if (x->p.t != y->p.t)
		return (x->p.t > y->p.t) - (x->p.t < y->p.t);
	return (x->i > y->i) - (x->i < y->i);
}

#define ERR(...)                                                                                                       \
	do {                                                                                                           \
		snprintf(err, el, __VA_ARGS__);                                                                        \
		goto echec;                                                                                            \
	} while (0)

int mh_kp_lire(const char *s, size_t n, mh_kp_serie *out, char *err, size_t el)
{
	*out = (mh_kp_serie){0};
	json_t *j = nullptr;
	if (n > MH_KP_ENTREE_MAX)
		ERR("produit de plus de %zu octets", MH_KP_ENTREE_MAX);
	json_error_t je;
	j = json_loadb(s, n, JSON_REJECT_DUPLICATES, &je);
	if (!json_is_array(j))
		ERR("produit illisible : tableau JSON attendu");
	size_t na = json_array_size(j);
	if (na > MH_KP_POINTS_MAX + 1)
		ERR("produit de plus de %d lignes", MH_KP_POINTS_MAX);
	if (na == 0)
		goto fin;
	out->p = calloc(na, sizeof *out->p);
	if (!out->p)
		ERR("mémoire");
	const json_t *e0 = json_array_get(j, 0);
	if (json_is_array(e0)) {
		/* ligne d'en-tête : « time_tag » et une colonne de Kp */
		long ct = -1, ck = -1;
		static const char *const noms[] = {"Kp", "estimated_kp", "kp_index"};
		int rang = 99;
		for (size_t c = 0; c < json_array_size(e0) && c < 64; c++) {
			const char *h = json_string_value(json_array_get(e0, c));
			if (!h)
				continue;
			if (!strcmp(h, "time_tag"))
				ct = (long)c;
			for (int k = 0; k < 3; k++)
				if (!strcmp(h, noms[k]) && k < rang) {
					rang = k;
					ck = (long)c;
				}
		}
		if (ct < 0 || ck < 0)
			ERR("en-tête sans « time_tag » ni colonne de Kp");
		for (size_t i = 1; i < na; i++) {
			const json_t *l = json_array_get(j, i);
			const json_t *ts = json_array_get(l, (size_t)ct);
			mh_kp_point p;
			if (!json_is_array(l) || !json_is_string(ts) ||
			    !mh_kp_temps(json_string_value(ts), json_string_length(ts), &p.t) ||
			    !valeur_kp(json_array_get(l, (size_t)ck), &p.kp)) {
				out->rejetes++;
				continue;
			}
			out->p[out->n++] = p;
		}
	} else if (json_is_object(e0)) {
		for (size_t i = 0; i < na; i++) {
			const json_t *o = json_array_get(j, i), *ts = json_object_get(o, "time_tag");
			mh_kp_point p;
			bool ok = json_is_object(o) && json_is_string(ts) &&
				  mh_kp_temps(json_string_value(ts), json_string_length(ts), &p.t);
			const json_t *v = nullptr;
			if (ok) {
				v = json_object_get(o, "Kp");
				if (!v)
					v = json_object_get(o, "estimated_kp");
				if (!v)
					v = json_object_get(o, "kp_index");
			}
			if (!ok || !v || !valeur_kp(v, &p.kp)) {
				out->rejetes++;
				continue;
			}
			out->p[out->n++] = p;
		}
	} else {
		ERR("produit illisible : lignes ni tableaux ni objets");
	}
	if (out->n == 0 && out->rejetes > 0)
		ERR("aucune valeur de Kp lisible");
	if (out->n) {
		rang_kp *r = malloc(out->n * sizeof *r);
		if (!r)
			ERR("mémoire");
		for (size_t i = 0; i < out->n; i++)
			r[i] = (rang_kp){out->p[i], i};
		qsort(r, out->n, sizeof *r, cmp_point);
		size_t k = 0;
		for (size_t i = 0; i < out->n; i++) {
			if (k > 0 && out->p[k - 1].t == r[i].p.t)
				k--;
			out->p[k++] = r[i].p;
		}
		free(r);
		out->n = k;
	}
fin:
	json_decref(j);
	return 0;
echec:
	json_decref(j);
	mh_kp_liberer(out);
	return -1;
}

void mh_kp_liberer(mh_kp_serie *s)
{
	free(s->p);
	*s = (mh_kp_serie){0};
}
