/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Âges des corrections SSR par constellation : voir ssr_ages.h. */
#include "ssr_ages.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_sat.h"

static int cmp_double(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

void mh_ages_resumer(double *v, size_t n, mh_ages_resume *out)
{
	*out = (mh_ages_resume){.n = n};
	if (!n)
		return;
	qsort(v, n, sizeof *v, cmp_double);
	out->mediane = n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
	/* Rang le plus proche : ⌈0,95 n⌉ (de 1 à n), calculé en entiers pour éviter l'arrondi. */
	size_t rang = (95 * n + 99) / 100;
	out->p95 = v[(rang ? rang : 1) - 1];
	out->max = v[n - 1];
}

static json_t *dixieme(double x)
{
	return json_real(round(x * 10.0) / 10.0);
}

static json_t *resume_json(const mh_ages_resume *r)
{
	if (!r->n)
		return json_pack("{s:i,s:n,s:n,s:n}", "n", 0, "median_s", "p95_s", "max_s");
	return json_pack("{s:I,s:o,s:o,s:o}", "n", (json_int_t)r->n, "median_s", dixieme(r->mediane), "p95_s",
			 dixieme(r->p95), "max_s", dixieme(r->max));
}

/* Groupe des satellites retenus par `garde` (constellation, ou toutes si < 0). */
static json_t *groupe(const ge_ssr_store *st, ge_epoch now, double so, double sh, int sys, double *orb,
		      double *hor)
{
	size_t no = 0, nh = 0, sats = 0, ok = 0;
	for (size_t i = 0; i < st->n_sats; i++) {
		const ge_ssr_sat *x = &st->sats[i];
		if (sys >= 0 && (int)x->sat.sys != sys)
			continue;
		if (!x->orbit.has && !x->clock.has)
			continue;
		sats++;
		double ao = 0, ah = 0;
		if (x->orbit.has) {
			ao = ge_epoch_diff(now, x->orbit.s.epoch);
			if (isfinite(ao))
				orb[no++] = ao;
		}
		if (x->clock.has) {
			ah = ge_epoch_diff(now, x->clock.s.epoch);
			if (isfinite(ah))
				hor[nh++] = ah;
		}
		ok += x->orbit.has && x->clock.has && isfinite(ao) && isfinite(ah) && ao <= so && ah <= sh;
	}
	mh_ages_resume ro, rh;
	mh_ages_resumer(orb, no, &ro);
	mh_ages_resumer(hor, nh, &rh);
	return json_pack("{s:I,s:I,s:o,s:o}", "satellites", (json_int_t)sats, "usable", (json_int_t)ok, "orbit",
			 resume_json(&ro), "clock", resume_json(&rh));
}

json_t *mh_ssr_ages_json(const ge_ssr_store *st, ge_epoch now, double so, double sh)
{
	size_t n = st->n_sats ? st->n_sats : 1;
	double *orb = malloc(n * sizeof *orb), *hor = malloc(n * sizeof *hor);
	json_t *doc = nullptr, *cons = json_object();
	if (!orb || !hor || !cons)
		goto out;
	/* Ordre des constellations : celui du codec (G, R, E, S, J, C, I). */
	for (int sys = 0; sys < GC_N_CONSTELLATIONS; sys++) {
		bool present = false;
		for (size_t i = 0; i < st->n_sats && !present; i++)
			present = (int)st->sats[i].sat.sys == sys && (st->sats[i].orbit.has || st->sats[i].clock.has);
		if (!present)
			continue;
		char k[2] = {gc_sys_letter((gc_constellation)sys), 0};
		json_t *g = groupe(st, now, so, sh, sys, orb, hor);
		if (!g || !k[0] || json_object_set_new(cons, k, g) != 0)
			goto out;
	}
	json_t *tot = groupe(st, now, so, sh, -1, orb, hor);
	doc = tot ? json_pack("{s:{s:o,s:o},s:o,s:O}", "thresholds", "orbit_s", dixieme(so), "clock_s", dixieme(sh),
			      "total", tot, "constellations", cons)
		  : nullptr;
out:
	json_decref(cons);
	free(orb);
	free(hor);
	return doc;
}

bool mh_ssr_ages_total(const json_t *doc, size_t *satellites, size_t *exploitables)
{
	const json_t *t = json_object_get(doc, "total");
	const json_t *s = json_object_get(t, "satellites"), *u = json_object_get(t, "usable");
	if (!json_is_integer(s) || !json_is_integer(u) || json_integer_value(s) < 0 ||
	    json_integer_value(u) < 0 || json_integer_value(u) > json_integer_value(s))
		return false;
	*satellites = (size_t)json_integer_value(s);
	*exploitables = (size_t)json_integer_value(u);
	return true;
}

bool mh_ssr_ages_reglage_lire(const char *txt, size_t n, bool *actif)
{
	if (!txt || n == 0 || n > 256 || memchr(txt, '\0', n))
		return false;
	json_t *v = json_loadb(txt, n, JSON_REJECT_DUPLICATES, nullptr);
	json_t *a = json_object_get(v, "enabled");
	bool ok = json_is_boolean(a);
	if (ok)
		*actif = json_is_true(a);
	json_decref(v);
	return ok;
}
