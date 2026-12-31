/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du contrôle qualité (src/qc.c) : les deux essais de crates/hub/src/qc.rs repris
 * (fenetre_complete_et_score, banc_meme_antenne), plus le texte JSON d'une fenêtre. La
 * comparaison au bit près avec le Rust est faite par tools/compare_qc.py (oracle-qc).
 */
#include <jansson.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "json.h"
#include "qc.h"

#include "gnss_codec/gc_bits.h"
#include "gnss_codec/gc_msm.h"
#include "gnss_codec/gc_time.h"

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

static void put_frame(mh_buf *s, const uint8_t *p, size_t n)
{
	uint8_t f[GC_MAX_FRAME];
	size_t fl;
	CHECK(gc_encode_frame(p, n, f, sizeof f, &fl) == GC_OK);
	mh_buf_put(s, f, fl);
}

/* msm() des essais Rust : en-tête MSM, satellites et signaux, masque de cellules plein. */
static void msm(mh_buf *s, uint16_t type, uint32_t epoch, const uint8_t *sats, size_t ns, const uint8_t *sigs,
		size_t ng)
{
	uint8_t b[1023] = {0};
	gc_bitwriter w;
	gc_bw_init(&w, b, sizeof b);
	gc_bw_u(&w, type, 12);
	gc_bw_u(&w, 1, 12);
	gc_bw_u(&w, epoch, 30);
	gc_bw_u(&w, 0, 1 + 3 + 7 + 2 + 2 + 1 + 3);
	uint64_t sm = 0, gm = 0;
	for (size_t i = 0; i < ns; i++)
		sm |= 1ull << (64 - sats[i]);
	for (size_t i = 0; i < ng; i++)
		gm |= 1ull << (32 - sigs[i]);
	gc_bw_u(&w, sm, 64);
	gc_bw_u(&w, gm, 32);
	size_t n = ns * ng;
	gc_bw_u(&w, (1ull << n) - 1, n);
	/* MSM7 complet, distances entières valides et cellules non réservées. */
	for (size_t i = 0; i < ns; i++)
		gc_bw_u(&w, 70, 8);
	for (size_t i = 0; i < ns * 28 + n * 80; i++)
		gc_bw_u(&w, 0, 1);
	CHECK(!w.overflow);
	put_frame(s, b, gc_bw_len_bytes(&w));
}

