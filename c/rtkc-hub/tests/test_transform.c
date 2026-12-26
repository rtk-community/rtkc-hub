/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais des règles du relais (src/transform.c) : les essais de crates/hub/src/transform.rs
 * repris un à un (réécriture, filtrage, décimation ; messages 1021/1026/1023 ; réglages d'essai ;
 * transformation désactivée par défaut ; refus ; validation), plus le passage intact des trames
 * SSR (1057–1068, 1240–1270), IGS 4076 et propriétaires. La comparaison au bit près avec le Rust
 * est faite par tools/compare_transform.py (oracle-transform).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "transform.h"

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_station.h"

#include "mh_common.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

static void parse_ok(const char *json, mh_rules *r)
{
	mh_buf e;
	mh_buf_init(&e, 0);
	int rc = mh_rules_parse(json, strlen(json), r, &e);
	if (rc != 0)
		fprintf(stderr, "règles refusées : %s : %.*s\n", json, (int)e.len, e.data ? e.data : "");
	CHECK(rc == 0);
	mh_buf_free(&e);
}

/* Rules::validate (par les champs, comme le back-office). */
static const char *validate(const char *json, char *buf, size_t bl)
{
	json_t *v = mh_json_parse_serde(json, strlen(json));
	mh_rules_fields x;
	mh_rules_fields_init(&x);
	mh_buf e;
	mh_buf_init(&e, 0);
	const char *r = "lecture refusée";
	if (v && mh_serde_struct_value(v, "Rules", x.ru, MH_RU_N, true, &e) == 0) {
		const char *m = mh_rules_validate(&x, buf, bl);
		if (m && m != buf)
			snprintf(buf, bl, "%s", m);
		r = m ? buf : nullptr;
		mh_rules_fields_free(&x);
	}
	json_decref(v);
	mh_buf_free(&e);
	return r;
}

/* Une réécriture (comme le back-office : champs lus, puis mh_rules_text). Faux si refusée. */
static bool reecrire(const char *json, char *out, size_t cap)
{
	json_t *v = mh_json_parse_serde(json, strlen(json));
	mh_rules_fields x;
	mh_rules_fields_init(&x);
	mh_buf e, t;
	mh_buf_init(&e, 0);
	mh_buf_init(&t, 0);
	bool ok = false;
	if (v && mh_serde_struct_value(v, "Rules", x.ru, MH_RU_N, true, &e) == 0) {
		ok = mh_rules_text(&x, &t) == 0 && t.len < cap;
		if (ok) {
			memcpy(out, t.data, t.len);
			out[t.len] = 0;
		}
		mh_rules_fields_free(&x);
	}
	json_decref(v);
	mh_buf_free(&e);
	mh_buf_free(&t);
	return ok;
}

/*
 * Issue #124 : un nombre de plus de 15 chiffres significatifs peut changer de dernier chiffre
 * quand la règle est réécrite puis relue, parce que le hub lit les nombres comme serde_json sans
 * « float_roundtrip ». Les textes attendus ci-dessous sont ceux du hub Rust, relevés avec
 * oracle-transform (commande « regles », trois passes de suite) : le C doit rendre les mêmes,
 * passe après passe. Premier cas : règle valide, la position bouge de 1e-11 m à la deuxième
 * passe, puis ne bouge plus. Les deux positions hors de la Terre sont refusées : la première
 * oscille entre deux doubles voisins, la graine exacte de #124 change à chacune des trois passes.
 */
