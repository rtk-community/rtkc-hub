/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Âges des corrections SSR par constellation (src/ssr_ages.c, propre au hub C) : critère gelé D1
 * de docs/hub-c/ssr-observe-criteres.md (médiane, p95 au rang le plus proche, maximum, satellites
 * exploitables aux seuils du moteur, bornes à 60,0 et 60,1 s, constellation absente, magasin vide),
 * lecture du réglage. De bout en bout : tools/essai_ssr_ages.py.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ssr_ages.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static ge_epoch now;

/* Ajoute un satellite : âge < 0 pour « absent ». */
static void ajouter(ge_ssr_store *st, gc_constellation sys, uint8_t prn, double age_orbite, double age_horloge)
{
	if (st->n_sats == st->cap_sats) {
		st->cap_sats = st->cap_sats ? 2 * st->cap_sats : 8;
		ge_ssr_sat *n = realloc(st->sats, st->cap_sats * sizeof *n);
		if (!n)
			abort();
		st->sats = n;
	}
	ge_ssr_sat *x = &st->sats[st->n_sats++];
	memset(x, 0, sizeof *x);
	x->sat = gc_sat_new(sys, prn);
	if (age_orbite >= 0) {
		x->orbit.has = true;
		x->orbit.s.epoch = ge_epoch_add_secs(now, -age_orbite);
	}
	if (age_horloge >= 0) {
		x->clock.has = true;
		x->clock.s.epoch = ge_epoch_add_secs(now, -age_horloge);
	}
}

static double reel(const json_t *o, const char *a, const char *b, const char *c)
{
	const json_t *v = json_object_get(json_object_get(json_object_get(o, a), b), c);
	return json_is_number(v) ? json_number_value(v) : NAN;
}

static long long entier(const json_t *o, const char *a, const char *b)
{
	const json_t *v = json_object_get(json_object_get(o, a), b);
	return json_is_integer(v) ? json_integer_value(v) : -1;
}

static bool proche(double a, double b)
{
	return fabs(a - b) < 1e-9;
}

static void resume(void)
{
	double v[] = {5, 1, 4, 2, 3};
	mh_ages_resume r;
	mh_ages_resumer(v, 5, &r);
	CHECK(r.n == 5 && proche(r.mediane, 3) && proche(r.p95, 5) && proche(r.max, 5));
	double w[20];
	for (int i = 0; i < 20; i++)
		w[i] = 20 - i;
	mh_ages_resumer(w, 20, &r);
	/* ⌈0,95 × 20⌉ = 19 : 19e valeur. */
	CHECK(r.n == 20 && proche(r.mediane, 10.5) && proche(r.p95, 19) && proche(r.max, 20));
	double u[1] = {7};
	mh_ages_resumer(u, 1, &r);
	CHECK(r.n == 1 && proche(r.mediane, 7) && proche(r.p95, 7) && proche(r.max, 7));
	mh_ages_resumer(nullptr, 0, &r);
	CHECK(r.n == 0 && r.mediane == 0 && r.p95 == 0 && r.max == 0);
}

/* D1 : 20 satellites GPS (horloge 1 à 19 s et 300 s, orbite 10 s) et un satellite avec orbite seule. */
static void critere_d1(void)
{
	ge_ssr_options o;
	ge_ssr_options_default(&o);
	CHECK(o.max_age_orbit_s == 120 && o.max_age_clock_s == 60);
	ge_ssr_store st;
	ge_ssr_store_init(&st, &o);
	for (int i = 1; i <= 19; i++)
		ajouter(&st, GC_GPS, (uint8_t)i, 10, i);
	ajouter(&st, GC_GPS, 20, 10, 300);
	ajouter(&st, GC_GPS, 21, 10, -1);
	json_t *d = mh_ssr_ages_json(&st, now, o.max_age_orbit_s, o.max_age_clock_s);
	CHECK(d != nullptr);
	const json_t *g = json_object_get(json_object_get(d, "constellations"), "G");
	CHECK(entier(json_object_get(d, "constellations"), "G", "satellites") == 21);
	CHECK(entier(json_object_get(d, "constellations"), "G", "usable") == 19);
	CHECK(entier(g, "clock", "n") == 20 && entier(g, "orbit", "n") == 21);
	CHECK(proche(reel(json_object_get(d, "constellations"), "G", "clock", "median_s"), 10.5));
	CHECK(proche(reel(json_object_get(d, "constellations"), "G", "clock", "p95_s"), 19));
	CHECK(proche(reel(json_object_get(d, "constellations"), "G", "clock", "max_s"), 300));
	CHECK(proche(reel(json_object_get(d, "constellations"), "G", "orbit", "median_s"), 10));
	CHECK(json_object_size(json_object_get(d, "constellations")) == 1);
	CHECK(json_object_get(json_object_get(d, "constellations"), "E") == nullptr);
	CHECK(proche(json_number_value(json_object_get(json_object_get(d, "thresholds"), "orbit_s")), 120));
	CHECK(proche(json_number_value(json_object_get(json_object_get(d, "thresholds"), "clock_s")), 60));
	size_t s = 0, u = 0;
	CHECK(mh_ssr_ages_total(d, &s, &u) && s == 21 && u == 19);
	json_decref(d);
	ge_ssr_store_free(&st);
}