static void fenetre_complete_et_score(void)
{
	int64_t now = 1793437200000;
	uint32_t tow = (uint32_t)gc_gps_tow_ms(now);
	gc_station_position refp = {.msg_type = 1006, .station_id = 1, .gps = true, .galileo = true, .x = 4627851.7652,
				    .y = 119640.0711, .z = 4372993.5263, .has_antenna_height = true};
	gc_ecef ref = {refp.x, refp.y, refp.z + 0.01};
	static mh_qc_analyzer a;
	mh_qc_init(&a, "STN", &ref);
	mh_buf s;
	mh_buf_init(&s, 0);
	uint8_t p[256];
	size_t pl;
	CHECK(gc_encode_1005(&refp, p, sizeof p, &pl) == GC_OK);
	put_frame(&s, p, pl);
	gc_receiver_info ri = {0};
	gc_rtcm_str_set(&ri.receiver, "SEPT MOSAIC-X5", 14);
	CHECK(gc_encode_1033(&ri, p, sizeof p, &pl) == GC_OK);
	put_frame(&s, p, pl);
	put_frame(&s, (const uint8_t[]){0x3F, 0xE0, 0x00}, 3); /* 1022 : ignoré */
	put_frame(&s, (const uint8_t[]){0x41, 0x60, 0x00}, 3); /* 1046 éphémérides Galileo */
	msm(&s, 1077, tow - 400, (const uint8_t[]){1, 3, 7, 8, 11, 14, 17, 19, 22, 30}, 10, (const uint8_t[]){2, 16, 22}, 3);
	msm(&s, 1097, tow - 600, (const uint8_t[]){2, 4, 5, 9, 11, 12, 24, 26, 31, 33, 34, 36, 3, 7}, 14,
	    (const uint8_t[]){2, 14, 22}, 3);
	CHECK(mh_qc_push(&a, (const uint8_t *)s.data, s.len, now) == 6);
	mh_qc_window w;
	CHECK(mh_qc_close_window(&a, 10, now, &w) == 0);
	CHECK(w.frames == 6);
	mh_buf_putc(&w.sats, 0);
	mh_buf_putc(&w.bands, 0);
	CHECK(!strcmp(w.sats.data, "{\"E\":14,\"G\":10}"));
	CHECK(strstr(w.bands.data, "\"E\":[\"E1\",\"E5a\",\"E5b\"]") != nullptr);
	CHECK(w.has_latency && fabs(w.latency_ms_avg - 500.0) < 1.0);
	CHECK(w.has_1005 && w.has_1033 && w.has_eph);
	CHECK(w.recu_position_ms == now && w.position.msg_type == 1006); /* 1006 seule */
	CHECK(w.has_pos_dev && fabs(w.pos_dev_m - 0.01) < 1e-3);
	/* 30 + 15 + 20 (sans GLONASS, 1230 non exigé) + 15 + 10 + 10 = 100 */
	CHECK(w.score == 100);
	/* Octets par type (propre au hub C, collecte « rtcm ») : trames entières, mêmes types que
	 * msg_counts, somme = octets reçus ; absents du JSON de la fenêtre comparé au Rust. */
	{
		json_error_t je;
		json_t *ob = json_loadb(w.msg_bytes.data, w.msg_bytes.len, 0, &je);
		json_t *oc = json_loadb(w.msg_counts.data, w.msg_counts.len, 0, &je);
		CHECK(json_is_object(ob) && json_is_object(oc) && json_object_size(ob) == json_object_size(oc));
		json_int_t tot = 0;
		const char *k;
		json_t *x;
		json_object_foreach(ob, k, x)
		{
			CHECK(json_object_get(oc, k) != nullptr);
			tot += json_integer_value(x);
		}
		CHECK(tot == (json_int_t)s.len && (uint64_t)tot == w.bytes);
		CHECK(json_integer_value(json_object_get(ob, "1022")) == 9 && json_integer_value(json_object_get(ob, "1046")) == 9);
		json_decref(ob);
		json_decref(oc);
		mh_buf_putc(&w.json, 0);
		CHECK(strstr(w.json.data, "msg_bytes") == nullptr);
	}
	mh_qc_window_free(&w);
	/* Fenêtre suivante sans données : disponibilité perdue, compteurs remis à zéro. */
	CHECK(mh_qc_close_window(&a, 10, now + 10000, &w) == 0);
	CHECK(w.frames == 0 && w.score <= 70);
	CHECK(w.msg_bytes.len == 2 && !memcmp(w.msg_bytes.data, "{}", 2));
	mh_buf_putc(&w.json, 0);
	CHECK(!strncmp(w.json.data, "{\"mountpoint\":\"STN\",\"window_s\":10,\"bytes\":0,\"frames\":0,", 54));
	mh_qc_window_free(&w);
	/* Deux positions corrigées, puis une 1006 : garder le dernier point reçu. */
	for (int k = 0; k < 3; k++) {
		refp.msg_type = k == 2 ? 1006 : 1005;
		refp.has_antenna_height = k == 2;
		refp.x += 1;
		mh_buf_reset(&s);
		CHECK(gc_encode_1005(&refp, p, sizeof p, &pl) == GC_OK);
		put_frame(&s, p, pl);
		CHECK(mh_qc_push(&a, (const uint8_t *)s.data, s.len, now + 11000 + k) == 1);
	}
	CHECK(mh_qc_close_window(&a, 10, now + 20000, &w) == 0);
	CHECK(w.recu_position_ms == now + 11002 && w.position.msg_type == 1006);
	CHECK(fabs(w.position.x - refp.x) < 0.001);
	mh_qc_window_free(&w);
	/* L'ordre inverse doit aussi retenir le point le plus récent. */
	for (int k = 0; k < 2; k++) {
		refp.msg_type = k ? 1005 : 1006;
		refp.has_antenna_height = !k;
		refp.x += 1;
		mh_buf_reset(&s);
		CHECK(gc_encode_1005(&refp, p, sizeof p, &pl) == GC_OK);
		put_frame(&s, p, pl);
		CHECK(mh_qc_push(&a, (const uint8_t *)s.data, s.len, now + 21000 + k) == 1);
	}
	CHECK(mh_qc_close_window(&a, 10, now + 30000, &w) == 0);
	CHECK(w.recu_position_ms == now + 21001 && w.position.msg_type == 1005);
	CHECK(fabs(w.position.x - refp.x) < 0.001);
	mh_qc_window_free(&w);
	CHECK(mh_qc_close_window(&a, 10, now + 40000, &w) == 0 && w.recu_position_ms == 0);
	mh_qc_window_free(&w);
	mh_buf_free(&s);
	mh_qc_free(&a);
}

