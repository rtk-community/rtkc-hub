/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Règles du relais transformateur (crates/hub/src/transform.rs). Voir transform.h.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "transform.h"

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_station.h"
#include "gnss_engine/ge_time.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ lecture et validation */

void mh_rules_fields_init(mh_rules_fields *x)
{
	static const mh_field ct[MH_CT_N] = {
		{.name = "interval_s", .type = MH_T_U32, .dflt = true},
		{.name = "projection", .type = MH_T_STR, .dflt = true},
		{.name = "ngf_heights", .type = MH_T_BOOL, .dflt = true},
		{.name = "rotation_convention", .type = MH_T_OPT_STR, .dflt = true},
		{.name = "system_id", .type = MH_T_U8, .dflt = true},
		{.name = "grid_extent_deg", .type = MH_T_OPT_F64, .dflt = true},
		{.name = "height_indicator", .type = MH_T_OPT_U8, .dflt = true},
		{.name = "geoid_sign_reversed", .type = MH_T_BOOL, .dflt = true}};
	memcpy(x->ct, ct, sizeof ct);
	mh_field ru[MH_RU_N] = {{.name = "rewrite_position", .type = MH_T_OPT_F64X3, .dflt = true},
				{.name = "position_from_reference", .type = MH_T_BOOL, .dflt = true},
				{.name = "keep_types", .type = MH_T_U16SET, .dflt = true},
				{.name = "drop_types", .type = MH_T_U16SET, .dflt = true},
				{.name = "min_interval_s", .type = MH_T_U16U32MAP, .dflt = true},
				{.name = "coordinate_transformation", .type = MH_T_OPT_STRUCT, .dflt = true, .deny = true,
				 .sub = x->ct, .nsub = MH_CT_N, .sub_name = "CoordinateTransformation"}};
	memcpy(x->ru, ru, sizeof ru);
}

void mh_rules_fields_free(mh_rules_fields *x)
{
	mh_fields_free(x->ru, MH_RU_N);
}

static bool set_has(const mh_field *f, unsigned v)
{
	size_t k;
	json_t *e;
	if (!f->present || !f->j)
		return false;
	json_array_foreach(f->j, k, e) if ((unsigned)json_integer_value(e) == v) return true;
	return false;
}

static bool set_empty(const mh_field *f)
{
	return !f->present || !f->j || json_array_size(f->j) == 0;
}

/* CoordinateTransformation::validate (sans le préfixe : le même texte sert aux deux). */
static const char *ct_validate(uint32_t interval, const char *proj, size_t projn, bool has_rot, const char *rot,
			       size_t rotn, bool has_grid, double grid, bool has_height, unsigned height)
{
	ge_projection_france pf;
	if (interval < 5 || interval > 600)
		return "coordinate_transformation.interval_s : entre 5 et 600 s";
	if (ge_projection_france_parse(proj, projn, &pf) != GC_OK)
		return "coordinate_transformation.projection : lambert93 ou cc42 … cc50";
	ge_convention_rotation cv;
	if (has_rot && ge_convention_rotation_parse(rot, rotn, &cv) != GC_OK)
		return "coordinate_transformation.rotation_convention : position_vector ou coordinate_frame";
	if (has_grid && !(grid >= 0.02 && grid <= 0.5))
		return "coordinate_transformation.grid_extent_deg : entre 0,02 et 0,5";
	if (has_height && height > 2)
		return "coordinate_transformation.height_indicator : 0, 1 ou 2";
	return nullptr;
}

