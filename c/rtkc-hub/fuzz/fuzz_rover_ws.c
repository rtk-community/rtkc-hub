/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Entrées de la passerelle WebSocket des rovers (rover_ws.c) : trames du rover (lecteur de
 * tungstenite, messages de 4 096 octets au plus), phrases GGA (accept_gga), ligne d'état et
 * en-têtes du caster (mh_rws_status), flux RTCM 3 du caster découpé en trames (Framer de
 * gnss-codec), poussé par morceaux de tailles tirées de l'entrée.
 */
#include <stdint.h>
#include <string.h>

#include "gnss_codec/gc_frame.h"
#include "http.h"
#include "rover_ws.h"
#include "ws.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	unsigned mode = data[0] % 4;
	const uint8_t *d = data + 1;
	size_t n = size - 1;
	if (mode == 0) {
		mh_ws_reader r;
		mh_ws_reader_init_max(&r, MH_RWS_MAX_MESSAGE);
		size_t off = 0;
		for (;;) {
			mh_ws_kind k;
			unsigned char ping[125];
			size_t pl;
			long got = mh_ws_read(&r, d + off, n - off, &k, ping, &pl);
			if (got <= 0)
				break;
			if (k == MH_WS_TEXT || k == MH_WS_BINARY) {
				char g[124];
				size_t gl;
				if (k == MH_WS_TEXT && mh_rws_accept_gga(r.msg.data, r.msg.len, g, &gl) && (gl < 3 || gl > 122))
					__builtin_trap();
			}
			off += (size_t)got;
		}
		mh_ws_reader_free(&r);
	} else if (mode == 1) {
		char g[124];
		size_t gl;
		if (mh_utf8_valid((const char *)d, n) && mh_rws_accept_gga((const char *)d, n, g, &gl) &&
		    (g[gl - 2] != '\r' || g[gl - 1] != '\n' || gl > 122))
			__builtin_trap();
	} else if (mode == 2) {
		/* lignes successives (ligne d'état puis en-têtes) */
		size_t i = 0;
		while (i < n) {
			const uint8_t *e = memchr(d + i, '\n', n - i);
			size_t l = e ? (size_t)(e - (d + i)) + 1 : n - i;
			if (mh_utf8_valid((const char *)d + i, l))
				(void)mh_rws_status((const char *)d + i, l);
			i += l;
		}
	} else {
		gc_framer f;
		gc_framer_init(&f);
		size_t i = 0;
		while (i < n) {
			size_t step = 1 + (size_t)(d[i] % 97) * 31;
			if (step > n - i)
				step = n - i;
			if (gc_framer_push(&f, d + i, step) != GC_OK)
				break;
			gc_frame fr;
			while (gc_framer_next_frame(&f, &fr) == GC_OK)
				if (fr.len < 6 || fr.len > GC_MAX_FRAME || fr.raw[0] != 0xD3)
					__builtin_trap();
			i += step;
		}
		gc_framer_free(&f);
	}
	return 0;
}
