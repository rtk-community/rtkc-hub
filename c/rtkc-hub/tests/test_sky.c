/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du ciel par base (src/sky.c) : les essais de crates/hub/src/sky.rs repris un à un
 * (grille_des_epoques, intervalles, suite_des_messages, ephemerides_communes, les quatre essais
 * de DuplicateWatch, qualite_par_signal_dans_la_fenetre), plus une salve plus longue que
 * 128 caractères (motif non tronqué). La comparaison au bit près avec le Rust est faite par
 * tools/compare_qc.py (oracle-qc, commandes « ciel » et « doublons »).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "sky.h"

#include "gnss_codec/gc_frame.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_sim.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

static void grille_des_epoques(void)
{
	bool has;
	double g, m, w;
	mh_sky_epoch_grid((double[]){0.0, 0.0}, 2, true, 1.0, &has, &g, &m, &w);
	CHECK(has && g == 1.0 && m == 0.0 && w == 0.0);
	/* datation à la milliseconde près de la seconde suivante : 1 ms d'écart */
	mh_sky_epoch_grid((double[]){0.999, 0.999}, 2, true, 1.0, &has, &g, &m, &w);
	CHECK(has && w == -0.001);
	/* décalage de 0,1 s à 1 Hz : hors grille */
	mh_sky_epoch_grid((double[]){0.1, 0.1}, 2, true, 1.0, &has, &g, &m, &w);
	CHECK(has && w == 0.1);
	/* 5 Hz : 0,2 / 0,4 sont sur la grille */
	mh_sky_epoch_grid((double[]){0.2, 0.4, 0.6}, 3, true, 0.2, &has, &g, &m, &w);
	CHECK(has && g == 0.2 && m == 0.4 && w == 0.0);
	mh_sky_epoch_grid(nullptr, 0, false, 0.0, &has, &g, &m, &w);
	CHECK(!has);
}

static void intervalles(void)
{
	bool has;
	double m, j;
	mh_sky_intervals((int64_t[]){0, 1000, 2000, 3000}, 4, &has, &m, &j);
	CHECK(has && m == 1.0 && j == 0.0);
	mh_sky_intervals((int64_t[]){0, 1000, 3000}, 3, &has, &m, &j);
	CHECK(has && m == 1.5);
	mh_sky_intervals((int64_t[]){5}, 1, &has, &m, &j);
	CHECK(!has);
}

/* Trame RTCM de 8 octets de charge dont l'en-tête porte le type `t`. */
static size_t frame_of(uint16_t t, uint8_t *out, size_t cap)
{
	uint8_t p[8] = {(uint8_t)(t >> 4), (uint8_t)((t & 0xf) << 4)};
	size_t n = 0;
	if (gc_encode_frame(p, sizeof p, out, cap, &n) != GC_OK)
		return 0;
	return n;
}

static json_t *suite_of(const mh_sky_window *w)
{
	return json_loadb(w->suite_json.data, w->suite_json.len, 0, nullptr);
}