static void reecritures_comme_le_rust(void)
{
#define TETE(types) "{\"drop_types\":" types ",\"keep_types\":[],\"min_interval_s\":{},\"position_from_reference\":false,\"rewrite_position\":["
	static const char *const valide[4] = {
		"{\"rewrite_position\":[4627851.1,119640.8609139099603082462,4372993.3]}",
		TETE("[]") "4627851.1,119640.86091390997,4372993.3]}",
		TETE("[]") "4627851.1,119640.86091390996,4372993.3]}",
		TETE("[]") "4627851.1,119640.86091390996,4372993.3]}",
	};
	static const char *const enorme[4] = {
		"{\"rewrite_position\":[22222222222222222222222222222222222222224627851.1,119640.2,4372993.3]}",
		TETE("[]") "2.222222222222222e+46,119640.2,4372993.3]}",
		TETE("[]") "2.2222222222222219e+46,119640.2,4372993.3]}",
		TETE("[]") "2.222222222222222e+46,119640.2,4372993.3]}",
	};
	static const char *const issue124[4] = {
		"{\"rewrite_position\":[2222222222222222222222222222222222222222224627851.1,119640.2,4372993.3],\"drop_types\":[1230]}",
		TETE("[1230]") "2.2222222222222224e+48,119640.2,4372993.3]}",
		TETE("[1230]") "2.2222222222222227e+48,119640.2,4372993.3]}",
		TETE("[1230]") "2.222222222222223e+48,119640.2,4372993.3]}",
	};
#undef TETE
	char t[512], vb[256];
	for (int k = 0; k < 3; k++) {
		CHECK(reecrire(valide[k], t, sizeof t) && !strcmp(t, valide[k + 1]));
		CHECK(reecrire(enorme[k], t, sizeof t) && !strcmp(t, enorme[k + 1]));
		CHECK(reecrire(issue124[k], t, sizeof t) && !strcmp(t, issue124[k + 1]));
	}
	CHECK(validate(valide[0], vb, sizeof vb) == nullptr);
	const char *m = validate(enorme[0], vb, sizeof vb);
	CHECK(m && !strcmp(m, "rewrite_position n'est pas une position ECEF terrestre (m)"));
	m = validate(issue124[0], vb, sizeof vb);
	CHECK(m && !strcmp(m, "rewrite_position n'est pas une position ECEF terrestre (m)"));
	/* nombre lu exactement (15 chiffres au plus) : la réécriture ne bouge jamais */
	CHECK(reecrire("{\"rewrite_position\":[4627851.12345678,119640.123456789,-4372993.3]}", t, sizeof t));
	char u[512];
	CHECK(reecrire(t, u, sizeof u) && !strcmp(t, u));
}

/* Trames d'un tampon (Framer). */
static size_t frames_of(const mh_buf *b, gc_frame *out, size_t max)
{
	gc_framer f;
	gc_framer_init(&f);
	size_t n = 0;
	CHECK(gc_framer_push(&f, (const uint8_t *)(b->data ? b->data : ""), b->len) == GC_OK);
	while (n < max && gc_framer_next_frame(&f, &out[n]) == GC_OK)
		n++;
	gc_framer_free(&f);
	return n;
}

static void framed(const uint8_t *p, size_t n, uint8_t *out, size_t *ol)
{
	CHECK(gc_encode_frame(p, n, out, GC_MAX_FRAME, ol) == GC_OK);
}

static void reecriture_filtrage_decimation(void)
{
	gc_station_position p = {.msg_type = 1005, .station_id = 3, .gps = true, .glonass = true, .galileo = true,
				 .x = 4627851.0, .y = 119640.0, .z = 4372993.0};
	uint8_t pay[32];
	size_t pl;
	CHECK(gc_encode_1005(&p, pay, sizeof pay, &pl) == GC_OK);
	uint8_t f0[GC_MAX_FRAME], f1[GC_MAX_FRAME], f2[GC_MAX_FRAME];
	size_t l0, l1, l2;
	framed(pay, pl, f0, &l0);
	framed((const uint8_t[]){0x4C, 0xE0, 0x00}, 3, f1, &l1); /* 1230 */
	framed((const uint8_t[]){0x40, 0x90, 0x00}, 3, f2, &l2); /* 1033 */
	mh_rules r;
	parse_ok("{\"rewrite_position\":[4627851.1,119640.2,4372993.3],\"drop_types\":[1230],\"min_interval_s\":{\"1033\":30}}",
		 &r);
	char vb[256];
	CHECK(validate("{\"rewrite_position\":[4627851.1,119640.2,4372993.3],\"drop_types\":[1230],\"min_interval_s\":{\"1033\":30}}",
		       vb, sizeof vb) == nullptr);
	mh_transformer t;
	CHECK(mh_transformer_init(&t, &r, nullptr) == 0);
	mh_buf o;
	mh_buf_init(&o, 0);
	CHECK(mh_transformer_apply(&t, f0, l0, 0, &o));
	gc_frame fr[4];
	CHECK(frames_of(&o, fr, 4) == 1);
	size_t off, n;
	gc_frame_payload(fr[0].raw, fr[0].len, &off, &n);
	gc_station_position d;
	CHECK(gc_decode_1005(fr[0].raw + off, n, &d) == GC_OK);
	CHECK(fabs(d.x - 4627851.1) < 1e-4 && fabs(d.z - 4372993.3) < 1e-4);
	CHECK(d.station_id == 3);
	CHECK(!mh_transformer_apply(&t, f1, l1, 0, &o));      /* 1230 supprimé */
	CHECK(mh_transformer_apply(&t, f2, l2, 0, &o));       /* 1033 premier passage */
	CHECK(!mh_transformer_apply(&t, f2, l2, 10000, &o));  /* trop tôt */
	CHECK(mh_transformer_apply(&t, f2, l2, 31000, &o));
	CHECK(t.rewritten == 1 && t.dropped == 2);
	mh_buf_free(&o);
	mh_transformer_free(&t);
	mh_rules_free(&r);
}

