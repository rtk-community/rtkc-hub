// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "net/tampon.h"

#include <openssl/crypto.h>

void tampon_effacer(struct evbuffer *e, size_t n)
{
	size_t l = evbuffer_get_length(e);
	size_t total = n < l ? n : l;
	size_t fait = 0;
	while (fait < total) {
		// Par paquets de 16 morceaux : evbuffer_peek ne rend que ceux qu'on lui laisse.
		struct evbuffer_iovec v[16];
		struct evbuffer_ptr debut;
		if (evbuffer_ptr_set(e, &debut, fait, EVBUFFER_PTR_SET) != 0) {
			return;
		}
		int nb = evbuffer_peek(e, (ev_ssize_t)(total - fait), &debut, v, 16);
		if (nb <= 0) {
			return;
		}
		for (int k = 0; k < nb && k < 16 && fait < total; k++) {
			size_t t = v[k].iov_len < total - fait ? v[k].iov_len : total - fait;
			OPENSSL_cleanse(v[k].iov_base, t);
			fait += t;
		}
	}
}

void tampon_vider(struct evbuffer *e)
{
	size_t l = evbuffer_get_length(e);
	tampon_effacer(e, l);
	evbuffer_drain(e, l);
}