/* L’UTC se décale en avant puis en arrière. Seule la deuxième série a un vrai retard. */
static void cadence_et_remises_a_l_heure(void)
{
	const int64_t utc[] = {1700000000000, 1700000002185, 1700000001800, 1700000002800};
	for (int retard = 0; retard <= 1; retard++) {
		mh_sky a;
		CHECK(mh_sky_init(&a, nullptr) == 0);
		uint8_t f[64];
		size_t n = frame_of(1005, f, sizeof f);
		for (int k = 0; k < 4; k++) {
			int64_t arrivee = 5000 + 1000 * k + (k >= 2 ? 1500 * retard : 0);
			mh_sky_push_at(&a, f, n, utc[k], arrivee);
			if (k == 1) {
				uint8_t unique[64];
				size_t len = frame_of(1019, unique, sizeof unique);
				mh_sky_push_at(&a, unique, len, utc[k], arrivee);
			}
		}
		mh_sky_window w;
		CHECK(mh_sky_close_window(&a, 9000 + 1500 * retard, &w) == 0);
		json_t *s = suite_of(&w);
		CHECK(s != nullptr);
		CHECK(json_integer_value(json_object_get(s, "bursts")) == 4);
		CHECK(json_real_value(json_object_get(s, "cadence_s")) == (retard ? 1.5 : 1.0));
		json_t *jitter = json_object_get(s, "jitter_s");
		CHECK(json_is_real(jitter));
		CHECK(json_real_value(jitter) == (retard ? 0.707 : 0.0));
		json_t *t = json_object_get(json_object_get(s, "types"), "1005");
		CHECK(json_real_value(json_object_get(t, "interval_s")) == (retard ? 1.5 : 1.0));
		/* Une seule occurrence : l’intervalle couvre la fenêtre entière, ouverture à 5000 ms. */
		json_t *unique = json_object_get(json_object_get(s, "types"), "1019");
		CHECK(json_integer_value(json_object_get(unique, "n")) == 1);
		CHECK(json_real_value(json_object_get(unique, "interval_s")) == (retard ? 5.5 : 4.0));
		json_decref(s);
		mh_sky_window_free(&w);
		mh_sky_free(&a);
	}
}

static void suite_des_messages(void)
{
	mh_sky a;
	CHECK(mh_sky_init(&a, nullptr) == 0);
	uint8_t f[64];
	for (int64_t i = 0; i < 3; i++) {
		int64_t t0 = 1000000 + i * 1000;
		size_t n = frame_of(1005, f, sizeof f);
		mh_sky_push(&a, f, n, t0);
		n = frame_of(1077, f, sizeof f);
		mh_sky_push(&a, f, n, t0 + 10);
		n = frame_of(1087, f, sizeof f);
		mh_sky_push(&a, f, n, t0 + 20);
	}
	mh_sky_window w;
	CHECK(mh_sky_close_window(&a, 1003000, &w) == 0);
	json_t *s = suite_of(&w);
	CHECK(s != nullptr);
	CHECK(!strcmp(json_string_value(json_object_get(s, "pattern")), "1005 1077 1087"));
	CHECK(json_integer_value(json_object_get(s, "bursts")) == 3);
	CHECK(json_real_value(json_object_get(s, "cadence_s")) == 1.0);
	CHECK(json_integer_value(json_object_get(json_object_get(json_object_get(s, "types"), "1077"), "n")) == 3);
	json_decref(s);
	mh_sky_window_free(&w);

	/* salve de 40 messages (199 caractères) : motif entier, comme la String du Rust */
	for (int k = 0; k < 2; k++)
		for (int i = 0; i < 40; i++) {
			size_t n = frame_of(1019, f, sizeof f);
			mh_sky_push(&a, f, n, 2000000 + k * 1000);
		}
	CHECK(mh_sky_close_window(&a, 2002000, &w) == 0);
	s = suite_of(&w);
	const char *p = s ? json_string_value(json_object_get(s, "pattern")) : nullptr;
	CHECK(p && strlen(p) == 40 * 5 - 1);
	CHECK(s && json_real_value(json_object_get(s, "pattern_share")) == 1.0);
	json_decref(s);
	mh_sky_window_free(&w);
	mh_sky_free(&a);
}

typedef struct {
	ge_sim_world w;
	ge_epoch t0;
	double truth[3];
	ge_epoch_obs ep[30];
	size_t nep;
} sim;

static bool sim_new(sim *s, double noise_code, size_t nep)
{
	ge_sim_config c;
	ge_sim_config_default(&c);
	c.duration_s = 60.0;
	c.interval_s = 1.0;
	if (noise_code > 0)
		c.noise_code = noise_code;
	memset(s, 0, sizeof *s);
	if (ge_sim_world_new(&s->w, &c) != GC_OK)
		return false;
	s->t0 = s->w.cfg.start;
	ge_sim_truth_position(&s->w, s->t0, s->truth);
	for (size_t i = 0; i < nep; i++) {
		if (ge_sim_next_epoch(&s->w, ge_epoch_add_secs(s->t0, 30.0 + (double)i), &s->ep[i], nullptr) != GC_OK)
			return false;
		s->nep++;
	}
	return true;
}

