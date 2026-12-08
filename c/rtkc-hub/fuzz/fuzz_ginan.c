/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing de ginan.c (port de crates/hub/src/ginan.rs, partie sans base) : une base tirée des
 * octets (textes de la table bases, rendus en UTF-8 comme ils sortent de PostgreSQL, coordonnées et
 * hauteur en double quelconques, NaN et infinis compris), un fichier ANTEX facultatif, puis
 * station, sinex_antenna, pick_id, render_stations, render_secret, apriori_epoch et silent.
 * Propriétés vérifiées : pas d'erreur mémoire ni de comportement indéfini, sinex_antenna rend 20
 * caractères ASCII, pick_id rend 4 caractères absents de la liste, une station garde l'identifiant
 * enregistré et le rendu YAML n'a pas d'octet nul.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ginan.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_engine/ge_products.h"

#include "mh_common.h"

#define NF 13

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

static double f64_at(const uint8_t *d, size_t n, size_t k)
{
	uint64_t u = 0;
	for (size_t i = 0; i < 8; i++)
		u = u << 8 | (k * 8 + i < n ? d[k * 8 + i] : 0);
	double x;
	memcpy(&x, &u, sizeof x);
	return x;
}

/* Instant dans les bornes de time::OffsetDateTime (celles de l'oracle). */
static mh_ginan_instant instant_at(double x, uint8_t flag)
{
	const int64_t lo = -8334601228800, hi = 8210266876799;
	mh_ginan_instant t = {.has = flag & 1};
	if (!isfinite(x))
		x = 0;
	double r = fmod(x, (double)(hi - lo + 1));
	t.secs = lo + (int64_t)fabs(r);
	t.nanos = (int32_t)((flag >> 1) * 7812500 % 1000000000);
	return t;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 48)
		return 0;
	/* en-tête : 4 doubles (ref[3], hauteur), 8 octets d'options, 8 octets pour l'heure */
	const uint8_t *h = data;
	const uint8_t *opt = data + 32;
	double now = f64_at(data + 40, 8, 0);
	data += 48;
	size -= 48;
	/* champs séparés par des octets nuls ; le dernier sert de fichier ANTEX */
	char *f[NF + 1] = {nullptr};
	size_t start = 0, k = 0;
	for (size_t i = 0; i <= size && k <= NF; i++)
		if (i == size || data[i] == 0) {
			f[k] = lossy(data + start, i - start);
			if (!f[k])
				goto out;
			k++;
			start = i + 1;
		}
	for (; k <= NF; k++) {
		f[k] = lossy(data, 0);
		if (!f[k])
			goto out;
	}

	mh_ginan_base b = {
		.mountpoint = f[0],
		.origin = f[1],
		.identifier = f[2],
		.ginan_id = opt[0] & 1 ? f[3] : nullptr,
		.ref_frame = opt[0] & 2 ? f[4] : nullptr,
		.ref_point = opt[0] & 4 ? f[5] : nullptr,
		.announced_antenna = opt[0] & 8 ? f[6] : nullptr,
		.antenna = opt[0] & 16 ? f[7] : nullptr,
		.antenna_serial = opt[0] & 32 ? f[8] : nullptr,
		.has_arp_height = opt[0] & 64,
		.arp_height_m = f64_at(h, 32, 3),
		.receiver_type = opt[0] & 128 ? f[9] : nullptr,
	};
	for (size_t i = 0; i < 3; i++) {
		b.has_ref[i] = opt[1] >> i & 1;
		b.ref[i] = f64_at(h, 32, i);
	}

	ge_antex atx = {0};
	bool has_atx = (opt[1] & 8) && ge_parse_antex(f[NF], strlen(f[NF]), &atx) == 0;

	ge_epoch t;
	char label[48];
	mh_ginan_apriori_epoch(now, &t, label);
	if (!memchr(label, '\0', sizeof label))
		abort();

	char ant[21];
	if (mh_ginan_sinex_antenna(f[7], ant)) {
		if (strlen(ant) != 20)
			abort();
		for (size_t i = 0; i < 20; i++)
			if ((unsigned char)ant[i] > 0x7f) /* ASCII (is_ascii en Rust), contrôles compris */
				abort();
	}

	const char *taken[4] = {f[10], f[11], f[12], f[3]};
	char id[5];
	if (mh_ginan_pick_id(f[2], f[0], taken, 4, id)) {
		if (strlen(id) != 4)
			abort();
		for (size_t i = 0; i < 4; i++)
			if (!strcmp(taken[i], id))
				abort();
	}

	mh_ginan_station st = {0};
	mh_buf reason;
	mh_buf_init(&reason, 1 << 16);
	int r = mh_ginan_station_of(&b, has_atx ? &atx : nullptr, t, &st, &reason);
	size_t ns = 0;
	if (r == 0) {
		ns = 1;
		if (!st.id || strcmp(st.id, b.ginan_id)) /* l'identifiant enregistré, tel quel */
			abort();
	}

	mh_ginan_settings s = {
		.ginan_enabled = opt[2] & 1,
		.ginan_mountpoint = f[10],
		.ginan_password = opt[2] & 2 ? f[11] : nullptr,
		.ginan_orbit_mountpoint = opt[2] & 4 ? f[12] : nullptr,
		.enabled = opt[2] & 8,
		.output_mountpoint = f[11],
		.eph_enabled = opt[2] & 16,
		.eph_mountpoint = f[12],
		.provider_id = (int32_t)(opt[3] | opt[4] << 8) - 1000,
		.solution_id = (int32_t)opt[5] - 100,
	};
	mh_ginan_skipped sk = {.mountpoint = f[0], .reason = r == 1 && reason.data ? reason.data : f[1]};
	mh_buf out;
	mh_buf_init(&out, 1 << 20);
	mh_ginan_render_stations(&s, f[1], &st, ns, &sk, r == 1 ? 1 : 0, label, &out);
	mh_ginan_render_secret(f[11], &out);
	if (!mh_buf_failed(&out) && out.len && memchr(out.data, '\0', out.len))
		abort();
	mh_buf_free(&out);
	mh_buf_free(&reason);
	mh_ginan_station_free(&st);
	if (has_atx)
		ge_antex_free(&atx);

	int32_t p, so;
	mh_ginan_stream_ids(&s, &p, &so);
	size_t on = 0;
	const char *om = mh_ginan_orbit_mountpoint(&s, &on);
	if (om && on > strlen(om))
		abort();

	mh_ginan_instant a = instant_at(f64_at(h, 32, 0), opt[6]), w = instant_at(f64_at(h, 32, 1), opt[7]),
			 n = instant_at(now, 1);
	(void)mh_ginan_silent(opt[3] & 1, a, w, opt[4], n);
out:
	for (size_t i = 0; i <= NF; i++)
		free(f[i]);
	return 0;
}