const char *mh_rules_validate(const mh_rules_fields *x, char *buf, size_t bl)
{
	const mh_field *ru = x->ru, *ct = x->ct;
	if (ru[MH_RU_REWRITE].present && ru[MH_RU_FROMREF].present && ru[MH_RU_FROMREF].b)
		return "rewrite_position et position_from_reference sont exclusifs";
	if (ru[MH_RU_REWRITE].present) {
		double a = json_real_value(json_array_get(ru[MH_RU_REWRITE].j, 0)),
		       b = json_real_value(json_array_get(ru[MH_RU_REWRITE].j, 1)),
		       c = json_real_value(json_array_get(ru[MH_RU_REWRITE].j, 2));
		double r = sqrt(a * a + b * b + c * c);
		if (!(r >= 6300000.0 && r <= 6400000.0))
			return "rewrite_position n'est pas une position ECEF terrestre (m)";
	}
	if (!set_empty(&ru[MH_RU_KEEP]) && !set_empty(&ru[MH_RU_DROP]))
		return "keep_types et drop_types sont exclusifs";
	if (ru[MH_RU_CT].present) {
		const char *e = ct_validate(
			ct[MH_CT_INTERVAL].present ? (uint32_t)ct[MH_CT_INTERVAL].i : 30,
			ct[MH_CT_PROJ].present ? ct[MH_CT_PROJ].s : "lambert93", ct[MH_CT_PROJ].present ? ct[MH_CT_PROJ].len : 9,
			ct[MH_CT_ROT].present, ct[MH_CT_ROT].s, ct[MH_CT_ROT].len, ct[MH_CT_GRID].present, ct[MH_CT_GRID].d,
			ct[MH_CT_HEIGHT].present, (unsigned)ct[MH_CT_HEIGHT].i);
		if (e)
			return e;
		static const unsigned ts[3] = {1021, 1023, 1026};
		for (int k = 0; k < 3; k++)
			if (set_has(&ru[MH_RU_DROP], ts[k]) || (!set_empty(&ru[MH_RU_KEEP]) && !set_has(&ru[MH_RU_KEEP], ts[k]))) {
				snprintf(buf, bl, "coordinate_transformation : le type %u est filtré par keep_types/drop_types",
					 ts[k]);
				return buf;
			}
	}
	return nullptr;
}

static json_t *jdup(const mh_field *f, json_t *dflt)
{
	if (f->present && f->j) {
		json_decref(dflt);
		return json_deep_copy(f->j);
	}
	return dflt;
}

int mh_rules_text(const mh_rules_fields *x, mh_buf *out)
{
	const mh_field *ru = x->ru, *ct = x->ct;
	json_t *o = json_pack("{s:o,s:b,s:o,s:o,s:o}", "rewrite_position", jdup(&ru[MH_RU_REWRITE], json_null()),
			      "position_from_reference", ru[MH_RU_FROMREF].present && ru[MH_RU_FROMREF].b, "keep_types",
			      jdup(&ru[MH_RU_KEEP], json_array()), "drop_types", jdup(&ru[MH_RU_DROP], json_array()),
			      "min_interval_s", jdup(&ru[MH_RU_MININT], json_object()));
	if (o && ru[MH_RU_CT].present) {
		json_t *c = json_pack(
			"{s:I,s:s%,s:b,s:o,s:I,s:o,s:o,s:b}", "interval_s",
			(json_int_t)(ct[MH_CT_INTERVAL].present ? ct[MH_CT_INTERVAL].i : 30), "projection",
			ct[MH_CT_PROJ].present ? ct[MH_CT_PROJ].s : "lambert93", ct[MH_CT_PROJ].present ? ct[MH_CT_PROJ].len : 9,
			"ngf_heights", ct[MH_CT_NGF].present && ct[MH_CT_NGF].b, "rotation_convention",
			ct[MH_CT_ROT].present ? json_stringn(ct[MH_CT_ROT].s, ct[MH_CT_ROT].len) : json_null(), "system_id",
			(json_int_t)(ct[MH_CT_SYS].present ? ct[MH_CT_SYS].i : 0), "grid_extent_deg",
			ct[MH_CT_GRID].present ? json_real(ct[MH_CT_GRID].d) : json_null(), "height_indicator",
			ct[MH_CT_HEIGHT].present ? json_integer(ct[MH_CT_HEIGHT].i) : json_null(), "geoid_sign_reversed",
			ct[MH_CT_GEOID].present && ct[MH_CT_GEOID].b);
		if (!c || json_object_set_new(o, "coordinate_transformation", c) != 0) {
			json_decref(o);
			o = nullptr;
		}
	}
	int rc = o && mh_json_dump(o, out) == 0 && !mh_buf_failed(out) ? 0 : -1;
	json_decref(o);
	return rc;
}

