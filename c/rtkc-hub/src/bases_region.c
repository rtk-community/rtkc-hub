/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Pays, région et département d'une base (bases_region.h). */
#include <math.h>
#include <string.h>

#include "bases_region.h"

/* Le point traverse-t-il un nombre impair de côtés de l'anneau (tableau de [lon, lat]) ? */
static bool anneau(const json_t *a, double x, double y, bool *ok)
{
	size_t n = json_array_size(a);
	bool dedans = false;
	if (n < 3)
		return false;
	double px = 0, py = 0;
	for (size_t i = 0; i <= n; i++) {
		const json_t *p = json_array_get(a, i % n);
		const json_t *jx = json_array_get(p, 0), *jy = json_array_get(p, 1);
		if (!json_is_number(jx) || !json_is_number(jy)) {
			*ok = false;
			return false;
		}
		double qx = json_number_value(jx), qy = json_number_value(jy);
		if (!isfinite(qx) || !isfinite(qy)) {
			*ok = false;
			return false;
		}
		if (i > 0 && ((py > y) != (qy > y)) && x < (qx - px) * (y - py) / (qy - py) + px)
			dedans = !dedans;
		px = qx, py = qy;
	}
	return dedans;
}

/* Polygone : tableau d'anneaux, le premier extérieur, les suivants des trous. */
static bool polygone(const json_t *pg, double x, double y, bool *ok)
{
	if (!json_is_array(pg))
		return *ok = false;
	bool dedans = false;
	for (size_t i = 0; i < json_array_size(pg); i++) {
		const json_t *a = json_array_get(pg, i);
		if (!json_is_array(a))
			return *ok = false;
		if (anneau(a, x, y, ok))
			dedans = !dedans;
		if (!*ok)
			return false;
	}
	return dedans;
}

bool mh_geo_contient(const json_t *geom, double lon, double lat)
{
	if (!json_is_object(geom) || !isfinite(lon) || !isfinite(lat))
		return false;
	const char *t = json_string_value(json_object_get(geom, "type"));
	const json_t *c = json_object_get(geom, "coordinates");
	bool ok = true;
	if (!t || !json_is_array(c))
		return false;
	if (!strcmp(t, "Polygon"))
		return polygone(c, lon, lat, &ok) && ok;
	if (!strcmp(t, "MultiPolygon")) {
		for (size_t i = 0; i < json_array_size(c); i++) {
			if (polygone(json_array_get(c, i), lon, lat, &ok) && ok)
				return true;
			if (!ok)
				return false;
		}
	}
	return false;
}

const json_t *mh_geo_trouver(const json_t *fc, double lon, double lat)
{
	const json_t *fs = json_object_get(fc, "features");
	for (size_t i = 0; i < json_array_size(fs); i++) {
		const json_t *f = json_array_get(fs, i);
		const json_t *pr = json_object_get(f, "properties");
		if (json_is_object(pr) && mh_geo_contient(json_object_get(f, "geometry"), lon, lat))
			return pr;
	}
	return nullptr;
}

json_t *mh_geo_lire(const char *s, size_t n)
{
	if (!s || n > MH_REGION_GEO_MAX)
		return nullptr;
	json_error_t e;
	json_t *v = json_loadb(s, n, JSON_REJECT_DUPLICATES, &e);
	if (!json_is_object(v) || !json_is_array(json_object_get(v, "features"))) {
		json_decref(v);
		return nullptr;
	}
	return v;
}
