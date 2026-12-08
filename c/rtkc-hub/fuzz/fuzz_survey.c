/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing du levé absolu (src/survey.c) sur ce qui vient de l'extérieur : le corps d'un produit
 * téléchargé (gzip à un ou plusieurs membres, ou n'importe quoi servi en .gz), le résumé JSON que
 * relit le levé après `post`, et les instants d'un levé (jours couverts, modèles d'URL).
 * Propriétés vérifiées : pas d'erreur mémoire ni de comportement indéfini ; un gzip à un membre
 * que zlib lit en entier est lu à l'identique ; le résultat publié est un objet ou rien, et se
 * réécrit en JSON ; les jours couverts sont consécutifs et bornés.
 */
#include <jansson.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "json.h"
#include "log.h"
#include "survey.h"

#include "mh_common.h"

/* zlib, gzip seul (un membre) : 1 et la sortie si tout le corps est un membre valide. */
static int zlib_gunzip(const uint8_t *d, size_t n, mh_buf *out)
{
	z_stream z = {0};
	if (inflateInit2(&z, 15 + 16) != Z_OK)
		return 0;
	z.next_in = (Bytef *)(uintptr_t)d;
	z.avail_in = (uInt)n;
	unsigned char tmp[1 << 14];
	int r;
	do {
		z.next_out = tmp;
		z.avail_out = sizeof tmp;
		r = inflate(&z, Z_NO_FLUSH);
		mh_buf_put(out, (const char *)tmp, sizeof tmp - z.avail_out);
	} while (r == Z_OK && (z.avail_in || !z.avail_out));
	bool ok = r == Z_STREAM_END && z.avail_in == 0;
	inflateEnd(&z);
	return ok;
}

static void corps(const uint8_t *d, size_t n)
{
	mh_buf a, b;
	mh_buf_init(&a, 0);
	mh_buf_init(&b, 0);
	const char *e = nullptr;
	int rc = mh_survey_gunzip(d, n, &a, &e);
	if (rc != 0 && !e)
		abort();
	if (zlib_gunzip(d, n, &b) && !mh_buf_failed(&b) && !mh_buf_failed(&a)) {
		/* un membre valide (zlib) : même contenu (zlib refuse ce que miniz accepte, pas
		 * l'inverse : distances avant le début, lues comme des zéros ; flate2 seul borne un
		 * champ de l'en-tête à 65 535 octets) */
		bool borne = rc != 0 && !strcmp(e, "gzip header field too long");
		if (!borne && (rc != 0 || a.len != b.len || (a.len && memcmp(a.data, b.data, a.len) != 0)))
			abort();
	}
	mh_buf_free(&a);
	mh_buf_free(&b);
}

static void resume(const uint8_t *d, size_t n)
{
	if (n < 20)
		return;
	mh_survey_input in = {.tag = "f"};
	in.starts_at.secs = 1700000000 + (int64_t)(d[0] | d[1] << 8 | d[2] << 16);
	in.ends_at.secs = in.starts_at.secs + (int64_t)(d[3] | d[4] << 8 | d[5] << 16);
	in.starts_at.nanos = (int32_t)((d[6] | d[7] << 8 | d[8] << 16) % 1000000000);
	in.ends_at.nanos = (int32_t)((d[9] | d[10] << 8 | d[11] << 16) % 1000000000);
	in.has_arp_height = d[12] & 1;
	memcpy(&in.arp_height_m, d + 12, 8);
	in.antenna = (d[12] & 2) ? "TRM59800.00 NONE" : (d[12] & 4) ? "ADVNULLANTENNA" : nullptr;
	mh_survey_products p = {.family = "f", .kind = (d[12] & 8) ? "rapid" : "final"};
	json_t *sum = mh_json_parse_serde((const char *)d + 20, n - 20);
	if (!sum)
		return;
	json_t *r = mh_survey_assemble(sum, &in, &p);
	if (r) {
		if (!json_is_object(r))
			abort();
		mh_buf o;
		mh_buf_init(&o, 0);
		if (mh_json_dump_pretty(r, &o) != 0 && !mh_buf_failed(&o))
			abort();
		mh_buf_free(&o);
		json_decref(r);
	}
	json_decref(sum);
}

static void jours(const uint8_t *d, size_t n)
{
	if (n < 16)
		return;
	int64_t s;
	memcpy(&s, d, 8);
	s %= (int64_t)200000 * 86400; /* ± 5 000 ans autour de 1970 */
	uint32_t span;
	memcpy(&span, d + 8, 4);
	mh_hdate a = {s, (int32_t)(d[12] * 3900000)}, b = {s + span % (40 * 86400), 0};
	size_t nd;
	mh_survey_day *v = mh_survey_days(a, b, &nd);
	if (!v)
		return;
	if (nd > 41)
		abort();
	char *tpl = strndup((const char *)d + 16, n - 16);
	for (size_t i = 0; i < nd; i++) {
		if (v[i].doy < 1 || v[i].doy > 366)
			abort();
		if (i && v[i].doy != v[i - 1].doy + 1 && !(v[i].doy == 1 && v[i].year == v[i - 1].year + 1))
			abort();
		if (tpl) {
			mh_buf u;
			mh_buf_init(&u, 0);
			mh_survey_fill(&v[i], tpl, &u);
			mh_buf_free(&u);
		}
	}
	free(tpl);
	free(v);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static bool init;
	if (!init) {
		mh_log_off();
		init = true;
	}
	if (size < 1)
		return 0;
	switch (data[0] % 3) {
	case 0:
		corps(data + 1, size - 1);
		break;
	case 1:
		resume(data + 1, size - 1);
		break;
	default:
		jours(data + 1, size - 1);
		break;
	}
	return 0;
}
