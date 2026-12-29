/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing des entrées extérieures de mh-mcp (premier octet : laquelle) :
 *   0  ligne JSON-RPC de l'entrée, sans hub : au plus une ligne de sortie, JSON relisible ;
 *   1  réponse HTTP du hub (mcp_http_parse), connexion ouverte puis fermée : bornes vérifiées ;
 *   2  adresse (HUB_URL, Location) : écrite puis relue, même écriture et même refus de http:// hors de
 *      ce poste ; une adresse admise en http:// ne nomme que la boucle locale ; requête ajoutée ;
 *   3  corps JSON du hub : relu, écrit (compact et « pretty »), les deux relus : même valeur ;
 *   4  ligne JSON-RPC avec un hub « ftp://h » (refusé avant toute connexion) : construction de
 *      l'adresse, de la requête et du corps de la proposition, sans réseau.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buf.h"
#include "mcp.h"
#include "mcp_http.h"
#include "mcp_json.h"
#include "mcp_url.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void line_ok(const mh_buf *o)
{
	if (!o->len)
		return;
	if (o->data[o->len - 1] != '\n' || memchr(o->data, '\n', o->len - 1))
		abort();
	mh_buf e;
	mh_buf_init(&e, 0);
	mj *v = mj_parse(o->data, o->len - 1, &e);
	mh_buf_free(&e);
	if (!v)
		abort();
	mj_free(v);
}

static mcp_hub hub;
static bool hub_ok;

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	const char *s = (const char *)data + 1;
	size_t n = size - 1;
	switch (data[0] % 5) {
	case 0: {
		mh_buf o;
		mh_buf_init(&o, 0);
		mcp_line(nullptr, "essai", s, n, &o);
		if (!mh_buf_failed(&o))
			line_ok(&o);
		mh_buf_free(&o);
		break;
	}
	case 1:
		for (int eof = 0; eof < 2; eof++) {
			mcp_resp r;
			memset(&r, 0, sizeof r);
			mh_buf_init(&r.body, 0);
			size_t hl = 0;
			int k = mcp_http_parse((const unsigned char *)s, n, eof, &r, &hl);
			if (k < -1 || k > 2 || (k == 2 && (hl == 0 || hl > n)) || (k == 1 && r.body.len > n) ||
			    (k >= 1 && (r.status < 0 || r.status > 999)))
				abort();
			mcp_resp_free(&r);
		}
		break;
	case 2: {
		char *z = malloc(n + 1);
		if (!z)
			return 0;
		memcpy(z, s, n);
		z[n] = 0;
		mu_url u;
		if (mu_parse(z, nullptr, &u) == 0) {
			mh_buf a, b;
			mh_buf_init(&a, 0);
			mh_buf_init(&b, 0);
			mu_write(&u, &a);
			mh_buf_putc(&a, 0);
			mu_url v;
			if (!mh_buf_failed(&a)) {
				if (mu_parse(a.data, nullptr, &v) != 0)
					abort();
				mu_write(&v, &b);
				mh_buf_putc(&b, 0);
				if (mcp_http_clair_refuse(&u) != mcp_http_clair_refuse(&v))
					abort();
				if (!strcmp(u.scheme, "http") && !mcp_http_clair_refuse(&u) &&
				    strcmp(v.host, "127.0.0.1") && strcmp(v.host, "[::1]") && strcmp(v.host, "localhost"))
					abort();
				if (!mh_buf_failed(&b) && strcmp(a.data, b.data) != 0)
					abort();
				/* relative à elle-même (Location) */
				mu_url w;
				if (mu_parse(z, &v, &w) == 0)
					mu_free(&w);
				mu_free(&v);
			}
			const char *k[] = {"hours", "q"};
			const char *vals[] = {z, "é &+="};
			size_t vl[] = {n < 64 ? n : 64, strlen(vals[1])};
			if (mu_append_query(&u, k, vals, vl, 2) == 0) {
				mh_buf_reset(&b);
				mu_write(&u, &b);
			}
			mh_buf_free(&a);
			mh_buf_free(&b);
			mu_free(&u);
		}
		free(z);
		break;
	}
	case 3: {
		mh_buf e;
		mh_buf_init(&e, 0);
		mj *v = mj_parse(s, n, &e);
		mh_buf_free(&e);
		if (!v)
			break;
		mh_buf a, p, b;
		mh_buf_init(&a, 0);
		mh_buf_init(&p, 0);
		mh_buf_init(&b, 0);
		mj_write(v, &a);
		mj_write_pretty(v, &p);
		mj *c = mj_clone(v);
		mj_free(v);
		if (!mh_buf_failed(&a) && !mh_buf_failed(&p) && c) {
			/* serde_json (sans float_roundtrip) ne relit pas toujours un flottant à
			 * l'identique : on vérifie que les écritures compacte et « pretty », qui portent les
			 * mêmes nombres, se relisent en la même valeur, et que la copie s'écrit pareil. */
			mh_buf a2;
			mh_buf_init(&a2, 0);
			mh_buf_init(&e, 0);
			mj *w = mj_parse(p.data, p.len, &e);
			mj *x = mj_parse(a.data, a.len, &e);
			mh_buf_free(&e);
			if (!w || !x)
				abort();
			mj_write(w, &b);
			mj_write(x, &a2);
			mj_free(w);
			mj_free(x);
			if (!mh_buf_failed(&b) && !mh_buf_failed(&a2) && (a2.len != b.len || memcmp(a2.data, b.data, b.len)))
				abort();
			mh_buf_free(&a2);
			mh_buf_reset(&b);
			mj_write(c, &b);
			if (!mh_buf_failed(&b) && (a.len != b.len || memcmp(a.data, b.data, a.len)))
				abort();
		}
		mj_free(c);
		mh_buf_free(&a);
		mh_buf_free(&p);
		mh_buf_free(&b);
		break;
	}
	case 4: {
		if (!hub_ok) {
			mh_buf err;
			mh_buf_init(&err, 0);
			if (setenv("HUB_URL", "ftp://h", 1) != 0 || setenv("RTKC_TOKEN", "ai1.fuzz", 1) != 0 ||
			    mcp_hub_from_env(&hub, &err) != 0)
				abort();
			mh_buf_free(&err);
			hub_ok = true;
		}
		mh_buf o;
		mh_buf_init(&o, 0);
		mcp_line(&hub, nullptr, s, n, &o);
		if (!mh_buf_failed(&o))
			line_ok(&o);
		mh_buf_free(&o);
		break;
	}
	}
	return 0;
}