static void sim_free(sim *s)
{
	for (size_t i = 0; i < s->nep; i++)
		ge_epoch_obs_free(&s->ep[i]);
	ge_sim_world_free(&s->w);
}

/* Pousse les époques (encode_msm7, station 1) à t0 + 30,2 + i, ferme la fenêtre une seconde après. */
static bool push_all(const sim *s, mh_sky *a, mh_sky_window *w)
{
	int64_t ms = 0;
	for (size_t i = 0; i < s->nep; i++) {
		ms = (int64_t)(ge_epoch_to_unix_utc(ge_epoch_add_secs(s->t0, 30.2 + (double)i), nullptr) * 1000.0);
		ge_payloads p = {0};
		if (ge_encode_msm7(&s->ep[i], 1, &p) != GC_OK)
			return false;
		for (size_t k = 0; k < p.n; k++) {
			uint8_t f[GE_RTCM_MAX_PAYLOAD + 6];
			size_t n = 0;
			if (gc_encode_frame(p.items[k].data, p.items[k].len, f, sizeof f, &n) == GC_OK)
				mh_sky_push(a, f, n, ms);
		}
		ge_payloads_free(&p);
	}
	return mh_sky_close_window(a, ms + 1000, w) == 0;
}

static void ephemerides_communes(void)
{
	sim s;
	CHECK(sim_new(&s, 0, 3));
	/* sans magasin commun : satellites suivis, mais pas de géométrie */
	mh_sky a;
	mh_sky_window w;
	CHECK(mh_sky_init(&a, s.truth) == 0);
	CHECK(push_all(&s, &a, &w));
	json_t *sats = json_loadb(w.sats_json.data, w.sats_json.len, 0, nullptr);
	CHECK(json_array_size(sats) > 0);
	size_t i;
	json_t *x;
	bool aucun = true;
	json_array_foreach(sats, i, x)
		aucun = aucun && json_is_null(json_object_get(x, "el"));
	CHECK(aucun);
	json_decref(sats);
	mh_sky_window_free(&w);
	mh_sky_free(&a);
	/* avec les éphémérides d'un autre flux : élévation connue */
	mh_shared_nav sh;
	mh_shared_nav_init(&sh);
	CHECK(ge_nav_store_merge(&sh.nav, &s.w.nav) == GC_OK);
	CHECK(mh_sky_init(&a, s.truth) == 0);
	mh_sky_set_shared(&a, &sh);
	CHECK(push_all(&s, &a, &w));
	sats = json_loadb(w.sats_json.data, w.sats_json.len, 0, nullptr);
	size_t n_el = 0;
	json_array_foreach(sats, i, x)
		n_el += !json_is_null(json_object_get(x, "el"));
	CHECK(n_el * 2 > json_array_size(sats));
	json_decref(sats);
	mh_sky_window_free(&w);
	mh_sky_free(&a);
	mh_shared_nav_free(&sh);
	sim_free(&s);
}

static void qualite_par_signal_dans_la_fenetre(void)
{
	sim s;
	CHECK(sim_new(&s, 0.15, 30)); /* bruit de code d'un bon récepteur géodésique */
	mh_shared_nav sh;
	mh_shared_nav_init(&sh);
	CHECK(ge_nav_store_merge(&sh.nav, &s.w.nav) == GC_OK);
	mh_sky a;
	mh_sky_window w;
	CHECK(mh_sky_init(&a, s.truth) == 0);
	mh_sky_set_shared(&a, &sh);
	CHECK(push_all(&s, &a, &w));
	json_t *suite = suite_of(&w);
	json_t *q = json_object_get(suite, "sigqc");
	CHECK(json_is_object(q));
	CHECK(json_integer_value(json_object_get(q, "epochs")) == 30);
	CHECK(json_object_size(json_object_get(q, "mp_rms_m")) > 0);
	const char *k;
	json_t *v;
	bool bas = true;
	json_object_foreach(json_object_get(q, "mp_rms_sys_m"), k, v)
		bas = bas && json_real_value(v) < 0.30;
	CHECK(bas);
	CHECK(json_integer_value(json_object_get(q, "slips")) == 0);
	CHECK(json_is_real(json_object_get(q, "completeness")) && json_real_value(json_object_get(q, "completeness")) > 0.95);
	CHECK(json_is_true(json_object_get(q, "igs_ok")));
	json_decref(suite);
	mh_sky_window_free(&w);
	mh_sky_free(&a);
	mh_shared_nav_free(&sh);
	sim_free(&s);
}