static uint16_t *set_array(const mh_field *f, size_t *n)
{
	*n = f->present && f->j ? json_array_size(f->j) : 0;
	uint16_t *a = calloc(*n ? *n : 1, sizeof *a);
	for (size_t k = 0; a && k < *n; k++)
		a[k] = (uint16_t)json_integer_value(json_array_get(f->j, k));
	return a;
}

static char *dupn(const char *s, size_t n)
{
	char *d = malloc(n + 1);
	if (d) {
		memcpy(d, s, n);
		d[n] = 0;
	}
	return d;
}

void mh_rules_free(mh_rules *r)
{
	free(r->keep);
	free(r->drop);
	free(r->mi_type);
	free(r->mi_s);
	free(r->ct.projection);
	free(r->ct.rotation);
	*r = (mh_rules){0};
}

int mh_rules_parse(const char *s, size_t n, mh_rules *out, mh_buf *err)
{
	*out = (mh_rules){0};
	mh_buf_reset(err);
	json_t *v = mh_json_parse_serde(s, n);
	if (!v) {
		mh_buf_puts(err, "valeur JSON illisible");
		return -1;
	}
	mh_rules_fields x;
	mh_rules_fields_init(&x);
	int rc = mh_serde_struct_value(v, "Rules", x.ru, MH_RU_N, true, err);
	json_decref(v);
	if (rc != 0)
		return -1;
	const mh_field *ru = x.ru, *ct = x.ct;
	if (ru[MH_RU_REWRITE].present) {
		out->has_rewrite = true;
		for (size_t k = 0; k < 3; k++)
			out->rewrite[k] = json_real_value(json_array_get(ru[MH_RU_REWRITE].j, k));
	}
	out->from_reference = ru[MH_RU_FROMREF].present && ru[MH_RU_FROMREF].b;
	out->keep = set_array(&ru[MH_RU_KEEP], &out->nkeep);
	out->drop = set_array(&ru[MH_RU_DROP], &out->ndrop);
	/* BTreeMap<u16, u32> : clés triées en nombre */
	const json_t *m = ru[MH_RU_MININT].present ? ru[MH_RU_MININT].j : nullptr;
	out->nmi = m ? json_object_size(m) : 0;
	out->mi_type = calloc(out->nmi ? out->nmi : 1, sizeof *out->mi_type);
	out->mi_s = calloc(out->nmi ? out->nmi : 1, sizeof *out->mi_s);
	bool ok = out->keep && out->drop && out->mi_type && out->mi_s;
	if (ok && m) {
		size_t k = 0;
		const char *key;
		json_t *val;
		json_object_foreach((json_t *)m, key, val)
		{
			uint16_t t = (uint16_t)strtoul(key, nullptr, 10);
			size_t j = k;
			while (j > 0 && out->mi_type[j - 1] > t) {
				out->mi_type[j] = out->mi_type[j - 1];
				out->mi_s[j] = out->mi_s[j - 1];
				j--;
			}
			out->mi_type[j] = t;
			out->mi_s[j] = (uint32_t)json_integer_value(val);
			k++;
		}
	}
	if (ok && ru[MH_RU_CT].present) {
		out->has_ct = true;
		out->ct.interval_s = ct[MH_CT_INTERVAL].present ? (uint32_t)ct[MH_CT_INTERVAL].i : 30;
		if (ct[MH_CT_PROJ].present) {
			out->ct.projection = dupn(ct[MH_CT_PROJ].s, ct[MH_CT_PROJ].len);
			out->ct.projection_len = ct[MH_CT_PROJ].len;
		} else {
			out->ct.projection = dupn("lambert93", 9);
			out->ct.projection_len = 9;
		}
		out->ct.ngf_heights = ct[MH_CT_NGF].present && ct[MH_CT_NGF].b;
		if (ct[MH_CT_ROT].present) {
			out->ct.has_rotation = true;
			out->ct.rotation = dupn(ct[MH_CT_ROT].s, ct[MH_CT_ROT].len);
			out->ct.rotation_len = ct[MH_CT_ROT].len;
			ok = out->ct.rotation != nullptr;
		}
		out->ct.system_id = ct[MH_CT_SYS].present ? (uint8_t)ct[MH_CT_SYS].i : 0;
		out->ct.has_grid_extent = ct[MH_CT_GRID].present;
		out->ct.grid_extent_deg = ct[MH_CT_GRID].d;
		out->ct.has_height_indicator = ct[MH_CT_HEIGHT].present;
		out->ct.height_indicator = (uint8_t)ct[MH_CT_HEIGHT].i;
		out->ct.geoid_sign_reversed = ct[MH_CT_GEOID].present && ct[MH_CT_GEOID].b;
		ok = ok && out->ct.projection;
	}
	mh_rules_fields_free(&x);
	if (!ok) {
		mh_rules_free(out);
		mh_buf_puts(err, "out of memory");
		return -1;
	}
	return 0;
}