static void banc_meme_antenne(void)
{
	gc_station_position p[3];
	double dz[3] = {0.0, 0.0, 0.08};
	for (int i = 0; i < 3; i++)
		p[i] = (gc_station_position){.msg_type = 1005, .station_id = 1, .gps = true, .glonass = true, .galileo = true,
					    .x = 4627851.0, .y = 119640.0, .z = 4372993.0 + dz[i]};
	mh_bench_input m[4] = {{"STN", 95, 30, &p[0], nullptr, 0},
			       {"STN2", 90, 28, &p[1], nullptr, 0},
			       {"STN3", 80, 25, &p[2], nullptr, 0},
			       {"STN4", -1, 0, nullptr, nullptr, 0}};
	double e[4], n[4], u[4];
	bool h[4];
	mh_buf out;
	mh_buf_init(&out, 0);
	mh_qc_compare_bench(m, 4, &out, e, n, u, h);
	/* Écart de 8 cm en Z ECEF, moyenne à 2,7 cm : STN3 est à 5,3 cm du centre du banc. */
	double d = sqrt(e[2] * e[2] + n[2] * n[2] + u[2] * u[2]);
	CHECK(fabs(d - 0.0533) < 1e-3);
	CHECK(u[0] < 0.0);
	CHECK(!h[3]);
	mh_buf_putc(&out, 0);
	CHECK(strstr(out.data, "{\"mountpoint\":\"STN4\",\"score\":null,\"sats\":0,\"east_m\":null,\"north_m\":null,\"up_m\":null,"
			       "\"antenna_height_m\":null,\"receiver\":null}") != nullptr);
	mh_buf_free(&out);
}

static void niveaux_msm(void)
{
	/* Tailles en octets, pour un satellite, un signal et une cellule active. */
	static const size_t tailles[] = {0, 25, 26, 28, 30, 34, 32, 36};
	for (unsigned niveau = 1; niveau <= 7; niveau++) {
		uint8_t b[37] = {0};
		gc_bitwriter w;
		gc_bw_init(&w, b, sizeof b);
		gc_bw_u(&w, 1070 + niveau, 12);
		gc_bw_u(&w, 42, 12);
		gc_bw_u(&w, 0, 49);
		gc_bw_u(&w, 1, 64);
		gc_bw_u(&w, 1, 32);
		gc_bw_u(&w, 1, 1);
		gc_msm_header h;
		size_t n = tailles[niveau];
		CHECK(gc_msm_observations(b, n, &h) == GC_OK);
		CHECK(h.level == niveau && h.cells == 1 && h.satellites[0] == 64 && h.signals[0] == 32);
		CHECK(gc_msm_observations(b, n - 1, &h) == GC_NONE);
		/* Un octet de bourrage en trop ne change pas les mesures. */
		CHECK(gc_msm_observations(b, n + 1, &h) == GC_OK);
		CHECK(h.level == niveau && h.cells == 1 && h.satellites[0] == 64 && h.signals[0] == 32);
		/* Valeurs réservées des mesures fines, sans invalider la distance entière. */
		gc_bw_u(&w, 0, niveau < 4 ? 10 : (niveau == 4 || niveau == 6 ? 18 : 36));
		if (niveau != 2)
			gc_bw_u(&w, niveau >= 6 ? 524288 : 16384, niveau >= 6 ? 20 : 15);
		if (niveau != 1)
			gc_bw_u(&w, niveau >= 6 ? 8388608 : 2097152, niveau >= 6 ? 24 : 22);
		CHECK(!w.overflow && gc_msm_observations(b, n, &h) == GC_NONE);
	}
}