/* Grille synthétique N = 48 + 0,5·(lat − 46) (aucune valeur réelle de RAF20). */
static void base(bool geoid, ge_grille_reguliere *g, mh_transfo_base *b)
{
	double vals[121];
	for (int r = 0; r < 11; r++)
		for (int c = 0; c < 11; c++)
			vals[r * 11 + c] = 48.0 + 0.5 * (47.0 - 0.2 * r - 46.0);
	ge_string e = {0};
	CHECK(ge_grille_new(47.0, 4.0, 0.2, 0.2, 11, 11, vals, 121, g, &e) == GC_OK);
	ge_string_free(&e);
	*b = (mh_transfo_base){.frame = GE_FRAME_ITRF2020, .lat = 46.0, .lon = 5.0, .geoid = geoid ? g : nullptr};
}

static void messages_de_transformation(void)
{
	mh_rules r;
	parse_ok("{\"coordinate_transformation\":{\"interval_s\":30,\"projection\":\"CC46\",\"ngf_heights\":true}}", &r);
	ge_grille_reguliere g;
	mh_transfo_base b;
	base(true, &g, &b);
	mh_transformer t;
	CHECK(mh_transformer_init(&t, &r, nullptr) == 0);
	char err[256];
	CHECK(mh_transformer_with_transformation(&t, &b, err, sizeof err) == 0);
	int64_t now = 1794268800000; /* 2026-11-10 */
	mh_buf o;
	mh_buf_init(&o, 0);
	CHECK(mh_transformer_frames(&t, now, &o, err, sizeof err) == 0);
	gc_frame fr[4];
	CHECK(frames_of(&o, fr, 4) == 3);
	CHECK(gc_frame_msg_type(fr[0].raw, fr[0].len) == 1021 && gc_frame_msg_type(fr[1].raw, fr[1].len) == 1026 &&
	      gc_frame_msg_type(fr[2].raw, fr[2].len) == 1023);
	size_t off, n;
	gc_transfo_error te;
	gc_helmert1021 h;
	gc_frame_payload(fr[0].raw, fr[0].len, &off, &n);
	CHECK(gc_decode_1021(fr[0].raw + off, n, &h, &te) == GC_OK);
	CHECK(h.source_name_len == 8 && !memcmp(h.source_name, "ITRF2020", 8));
	CHECK(h.target_name_len == 9 && !memcmp(h.target_name, "RGF93 v2b", 9));
	CHECK(h.height_indicator == 1);
	CHECK(h.dx_m != 0.0 && h.r3_arcsec > 0.0);
	CHECK(fabs(h.validity_lat_deg - 44.0) < 1e-3 && fabs(h.validity_dlon_deg - 8.0) < 1e-9);
	gc_lcc2sp1026 l;
	gc_frame_payload(fr[1].raw, fr[1].len, &off, &n);
	CHECK(gc_decode_1026(fr[1].raw + off, n, &l, &te) == GC_OK);
	CHECK(fabs(l.lat_false_origin_deg - 46.0) < 1e-7 && fabs(l.northing_false_origin_m - 5200000.0) < 1e-6);
	gc_residuals1023 rr;
	gc_frame_payload(fr[2].raw, fr[2].len, &off, &n);
	CHECK(gc_decode_1023(fr[2].raw + off, n, &rr, &te) == GC_OK);
	CHECK(rr.mjd == 61354);
	CHECK(fabs(rr.origin_lat_deg - 46.0) < 1e-9 && fabs(rr.origin_lon_deg - 5.0) < 1e-9);
	CHECK(fabs(rr.spacing_lat_deg - GE_ETENDUE_GRILLE_DEFAUT_DEG / 3.0) < 1e-9);
	double ecart;
	CHECK(mh_transformer_ecart(&t, &ecart) && fabs(ecart - 0.01) < 1e-6);
	CHECK(fabs(rr.mean_dh_m + rr.points[5].dh_m + 48.0) < 0.1);
	mh_buf_reset(&o);
	CHECK(mh_transformer_frames(&t, now + 29000, &o, err, sizeof err) == 0 && o.len == 0);
	CHECK(mh_transformer_frames(&t, now + 30000, &o, err, sizeof err) == 0 && o.len > 0);
	CHECK(t.transfo_sent == 2);
	mh_transformer_free(&t);
	mh_rules_free(&r);
	/* Base déjà en RGF93 : Helmert identité ; sans altitudes : pas de 1023. */
	parse_ok("{\"coordinate_transformation\":{}}", &r);
	b.frame = GE_FRAME_ETRF2000;
	b.geoid = nullptr;
	CHECK(mh_transformer_init(&t, &r, nullptr) == 0);
	CHECK(mh_transformer_with_transformation(&t, &b, err, sizeof err) == 0);
	mh_buf_reset(&o);
	CHECK(mh_transformer_frames(&t, now, &o, err, sizeof err) == 0);
	CHECK(frames_of(&o, fr, 4) == 2);
	gc_frame_payload(fr[0].raw, fr[0].len, &off, &n);
	CHECK(gc_decode_1021(fr[0].raw + off, n, &h, &te) == GC_OK);
	CHECK(h.dx_m == 0.0 && h.r1_arcsec == 0.0 && h.height_indicator == 0);
	mh_transformer_free(&t);
	mh_rules_free(&r);
	mh_buf_free(&o);
	ge_grille_free(&g);
}