/* ------------------------------------------------------------------ Transformer */

static bool in_set(const uint16_t *a, size_t n, uint16_t v)
{
	size_t lo = 0, hi = n;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		if (a[mid] == v)
			return true;
		if (a[mid] < v)
			lo = mid + 1;
		else
			hi = mid;
	}
	return false;
}

int mh_transformer_init(mh_transformer *t, const mh_rules *rules, const double *reference)
{
	*t = (mh_transformer){.rules = rules};
	if (rules->from_reference) {
		if (reference) {
			t->has_position = true;
			memcpy(t->position, reference, sizeof t->position);
		}
	} else if (rules->has_rewrite) {
		t->has_position = true;
		memcpy(t->position, rules->rewrite, sizeof t->position);
	}
	t->mi_has = calloc(rules->nmi ? rules->nmi : 1, sizeof *t->mi_has);
	t->mi_last = calloc(rules->nmi ? rules->nmi : 1, sizeof *t->mi_last);
	if (!t->mi_has || !t->mi_last) {
		mh_transformer_free(t);
		return -1;
	}
	return 0;
}

void mh_transformer_hauteur(mh_transformer *t, double hauteur_m)
{
	t->has_hauteur = true;
	t->hauteur_m = hauteur_m;
}

void mh_transformer_free(mh_transformer *t)
{
	free(t->mi_has);
	free(t->mi_last);
	t->mi_has = nullptr;
	t->mi_last = nullptr;
}

/* GeoideInverse : ondulation de signe inversé (réglage d'essai geoid_sign_reversed). */
static int inverse_ondulation(const void *ctx, double lat, double lon, double *n)
{
	const ge_grille_geoide *g = ctx;
	int rc = g->ondulation(g->ctx, lat, lon, n);
	if (rc == GC_OK)
		*n = -*n;
	return rc;
}

/* Message d'une erreur de codage de gnss-codec (Display de TransfoError). */
static void transfo_err(const char *pre, const gc_transfo_error *e, char *err, size_t el)
{
	char m[256];
	gc_transfo_error_format(e, m, sizeof m);
	snprintf(err, el, "%s : %s", pre, m);
}

