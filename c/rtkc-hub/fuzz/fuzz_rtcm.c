/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing de l'inspection d'un flux (lot C) : réponse NTRIP du caster (en-tête ICY / SOURCETABLE /
 * HTTP, corps brut ou chunked : ntrip.c), tramage RTCM3 (rtcm_inspect.c), en-tête MSM, famille et
 * décodage complet (c_port/gc_rtcm_full.c), écriture JSON. Premier octet : mode.
 *   0 : charge utile, tramée ici (CRC juste) : la trame doit ressortir du tramage, puis décodée ;
 *   1 : flux brut poussé morceau par morceau dans le tramage ;
 *   2 : réponse NTRIP entière (fin de flux) : en-tête, corps, tramage ;
 *   3 : trame quelconque donnée telle quelle à decode_full_json.
 */
#include <event2/buffer.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_rtcm_full.h"
#include "http.h"
#include "json.h"
#include "ntrip.h"
#include "rtcm_inspect.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void decode(const uint8_t *f, size_t n)
{
	const uint8_t *pl = f + 3;
	size_t pn = n >= 6 ? n - 6 : 0;
	uint16_t t = mh_rtcm_msg_type(pl, pn);
	if (!mh_rtcm_family(t))
		abort();
	bool nomem;
	json_t *m = mh_rtcm_msm_json(pl, pn, &nomem);
	json_t *d = gc_decode_full_json(f, n, nullptr);
	if (!d)
		abort();
	mh_buf o;
	mh_buf_init(&o, 0);
	if (mh_json_dump(d, &o) != 0 || (m && mh_json_dump(m, &o) != 0))
		abort();
	if (!mh_utf8_valid(o.data ? o.data : "", o.len))
		abort();
	mh_buf_free(&o);
	json_decref(m);
	json_decref(d);
}

static void frames(const uint8_t *d, size_t n, size_t step)
{
	mh_framer fr;
	mh_framer_init(&fr);
	for (size_t i = 0; i < n; i += step) {
		size_t k = n - i < step ? n - i : step;
		if (mh_framer_push(&fr, d + i, k) != 0)
			abort();
		const uint8_t *f;
		size_t fl;
		while (mh_framer_next(&fr, &f, &fl)) {
			if (fl < 6 || f[0] != 0xd3)
				abort();
			decode(f, fl);
		}
	}
	mh_framer_free(&fr);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	int mode = data[0] % 4;
	data++;
	size--;
	if (mode == 0) {
		size_t pn = size > 1023 ? 1023 : size;
		uint8_t fr[1029];
		fr[0] = 0xd3;
		fr[1] = (uint8_t)(pn >> 8);
		fr[2] = (uint8_t)(pn & 0xff);
		if (pn)
			memcpy(fr + 3, data, pn);
		uint32_t crc = 0;
		for (size_t i = 0; i < pn + 3; i++) {
			crc ^= (uint32_t)fr[i] << 16;
			for (int b = 0; b < 8; b++) {
				crc <<= 1;
				if (crc & 0x1000000u)
					crc ^= 0x1864cfbu;
			}
		}
		fr[pn + 3] = (uint8_t)(crc >> 16);
		fr[pn + 4] = (uint8_t)(crc >> 8);
		fr[pn + 5] = (uint8_t)crc;
		mh_framer f;
		mh_framer_init(&f);
		const uint8_t *g;
		size_t gl;
		if (mh_framer_push(&f, fr, pn + 6) != 0 || !mh_framer_next(&f, &g, &gl) || gl != pn + 6 ||
		    memcmp(g, fr, gl) != 0)
			abort();
		mh_framer_free(&f);
		decode(fr, pn + 6);
	} else if (mode == 1) {
		frames(data, size, size > 0 ? (size_t)data[0] % 64 + 1 : 1);
	} else if (mode == 2) {
		struct evbuffer *in = evbuffer_new();
		if (!in || evbuffer_add(in, data, size) != 0)
			abort();
		mh_ntrip_head h = {0};
		char err[9216];
		if (mh_ntrip_head_step(in, true, &h, err, sizeof err) == 1 && mh_ntrip_head_check(&h, "MP", err, sizeof err) == 0) {
			mh_ntrip_body b = {.chunked = h.chunked, .icy = h.icy_pending ? 2 : 0};
			mh_buf_init(&b.line, 0);
			mh_buf body;
			mh_buf_init(&body, 0);
			uint8_t buf[8192];
			for (;;) {
				size_t n;
				int r = mh_ntrip_body_step(&b, in, true, buf, sizeof buf, &n, err, sizeof err);
				if (r != 1)
					break;
				if (n == 0 || n > sizeof buf)
					abort();
				mh_buf_put(&body, (const char *)buf, n);
			}
			frames((const uint8_t *)(body.data ? body.data : ""), body.len, 4096);
			mh_buf_free(&body);
			mh_buf_free(&b.line);
		}
		evbuffer_free(in);
	} else {
		json_t *d = gc_decode_full_json(data, size, nullptr);
		if (!d)
			abort();
		json_decref(d);
	}
	return 0;
}
