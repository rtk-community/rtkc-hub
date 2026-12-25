/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mesures et rapport de la flotte (port de crates/hub/src/sim_flotte/rapport.rs) et garde de
 * sécurité (garde.rs) : histogrammes à classes fixes, centiles, agrégats, rapport JSON
 * (serde_json, champs dans l'ordre des structures) et Markdown.
 */
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "http.h"
#include "json.h"
#include "sim_flotte_int.h"
#include "text.h"

const uint32_t FL_BORNES_MS[FL_NB_BORNES] = {5,    10,   20,   30,   50,   75,   100,  150,  200,   300,	400,
					     500,  600,  700,  800,  900,  1000, 1250, 1500, 1750,  2000,	2500,
					     3000, 4000, 5000, 7500, 10000, 15000, 20000, 30000, 60000, 120000};

size_t fl_classe(double ms)
{
	for (size_t i = 0; i < FL_NB_BORNES; i++)
		if (ms <= (double)FL_BORNES_MS[i])
			return i;
	return FL_NB_BORNES;
}

static bool centile_classes(const uint64_t *c, double q, double *out)
{
	uint64_t total = 0;
	for (size_t i = 0; i < FL_NB_CLASSES; i++)
		total += c[i];
	if (total == 0)
		return false;
	double x = ceil(q * (double)total);
	uint64_t rang = x >= 18446744073709551616.0 ? UINT64_MAX : x > 0 ? (uint64_t)x : 0;
	if (rang < 1)
		rang = 1;
	uint64_t cumul = 0;
	for (size_t i = 0; i < FL_NB_CLASSES; i++) {
		cumul += c[i];
		if (cumul >= rang) {
			*out = i < FL_NB_BORNES ? (double)FL_BORNES_MS[i] : INFINITY;
			return true;
		}
	}
	return false;
}

fl_centiles fl_centiles_classes(const uint64_t *c)
{
	fl_centiles r = {0};
	for (size_t i = 0; i < FL_NB_CLASSES; i++)
		r.n += c[i];
	r.has_p50 = centile_classes(c, 0.50, &r.p50) && isfinite(r.p50);
	r.has_p95 = centile_classes(c, 0.95, &r.p95) && isfinite(r.p95);
	r.has_p99 = centile_classes(c, 0.99, &r.p99) && isfinite(r.p99);
	r.has_max = centile_classes(c, 1.0, &r.max) && isfinite(r.max);
	return r;
}

/* f64::total_cmp */
static int total_cmp(const void *pa, const void *pb)
{
	int64_t x, y;
	memcpy(&x, pa, sizeof x);
	memcpy(&y, pb, sizeof y);
	x ^= (int64_t)((uint64_t)(x >> 63) >> 1);
	y ^= (int64_t)((uint64_t)(y >> 63) >> 1);
	return x < y ? -1 : x > y;
}

fl_centiles fl_centiles_exacts(double *v, size_t n)
{
	fl_centiles r = {0};
	if (n)
		qsort(v, n, sizeof *v, total_cmp);
	r.n = n;
	if (n == 0)
		return r;
	const double qs[3] = {0.50, 0.95, 0.99};
	double *out[3] = {&r.p50, &r.p95, &r.p99};
	for (int k = 0; k < 3; k++) {
		double x = ceil(qs[k] * (double)n);
		size_t i = x >= 18446744073709551616.0 ? SIZE_MAX : x > 0 ? (size_t)x : 0;
		if (i < 1)
			i = 1;
		if (i > n)
			i = n;
		*out[k] = v[i - 1];
	}
	r.has_p50 = r.has_p95 = r.has_p99 = r.has_max = true;
	r.max = v[n - 1];
	return r;
}

/* ---- StatsRover ---- */

void fl_stats_trame(fl_stats *s, uint16_t t)
{
	for (size_t i = 0; i < s->ntrames; i++)
		if (s->trames_t[i] == t) {
			s->trames_n[i]++;
			return;
		}
	if (s->ntrames < 32) {
		s->trames_t[s->ntrames] = t;
		s->trames_n[s->ntrames++] = 1;
	}
}

void fl_stats_erreur(fl_stats *s, const char *genre)
{
	for (size_t i = 0; i < s->nerreurs; i++)
		if (!strcmp(s->erreurs_g[i], genre)) {
			s->erreurs_n[i]++;
			return;
		}
	if (s->nerreurs < sizeof s->erreurs_g / sizeof s->erreurs_g[0]) {
		s->erreurs_g[s->nerreurs] = genre;
		s->erreurs_n[s->nerreurs++] = 1;
	}
}

void fl_stats_station(fl_stats *s, uint16_t id, const double *arp)
{
	if (s->has_station && s->station != id)
		s->changements_base++;
	s->has_station = true;
	s->station = id;
	bool vu = false;
	for (size_t i = 0; i < s->nstations; i++)
		vu = vu || s->stations[i] == id;
	if (!vu && s->nstations < 16)
		s->stations[s->nstations++] = id;
	if (arp) {
		if (s->has_arp) {
			double a = arp[0] - s->arp[0], b = arp[1] - s->arp[1], c = arp[2] - s->arp[2];
			double d = sqrt(a * a + b * b + c * c);
			if (d > 10.0)
				s->changements_arp++;
		}
		s->has_arp = true;
		memcpy(s->arp, arp, sizeof s->arp);
	}
}

void fl_stats_age(fl_stats *s, double ms)
{
	size_t i = fl_classe(ms);
	if (s->age[i] < UINT32_MAX)
		s->age[i]++;
	s->age_somme_ms += ms;
	s->age_max_ms = fmax(s->age_max_ms, ms);
}

void fl_stats_reconnexion(fl_stats *s, double ms)
{
	s->reconnexions++;
	if (s->nreconnexion_ms < 64)
		s->reconnexion_ms[s->nreconnexion_ms++] = ms;
}

/* Une nouvelle tentative sans trame valide ne remet pas le chronomètre à zéro. */
void fl_service_perdu(fl_stats *s)
{
	s->en_coupure = s->servi;
}

void fl_service_fin(fl_stats *s, int64_t instant_ns)
{
	if (!s->servi)
		return;
	bool ferme = s->en_coupure;
	s->servi = false;
	s->en_coupure = false;
	int64_t duree = instant_ns - s->derniere_trame_ns;
	/* Sans fermeture, la cadence ordinaire ne constitue pas une coupure. */
	if (!ferme && duree <= 10000000000LL)
		return;
	if (duree > 10000000000LL)
		s->coupures_plus_10s++;
	if (duree > s->coupure_max_ns)
		s->coupure_max_ns = duree;
}

void fl_service_trame(fl_stats *s, int64_t instant_ns)
{
	fl_service_fin(s, instant_ns);
	s->derniere_trame_ns = instant_ns;
	s->servi = true;
}

/* ---- JSON ---- */

static void jopt(bool has, double v, mh_buf *o)
{
	if (has)
		mh_json_put_f64(v, o);
	else
		mh_buf_puts(o, "null");
}

static void jkey(const char *k, mh_buf *o)
{
	mh_buf_putc(o, '"');
	mh_buf_puts(o, k);
	mh_buf_puts(o, "\":");
}

static void ju(const char *k, uint64_t v, mh_buf *o)
{
	jkey(k, o);
	mh_buf_putf(o, "%llu,", (unsigned long long)v);
}

static void jf(const char *k, double v, mh_buf *o)
{
	jkey(k, o);
	mh_json_put_f64(v, o);
	mh_buf_putc(o, ',');
}

static void jo(const char *k, bool has, double v, mh_buf *o)
{
	jkey(k, o);
	jopt(has, v, o);
	mh_buf_putc(o, ',');
}

static void js(const char *k, const char *s, size_t n, mh_buf *o)
{
	jkey(k, o);
	mh_json_put_str(s, n, o);
	mh_buf_putc(o, ',');
}

static int u16_cmp(const void *a, const void *b)
{
	uint16_t x = *(const uint16_t *)a, y = *(const uint16_t *)b;
	return x < y ? -1 : x > y;
}

void fl_rover_json(const fl_rover_rapport *r, mh_buf *o)
{
	const fl_stats *st = r->st;
	mh_buf_putc(o, '{');
	ju("id", r->id, o);
	js("groupe", r->groupe, r->groupe_n, o);
	js("scenario", r->scenario, strlen(r->scenario), o);
	js("montage", r->montage, r->montage_n, o);
	ju("graine", r->graine, o);
	jf("lat0", r->lat0, o);
	jf("lon0", r->lon0, o);
	jf("session_s", r->session_s, o);
	jf("duree_reelle_s", r->duree_reelle_s, o);
	jf("temps_simule_s", r->temps_simule_s, o);
	jf("distance_km", r->distance_km, o);
	ju("connexions", r->connexions, o);
	jo("connexion_ms", r->has_connexion_ms, r->connexion_ms, o);
	jo("premier_rtcm_ms", r->has_premier_rtcm_ms, r->premier_rtcm_ms, o);
	ju("octets", r->octets, o);
	jkey("trames", o);
	mh_buf_putc(o, '{');
	{
		/* BTreeMap<u16, u64> : clés numériques triées */
		uint16_t t[32];
		memcpy(t, st->trames_t, st->ntrames * sizeof *t);
		qsort(t, st->ntrames, sizeof *t, u16_cmp);
		for (size_t i = 0; i < st->ntrames; i++) {
			uint64_t n = 0;
			for (size_t j = 0; j < st->ntrames; j++)
				if (st->trames_t[j] == t[i])
					n = st->trames_n[j];
			mh_buf_putf(o, "%s\"%u\":%llu", i ? "," : "", t[i], (unsigned long long)n);
		}
	}
	mh_buf_puts(o, "},");
	ju("crc_faux", r->crc_faux, o);
	jo("age_moyen_ms", r->has_age, r->age_moyen_ms, o);
	jo("age_max_ms", r->has_age, r->age_max_ms, o);
	ju("ages", r->ages, o);
	jkey("stations", o);
	mh_buf_putc(o, '[');
	for (size_t i = 0; i < st->nstations; i++)
		mh_buf_putf(o, "%s%u", i ? "," : "", st->stations[i]);
	mh_buf_puts(o, "],");
	ju("changements_base", r->changements_base, o);
	ju("changements_position_base", r->changements_position_base, o);
	ju("masques", r->masques, o);
	ju("coupures", r->coupures, o);
	ju("coupures_reseau", r->coupures_reseau, o);
	ju("reconnexions", r->reconnexions, o);
	jo("reconnexion_ms_max", r->has_reco_max, r->reconnexion_ms_max, o);
	ju("coupures_plus_10s", st->coupures_plus_10s, o);
	jf("coupure_max_ms", (double)st->coupure_max_ns / 1e6, o);
	ju("gga_envoyees", r->gga_envoyees, o);
	jkey("erreurs", o);
	mh_buf_putc(o, '{');
	{
		/* BTreeMap<String, u32> : clés triées (octets) */
		bool fait[16] = {false};
		for (size_t k = 0; k < st->nerreurs; k++) {
			size_t m = SIZE_MAX;
			for (size_t j = 0; j < st->nerreurs; j++)
				if (!fait[j] && (m == SIZE_MAX || strcmp(st->erreurs_g[j], st->erreurs_g[m]) < 0))
					m = j;
			fait[m] = true;
			if (k)
				mh_buf_putc(o, ',');
			mh_json_put_str(st->erreurs_g[m], strlen(st->erreurs_g[m]), o);
			mh_buf_putf(o, ":%u", st->erreurs_n[m]);
		}
	}
	mh_buf_puts(o, "},");
	jkey("interrompu", o);
	mh_buf_puts(o, r->interrompu ? "true}" : "false}");
}

/* ---- Agrégat ---- */

void fl_agregat_init(fl_agregat *a)
{
	memset(a, 0, sizeof *a);
}

void fl_agregat_free(fl_agregat *a)
{
	free(a->connexion_ms);
	free(a->premier_rtcm_ms);
	free(a->reconnexion_ms);
	free(a->tt);
	free(a->tn);
	for (size_t i = 0; i < a->nerreurs; i++)
		free(a->erreurs[i].cle);
	free(a->erreurs);
	memset(a, 0, sizeof *a);
}

static void pousser(fl_agregat *a, double **v, size_t *n, size_t *cap, double x)
{
	if (*n == *cap) {
		size_t c = *cap ? *cap * 2 : 64;
		double *p = realloc(*v, c * sizeof *p);
		if (!p) {
			a->oom = true;
			return;
		}
		*v = p;
		*cap = c;
	}
	(*v)[(*n)++] = x;
}

static void trame_ajouter(fl_agregat *a, uint16_t t, uint64_t n)
{
	size_t lo = 0, hi = a->ntr;
	while (lo < hi) {
		size_t m = (lo + hi) / 2;
		if (a->tt[m] < t)
			lo = m + 1;
		else
			hi = m;
	}
	if (lo < a->ntr && a->tt[lo] == t) {
		a->tn[lo] += n;
		return;
	}
	if (a->ntr == a->ctr) {
		size_t c = a->ctr ? a->ctr * 2 : 16;
		uint16_t *x = realloc(a->tt, c * sizeof *x);
		if (!x) {
			a->oom = true;
			return;
		}
		a->tt = x;
		uint64_t *y = realloc(a->tn, c * sizeof *y);
		if (!y) {
			a->oom = true;
			return;
		}
		a->tn = y;
		a->ctr = c;
	}
	memmove(a->tt + lo + 1, a->tt + lo, (a->ntr - lo) * sizeof *a->tt);
	memmove(a->tn + lo + 1, a->tn + lo, (a->ntr - lo) * sizeof *a->tn);
	a->tt[lo] = t;
	a->tn[lo] = n;
	a->ntr++;
}

static void erreur_ajouter(fl_agregat *a, const char *g, uint64_t n)
{
	size_t lo = 0, hi = a->nerreurs;
	while (lo < hi) {
		size_t m = (lo + hi) / 2;
		if (strcmp(a->erreurs[m].cle, g) < 0)
			lo = m + 1;
		else
			hi = m;
	}
	if (lo < a->nerreurs && !strcmp(a->erreurs[lo].cle, g)) {
		a->erreurs[lo].n += n;
		return;
	}
	if (a->nerreurs == a->cerreurs) {
		size_t c = a->cerreurs ? a->cerreurs * 2 : 8;
		fl_cle_n *x = realloc(a->erreurs, c * sizeof *x);
		if (!x) {
			a->oom = true;
			return;
		}
		a->erreurs = x;
		a->cerreurs = c;
	}
	char *k = strdup(g);
	if (!k) {
		a->oom = true;
		return;
	}
	memmove(a->erreurs + lo + 1, a->erreurs + lo, (a->nerreurs - lo) * sizeof *a->erreurs);
	a->erreurs[lo] = (fl_cle_n){k, n};
	a->nerreurs++;
}

void fl_agregat_ajouter(fl_agregat *a, const fl_rover_rapport *r)
{
	const fl_stats *st = r->st;
	a->age_init = true;
	a->rovers++;
	if (r->connexions > 0)
		a->connectes++;
	if (!r->has_premier_rtcm_ms)
		a->sans_rtcm++;
	if (r->interrompu)
		a->interrompus++;
	if (r->has_connexion_ms)
		pousser(a, &a->connexion_ms, &a->nconnexion, &a->cconnexion, r->connexion_ms);
	if (r->has_premier_rtcm_ms)
		pousser(a, &a->premier_rtcm_ms, &a->npremier, &a->cpremier, r->premier_rtcm_ms);
	for (size_t i = 0; i < st->nreconnexion_ms; i++)
		pousser(a, &a->reconnexion_ms, &a->nreco, &a->creco, st->reconnexion_ms[i]);
	for (size_t i = 0; i < FL_NB_CLASSES; i++)
		a->age[i] += st->age[i];
	a->age_max_ms = fmax(a->age_max_ms, r->has_age ? r->age_max_ms : 0.0);
	a->octets += r->octets;
	for (size_t i = 0; i < st->ntrames; i++)
		trame_ajouter(a, st->trames_t[i], st->trames_n[i]);
	a->crc_faux += r->crc_faux;
	a->changements_base += r->changements_base;
	a->changements_position_base += r->changements_position_base;
	a->masques += r->masques;
	a->coupures += r->coupures;
	a->coupures_reseau += r->coupures_reseau;
	a->reconnexions += r->reconnexions;
	a->gga += r->gga_envoyees;
	a->distance_km += r->distance_km;
	a->temps_simule_s += r->temps_simule_s;
	for (size_t i = 0; i < st->nerreurs; i++)
		erreur_ajouter(a, st->erreurs_g[i], st->erreurs_n[i]);
}

static void centiles_json(const fl_centiles *c, mh_buf *o)
{
	mh_buf_putf(o, "{\"n\":%llu,\"p50\":", (unsigned long long)c->n);
	jopt(c->has_p50, c->p50, o);
	mh_buf_puts(o, ",\"p95\":");
	jopt(c->has_p95, c->p95, o);
	mh_buf_puts(o, ",\"p99\":");
	jopt(c->has_p99, c->p99, o);
	mh_buf_puts(o, ",\"max\":");
	jopt(c->has_max, c->max, o);
	mh_buf_putc(o, '}');
}

/* Agregat::rapport() : centiles et agrégats (les listes sont triées au passage). */
typedef struct {
	fl_centiles connexion, premier, age, reco;
} agr_centiles;

static agr_centiles agr_calc(fl_agregat *a)
{
	agr_centiles c;
	c.connexion = fl_centiles_exacts(a->connexion_ms, a->nconnexion);
	c.premier = fl_centiles_exacts(a->premier_rtcm_ms, a->npremier);
	c.age = fl_centiles_classes(a->age);
	c.reco = fl_centiles_exacts(a->reconnexion_ms, a->nreco);
	return c;
}

static void agregat_json(fl_agregat *a, mh_buf *o)
{
	agr_centiles c = agr_calc(a);
	mh_buf_putc(o, '{');
	ju("rovers", a->rovers, o);
	ju("connectes", a->connectes, o);
	ju("jamais_connectes", a->rovers - a->connectes, o);
	ju("sans_rtcm", a->sans_rtcm, o);
	ju("interrompus", a->interrompus, o);
	jkey("connexion_ms", o);
	centiles_json(&c.connexion, o);
	mh_buf_putc(o, ',');
	jkey("premier_rtcm_ms", o);
	centiles_json(&c.premier, o);
	mh_buf_putc(o, ',');
	jkey("age_correction_ms", o);
	centiles_json(&c.age, o);
	mh_buf_putc(o, ',');
	jf("age_correction_max_ms", a->age_max_ms, o);
	jkey("reconnexion_ms", o);
	centiles_json(&c.reco, o);
	mh_buf_putc(o, ',');
	ju("octets", a->octets, o);
	jkey("trames", o);
	mh_buf_putc(o, '{');
	for (size_t i = 0; i < a->ntr; i++)
		mh_buf_putf(o, "%s\"%u\":%llu", i ? "," : "", a->tt[i], (unsigned long long)a->tn[i]);
	mh_buf_puts(o, "},");
	ju("crc_faux", a->crc_faux, o);
	ju("changements_base", a->changements_base, o);
	ju("changements_position_base", a->changements_position_base, o);
	ju("masques", a->masques, o);
	ju("coupures", a->coupures, o);
	ju("coupures_reseau", a->coupures_reseau, o);
	ju("reconnexions", a->reconnexions, o);
	ju("gga_envoyees", a->gga, o);
	jf("distance_km", a->distance_km, o);
	jf("heures_simulees", a->temps_simule_s / 3600.0, o);
	jkey("erreurs", o);
	mh_buf_putc(o, '{');
	for (size_t i = 0; i < a->nerreurs; i++) {
		if (i)
			mh_buf_putc(o, ',');
		mh_json_put_str(a->erreurs[i].cle, strlen(a->erreurs[i].cle), o);
		mh_buf_putf(o, ":%llu", (unsigned long long)a->erreurs[i].n);
	}
	mh_buf_puts(o, "}}");
}

int fl_rapport_json(fl_rapport *r, mh_buf *out)
{
	mh_buf o;
	mh_buf_init(&o, 0);
	mh_buf_putc(&o, '{');
	js("caster", r->caster, strlen(r->caster), &o);
	js("debut", r->debut, strlen(r->debut), &o);
	jf("duree_s", r->duree_s, &o);
	jf("echelle_temps", r->echelle_temps, &o);
	js("fin", r->fin, strlen(r->fin), &o);
	jkey("arret_securite", &o);
	if (r->arret_securite)
		mh_json_put_str(r->fin, strlen(r->fin), &o);
	else
		mh_buf_puts(&o, "null");
	mh_buf_putc(&o, ',');
	ju("rovers_prevus", r->rovers_prevus, &o);
	ju("rovers_lances", r->rovers_lances, &o);
	ju("connectes_max", r->connectes_max, &o);
	ju("connectes_a_l_arret", r->connectes_a_l_arret, &o);
	mh_buf_putf(&o, "\"descripteurs\":{\"souple_avant\":%llu,\"souple\":%llu,\"dur\":%llu,\"besoin\":%llu},",
		    (unsigned long long)r->d_souple_avant, (unsigned long long)r->d_souple,
		    (unsigned long long)r->d_dur, (unsigned long long)r->d_besoin);
	mh_buf_puts(&o, "\"simulateur\":{");
	jo("rss_fin_mo", r->has_rss_fin, r->rss_fin_mo, &o);
	jo("rss_max_mo", r->has_rss_max, r->rss_max_mo, &o);
	jo("cpu_s", r->has_cpu_s, r->cpu_s, &o);
	jo("cpu_moyen_pct", r->has_cpu_moyen, r->cpu_moyen_pct, &o);
	jkey("kio_par_rover", &o);
	jopt(r->has_kio, r->kio_par_rover, &o);
	mh_buf_puts(&o, "},");
	jkey("global", &o);
	agregat_json(r->global, &o);
	mh_buf_puts(&o, ",\"scenarios\":{");
	for (size_t i = 0; i < r->nscenarios; i++) {
		if (i)
			mh_buf_putc(&o, ',');
		mh_json_put_str(r->scenarios[i].nom, strlen(r->scenarios[i].nom), &o);
		mh_buf_putc(&o, ':');
		agregat_json(r->scenarios[i].a, &o);
	}
	mh_buf_puts(&o, "},\"paliers\":[");
	for (size_t i = 0; i < r->npaliers; i++) {
		const fl_palier_rapport *p = &r->paliers[i];
		if (i)
			mh_buf_putc(&o, ',');
		mh_buf_putc(&o, '{');
		ju("cible", p->cible, &o);
		ju("lances", p->lances, &o);
		ju("connectes", p->connectes, &o);
		jf("duree_s", p->duree_s, &o);
		jkey("connexion_ms", &o);
		centiles_json(&p->connexion_ms, &o);
		mh_buf_putc(&o, ',');
		jkey("premier_rtcm_ms", &o);
		centiles_json(&p->premier_rtcm_ms, &o);
		mh_buf_putc(&o, ',');
		jkey("age_correction_ms", &o);
		centiles_json(&p->age_correction_ms, &o);
		mh_buf_putc(&o, ',');
		ju("erreurs", p->erreurs, &o);
		jf("octets_par_s", p->octets_par_s, &o);
		jo("cpu_machine_pct", p->has_cpu, p->cpu_machine_pct, &o);
		jo("mem_disponible_pct", p->has_mem, p->mem_disponible_pct, &o);
		jkey("rss_simulateur_mo", &o);
		jopt(p->has_rss, p->rss_simulateur_mo, &o);
		mh_buf_putc(&o, '}');
	}
	mh_buf_puts(&o, "]}");
	int rc = mh_buf_failed(&o) ? -1 : mh_json_text_pretty(o.data, o.len, out);
	mh_buf_free(&o);
	return rc;
}

/* format!("{:.N}") de Rust (NaN, inf). */
static void fixe(double v, int prec, mh_buf *o)
{
	if (isnan(v))
		mh_buf_puts(o, "NaN");
	else if (isinf(v))
		mh_buf_puts(o, v < 0 ? "-inf" : "inf");
	else
		mh_buf_putf(o, "%.*f", prec, v);
}

static void md_ms(const fl_centiles *c, mh_buf *o)
{
	const bool h[3] = {c->has_p50, c->has_p95, c->has_p99};
	const double v[3] = {c->p50, c->p95, c->p99};
	for (int k = 0; k < 3; k++) {
		if (k)
			mh_buf_puts(o, " / ");
		if (h[k])
			fixe(v[k], 0, o);
		else
			mh_buf_puts(o, "–");
	}
}

static void md_f(bool has, double v, const char *u, mh_buf *o)
{
	if (!has) {
		mh_buf_puts(o, "–");
		return;
	}
	fixe(v, 1, o);
	mh_buf_putc(o, ' ');
	mh_buf_puts(o, u);
}

static void md_ligne(const char *nom, fl_agregat *a, mh_buf *o)
{
	agr_centiles c = agr_calc(a);
	uint64_t err = 0;
	for (size_t i = 0; i < a->nerreurs; i++)
		err += a->erreurs[i].n;
	mh_buf_putf(o, "| %s | %llu | %llu | ", nom, (unsigned long long)a->rovers, (unsigned long long)a->connectes);
	md_ms(&c.connexion, o);
	mh_buf_puts(o, " | ");
	md_ms(&c.premier, o);
	mh_buf_puts(o, " | ");
	md_ms(&c.age, o);
	mh_buf_putf(o, " | %llu | %llu (%llu) | %llu | %llu |\n", (unsigned long long)a->changements_base,
		    (unsigned long long)a->coupures, (unsigned long long)a->coupures_reseau,
		    (unsigned long long)a->reconnexions, (unsigned long long)err);
}

void fl_rapport_markdown(fl_rapport *r, mh_buf *s)
{
	mh_buf_puts(s, "# Rapport de flotte simulée\n\n");
	mh_buf_putf(s, "- Caster : `%s` ; début %s ; durée ", r->caster, r->debut);
	fixe(r->duree_s, 0, s);
	mh_buf_puts(s, " s ; temps accéléré ×");
	mh_f64_display(r->echelle_temps, s);
	mh_buf_putf(s, "\n- Fin : %s\n", r->fin);
	mh_buf_putf(s, "- Rovers : %llu prévus, %llu lancés, %llu connectés au plus fort, %llu à l'arrêt\n",
		    (unsigned long long)r->rovers_prevus, (unsigned long long)r->rovers_lances,
		    (unsigned long long)r->connectes_max, (unsigned long long)r->connectes_a_l_arret);
	mh_buf_putf(s, "- Descripteurs : limite %llu (dure %llu), besoin %llu\n", (unsigned long long)r->d_souple,
		    (unsigned long long)r->d_dur, (unsigned long long)r->d_besoin);
	mh_buf_puts(s, "- Simulateur : mémoire max ");
	md_f(r->has_rss_max, r->rss_max_mo, "Mo", s);
	mh_buf_puts(s, ", processeur ");
	md_f(r->has_cpu_s, r->cpu_s, "s", s);
	mh_buf_puts(s, " (");
	md_f(r->has_cpu_moyen, r->cpu_moyen_pct, "%", s);
	mh_buf_puts(s, "), ");
	md_f(r->has_kio, r->kio_par_rover, "Kio", s);
	mh_buf_puts(s, " par rover\n\n");
	mh_buf_puts(s, "Temps en ms, p50 / p95 / p99.\n\n");
	mh_buf_puts(s, "| Scénario | Rovers | Connectés | Connexion | 1re trame | Âge correction | Bascules de base | "
		       "Coupures (réseau) | Reconnexions | Erreurs |\n");
	mh_buf_puts(s, "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
	for (size_t i = 0; i < r->nscenarios; i++)
		md_ligne(r->scenarios[i].nom, r->scenarios[i].a, s);
	md_ligne("**total**", r->global, s);
	if (r->global->nerreurs) {
		mh_buf_puts(s, "\nErreurs : ");
		for (size_t i = 0; i < r->global->nerreurs; i++)
			mh_buf_putf(s, "%s%s %llu", i ? ", " : "", r->global->erreurs[i].cle,
				    (unsigned long long)r->global->erreurs[i].n);
		mh_buf_putc(s, '\n');
	}
	if (r->npaliers) {
		mh_buf_puts(s, "\n## Paliers\n\n| Cible | Connectés | Connexion | 1re trame | Âge correction | Erreurs | "
			       "Processeur machine | Mémoire libre |\n| --- | --- | --- | --- | --- | --- | --- | --- |\n");
		for (size_t i = 0; i < r->npaliers; i++) {
			const fl_palier_rapport *p = &r->paliers[i];
			mh_buf_putf(s, "| %llu | %llu | ", (unsigned long long)p->cible, (unsigned long long)p->connectes);
			md_ms(&p->connexion_ms, s);
			mh_buf_puts(s, " | ");
			md_ms(&p->premier_rtcm_ms, s);
			mh_buf_puts(s, " | ");
			md_ms(&p->age_correction_ms, s);
			mh_buf_putf(s, " | %llu | ", (unsigned long long)p->erreurs);
			md_f(p->has_cpu, p->cpu_machine_pct, "%", s);
			mh_buf_puts(s, " | ");
			md_f(p->has_mem, p->mem_disponible_pct, "%", s);
			mh_buf_puts(s, " |\n");
		}
	}
}

/* ---- garde.rs ---- */

/* Ligne qui commence par `pre` (str::lines()) : début de la ligne, ou nullptr. */
static const char *ligne_avec(const char *t, const char *pre, size_t *len)
{
	size_t pl = strlen(pre);
	const char *p = t;
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t l = nl ? (size_t)(nl - p) : strlen(p);
		if (nl && l > 0 && p[l - 1] == '\r')
			l--;
		if (l >= pl && !memcmp(p, pre, pl)) {
			*len = l;
			return p;
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	return nullptr;
}

/* split_whitespace (blancs Unicode) : mot suivant de [*pos, n). */
static bool mot(const char *s, size_t n, size_t *pos, size_t *ws, size_t *wl)
{
	return mh_next_word(s, n, pos, ws, wl);
}

/* u64::from_str */
static bool u64_de(const char *s, size_t n, uint64_t *out)
{
	size_t i = 0;
	if (n > 0 && s[0] == '+')
		i = 1;
	if (i == n)
		return false;
	uint64_t v = 0;
	for (; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		uint64_t d = (uint64_t)(s[i] - '0');
		if (v > (UINT64_MAX - d) / 10)
			return false;
		v = v * 10 + d;
	}
	*out = v;
	return true;
}

bool fl_lire_proc_stat(const char *t, fl_cpu_stat *out)
{
	size_t l;
	const char *p = ligne_avec(t, "cpu ", &l);
	if (!p)
		return false;
	uint64_t v[8];
	size_t nv = 0, pos = 0, ws, wl, k = 0;
	while (k < 9 && mot(p, l, &pos, &ws, &wl)) {
		if (k > 0) {
			uint64_t x;
			if (u64_de(p + ws, wl, &x))
				v[nv++] = x;
		}
		k++;
	}
	if (nv < 4)
		return false;
	uint64_t tot = 0;
	for (size_t i = 0; i < nv; i++)
		tot += v[i];
	out->total = tot;
	out->inactif = v[3] + (nv > 4 ? v[4] : 0);
	return true;
}

bool fl_lire_champ_kio(const char *t, const char *nom, uint64_t *kio)
{
	size_t l;
	const char *p = ligne_avec(t, nom, &l);
	if (!p)
		return false;
	size_t pos = 0, ws, wl;
	if (!mot(p, l, &pos, &ws, &wl) || !mot(p, l, &pos, &ws, &wl))
		return false;
	return u64_de(p + ws, wl, kio);
}

bool fl_lire_meminfo(const char *t, uint64_t *total, uint64_t *dispo)
{
	return fl_lire_champ_kio(t, "MemTotal:", total) && fl_lire_champ_kio(t, "MemAvailable:", dispo);
}

bool fl_lire_pid_stat(const char *t, uint64_t *tics)
{
	const char *f = strrchr(t, ')');
	if (!f)
		return false;
	const char *a = f + 1;
	size_t n = strlen(a), pos = 0, ws, wl;
	uint64_t u = 0, s = 0;
	for (int k = 0; k <= 12; k++) {
		if (!mot(a, n, &pos, &ws, &wl))
			return false;
		if (k == 11 && !u64_de(a + ws, wl, &u))
			return false;
		if (k == 12 && !u64_de(a + ws, wl, &s))
			return false;
	}
	*tics = u + s;
	return true;
}

void fl_garde_new(fl_garde_etat *g, const fl_garde *cfg, double tics_par_s)
{
	memset(g, 0, sizeof *g);
	g->cfg = *cfg;
	g->tics_par_s = tics_par_s > 0.0 ? tics_par_s : 100.0;
}

void fl_garde_free(fl_garde_etat *g)
{
	free(g->hist_t);
	free(g->hist_p);
	g->hist_t = g->hist_p = nullptr;
}

bool fl_garde_cpu_moyen(const fl_garde_etat *g, double *out)
{
	if (g->hn == 0)
		return false;
	double s = 0;
	for (size_t i = 0; i < g->hn; i++)
		s += g->hist_p[(g->hdeb + i) % g->hcap];
	*out = s / (double)g->hn;
	return true;
}

static void hist_push(fl_garde_etat *g, double t, double p)
{
	if (g->hn == g->hcap) {
		size_t c = g->hcap ? g->hcap * 2 : 64;
		double *a = malloc(c * sizeof *a), *b = malloc(c * sizeof *b);
		if (!a || !b) {
			free(a);
			free(b);
			return;
		}
		for (size_t i = 0; i < g->hn; i++) {
			a[i] = g->hist_t[(g->hdeb + i) % g->hcap];
			b[i] = g->hist_p[(g->hdeb + i) % g->hcap];
		}
		free(g->hist_t);
		free(g->hist_p);
		g->hist_t = a;
		g->hist_p = b;
		g->hdeb = 0;
		g->hcap = c;
	}
	size_t i = (g->hdeb + g->hn) % g->hcap;
	g->hist_t[i] = t;
	g->hist_p[i] = p;
	g->hn++;
}

static uint64_t sat_sub(uint64_t a, uint64_t b)
{
	return a > b ? a - b : 0;
}

bool fl_garde_observer(fl_garde_etat *g, const fl_lecture *l, mh_buf *raison)
{
	double t = l->t_s;
	fl_cpu_stat c;
	if (l->stat && fl_lire_proc_stat(l->stat, &c)) {
		if (g->has_cpu_prec) {
			uint64_t dt = sat_sub(c.total, g->cpu_prec.total);
			if (dt > 0) {
				uint64_t occupe = sat_sub(dt, sat_sub(c.inactif, g->cpu_prec.inactif));
				double pct = 100.0 * (double)occupe / (double)dt;
				g->has_cpu_pct = true;
				g->cpu_pct = pct;
				hist_push(g, t, pct);
				while (g->hn > 0 && g->hist_t[g->hdeb] < t - g->cfg.fenetre_cpu_s) {
					g->hdeb = (g->hdeb + 1) % g->hcap;
					g->hn--;
				}
				if (pct > g->cfg.max_cpu_pct) {
					if (!g->has_cpu_haut) {
						g->has_cpu_haut = true;
						g->cpu_haut_depuis = t;
					}
					double depuis = g->cpu_haut_depuis;
					if (t - depuis >= g->cfg.fenetre_cpu_s) {
						mh_buf_puts(raison, "arrêt de sécurité : processeur de la machine à ");
						fixe(pct, 0, raison);
						mh_buf_puts(raison, " % depuis ");
						fixe(t - depuis, 0, raison);
						mh_buf_puts(raison, " s (seuil ");
						fixe(g->cfg.max_cpu_pct, 0, raison);
						mh_buf_puts(raison, " %)");
						return true;
					}
				} else {
					g->has_cpu_haut = false;
				}
			}
		}
		g->has_cpu_prec = true;
		g->cpu_prec = c;
	}
	uint64_t total, dispo;
	if (l->meminfo && fl_lire_meminfo(l->meminfo, &total, &dispo) && total > 0) {
		double pct = 100.0 * (double)dispo / (double)total;
		g->has_mem = true;
		g->mem_disponible_pct = pct;
		if (pct < g->cfg.min_mem_disponible_pct) {
			mh_buf_puts(raison, "arrêt de sécurité : mémoire disponible à ");
			fixe(pct, 1, raison);
			mh_buf_puts(raison, " % (plancher ");
			fixe(g->cfg.min_mem_disponible_pct, 0, raison);
			mh_buf_puts(raison, " %)");
			return true;
		}
	}
	uint64_t kio;
	if (l->cible_status && fl_lire_champ_kio(l->cible_status, "VmRSS:", &kio)) {
		double mo = (double)kio / 1024.0;
		g->has_rss = true;
		g->cible_rss_mo = mo;
		if (g->cfg.has_rss_max && mo > g->cfg.cible_rss_max_mo) {
			mh_buf_puts(raison, "arrêt de sécurité : le processus surveillé occupe ");
			fixe(mo, 0, raison);
			mh_buf_puts(raison, " Mo (plafond ");
			fixe(g->cfg.cible_rss_max_mo, 0, raison);
			mh_buf_puts(raison, " Mo)");
			return true;
		}
	}
	uint64_t tics;
	if (l->cible_stat && fl_lire_pid_stat(l->cible_stat, &tics)) {
		if (g->has_cible_prec && t > g->cible_prec_t) {
			double pct = 100.0 * (double)sat_sub(tics, g->cible_prec_tics) / g->tics_par_s / (t - g->cible_prec_t);
			g->has_cible_cpu = true;
			g->cible_cpu_pct = pct;
			if (g->cfg.has_cpu_max) {
				double max = g->cfg.cible_cpu_max_pct;
				if (pct > max) {
					if (!g->has_cible_haut) {
						g->has_cible_haut = true;
						g->cible_haut_depuis = t;
					}
					double depuis = g->cible_haut_depuis;
					if (t - depuis >= g->cfg.fenetre_cpu_s) {
						mh_buf_puts(raison, "arrêt de sécurité : le processus surveillé à ");
						fixe(pct, 0, raison);
						mh_buf_puts(raison, " % d'un cœur depuis ");
						fixe(t - depuis, 0, raison);
						mh_buf_puts(raison, " s (seuil ");
						fixe(max, 0, raison);
						mh_buf_puts(raison, " %)");
						return true;
					}
				} else {
					g->has_cible_haut = false;
				}
			}
		}
		g->has_cible_prec = true;
		g->cible_prec_t = t;
		g->cible_prec_tics = tics;
	}
	return false;
}

/* std::fs::read_to_string : texte UTF-8 valide, ou nullptr. */
static char *lire_texte(const char *chemin)
{
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return nullptr;
	size_t n = 0, cap = 4096;
	char *d = malloc(cap + 1);
	while (d) {
		size_t r = fread(d + n, 1, cap - n, f);
		n += r;
		if (r == 0)
			break;
		if (n == cap) {
			char *x = realloc(d, cap * 2 + 1);
			if (!x) {
				free(d);
				d = nullptr;
				break;
			}
			d = x;
			cap *= 2;
		}
	}
	bool err = ferror(f);
	fclose(f);
	if (!d)
		return nullptr;
	d[n] = 0;
	if (err || !mh_utf8_valid(d, n)) {
		free(d);
		return nullptr;
	}
	return d;
}

void fl_lire_proc(double t_s, bool has_pid, uint32_t pid, fl_lecture *l)
{
	memset(l, 0, sizeof *l);
	l->t_s = t_s;
	l->stat = lire_texte("/proc/stat");
	l->meminfo = lire_texte("/proc/meminfo");
	if (has_pid) {
		char p[64];
		snprintf(p, sizeof p, "/proc/%u/stat", pid);
		l->cible_stat = lire_texte(p);
		snprintf(p, sizeof p, "/proc/%u/status", pid);
		l->cible_status = lire_texte(p);
	}
}

void fl_lecture_free(fl_lecture *l)
{
	free(l->stat);
	free(l->meminfo);
	free(l->cible_stat);
	free(l->cible_status);
	memset(l, 0, sizeof *l);
}

bool fl_chercher_pid(const char *nom, size_t n, uint32_t *pid)
{
	DIR *d = opendir("/proc");
	if (!d)
		return false;
	size_t ns, nl;
	mh_trim_unicode(nom, n, &ns, &nl);
	bool trouve = false;
	uint32_t best = 0;
	struct dirent *e;
	while ((e = readdir(d))) {
		uint64_t v;
		if (!u64_de(e->d_name, strlen(e->d_name), &v) || v > UINT32_MAX)
			continue;
		char p[300];
		snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
		char *c = lire_texte(p);
		if (!c)
			continue;
		size_t cs, cl;
		mh_trim_unicode(c, strlen(c), &cs, &cl);
		if (cl == nl && !memcmp(c + cs, nom + ns, nl) && (!trouve || v < best)) {
			trouve = true;
			best = (uint32_t)v;
		}
		free(c);
	}
	closedir(d);
	if (trouve)
		*pid = best;
	return trouve;
}

double fl_tics_par_s(void)
{
	long v = sysconf(_SC_CLK_TCK);
	return v > 0 ? (double)v : 100.0;
}