int mh_transformer_with_transformation(mh_transformer *t, const mh_transfo_base *b, char *err, size_t el)
{
	const mh_rules *r = t->rules;
	if (!r->has_ct)
		return 0;
	/* options.validate() */
	const char *v = ct_validate(r->ct.interval_s, r->ct.projection, r->ct.projection_len, r->ct.has_rotation,
				    r->ct.rotation, r->ct.rotation_len, r->ct.has_grid_extent, r->ct.grid_extent_deg,
				    r->ct.has_height_indicator, r->ct.height_indicator);
	if (v) {
		snprintf(err, el, "%s", v);
		return -1;
	}
	ge_projection_france pf;
	if (ge_projection_france_parse(r->ct.projection, r->ct.projection_len, &pf) != GC_OK) {
		snprintf(err, el, "projection inconnue");
		return -1;
	}
	ge_convention_rotation cv = GE_ROT_ROTATION_REPERE; /* défaut de la norme */
	if (r->ct.has_rotation && ge_convention_rotation_parse(r->ct.rotation, r->ct.rotation_len, &cv) != GC_OK) {
		snprintf(err, el, "coordinate_transformation.rotation_convention : position_vector ou coordinate_frame");
		return -1;
	}
	gc_lcc2sp1026 l;
	ge_projection_france_lcc_1026(pf, r->ct.system_id, &l);
	uint8_t pay[GC_MAX_FRAME];
	size_t pl = 0;
	gc_transfo_error te = {0};
	if (gc_encode_1026(&l, pay, sizeof pay, &pl, &te) != GC_OK) {
		transfo_err("1026", &te, err, el);
		return -1;
	}
	bool has_h = false;
	ge_hauteurs1023 h = {0};
	if (r->ct.ngf_heights) {
		if (!b->geoid) {
			snprintf(err, el, "altitudes NGF demandées mais aucune grille de géoïde (RTCM_TRANSFO_GEOIDE)");
			return -1;
		}
		double e = r->ct.has_grid_extent ? r->ct.grid_extent_deg : GE_ETENDUE_GRILLE_DEFAUT_DEG;
		ge_grille_geoide g = ge_grille_as(b->geoid);
		ge_grille_geoide inv = {inverse_ondulation, &g};
		ge_erreur_grille ge = {0};
		if (ge_residus_1023(r->ct.geoid_sign_reversed ? &inv : &g, b->lat, b->lon, e, e, r->ct.system_id, 0, &h,
				    &ge) != GC_OK) {
			char m[256];
			ge_erreur_grille_format(&ge, m, sizeof m);
			snprintf(err, el, "1023 : %s", m);
			return -1;
		}
		has_h = true;
	}
	t->transfo = true;
	t->e.interval_s = r->ct.interval_s;
	t->e.system_id = r->ct.system_id;
	t->e.has_height_indicator = r->ct.has_height_indicator;
	t->e.height_indicator = r->ct.height_indicator;
	t->e.convention = cv;
	t->e.repere = ge_repere_base_of(b->frame);
	/* Zone de validité : origine à base − 2°, étendue 8° (voir la documentation). */
	t->e.zone = ge_zone_robuste(b->lat, b->lon, GE_MARGE_ZONE_DEG);
	if (gc_encode_frame(pay, pl, t->e.lcc, sizeof t->e.lcc, &t->e.lcc_len) != GC_OK)
		t->e.lcc_len = 0;
	t->e.has_hauteurs = has_h;
	if (has_h) {
		t->e.hauteurs = h.message;
		t->e.has_ecart = true;
		t->e.ecart_grille_m = h.ecart_crete_m;
	}
	t->e.has_dernier = false;
	return 0;
}

bool mh_transformer_ecart(const mh_transformer *t, double *ecart)
{
	if (!t->transfo || !t->e.has_ecart)
		return false;
	*ecart = t->e.ecart_grille_m;
	return true;
}

/* mjd : jour julien modifié d'un instant Unix (ms), borné à u16. */
static uint16_t mjd(int64_t now_ms)
{
	int64_t d = now_ms / 86400000;
	if (now_ms % 86400000 < 0)
		d--; /* div_euclid */
	d += 40587;
	return (uint16_t)(d < 0 ? 0 : d > UINT16_MAX ? UINT16_MAX : d);
}

/* encode_frame d'une charge, ajoutée à out (trame vide si la charge dépasse 1 023 octets). */
static void put_frame(const uint8_t *p, size_t n, mh_buf *out)
{
	uint8_t f[GC_MAX_FRAME + 8];
	size_t fl = 0;
	if (gc_encode_frame(p, n, f, sizeof f, &fl) == GC_OK)
		mh_buf_put(out, f, fl);
}

