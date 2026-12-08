/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing de la surveillance du frontal public (src/frontal.c) : tout ce qui vient de l'extérieur.
 * Premier octet : 0 octets reçus du frontal (deframer de rustls, par morceaux), 1 certificat DER
 * (échéance, émetteur et sujet), 2 nom distinctif DER seul, 3 adresse (HUB_FRONTAL_CHECK, lue
 * sans résolution) ; le reste de l'entrée est la donnée.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "buf.h"
#include "frontal.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	uint8_t which = data[0] % 4;
	data++;
	size--;
	switch (which) {
	case 0: {
		mh_frontal_deframer d;
		memset(&d, 0, sizeof d);
		mh_buf out;
		mh_buf_init(&out, 0);
		/* morceaux de tailles tirées de l'entrée : même verdict qu'en un seul bloc */
		size_t i = 0, step = 1 + (size ? data[0] % 7 : 0);
		while (i < size) {
			size_t k = size - i < step ? size - i : step;
			mh_frontal_deframe(&d, data + i, k, &out);
			i += k;
		}
		mh_frontal_deframer e;
		memset(&e, 0, sizeof e);
		mh_buf out2;
		mh_buf_init(&out2, 0);
		mh_frontal_deframe(&e, data, size, &out2);
		if (d.bad != e.bad || (d.bad && strcmp(d.err, e.err)) || out.len != out2.len ||
		    (out.len && memcmp(out.data, out2.data, out.len)))
			abort();
		mh_buf_free(&out);
		mh_buf_free(&out2);
		break;
	}
	case 1: {
		mh_frontal_cert c;
		if (mh_frontal_cert_from_der(data, size, &c) == 0) {
			if (c.self_signed != (c.issuer_len == c.subject_len && !memcmp(c.issuer, c.subject, c.issuer_len)))
				abort();
			mh_buf m;
			mh_buf_init(&m, 0);
			(void)mh_frontal_verdict(&c, (int64_t)size * 86400, size % 2, &m);
			mh_buf_free(&m);
			mh_frontal_cert_free(&c);
		}
		break;
	}
	case 2: {
		mh_buf b;
		mh_buf_init(&b, 0);
		(void)mh_frontal_name_string(data, size, &b);
		mh_buf_free(&b);
		break;
	}
	default: {
		char *s = malloc(size + 1);
		if (!s)
			return 0;
		memcpy(s, data, size);
		s[size] = 0;
		char out[80];
		mh_buf e;
		mh_buf_init(&e, 0);
		(void)mh_frontal_parse_addr(s, out, sizeof out, &e);
		mh_buf_free(&e);
		free(s);
		break;
	}
	}
	return 0;
}
