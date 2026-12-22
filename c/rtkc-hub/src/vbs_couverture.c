/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Lecture honnête de la carte de couverture VBS (voir vbs_couverture.h). */
#include "vbs_couverture.h"

#include <math.h>
#include <string.h>

static bool nombre(const json_t *v, double *out)
{
	if (!json_is_number(v))
		return false;
	double d = json_number_value(v);
	if (!isfinite(d))
		return false;
	*out = d;
	return true;
}

const char *mh_vbsc_classe_moteur(const json_t *tuile)
{
	if (json_is_true(json_object_get(tuile, "served")))
		return "vbs";
	double nk;
	const char *r = json_string_value(json_object_get(tuile, "reason"));
	if (nombre(json_object_get(tuile, "nearest_km"), &nk) && nk == 0.0 && r && strstr(r, "no bases"))
		return "out";
	return "near";
}

/* État de vbsd vu par le hub, du plus grave au meilleur. */
static const char *moteur(const json_t *doc, const mh_vbsc_ctx *x)
{
	if (!x->enabled)
		return "disabled";
	if (!x->bin_ok)
		return "missing";
	static const char *const VIVANT[] = {"ready", "synthesizing", "passthrough", "mixed", "degraded",
					     "configuration_pending"};
	for (size_t i = 0; x->runtime_state && i < sizeof VIVANT / sizeof VIVANT[0]; i++)
		if (!strcmp(x->runtime_state, VIVANT[i]))
			return "running";
	json_t *f = json_object_get(doc, "vbsd_feeds");
	if (json_is_integer(f) && json_integer_value(f) > 0)
		return "running";
	return "not_observed";
}

static int compter(json_t *counts, const char *k)
{
	json_t *v = json_object_get(counts, k);
	return json_object_set_new(counts, k, json_integer(json_integer_value(v) + 1));
}

json_t *mh_vbsc_evaluer(const json_t *doc, const mh_vbsc_ctx *x)
{
	json_t *out = json_object(), *tiles = json_array(),
	       *counts = json_pack("{s:i,s:i,s:i}", "vbs", 0, "near", 0, "out", 0);
	if (!out || !tiles || !counts)
		goto mem;
	const json_t *ca = json_object_get(doc, "computed_at");
	double age = NAN;
	bool a = nombre(json_object_get(doc, "age_s"), &age);
	if (a && age < 0)
		age = 0;
	const char *eng = moteur(doc, x);
	bool stale = a && age > x->stale_after_s;
	bool hist = a && (stale || !strcmp(eng, "disabled") || !strcmp(eng, "missing"));
	if (json_object_set_new(out, "computed_at", json_is_string(ca) ? json_string(json_string_value(ca)) : json_null()) ||
	    json_object_set_new(out, "age_s", a ? json_real(round(age)) : json_null()) ||
	    json_object_set_new(out, "stale_after_s", json_real(x->stale_after_s)) ||
	    json_object_set_new(out, "stale", json_boolean(stale)) || json_object_set_new(out, "engine", json_string(eng)) ||
	    json_object_set_new(out, "historical", json_boolean(hist)))
		goto mem;
	const json_t *in = json_object_get(doc, "tiles");
	size_t i;
	const json_t *t;
	json_array_foreach(in, i, t)
	{
		const char *id = json_string_value(json_object_get(t, "tile"));
		const char *em = mh_vbsc_classe_moteur(t);
		const char *st = em;
		const char *why = nullptr;
		json_t *e = json_pack("{s:s?,s:s,s:s,s:s?}", "tile", id, "status", st, "engine_status", em, "why", why);
		if (!e || json_array_append_new(tiles, e) || compter(counts, st))
			goto mem;
	}
	/* json_object_set_new libère la valeur même en cas d'échec. */
	int r1 = json_object_set_new(out, "tiles", tiles);
	int r2 = json_object_set_new(out, "counts", counts);
	tiles = counts = nullptr;
	if (r1 || r2)
		goto mem;
	return out;
mem:
	json_decref(out);
	json_decref(tiles);
	json_decref(counts);
	return nullptr;
}