static void reglages_d_essai(void)
{
	mh_rules r;
	parse_ok("{\"coordinate_transformation\":{\"ngf_heights\":true,\"height_indicator\":2,\"geoid_sign_reversed\":true,"
		 "\"rotation_convention\":\"position_vector\"}}",
		 &r);
	ge_grille_reguliere g;
	mh_transfo_base b;
	base(true, &g, &b);
	mh_transformer t;
	char err[256];
	CHECK(mh_transformer_init(&t, &r, nullptr) == 0);
	CHECK(mh_transformer_with_transformation(&t, &b, err, sizeof err) == 0);
	mh_buf o;
	mh_buf_init(&o, 0);
	CHECK(mh_transformer_frames(&t, 1794268800000, &o, err, sizeof err) == 0);
	gc_frame fr[4];
	CHECK(frames_of(&o, fr, 4) == 3);
	size_t off, n;
	gc_transfo_error te;
	gc_helmert1021 h;
	gc_frame_payload(fr[0].raw, fr[0].len, &off, &n);
	CHECK(gc_decode_1021(fr[0].raw + off, n, &h, &te) == GC_OK);
	CHECK(h.height_indicator == 2 && h.r3_arcsec < 0.0);
	gc_residuals1023 rr;
	gc_frame_payload(fr[2].raw, fr[2].len, &off, &n);
	CHECK(gc_decode_1023(fr[2].raw + off, n, &rr, &te) == GC_OK);
	CHECK(fabs(rr.mean_dh_m + rr.points[5].dh_m - 48.0) < 0.1);
	mh_buf_free(&o);
	mh_transformer_free(&t);
	mh_rules_free(&r);
	ge_grille_free(&g);
}