/* ------------------------------------------------------------------ DuplicateWatch */

typedef struct {
	mh_sat_snap s[10];
	char keys[10][4][16];
	double vals[10][4];
} ciel_t;

/* Dix satellites, quatre signaux chacun ; `d` décale les C/N0 en alternance (second récepteur). */
static void ciel(ciel_t *c, double d)
{
	static const char *sig[4] = {"1C", "2W", "2X", "5Q"};
	static const double off[4] = {0.0, -2.0, 1.0, 3.0};
	for (int i = 1; i <= 10; i++) {
		mh_sat_snap *s = &c->s[i - 1];
		snprintf(s->sat, sizeof s->sat, "G%02d", i);
		double b = 40.0 + i;
		for (int k = 0; k < 4; k++) {
			snprintf(c->keys[i - 1][k], 16, "%s", sig[k]);
			c->vals[i - 1][k] = b + off[k] + ((i + k) % 2 == 0 ? d : -d);
		}
		s->cnr_key = c->keys[i - 1];
		s->cnr_val = c->vals[i - 1];
		s->ncnr = 4;
	}
}

/* Second récepteur : `n_diff` signaux sur 40 diffèrent de `step` dB, les autres sont égaux. */
static void ciel_partiel(ciel_t *out, const ciel_t *base, size_t n_diff, double step)
{
	*out = *base;
	size_t k = 0;
	for (int i = 0; i < 10; i++) {
		out->s[i].cnr_key = out->keys[i];
		out->s[i].cnr_val = out->vals[i];
		for (int j = 0; j < 4; j++, k++)
			if (k < n_diff)
				out->vals[i][j] += step;
	}
}

static mh_dup_kind obs(mh_dup_watch *w, const char *mp, int64_t at, const ciel_t *c, const char *g, mh_dup_verdict *v)
{
	mh_dup_verdict tmp;
	if (!v)
		v = &tmp;
	CHECK(mh_dup_observe(w, mp, at, c->s, 10, 90000, g, v) == 0);
	return v->kind;
}

static mh_dup_kind trois_fenetres(const ciel_t *a, const ciel_t *b, const char *ga, const char *gb)
{
	mh_dup_watch w;
	mh_dup_init(&w);
	mh_dup_kind v = MH_DUP_DISTINCT;
	for (int64_t k = 0; k < 3; k++) {
		obs(&w, "STN", k * 60000, a, ga, nullptr);
		v = obs(&w, "STN2", k * 60000 + 1000, b, gb, nullptr);
	}
	mh_dup_free(&w);
	return v;
}

static void flux_identiques_reperes_apres_trois_fenetres(void)
{
	mh_dup_watch w;
	mh_dup_init(&w);
	ciel_t a, b;
	ciel(&a, 0.0);
	ciel(&b, 0.3);
	CHECK(obs(&w, "STN2", 0, &a, nullptr, nullptr) == MH_DUP_DISTINCT);
	CHECK(obs(&w, "STN3", 1000, &a, nullptr, nullptr) == MH_DUP_PENDING);
	obs(&w, "STN2", 60000, &a, nullptr, nullptr);
	CHECK(obs(&w, "STN3", 61000, &a, nullptr, nullptr) == MH_DUP_PENDING);
	obs(&w, "STN2", 120000, &a, nullptr, nullptr);
	mh_dup_verdict v;
	CHECK(obs(&w, "STN3", 121000, &a, nullptr, &v) == MH_DUP_DUPLICATE);
	CHECK(!strcmp(v.other, "STN2") && v.common == 40 && v.equal == 40);
	/* les flux redeviennent distincts : alerte levée aussitôt, une seule fois */
	CHECK(obs(&w, "STN3", 181000, &b, nullptr, nullptr) == MH_DUP_CLEARED);
	CHECK(obs(&w, "STN3", 241000, &b, nullptr, nullptr) == MH_DUP_DISTINCT);
	mh_dup_free(&w);
}