/* Bornes : horloge à 60,0 s exploitable, à 60,1 s non ; orbite à 120,0 s oui, 120,1 s non. Deux
 * constellations, total sur l'ensemble. */
static void bornes(void)
{
	ge_ssr_options o;
	ge_ssr_options_default(&o);
	ge_ssr_store st;
	ge_ssr_store_init(&st, &o);
	ajouter(&st, GC_GALILEO, 1, 10, 60.0);
	ajouter(&st, GC_GALILEO, 2, 10, 60.1);
	ajouter(&st, GC_GPS, 3, 120.0, 5);
	ajouter(&st, GC_GPS, 4, 120.1, 5);
	ajouter(&st, GC_GPS, 5, -1, 5);
	json_t *d = mh_ssr_ages_json(&st, now, o.max_age_orbit_s, o.max_age_clock_s);
	const json_t *c = json_object_get(d, "constellations");
	CHECK(entier(c, "E", "satellites") == 2 && entier(c, "E", "usable") == 1);
	CHECK(entier(c, "G", "satellites") == 3 && entier(c, "G", "usable") == 1);
	CHECK(entier(d, "total", "satellites") == 5 && entier(d, "total", "usable") == 2);
	CHECK(proche(reel(c, "E", "clock", "max_s"), 60.1));
	CHECK(proche(reel(d, "total", "orbit", "max_s"), 120.1));
	/* Ordre du codec : G avant E. */
	const char *k = json_object_iter_key(json_object_iter((json_t *)c));
	CHECK(k && !strcmp(k, "G"));
	json_decref(d);
	ge_ssr_store_free(&st);
}

static void vide(void)
{
	ge_ssr_options o;
	ge_ssr_options_default(&o);
	ge_ssr_store st;
	ge_ssr_store_init(&st, &o);
	json_t *d = mh_ssr_ages_json(&st, now, 120, 60);
	CHECK(d && entier(d, "total", "satellites") == 0 && entier(d, "total", "usable") == 0);
	CHECK(json_is_null(json_object_get(json_object_get(json_object_get(d, "total"), "clock"), "median_s")));
	CHECK(json_object_size(json_object_get(d, "constellations")) == 0);
	json_decref(d);
	ge_ssr_store_free(&st);
}

static void reglage(void)
{
	bool a = false;
	CHECK(mh_ssr_ages_reglage_lire("{\"enabled\": true}", 17, &a) && a);
	CHECK(mh_ssr_ages_reglage_lire("{\"enabled\":false}", 17, &a) && !a);
	CHECK(!mh_ssr_ages_reglage_lire("{\"enabled\":1}", 13, &a));
	CHECK(!mh_ssr_ages_reglage_lire("[]", 2, &a));
	CHECK(!mh_ssr_ages_reglage_lire("{\"enabled\":true,\"enabled\":false}", 32, &a));
	CHECK(!mh_ssr_ages_reglage_lire("", 0, &a));
	CHECK(!mh_ssr_ages_reglage_lire("{\"enabled\":tr\0ue}", 17, &a));
}

int main(void)
{
	now = ge_epoch_from_gps(2400, 345600.0);
	resume();
	critere_d1();
	bornes();
	vide();
	reglage();
	printf("test_ssr_ages : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