static void desactivee_refusee_validation(void)
{
	char vb[256], err[256];
	mh_rules r;
	parse_ok("{\"drop_types\":[1230]}", &r);
	CHECK(!r.has_ct);
	/* Des règles existantes se réécrivent à l'identique (aucun champ nouveau) : to_value, clés triées. */
	json_t *v = mh_json_parse_serde("{\"drop_types\":[1230]}", strlen("{\"drop_types\":[1230]}"));
	mh_rules_fields x;
	mh_rules_fields_init(&x);
	mh_buf e, txt;
	mh_buf_init(&e, 0);
	mh_buf_init(&txt, 0);
	CHECK(v && mh_serde_struct_value(v, "Rules", x.ru, MH_RU_N, true, &e) == 0);
	CHECK(mh_rules_text(&x, &txt) == 0);
	mh_buf_putc(&txt, 0);
	CHECK(!strcmp(txt.data, "{\"drop_types\":[1230],\"keep_types\":[],\"min_interval_s\":{},\"position_from_reference\":false,"
				"\"rewrite_position\":null}"));
	mh_rules_fields_free(&x);
	json_decref(v);
	mh_buf_free(&txt);
	mh_transformer t;
	ge_grille_reguliere g;
	mh_transfo_base b;
	base(true, &g, &b);
	CHECK(mh_transformer_init(&t, &r, nullptr) == 0);
	CHECK(mh_transformer_with_transformation(&t, &b, err, sizeof err) == 0);
	mh_buf o;
	mh_buf_init(&o, 0);
	CHECK(mh_transformer_frames(&t, 0, &o, err, sizeof err) == 0 && o.len == 0 && t.transfo_sent == 0);
	mh_transformer_free(&t);
	mh_rules_free(&r);
	static const char *const refus[][2] = {{"{\"interval_s\":2}", "interval_s"},
					       {"{\"projection\":\"utm31\"}", "projection"},
					       {"{\"rotation_convention\":\"autre\"}", "rotation_convention"},
					       {"{\"grid_extent_deg\":2.0}", "grid_extent_deg"},
					       {"{\"height_indicator\":3}", "height_indicator"}};
	for (size_t k = 0; k < 5; k++) {
		char j[200];
		snprintf(j, sizeof j, "{\"coordinate_transformation\":%s}", refus[k][0]);
		const char *m = validate(j, vb, sizeof vb);
		CHECK(m && strstr(m, refus[k][1]));
	}
	CHECK(mh_rules_parse("{\"coordinate_transformation\":{\"inconnu\":1}}", 41, &r, &e) != 0);
	CHECK(validate("{\"drop_types\":[1021],\"coordinate_transformation\":{}}", vb, sizeof vb) != nullptr);
	/* Altitudes demandées sans grille. */
	parse_ok("{\"coordinate_transformation\":{\"ngf_heights\":true}}", &r);
	b.geoid = nullptr;
	CHECK(mh_transformer_init(&t, &r, nullptr) == 0);
	CHECK(mh_transformer_with_transformation(&t, &b, err, sizeof err) != 0 && strstr(err, "grille"));
	mh_transformer_free(&t);
	mh_rules_free(&r);
	/* validation */
	CHECK(mh_rules_parse("{\"inconnu\":1}", 13, &r, &e) != 0);
	e.len = 0;
	CHECK(validate("{\"rewrite_position\":[1,2,3]}", vb, sizeof vb) != nullptr);
	CHECK(validate("{\"keep_types\":[1005],\"drop_types\":[1006]}", vb, sizeof vb) != nullptr);
	mh_buf_free(&e);
	mh_buf_free(&o);
	ge_grille_free(&g);
}

/* SSR, IGS 4076 et types propriétaires : rendus intacts quand aucune règle ne les cite. */
static void ssr_intact(void)
{
	mh_rules r;
	parse_ok("{\"drop_types\":[1230],\"min_interval_s\":{\"1033\":30},\"rewrite_position\":[4627851.1,119640.2,4372993.3]}",
		 &r);
	mh_transformer t;
	CHECK(mh_transformer_init(&t, &r, nullptr) == 0);
	unsigned types[60];
	size_t nt = 0;
	for (unsigned k = 1057; k <= 1068; k++)
		types[nt++] = k;
	for (unsigned k = 1240; k <= 1270; k++)
		types[nt++] = k;
	types[nt++] = 4076;
	types[nt++] = 4001;
	types[nt++] = 4095;
	int64_t now = 0;
	for (size_t k = 0; k < nt; k++) {
		uint8_t p[40], f[GC_MAX_FRAME];
		for (size_t i = 0; i < sizeof p; i++)
			p[i] = (uint8_t)(i * 37 + k);
		p[0] = (uint8_t)(types[k] >> 4);
		p[1] = (uint8_t)((types[k] & 15) << 4 | (p[1] & 15));
		size_t fl;
		framed(p, sizeof p, f, &fl);
		mh_buf o;
		mh_buf_init(&o, 0);
		CHECK(mh_transformer_apply(&t, f, fl, now += 1000, &o));
		CHECK(o.len == fl && !memcmp(o.data, f, fl));
		mh_buf_free(&o);
	}
	CHECK(t.passed == nt && t.dropped == 0 && t.rewritten == 0);
	mh_transformer_free(&t);
	mh_rules_free(&r);
}

