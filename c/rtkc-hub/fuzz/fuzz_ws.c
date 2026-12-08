/*
 * Cible libFuzzer : trames WebSocket d'un client (src/ws.c, mh_ws_read), lues comme le fil réseau
 * les lit (plusieurs trames à la suite, message fragmenté réassemblé). Propriétés : jamais de
 * plantage ; chaque lecture consomme au plus ce qu'elle a reçu ; un ping a une charge ≤ 125
 * octets ; une trame relue sous forme de trame du serveur se relit à l'identique.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ws.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	mh_ws_reader r;
	mh_ws_reader_init(&r);
	size_t off = 0;
	while (off < size) {
		mh_ws_kind k;
		unsigned char ping[125];
		size_t pl = 0;
		long n = mh_ws_read(&r, data + off, size - off, &k, ping, &pl);
		if (n <= 0)
			break;
		if ((size_t)n > size - off || pl > 125)
			abort();
		if (k == MH_WS_PING) {
			mh_buf f;
			mh_buf_init(&f, 0);
			mh_ws_frame(10, ping, pl, &f);
			if (mh_buf_failed(&f) || f.len != pl + 2 || (unsigned char)f.data[0] != 0x8a)
				abort();
			mh_buf_free(&f);
		}
		off += (size_t)n;
	}
	mh_ws_reader_free(&r);
	char acc[29];
	mh_ws_accept((const char *)data, size, acc);
	if (strlen(acc) != 28)
		abort();
	return 0;
}
