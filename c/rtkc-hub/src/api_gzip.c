/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Compression gzip des réponses JSON de l'API (api_gzip.h). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <zlib.h>

#include "api_gzip.h"
#include "http.h"
#include "vigie_entetes.h"

#include "mh_common.h"

bool mh_api_gzip_json(const char *entetes, size_t n)
{
	static const char nom[] = "content-type:", type[] = "application/json";
	size_t i = 0;
	while (i < n) {
		const char *l = entetes + i;
		const char *fin = memchr(l, '\r', n - i);
		size_t ln = fin ? (size_t)(fin - l) : n - i;
		if (ln >= sizeof nom - 1 && !strncasecmp(l, nom, sizeof nom - 1)) {
			size_t k = sizeof nom - 1;
			while (k < ln && (l[k] == ' ' || l[k] == '\t'))
				k++;
			if (ln - k < sizeof type - 1 || strncasecmp(l + k, type, sizeof type - 1))
				return false;
			k += sizeof type - 1;
			/* Fin de la valeur, ou paramètres (« ; charset=utf-8 »). */
			while (k < ln && (l[k] == ' ' || l[k] == '\t'))
				k++;
			return k == ln || l[k] == ';';
		}
		i += ln + 2;
	}
	return false;
}

bool mh_api_gzip_compresser(const void *d, size_t n, mh_buf *out)
{
	mh_buf_reset(out);
	if (n > (size_t)UINT32_MAX)
		return false;
	z_stream z = {0};
	/* Niveau 1 : le plus rapide (le hub tourne aussi sur un Raspberry Pi) ; 15 + 16 : en-tête gzip. */
	if (deflateInit2(&z, Z_BEST_SPEED, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK)
		return false;
	uLong borne = deflateBound(&z, (uLong)n);
	bool ok = false;
	unsigned char *o = malloc(borne);
	if (o) {
		z.next_in = (Bytef *)(uintptr_t)d;
		z.avail_in = (uInt)n;
		z.next_out = o;
		z.avail_out = (uInt)borne;
		if (deflate(&z, Z_FINISH) == Z_STREAM_END && z.total_out < n) {
			mh_buf_put(out, o, z.total_out);
			ok = !mh_buf_failed(out);
		}
		free(o);
	}
	deflateEnd(&z);
	return ok;
}

void mh_api_gzip(mh_ctx *c)
{
	mh_resp *r = &c->resp;
	if (r->status != 200 || r->body_ref || r->body.len < MH_API_GZIP_MIN || mh_resp_has_header(r, "content-encoding"))
		return;
	mh_slice p = mh_http_request_path(c->req);
	if (p.n < 5 || memcmp(p.p, "/api/", 5) != 0 || !mh_api_gzip_json(r->headers.data, r->headers.len))
		return;
	const mh_slice *ae = mh_http_get(c->req, "accept-encoding");
	if (!ae || !mh_accepte_gzip(ae->p, ae->n))
		return;
	mh_buf z;
	mh_buf_init(&z, r->body.max);
	if (mh_api_gzip_compresser(r->body.data, r->body.len, &z)) {
		mh_buf_free(&r->body);
		r->body = z;
		mh_resp_header(r, "content-encoding", "gzip");
		mh_resp_header(r, "vary", "accept-encoding");
	} else {
		mh_buf_free(&z);
	}
}
