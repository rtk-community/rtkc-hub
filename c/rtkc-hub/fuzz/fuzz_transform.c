/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing des entrées de mh-transform (premier octet : laquelle) :
 *   0  règles d'un relais (jsonb de transform_rules) : lecture comme from_value, validation,
 *      réécriture ; la réécriture d'une règle admise doit se relire, et se réécrire à l'identique
 *      (un nombre à virgule peut bouger de MH_ULP_MAX pas au plus, là seulement où la lecture
 *      de serde_json n'est pas exacte : voir meme_regle) ;
 *   1  flux reçu de la source : découpé en morceaux à des instants tirés des octets, passé au
 *      Framer puis au Transformer (règles choisies par le deuxième octet, dont filtrage,
 *      décimation, réécriture des 1005/1006, messages 1021/1026/1023 avec une grille) ; chaque
 *      sortie doit se relire en trames entières ;
 *   2  grille du géoïde (RTCM_TRANSFO_GEOIDE, texte ou MGRD).
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "transform.h"

#include "gnss_codec/gc_frame.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static const char *const RULES[] = {
	"{}",
	"{\"drop_types\":[1230],\"min_interval_s\":{\"1033\":3,\"1077\":1}}",
	"{\"keep_types\":[1005,1006,1077,4076],\"rewrite_position\":[4627851.1,119640.2,4372993.3]}",
	"{\"position_from_reference\":true,\"coordinate_transformation\":{\"interval_s\":5,\"projection\":\"CC46\",\"ngf_heights\":true}}",
	"{\"coordinate_transformation\":{\"interval_s\":5,\"rotation_convention\":\"position_vector\",\"height_indicator\":2}}",
};

/*
 * Deux réécritures successives d'une même règle (issue #124).
 *
 * Le hub lit les nombres comme serde_json sans « float_roundtrip » (src/json.c, from_parts) :
 * mantisse convertie en double, puis UNE multiplication ou division par une puissance de dix
 * (deux en dessous de 1e-308). Cette lecture est exacte quand la mantisse tient dans 53 bits et
 * que la puissance de dix est elle-même exacte : au plus 15 chiffres significatifs et un exposant
 * décimal entre -22 et 22. Au-delà, elle peut s'écarter du double le plus proche, et un nombre
 * réécrit (forme la plus courte) puis relu peut changer de quelques pas (« ulp »). Le hub Rust
 * fait exactement de même : les deux hubs rendent les mêmes textes, passe après passe
 * (oracle-transform, commande « regles » ; cas épinglés dans tests/test_transform.c).
 *
 * Ce qui est exigé ici, octet pour octet : toute la règle hors nombres à virgule, et tout nombre
 * dont la lecture est exacte. Pour les autres : le même nombre à MH_ULP_MAX pas près, mesuré par
 * strtod (lecture exacte de la libc, indépendante de celle du hub). Borne : trois arrondis d'un
 * demi-pas (mantisse, puissance de dix, opération), quatre sous 1e-308, donc moins de 2 pas
 * d'écart avec la lecture exacte, 4 pour la marge des nombres dénormalisés.
 */
#define MH_ULP_MAX 4

static bool debut_nombre(char c)
{
	return c == '-' || (c >= '0' && c <= '9');
}

static size_t fin_nombre(const char *s, size_t i, size_t n)
{
	while (i < n && (debut_nombre(s[i]) || s[i] == '+' || s[i] == '.' || s[i] == 'e' || s[i] == 'E'))
		i++;
	return i;
}