/* Trames réellement décodées par le lecteur, et non appels directs au témoin. */
static void observation(mh_qc_analyzer *a, int type, int64_t date, int64_t arrivee, bool suite, bool vide)
{
	uint8_t b[64] = {0};
	gc_bitwriter w;
	gc_bw_init(&w, b, sizeof b);
	gc_bw_u(&w, (unsigned)type, 12);
	gc_bw_u(&w, 23, 12);
	bool glo = (type >= 1009 && type <= 1012) || type == 1087;
	int64_t t = glo ? (date + 10800000) % 86400000 : gc_gps_tow_ms(date);
	if (type == 1087)
		t += ((date / 86400000 + 4) % 7) << 27;
	gc_bw_u(&w, (uint64_t)t, glo && type < 1013 ? 27 : 30);
	gc_bw_bool(&w, suite);
	size_t bits;
	if (type < 1013) {
		static const size_t taille[] = {58, 74, 101, 125, 64, 79, 107, 130};
		gc_bw_u(&w, 1, 5);
		gc_bw_u(&w, 0, 4);
		gc_bw_u(&w, 1, 6);
		bits = (glo ? 61u : 64u) + taille[type - (glo ? 1005 : 1001)];
	} else {
		gc_bw_u(&w, 0, 18);
		gc_bw_u(&w, 1ULL << 63, 64);
		gc_bw_u(&w, 1ULL << 31, 32);
		gc_bw_bool(&w, !vide);
		bits = 170 + 36 + (vide ? 0u : 80u);
	}
	mh_buf s;
	mh_buf_init(&s, 0);
	put_frame(&s, b, (bits + 7) / 8);
	CHECK(mh_qc_push(a, (const uint8_t *)s.data, s.len, arrivee) == 1);
	mh_buf_free(&s);
}

static void continuite(void)
{
	static mh_qc_analyzer a;
	const int types[] = {1001, 1002, 1003, 1004, 1009, 1010, 1011, 1012, 1077, 1077, 1077};
	for (unsigned cas = 0; cas < sizeof types / sizeof types[0]; cas++) {
		mh_qc_init(&a, "OBS", nullptr);
		for (int fen = 0; fen < 3; fen++) {
			int64_t debut = 1793437200000 + fen * 10000;
			for (int i = 0; i < 10; i++) {
				if (fen == 1 && i == 3)
					continue;
				int64_t now = debut + i * 1000;
				int64_t t = fen == 2 ? debut - 1000 : now;
				observation(&a, types[cas], t, now + 50, cas >= 9, false);
				if (cas == 10)
					observation(&a, 1087, t, now + 50, false, true);
			}
			mh_qc_window w;
			CHECK(!mh_qc_close_window(&a, 10, debut + 10000, &w));
			CHECK(strstr(w.temoin, fen == 0 ? "\"ok\"" : fen == 1 ? "\"pertes\"" : "\"fige\""));
			CHECK(strstr(w.temoin, fen == 0 ? "\"recues\":10" : fen == 1 ? "\"lacunes\":1" : "\"recues\":0"));
			mh_qc_window_free(&w);
		}
		mh_qc_free(&a);
	}
}

/* Base à 30 s et trois constellations : la suite d'une époque arrive 1,5 s plus tard,
 * dans la fenêtre d'après. Ce n'est ni une répétition ni un flux figé. */
static void suite_en_retard(void)
{
	static mh_qc_analyzer a;
	mh_qc_init(&a, "OBS", nullptr);
	for (int k = 0; k < 8; k++) {
		int64_t t = 1793437200000 + k * 30000;
		mh_qc_window w;
		observation(&a, 1077, t, t + 100, true, false);
		CHECK(!mh_qc_close_window(&a, 10, t + 400, &w));
		mh_qc_window_free(&w);
		observation(&a, 1087, t, t + 1600, true, false);
		observation(&a, 1097, t, t + 1605, false, false);
		CHECK(!mh_qc_close_window(&a, 10, t + 10400, &w));
		CHECK(strstr(w.temoin, "\"repetitions\":0") && !strstr(w.temoin, "\"fige\""));
		CHECK(k < 4 || strstr(w.temoin, "\"attente\""));
		mh_qc_window_free(&w);
	}
	mh_qc_free(&a);
}

