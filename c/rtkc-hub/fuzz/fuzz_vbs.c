/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing des entrées VBS (lot C, vbs.c) ; premier octet : mode.
 *   0 : sortie de vbsd --decide (vbs::parse_decide, UTF-8 valide) puis JSON de la décision ;
 *   1 : champ « generator » d'une ligne STR (receiver_from_generator) et famille ;
 *   2 : corps de PUT /vbs/coordinates relu comme serde_json (Body<Value>), puis chaque entrée de
 *       « sources » contrôlée comme vbs::import_coordinates ;
 *   3 : grille de couverture (coverage_grid) sur des points tirés de l'entrée ;
 *   4 : bloc « vbs: » du caster.yaml (mh_vbs_bloc_caster) : caster.yaml et fragment séparés par
 *       l'octet 0xFF ; réécrire deux fois donne le même fichier, vider puis remettre aussi, et le
 *       texte hors des balises n'est jamais touché.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "json.h"
#include "serde.h"
#include "vbs.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* Première position de `aig` dans h[0..hn) (octets quelconques), ou SIZE_MAX. */
static size_t trouve(const char *h, size_t hn, const char *aig)
{
	size_t an = strlen(aig);
	for (size_t i = 0; h && an <= hn && i <= hn - an; i++)
		if (memcmp(h + i, aig, an) == 0)
			return i;
	return SIZE_MAX;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	int mode = data[0] % 5;
	const char *s = (const char *)data + 1;
	size_t n = size - 1;
	if (mode == 0) {
		if (!mh_utf8_valid(s, n))
			return 0;
		mh_vbs_decision d;
		if (mh_vbs_parse_decide(s, n, &d) != 0)
			abort();
		json_t *j = mh_vbs_decision_json(&d);
		mh_buf o;
		mh_buf_init(&o, 0);
		if (!j || mh_json_dump(j, &o) != 0)
			abort();
		if (strlen(d.raw) > n)
			abort();
		mh_buf_free(&o);
		json_decref(j);
		mh_vbs_decision_free(&d);
	} else if (mode == 1) {
		if (!mh_utf8_valid(s, n))
			return 0;
		mh_buf rec, fw;
		mh_buf_init(&rec, 0);
		mh_buf_init(&fw, 0);
		mh_vbs_receiver_from_generator(s, n, &rec, &fw);
		if (rec.len > n || fw.len > n || !mh_vbs_family(rec.data ? rec.data : "", rec.len))
			abort();
		mh_buf_free(&rec);
		mh_buf_free(&fw);
	} else if (mode == 2) {
		json_t *v = nullptr;
		mh_buf err;
		mh_buf_init(&err, 0);
		if (mh_serde_value(s, n, &v, &err) == 0) {
			const json_t *src = json_is_object(v) ? json_object_get(v, "sources") : nullptr;
			const char *k;
			size_t kl;
			json_t *m;
			if (json_is_object(src))
				json_object_keylen_foreach((json_t *)src, k, kl, m)
				{
					(void)k;
					if (kl > n)
						abort();
					double x, y, z;
					const char *qs, *fs;
					size_t ql, fl;
					if (mh_vbs_source_ok(m, &x, &y, &z, &qs, &ql, &fs, &fl)) {
						double r = sqrt(x * x + y * y + z * z);
						if (!(r >= 6300000.0 && r <= 6400000.0))
							abort();
					}
				}
		}
		json_decref(v);
		mh_buf_free(&err);
	} else {
		/* au plus 8 points, pas de 20 à 275 km, marge de 0 à 255 km */
		if (n < 2)
			return 0;
		double step = 20.0 + (uint8_t)s[0], margin = (uint8_t)s[1];
		double pts[16];
		size_t np = 0;
		for (size_t i = 2; i + 4 <= n && np < 8; i += 4, np++) {
			int16_t la, lo;
			memcpy(&la, s + i, 2);
			memcpy(&lo, s + i + 2, 2);
			pts[2 * np] = la / 400.0;     /* ±82° */
			pts[2 * np + 1] = lo / 200.0; /* ±164° */
		}
		double *g;
		size_t ng;
		if (mh_vbs_coverage_grid(pts, np, step, margin, &g, &ng) == 0) {
			for (size_t i = 0; i < ng; i++)
				if (!(g[2 * i] >= -85.0 && g[2 * i] <= 85.0))
					abort();
			free(g);
		}
	}
	if (mode == 4) {
		const char *sep = memchr(s, 0xFF, n);
		size_t yl = sep ? (size_t)(sep - s) : n;
		const char *f = sep ? sep + 1 : nullptr;
		size_t fl = sep ? n - yl - 1 : 0;
		mh_buf a, b, c;
		mh_buf_init(&a, 0);
		mh_buf_init(&b, 0);
		mh_buf_init(&c, 0);
		int r = mh_vbs_bloc_caster(s, yl, f, fl, "VBS", &a);
		if (r == 0) {
			/* Texte avant la balise de début et après celle de fin inchangé. */
			size_t d = trouve(a.data, a.len, MH_VBS_BLOC_DEBUT "\n");
			if (d == SIZE_MAX || d > yl || memcmp(a.data, s, d) != 0)
				abort();
			if (mh_vbs_bloc_caster(a.data, a.len, f, fl, "VBS", &b) != 0 || b.len != a.len ||
			    memcmp(a.data, b.data, a.len) != 0)
				abort();
			if (mh_vbs_bloc_caster(a.data, a.len, nullptr, 0, "VBS", &b) != 0 ||
			    mh_vbs_bloc_caster(b.data, b.len, f, fl, "VBS", &c) != 0 || c.len != a.len ||
			    memcmp(a.data, c.data, a.len) != 0)
				abort();
		} else if (r == 1 && a.len != 0) {
			abort(); /* balises refusées : rien n'est rempli */
		}
		mh_buf_free(&a);
		mh_buf_free(&b);
		mh_buf_free(&c);
	}
	return 0;
}