/* Nombre à virgule (point ou exposant) ; `exacte` : lu sans arrondi intermédiaire par le hub. */
static bool reel(const char *s, size_t n, bool *exacte)
{
	bool r = false, frac = false, sig = false;
	long chiffres = 0, apres = 0, e10 = 0;
	size_t i = 0;
	for (; i < n && s[i] != 'e' && s[i] != 'E'; i++) {
		if (s[i] == '.') {
			r = frac = true;
		} else if (s[i] >= '0' && s[i] <= '9') {
			sig = sig || s[i] != '0';
			chiffres += sig ? 1 : 0;
			apres += frac ? 1 : 0;
		}
	}
	if (i < n) {
		r = true;
		char b[16];
		size_t l = n - i - 1;
		if (l == 0 || l >= sizeof b)
			return *exacte = false, r;
		memcpy(b, s + i + 1, l);
		b[l] = 0;
		e10 = strtol(b, nullptr, 10);
	}
	e10 -= apres;
	*exacte = chiffres <= 15 && e10 >= -22 && e10 <= 22;
	return r;
}

/* nombre de doubles entre a et b (deux voisins : 1), sans débordement quels que soient les signes */
static uint64_t pas_entre(double a, double b)
{
	uint64_t ba, bb;
	memcpy(&ba, &a, sizeof ba);
	memcpy(&bb, &b, sizeof bb);
	uint64_t ma = ba & 0x7fffffffffffffffULL, mb = bb & 0x7fffffffffffffffULL;
	if ((ba >> 63) != (bb >> 63))
		return ma + mb;
	return ma > mb ? ma - mb : mb - ma;
}

static bool meme_regle(const char *a, size_t an, const char *b, size_t bn)
{
	size_t i = 0, j = 0;
	bool chaine = false;
	while (i < an && j < bn) {
		if (chaine || !debut_nombre(a[i])) {
			if (a[i] != b[j])
				return false;
			if (chaine && a[i] == '\\') {
				if (i + 1 >= an || j + 1 >= bn || a[i + 1] != b[j + 1])
					return false;
				i++, j++;
			} else if (a[i] == '"') {
				chaine = !chaine;
			}
			i++, j++;
			continue;
		}
		if (!debut_nombre(b[j]))
			return false;
		size_t ie = fin_nombre(a, i, an), je = fin_nombre(b, j, bn);
		size_t la = ie - i, lb = je - j;
		if (la != lb || memcmp(a + i, b + j, la)) {
			char ta[64], tb[64];
			bool ea, eb;
			if (la >= sizeof ta || lb >= sizeof tb || !reel(a + i, la, &ea) || !reel(b + j, lb, &eb) || ea)
				return false;
			memcpy(ta, a + i, la);
			ta[la] = 0;
			memcpy(tb, b + j, lb);
			tb[lb] = 0;
			double da = strtod(ta, nullptr), db = strtod(tb, nullptr);
			if (!isfinite(da) || !isfinite(db))
				return false;
			if (pas_entre(da, db) > MH_ULP_MAX)
				return false;
		}
		i = ie, j = je;
	}
	return i == an && j == bn;
}

static void rules_case(const char *s, size_t n)
{
	mh_rules r;
	mh_buf e;
	mh_buf_init(&e, 0);
	if (mh_rules_parse(s, n, &r, &e) == 0)
		mh_rules_free(&r);
	json_t *v = mh_json_parse_serde(s, n);
	mh_rules_fields x;
	mh_rules_fields_init(&x);
	if (v && mh_serde_struct_value(v, "Rules", x.ru, MH_RU_N, true, &e) == 0) {
		char vb[256];
		(void)mh_rules_validate(&x, vb, sizeof vb);
		mh_buf t;
		mh_buf_init(&t, 0);
		if (mh_rules_text(&x, &t) == 0) {
			/* la réécriture se relit, et se réécrit à l'identique (meme_regle) */
			json_t *w = mh_json_parse_serde(t.data ? t.data : "", t.len);
			mh_rules_fields y;
			mh_rules_fields_init(&y);
			mh_buf e2, t2;
			mh_buf_init(&e2, 0);
			mh_buf_init(&t2, 0);
			if (!w || mh_serde_struct_value(w, "Rules", y.ru, MH_RU_N, true, &e2) != 0)
				abort();
			if (mh_rules_text(&y, &t2) != 0 || !meme_regle(t.data, t.len, t2.data, t2.len))
				abort();
			mh_rules_fields_free(&y);
			json_decref(w);
			mh_buf_free(&e2);
			mh_buf_free(&t2);
		}
		mh_buf_free(&t);
		mh_rules_fields_free(&x);
	}
	json_decref(v);
	mh_buf_free(&e);
}

