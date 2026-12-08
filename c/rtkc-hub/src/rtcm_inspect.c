/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Outils RTCM3 de l'inspection (gnss-codec : frame.rs, classify.rs, msm.rs) : voir rtcm_inspect.h.
 */
#include <stdlib.h>
#include <string.h>

#include "rtcm_inspect.h"

#include "mh_common.h"

static uint32_t crc24q(const uint8_t *d, size_t n)
{
	uint32_t crc = 0;
	for (size_t i = 0; i < n; i++) {
		crc ^= (uint32_t)d[i] << 16;
		for (int b = 0; b < 8; b++) {
			crc <<= 1;
			if (crc & 0x1000000u)
				crc ^= 0x864cfbu;
		}
		crc &= 0xffffffu;
	}
	return crc;
}

void mh_framer_init(mh_framer *f)
{
	memset(f, 0, sizeof *f);
}

void mh_framer_free(mh_framer *f)
{
	free(f->buf);
	memset(f, 0, sizeof *f);
}

int mh_framer_push(mh_framer *f, const uint8_t *d, size_t n)
{
	/* octets déjà examinés retirés d'abord (le Rust le fait au fil de scan : sans effet sur
	 * les trames rendues) */
	if (f->pos > 0) {
		memmove(f->buf, f->buf + f->pos, f->len - f->pos);
		f->len -= f->pos;
		f->pos = 0;
	}
	size_t need;
	if (ckd_add(&need, f->len, n))
		return -1;
	if (need > f->cap) {
		size_t nc = f->cap ? f->cap : 4096;
		while (nc < need)
			if (ckd_mul(&nc, nc, (size_t)2))
				return -1;
		uint8_t *nb = realloc(f->buf, nc);
		if (!nb)
			return -1;
		f->buf = nb;
		f->cap = nc;
	}
	if (n)
		memcpy(f->buf + f->len, d, n);
	f->len = need;
	return 0;
}

bool mh_framer_next(mh_framer *f, const uint8_t **frame, size_t *n)
{
	for (;;) {
		const uint8_t *a = f->buf + f->pos;
		size_t avail = f->len - f->pos;
		const uint8_t *s = avail ? memchr(a, 0xd3, avail) : nullptr;
		if (!s) {
			f->discarded += avail;
			f->pos = f->len;
			return false;
		}
		size_t start = (size_t)(s - a);
		f->discarded += start;
		f->pos += start;
		a = f->buf + f->pos;
		avail = f->len - f->pos;
		if (avail < 3)
			return false;
		size_t len = ((size_t)(a[1] & 3u) << 8) | a[2];
		size_t total = len + 6;
		if (avail < total)
			return false;
		uint32_t got = ((uint32_t)a[len + 3] << 16) | ((uint32_t)a[len + 4] << 8) | a[len + 5];
		if (crc24q(a, len + 3) == got) {
			*frame = a;
			*n = total;
			f->pos += total;
			return true;
		}
		f->crc_errors++;
		f->discarded++;
		f->pos++;
	}
}

uint16_t mh_rtcm_msg_type(const uint8_t *p, size_t n)
{
	if (n < 2)
		return 0;
	return (uint16_t)(((unsigned)p[0] << 4) | ((unsigned)p[1] >> 4));
}

/* msm::msm_kind : constellation (0 gps … 6 navic) et niveau, ou -1. */
static int msm_kind(uint16_t t, int *level)
{
	if (t < 1071 || t > 1137)
		return -1;
	int l = t % 10;
	if (l < 1 || l > 7)
		return -1;
	int c = t / 10 - 107;
	if (c < 0 || c > 6)
		return -1;
	*level = l;
	return c;
}

const char *mh_rtcm_family(uint16_t t)
{
	int l;
	if (msm_kind(t, &l) >= 0)
		return "msm";
	if ((t >= 1057 && t <= 1068) || (t >= 1240 && t <= 1270))
		return "ssr";
	if ((t >= 1001 && t <= 1004) || (t >= 1009 && t <= 1012))
		return "legacy_obs";
	if ((t >= 1005 && t <= 1008) || t == 1033)
		return "station";
	if (t == 1019 || t == 1020 || t == 1041 || t == 1042 || t == 1044 || t == 1045 || t == 1046)
		return "ephemeris";
	if (t == 1230)
		return "glonass_bias";
	if ((t >= 1014 && t <= 1017) || t == 1030 || t == 1031 || t == 1034 || t == 1035 || (t >= 1037 && t <= 1039))
		return "network_rtk";
	if (t >= 1021 && t <= 1027)
		return "transformation";
	if (t == 4076)
		return "igs_ssr";
	if (t >= 4001 && t <= 4095)
		return "proprietary";
	return "other";
}

typedef struct {
	const uint8_t *d;
	size_t n, pos;
} bits;

static bool rd(bits *b, size_t k, uint64_t *v)
{
	if (k > 64 || b->n * 8 - b->pos < k)
		return false;
	uint64_t x = 0;
	for (size_t i = 0; i < k; i++, b->pos++)
		x = (x << 1) | (((uint64_t)b->d[b->pos / 8] >> (7 - b->pos % 8)) & 1u);
	*v = x;
	return true;
}