static void deux_recepteurs_sur_la_meme_antenne_restent_distincts(void)
{
	ciel_t a, b;
	ciel(&a, 0.0);
	ciel(&b, 0.3);
	size_t c, e;
	mh_sky_cnr_overlap(a.s, 10, b.s, 10, &c, &e);
	CHECK(c == 40);
	CHECK(!mh_sky_looks_duplicated(c, e, false));
	/* fenêtre trop ancienne : pas de comparaison */
	mh_dup_watch w;
	mh_dup_init(&w);
	obs(&w, "A", 0, &a, nullptr, nullptr);
	mh_dup_verdict v;
	CHECK(mh_dup_observe(&w, "B", 200000, a.s, 10, 90000, nullptr, &v) == 0 && v.kind == MH_DUP_DISTINCT);
	mh_dup_free(&w);
	/* trop peu de signaux communs : pas de verdict */
	CHECK(!mh_sky_looks_duplicated(20, 20, false));
}

static void trois_recepteurs_msm4_sur_un_separateur_ne_sont_pas_des_doublons(void)
{
	/* MSM4 : C/N0 au dB près ; 85 % de valeurs égales entre deux récepteurs distincts */
	ciel_t a, b;
	ciel(&a, 0.0);
	ciel_partiel(&b, &a, 6, 1.0);
	CHECK(mh_sky_coarse_cnr(a.s, 10) && mh_sky_coarse_cnr(b.s, 10));
	size_t c, e;
	mh_sky_cnr_overlap(a.s, 10, b.s, 10, &c, &e);
	CHECK(c == 40 && e == 34);
	CHECK(mh_sky_looks_duplicated(c, e, false)); /* l'ancien critère les confondait */
	CHECK(trois_fenetres(&a, &b, nullptr, nullptr) == MH_DUP_DISTINCT);
	/* une vraie copie en MSM4 reste repérée */
	CHECK(trois_fenetres(&a, &a, nullptr, nullptr) == MH_DUP_DUPLICATE);
}

static void banc_declare_impose_le_critere_strict(void)
{
	/* MSM7 (C/N0 fins), 90 % égaux au dixième : membres d'un même banc → distincts ; hors banc,
	 * l'ancien critère s'applique */
	ciel_t a, b;
	ciel(&a, 0.0);
	for (int i = 0; i < 10; i++)
		for (int k = 0; k < 4; k++)
			a.vals[i][k] += 0.3125;
	ciel_partiel(&b, &a, 4, 0.25);
	CHECK(!mh_sky_coarse_cnr(a.s, 10));
	CHECK(trois_fenetres(&a, &b, "STN", "STN") == MH_DUP_DISTINCT);
	CHECK(trois_fenetres(&a, &b, "STN", nullptr) == MH_DUP_DUPLICATE);
	/* même banc, copie exacte : toujours repérée (ports série échangés) */
	CHECK(trois_fenetres(&a, &a, "STN", "STN") == MH_DUP_DUPLICATE);
}

int main(void)
{
	grille_des_epoques();
	intervalles();
	suite_des_messages();
	cadence_et_remises_a_l_heure();
	ephemerides_communes();
	qualite_par_signal_dans_la_fenetre();
	flux_identiques_reperes_apres_trois_fenetres();
	deux_recepteurs_sur_la_meme_antenne_restent_distincts();
	trois_recepteurs_msm4_sur_un_separateur_ne_sont_pas_des_doublons();
	banc_declare_impose_le_critere_strict();
	printf("test_sky : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