static ge_grille_reguliere grid;
static bool grid_ok;

static void stream_case(const uint8_t *d, size_t n)
{
	if (!grid_ok) {
		double vals[61 * 81];
		for (int i = 0; i < 61 * 81; i++)
			vals[i] = 45.0 + 0.01 * (i % 81);
		ge_string e = {0};
		grid_ok = ge_grille_new(52.0, -6.0, 0.2, 0.2, 81, 61, vals, 61 * 81, &grid, &e) == GC_OK;
		ge_string_free(&e);
		if (!grid_ok)
			return;
	}
	if (n < 1)
		return;
	const char *rt = RULES[d[0] % (sizeof RULES / sizeof RULES[0])];
	mh_rules r;
	mh_buf e;
	mh_buf_init(&e, 0);
	if (mh_rules_parse(rt, strlen(rt), &r, &e) != 0)
		abort();
	mh_buf_free(&e);
	mh_transformer t;
	if (mh_transformer_init(&t, &r, (const double[3]){4627851.0, 119640.0, 4372993.0}) != 0) {
		mh_rules_free(&r);
		return;
	}
	mh_transfo_base b = {.frame = (d[0] & 8) ? GE_FRAME_ITRF2020 : GE_FRAME_ETRF2000, .lat = 43.5, .lon = 1.1,
			     .geoid = &grid};
	char err[512];
	if (mh_transformer_with_transformation(&t, &b, err, sizeof err) != 0) {
		/* grille ou base refusée : seul le filtrage tourne */
	}
	gc_framer f;
	gc_framer_init(&f);
	int64_t now = 1794268800000;
	size_t i = 1;
	while (i < n) {
		size_t k = 1 + d[i] % 64;
		now += (int64_t)(d[i] % 7) * 997;
		i++;
		if (k > n - i)
			k = n - i;
		if (gc_framer_push(&f, d + i, k) != GC_OK)
			break;
		i += k;
		mh_buf o;
		mh_buf_init(&o, 0);
		gc_frame fr;
		while (gc_framer_next_frame(&f, &fr) == GC_OK)
			(void)mh_transformer_apply(&t, fr.raw, fr.len, now, &o);
		if (mh_transformer_frames(&t, now, &o, err, sizeof err) != 0) {
			/* hors des champs RTCM : signalé, flux continué */
		}
		/* la sortie se relit en trames entières, sans reste */
		gc_framer g;
		gc_framer_init(&g);
		if (o.len && gc_framer_push(&g, (const uint8_t *)o.data, o.len) == GC_OK) {
			gc_frame x;
			while (gc_framer_next_frame(&g, &x) == GC_OK)
				;
			if (gc_framer_pending(&g) != 0 || g.crc_errors != 0)
				abort();
		}
		gc_framer_free(&g);
		mh_buf_free(&o);
	}
	gc_framer_free(&f);
	mh_transformer_free(&t);
	mh_rules_free(&r);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	switch (data[0] % 3) {
	case 0:
		rules_case((const char *)data + 1, size - 1);
		break;
	case 1:
		stream_case(data + 1, size - 1);
		break;
	default: {
		ge_grille_reguliere g;
		ge_string e = {0};
		if (size > 5 && !memcmp(data + 1, "MGRD", 4)) {
			if (ge_grille_parse_mgrd(data + 1, size - 1, &g, &e) == GC_OK)
				ge_grille_free(&g);
		} else if (ge_grille_parse_texte((const char *)data + 1, size - 1, &g, &e) == GC_OK) {
			ge_grille_free(&g);
		}
		ge_string_free(&e);
	}
	}
	return 0;
}