/* msm::signal_band */
static const char *band(int c, unsigned s)
{
	switch (c) {
	case 0: /* gps */
		if ((s >= 2 && s <= 4) || (s >= 30 && s <= 32))
			return "L1";
		if (s >= 8 && s <= 17)
			return "L2";
		if (s >= 22 && s <= 24)
			return "L5";
		return nullptr;
	case 1: /* glonass */
		if (s >= 2 && s <= 3)
			return "G1";
		if (s >= 8 && s <= 9)
			return "G2";
		return nullptr;
	case 2: /* galileo */
		if (s >= 2 && s <= 6)
			return "E1";
		if (s >= 8 && s <= 12)
			return "E6";
		if (s >= 14 && s <= 16)
			return "E5b";
		if (s >= 18 && s <= 20)
			return "E5";
		if (s >= 22 && s <= 24)
			return "E5a";
		return nullptr;
	case 3: /* sbas */
		if (s == 2)
			return "L1";
		if (s >= 22 && s <= 24)
			return "L5";
		return nullptr;
	case 4: /* qzss */
		if (s == 2 || (s >= 30 && s <= 32))
			return "L1";
		if (s >= 9 && s <= 11)
			return "L6";
		if (s >= 15 && s <= 17)
			return "L2";
		if (s >= 22 && s <= 24)
			return "L5";
		return nullptr;
	case 5: /* beidou */
		if (s >= 2 && s <= 4)
			return "B1I";
		if (s >= 8 && s <= 10)
			return "B3";
		if (s >= 14 && s <= 16)
			return "B2I";
		if (s == 25)
			return "B2b";
		if (s >= 22 && s <= 24)
			return "B2a";
		if (s >= 30 && s <= 32)
			return "B1C";
		return nullptr;
	case 6: /* navic */
		if (s == 22)
			return "L5";
		if (s == 8)
			return "S";
		return nullptr;
	}
	return nullptr;
}

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

json_t *mh_rtcm_msm_json(const uint8_t *payload, size_t n, bool *nomem)
{
	static const char *const cons[] = {"gps", "glonass", "galileo", "sbas", "qzss", "beidou", "navic"};
	*nomem = false;
	bits b = {payload, n, 0};
	uint64_t t, st, d1, d2, mm, skip, satm, sigm, cellm;
	int level;
	if (!rd(&b, 12, &t))
		return nullptr;
	int c = msm_kind((uint16_t)t, &level);
	if (c < 0 || !rd(&b, 12, &st))
		return nullptr;
	json_t *epoch;
	if (c == 1) {
		if (!rd(&b, 3, &d1) || !rd(&b, 27, &d2))
			return nullptr;
		epoch = json_pack("{s:{s:I, s:I}}", "Glonass", "day", (json_int_t)d1, "tod_ms", (json_int_t)d2);
	} else {
		if (!rd(&b, 30, &d1))
			return nullptr;
		epoch = json_pack("{s:I}", c == 5 ? "BdsTow" : "GpsTow", (json_int_t)d1);
	}
	if (!epoch) {
		*nomem = true;
		return nullptr;
	}
	if (!rd(&b, 1, &mm) || !rd(&b, 18, &skip) || !rd(&b, 64, &satm) || !rd(&b, 32, &sigm)) {
		json_decref(epoch);
		return nullptr;
	}
	size_t nsat = 0, nsig = 0;
	const char *bands[32];
	size_t nb = 0;
	for (unsigned i = 0; i < 64; i++)
		nsat += (satm >> (63 - i)) & 1u;
	for (unsigned i = 0; i < 32; i++)
		if ((sigm >> (31 - i)) & 1u) {
			nsig++;
			const char *bd = band(c, i + 1);
			if (bd)
				bands[nb++] = bd;
		}
	if (nsat * nsig > 64 || !rd(&b, nsat * nsig, &cellm)) {
		json_decref(epoch);
		return nullptr;
	}
	qsort(bands, nb, sizeof bands[0], cmp_str);
	json_t *ba = json_array();
	for (size_t i = 0; ba && i < nb; i++)
		if ((i == 0 || strcmp(bands[i], bands[i - 1]) != 0) && json_array_append_new(ba, json_string(bands[i])) != 0) {
			json_decref(ba);
			ba = nullptr;
		}
	unsigned cells = 0;
	for (unsigned i = 0; i < 64; i++)
		cells += (unsigned)((cellm >> i) & 1u);
	json_t *o = ba ? json_pack("{s:s, s:i, s:I, s:o, s:I, s:o}", "constellation", cons[c], "level", level,
				   "satellites", (json_int_t)nsat, "bands", ba, "cells", (json_int_t)cells, "epoch", epoch)
		       : nullptr;
	if (!ba)
		json_decref(epoch);
	if (!o)
		*nomem = true;
	return o;
}