/* Une trame du type demandé (deux octets de charge suffisent) passe-t-elle avec ces règles ? */
static bool type_passe(const char *json, unsigned type)
{
	mh_rules r;
	parse_ok(json, &r);
	mh_transformer t;
	CHECK(mh_transformer_init(&t, &r, nullptr) == 0);
	uint8_t f[GC_MAX_FRAME];
	size_t l;
	framed((const uint8_t[]){(uint8_t)(type >> 4), (uint8_t)(type << 4), 0}, 3, f, &l);
	mh_buf o;
	mh_buf_init(&o, 0);
	bool passe = mh_transformer_apply(&t, f, l, 0, &o);
	mh_buf_free(&o);
	mh_transformer_free(&t);
	mh_rules_free(&r);
	return passe;
}

/* Interrupteurs GLONASS et MSM7 de Vigie (Réseau › Transformations) : règles qu'ils écrivent. */
static void interrupteurs_de_vigie(void)
{
	static const char glo[] =
		"{\"drop_types\":[1009,1010,1011,1012,1020,1081,1082,1083,1084,1085,1086,1087,1230]}";
	CHECK(!type_passe(glo, 1087) && !type_passe(glo, 1230));
	CHECK(type_passe(glo, 1077) && type_passe(glo, 1097) && type_passe(glo, 1127));
	static const char msm7[] = "{\"drop_types\":[1077,1097,1107,1117,1127,1137]}";
	CHECK(!type_passe(msm7, 1077) && type_passe(msm7, 1087) && type_passe(msm7, 1074));
	/* keep_types vide ne filtre rien ; sans type d'observation, la règle est acceptée (flux de position). */
	CHECK(type_passe("{\"keep_types\":[]}", 1077));
	CHECK(type_passe("{\"keep_types\":[1005]}", 1005) && !type_passe("{\"keep_types\":[1005]}", 1077));
	char vb[256];
	CHECK(validate("{\"keep_types\":[1005]}", vb, sizeof vb) == nullptr);
}

static void salves(void)
{
	mh_rules r;
	parse_ok("{\"min_interval_s\":{\"1019\":60,\"1020\":60,\"1042\":60,\"1044\":60,\"1045\":60,\"1046\":60,\"1033\":60}}", &r);
	mh_transformer t;
	CHECK(!mh_transformer_init(&t, &r, nullptr));
	unsigned types[] = {1019, 1020, 1042, 1044, 1045, 1046, 1033};
	for (unsigned k = 0; k < sizeof types / sizeof *types; k++)
		for (unsigned tour = 0; tour < 10; tour++)
			for (unsigned sat = 1; sat <= 8; sat++) {
				unsigned ty = types[k];
				unsigned id = sat << (ty == 1044 ? 8 : 6);
				uint8_t p[64] = {(uint8_t)(ty >> 4), (uint8_t)((ty << 4) | (id >> 8)), (uint8_t)id};
				uint8_t f[GC_MAX_FRAME];
				size_t fl;
				framed(p, sizeof p, f, &fl);
				mh_buf o;
				mh_buf_init(&o, 0);
				bool passe = mh_transformer_apply(&t, f, fl, tour * 30000, &o);
				CHECK(passe == (tour % 2 == 0 && (ty != 1033 || sat == 1)));
				CHECK(!passe || (o.len == fl && !memcmp(o.data, f, fl)));
				mh_buf_free(&o);
			}
	mh_transformer_free(&t);
	mh_rules_free(&r);
}

int main(void)
{
	salves();
	reecriture_filtrage_decimation();
	messages_de_transformation();
	reglages_d_essai();
	desactivee_refusee_validation();
	ssr_intact();
	reecritures_comme_le_rust();
	interrupteurs_de_vigie();
	printf("test_transform : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
