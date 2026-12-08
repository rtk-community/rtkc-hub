/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing de ppp.c (port de crates/hub/src/ppp.rs, partie sans base) sur ce qui vient de
 * l'extérieur : le nom d'antenne annoncé par la base (RTCM 1033, rendu en UTF-8 comme il sort de
 * PostgreSQL), la convention de point enregistrée, un fichier ANTEX, les textes d'erreur du flux
 * et le détail d'un refus de fixation ; réels quelconques (NaN et infinis compris) pour les
 * positions, le fil de l'eau et la moyenne.
 * Propriétés vérifiées : pas d'erreur mémoire ni de comportement indéfini ; les rendus JSON
 * (FeedInfo, ArSummary) se relisent avec jansson ; « {:.3} » n'est jamais vide ; la convention de
 * point est l'une des trois ; le retard du fil de l'eau n'est jamais négatif hors NaN.
 */
#include <jansson.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ppp.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_engine/ge_products.h"

#include "mh_common.h"

#define NF 6

static char *lossy(const uint8_t *d, size_t n)
{
	char *t = malloc(3 * n + 1);
	size_t ol = 0;
	if (!t || gc_utf8_lossy(d, n, t, 3 * n + 1, &ol) != 0) {
		free(t);
		return nullptr;
	}
	t[ol] = '\0';
	return t;
}

static double f64_at(const uint8_t *d, size_t k)
{
	uint64_t u = 0;
	for (size_t i = 0; i < 8; i++)
		u = u << 8 | d[k * 8 + i];
	double x;
	memcpy(&x, &u, sizeof x);
	return x;
}

static void json_ok(const mh_buf *b)
{
	if (mh_buf_failed(b))
		return;
	json_t *j = json_loadb(b->data ? b->data : "", b->len, JSON_DECODE_ANY, nullptr);
	if (!j)
		abort();
	json_decref(j);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	/* en-tête : 8 doubles, 8 octets d'options */
	if (size < 72)
		return 0;
	const uint8_t *h = data;
	const uint8_t *opt = data + 64;
	data += 72;
	size -= 72;
	char *f[NF] = {nullptr};
	size_t start = 0, k = 0;
	for (size_t i = 0; i <= size && k < NF; i++)
		if (i == size || data[i] == 0) {
			f[k] = lossy(data + start, i - start);
			if (!f[k])
				goto out;
			k++;
			start = i + 1;
		}
	for (; k < NF; k++) {
		f[k] = lossy(data, 0);
		if (!f[k])
			goto out;
	}

	const char *stored = opt[0] & 1 ? f[0] : nullptr, *announced = opt[0] & 2 ? f[1] : nullptr;
	mh_ref_point rp = mh_ppp_ref_point_of(stored, announced);
	if (rp != MH_RP_ARP && rp != MH_RP_APC_L1 && rp != MH_RP_MARKER)
		abort();
	mh_ref_point pp;
	if (mh_ref_point_parse(f[0], strlen(f[0]), &pp) && pp != rp && stored)
		abort();
	(void)mh_ppp_is_null_antenna(announced);
	(void)mh_survey_is_null_antenna(f[1], strlen(f[1]));

	ge_antex atx = {0};
	bool has_atx = (opt[0] & 4) && ge_parse_antex(f[5], strlen(f[5]), &atx) == 0;
	const ge_antenna_model *model =
		has_atx ? ge_antex_receiver(&atx, f[1], strlen(f[1]), f[2], strlen(f[2])) : nullptr;
	double d[3], pos[3] = {f64_at(h, 0), f64_at(h, 1), f64_at(h, 2)}, out3[3];
	(void)mh_ppp_arp_to_point_enu(rp, model, opt[0] & 8, f64_at(h, 3), d);
	mh_ppp_shift_enu(pos, d, out3);
	if (has_atx)
		ge_antex_free(&atx);

	mh_buf b;
	mh_buf_init(&b, 1 << 16);
	for (int i = 0; i < 8; i++) {
		size_t n0 = b.len;
		mh_fmt_fixed(&b, f64_at(h, (size_t)i), opt[1] % 10, opt[2] >> i & 1);
		if (!mh_buf_failed(&b) && b.len == n0)
			abort();
	}
	mh_buf_free(&b);

	mh_ppp_feed fd = {
		.frames = opt[3],
		.last_error = opt[0] & 16 ? f[2] : nullptr,
		.provider = f[3],
		.antenna_model = opt[0] & 32 ? f[1] : nullptr,
		.point = opt[0] & 64 ? f[4] : nullptr,
		.lag_s = f64_at(h, 4),
	};
	mh_buf_init(&b, 1 << 16);
	mh_ppp_feed_json(&fd, &b);
	json_ok(&b);
	mh_buf_free(&b);

	ge_ar_summary a = {.ratio = f64_at(h, 5), .success_rate = f64_at(h, 6), .has_refusal = opt[4] & 1};
	ge_ar_excluded ex = {.sat = {.sys = (gc_constellation)(opt[5] % 7), .prn = opt[6]},
			     .why = {.s = f[4][0] ? f[4] : nullptr, .len = strlen(f[4])}};
	a.excluded = &ex;
	a.n_excluded = 1;
	a.refusal.kind = (ge_ar_refusal_kind)((opt[4] >> 1) % 12);
	a.refusal.has_sat = opt[4] & 0x80;
	a.refusal.sat = ex.sat;
	a.refusal.ratio = f64_at(h, 7);
	size_t dl = strlen(f[2]);
	if (dl >= sizeof a.refusal.detail)
		dl = sizeof a.refusal.detail - 1;
	/* coupe sur une frontière de caractère, comme une String Rust */
	while (dl && ((unsigned char)f[2][dl] & 0xc0) == 0x80)
		dl--;
	memcpy(a.refusal.detail, f[2], dl);
	a.refusal.detail[dl] = '\0';
	a.reason = (ge_string){.s = f[3][0] ? f[3] : nullptr, .len = strlen(f[3])};
	mh_buf_init(&b, 1 << 16);
	mh_ar_summary_json(&a, &b);
	json_ok(&b);
	mh_buf_free(&b);

	mh_live_edge e = {0};
	mh_ppp_mean m = {0};
	for (size_t i = 0; i + 1 < 8; i++) {
		(void)mh_live_edge_late(&e, f64_at(h, i), f64_at(h, i + 1));
		if (e.lag_s < 0)
			abort();
		double p[3] = {f64_at(h, i), f64_at(h, i + 1), (double)i};
		mh_ppp_mean_push(&m, p);
	}
	double v[3];
	(void)mh_ppp_mean_value(&m, v);
out:
	for (size_t i = 0; i < NF; i++)
		free(f[i]);
	return 0;
}