int mh_transformer_frames(mh_transformer *t, int64_t now_ms, mh_buf *out, char *err, size_t el)
{
	if (!t->transfo)
		return 0;
	if (t->e.has_dernier && now_ms - t->e.dernier_ms < (int64_t)t->e.interval_s * 1000)
		return 0;
	t->e.has_dernier = true;
	t->e.dernier_ms = now_ms;
	double annee = ge_decimal_year(ge_epoch_from_unix_utc((double)now_ms / 1000.0, nullptr));
	gc_helmert1021 h;
	ge_helmert_1021(t->e.repere, annee, t->e.convention, t->e.system_id, t->e.zone, t->e.has_hauteurs, &h);
	if (t->e.has_height_indicator)
		h.height_indicator = t->e.height_indicator;
	uint8_t pay[GC_MAX_FRAME];
	size_t pl = 0;
	gc_transfo_error te = {0};
	if (gc_encode_1021(&h, pay, sizeof pay, &pl, &te) != GC_OK) {
		transfo_err("1021", &te, err, el);
		return -1;
	}
	mh_buf tmp;
	mh_buf_init(&tmp, 0);
	put_frame(pay, pl, &tmp);
	mh_buf_put(&tmp, t->e.lcc, t->e.lcc_len);
	if (t->e.has_hauteurs) {
		t->e.hauteurs.mjd = mjd(now_ms);
		if (gc_encode_1023(&t->e.hauteurs, pay, sizeof pay, &pl, &te) != GC_OK) {
			mh_buf_free(&tmp);
			transfo_err("1023", &te, err, el);
			return -1;
		}
		put_frame(pay, pl, &tmp);
	}
	mh_buf_put(out, tmp.data ? tmp.data : (const char *)"", tmp.len);
	mh_buf_free(&tmp);
	t->transfo_sent++;
	return 0;
}

/* Plus grande hauteur d'une 1006 (DF028 : 16 bits, 0,1 mm). */
#define HAUTEUR_1006_MAX_M 6.5535

/* Réécrit une 1005/1006 (gc_rewrite_1005) ; quand la hauteur d'antenne est connue, une 1006 porte
 * cette hauteur : la garder de la source la contredirait. Une hauteur que la 1006 ne sait pas porter
 * donne une 1005 (même position, sans hauteur), jamais une hauteur tronquée. */
static int reecrire(const mh_transformer *t, const uint8_t *p, size_t n, uint8_t *out, size_t cap, size_t *on)
{
	const double *x = t->position;
	gc_station_position s;
	if (!t->has_hauteur || gc_decode_1005(p, n, &s) != GC_OK || !s.has_antenna_height)
		return gc_rewrite_1005(p, n, x[0], x[1], x[2], out, cap, on);
	s.x = x[0];
	s.y = x[1];
	s.z = x[2];
	s.has_antenna_height = t->hauteur_m >= 0.0 && t->hauteur_m <= HAUTEUR_1006_MAX_M;
	s.antenna_height = t->hauteur_m;
	return gc_encode_1005(&s, out, cap, on);
}

bool mh_transformer_apply(mh_transformer *t, const uint8_t *raw, size_t len, int64_t now_ms, mh_buf *out)
{
	const mh_rules *r = t->rules;
	uint16_t ty = gc_frame_msg_type(raw, len);
	if ((r->nkeep && !in_set(r->keep, r->nkeep, ty)) || in_set(r->drop, r->ndrop, ty)) {
		t->dropped++;
		return false;
	}
	for (size_t k = 0; k < r->nmi; k++) {
		if (r->mi_type[k] != ty)
			continue;
		unsigned sv = 0;
		if (ty == 1019 || ty == 1020 || ty == 1042 || ty == 1044 || ty == 1045 || ty == 1046) {
			size_t off, pl;
			gc_frame_payload(raw, len, &off, &pl);
			if (ty == 1044 && pl >= 2)
				sv = raw[off + 1] & 15u;
			else if (pl >= 3)
				sv = ((raw[off + 1] & 15u) << 2) | (raw[off + 2] >> 6);
		}
		if (t->mi_has[k][sv] && now_ms - t->mi_last[k][sv] < (int64_t)r->mi_s[k] * 1000) {
			t->dropped++;
			return false;
		}
		t->mi_has[k][sv] = true;
		t->mi_last[k][sv] = now_ms;
		break;
	}
	if ((ty == 1005 || ty == 1006) && t->has_position) {
		size_t off, pl;
		gc_frame_payload(raw, len, &off, &pl);
		uint8_t p[GC_MAX_FRAME];
		size_t np = 0;
		if (reecrire(t, raw + off, pl, p, sizeof p, &np) == GC_OK) {
			t->rewritten++;
			t->passed++;
			put_frame(p, np, out);
			return true;
		}
	}
	t->passed++;
	mh_buf_put(out, raw, len);
	return true;
}