/* Une mesure réservée sur deux, ou un octet de bourrage : l'époque compte quand même pour le témoin. */
static void continuite_partielle(void)
{
	static mh_qc_analyzer a;
	for (int cas = 0; cas < 3; cas++) {
		bool reserve = cas == 1, bourrage = cas == 2;
		mh_qc_init(&a, "OBS", nullptr);
		int64_t debut = 1793437200000;
		for (int i = 0; i < 10; i++) {
			int64_t t = debut + i * 1000;
			uint8_t b[64] = {0};
			gc_bitwriter w;
			gc_bw_init(&w, b, sizeof b);
			gc_bw_u(&w, 1077, 12);
			gc_bw_u(&w, 23, 12);
			gc_bw_u(&w, (uint64_t)gc_gps_tow_ms(t), 30);
			gc_bw_u(&w, 0, 19);
			gc_bw_u(&w, 3ULL << 62, 64);
			gc_bw_u(&w, 1ULL << 31, 32);
			gc_bw_u(&w, 3, 2);
			gc_bw_u(&w, 0, 36);
			gc_bw_u(&w, 0, 36);
			gc_bw_u(&w, 0, 20);
			gc_bw_u(&w, reserve ? 524288 : 0, 20);
			gc_bw_u(&w, 0, 24);
			gc_bw_u(&w, reserve ? 8388608 : 0, 24);
			gc_bw_u(&w, 0, 36);
			gc_bw_u(&w, 0, 36);
			CHECK(!w.overflow);
			mh_buf s;
			mh_buf_init(&s, 0);
			put_frame(&s, b, gc_bw_len_bytes(&w) + (bourrage ? 1u : 0u));
			CHECK(mh_qc_push(&a, (const uint8_t *)s.data, s.len, t + 50) == 1);
			mh_buf_free(&s);
		}
		mh_qc_window f;
		CHECK(!mh_qc_close_window(&a, 10, debut + 10000, &f));
		CHECK(strstr(f.temoin, "\"ok\"") && strstr(f.temoin, "\"recues\":10"));
		mh_qc_window_free(&f);
		mh_qc_free(&a);
	}
	/* Un message final vide ferme l'époque ; celui d'une autre date ne ferme rien. */
	mh_qc_init(&a, "OBS", nullptr);
	int64_t t = 1793437200000;
	observation(&a, 1077, t, t + 50, true, false);
	CHECK(a.temoin.fragment);
	observation(&a, 1087, t + 1000, t + 1050, false, true);
	CHECK(a.temoin.fragment);
	observation(&a, 1087, t, t + 60, false, true);
	CHECK(!a.temoin.fragment && a.temoin.c.recues == 1);
	mh_qc_free(&a);
}

static void rejets_crc(void)
{
	static const struct {
		uint32_t valides, rejets;
		double part;
		bool alerte;
	} cas[] = {{99, 1, 0.01, false}, {1, 2, 2.0 / 3.0, true}, {0, 1, 1, true}, {0, 0, NAN, false},
		   {100, 0, 0, false}};
	static mh_qc_analyzer a;
	mh_qc_init(&a, "CRC", nullptr);
	const uint8_t charge[] = {0x41, 0x20, 0x00, 0x01};
	uint8_t trame[GC_MAX_FRAME];
	size_t n;
	CHECK(gc_encode_frame(charge, sizeof charge, trame, sizeof trame, &n) == GC_OK);
	for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++) {
		int64_t t = (int64_t)i * 10000;
		for (uint32_t j = 0; j < cas[i].valides; j++)
			mh_qc_push(&a, trame, n, t + 1000 + j);
		trame[n - 1] ^= 1;
		for (uint32_t j = 0; j < cas[i].rejets; j++)
			mh_qc_push(&a, trame, n, t + 2000 + j);
		trame[n - 1] ^= 1;
		mh_qc_window w;
		CHECK(mh_qc_close_window(&a, 10, t + 10000, &w) == 0);
		CHECK(w.frames == cas[i].valides && w.crc_errors == cas[i].rejets);
		double part = mh_qc_part_crc(w.frames, w.crc_errors);
		CHECK(isnan(cas[i].part) ? isnan(part) : part == cas[i].part);
		CHECK((part > 0.01) == cas[i].alerte);
		mh_qc_window_free(&w);
	}
	mh_qc_free(&a);
	CHECK(mh_qc_part_crc(UINT32_MAX, UINT32_MAX) == 0.5);
}

int main(void)
{
	rejets_crc();
	niveaux_msm();
	continuite();
	continuite_partielle();
	suite_en_retard();
	fenetre_complete_et_score();
	banc_meme_antenne();
	printf("test_qc : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
