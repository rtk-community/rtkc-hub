/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing du moteur côté hub (engine.h) : réponse d'un caster SSR (read_head, read_sourcetable_body)
 * lue d'un coup ET par morceaux de tailles tirées (les deux lectures doivent donner le même
 * résultat, comme la boucle libevent de ntrip.c qui relit à chaque arrivée d'octets), lignes STR et
 * flux classés, comptes réservés, repère d'une base, fichiers ANTEX (port C de gnss-engine).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_engine/ge_products.h"

#include "mh_common.h"

/* Lecture complète : en-tête puis corps ; `cut` : tailles des arrivées successives (nullptr :
 * tout d'un coup). Rend le code et remplit `body` et `err`. */
static int read_all(const uint8_t *d, size_t n, const uint8_t *cut, size_t ncut, mh_buf *body, mh_buf *err)
{
	mh_srctab_head h = {.status = -1};
	mh_srctab_body bs = {.stage = 1};
	size_t have = cut ? 0 : n, off = 0, k = 0;
	int phase = 0;
	for (;;) {
		bool eof = have == n;
		size_t used = 0;
		int r = phase == 0 ? mh_srctab_head_parse((const char *)d + off, have - off, eof, &h, &used, err)
				   : mh_srctab_body_step((const char *)d + off, have - off, eof, &h, &bs, body, &used, err);
		if (used > have - off)
			abort();
		off += used;
		if (r < 0)
			return -1 - phase;
		if (r == 1 && phase == 0) {
			if (h.status != 200)
				return 10 + (h.status & 0xffff);
			phase = 1;
			continue;
		}
		if (r == 1)
			return 1;
		if (eof)
			abort(); /* « il faut plus d'octets » à la fin du flux */
		size_t step = cut && k < ncut ? (size_t)cut[k++] % 64 + 1 : n;
		have = have + step > n ? n : have + step;
	}
}

static char *lossy(const uint8_t *d, size_t n, size_t *ol)
{
	char *t = malloc(3 * n + 1);
	if (!t || gc_utf8_lossy(d, n, t, 3 * n + 1, ol) != 0) {
		free(t);
		return nullptr;
	}
	t[*ol] = '\0';
	return t;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	uint8_t mode = data[0] % 5;
	const uint8_t *d = data + 1;
	size_t n = size - 1;
	if (mode == 0) {
		/* découpage : les 16 premiers octets donnent les tailles des arrivées */
		size_t nc = n < 16 ? n : 16;
		const uint8_t *cut = d;
		d += nc;
		n -= nc;
		mh_buf b1, e1, b2, e2;
		mh_buf_init(&b1, 0);
		mh_buf_init(&e1, 0);
		mh_buf_init(&b2, 0);
		mh_buf_init(&e2, 0);
		int r1 = read_all(d, n, nullptr, 0, &b1, &e1);
		int r2 = read_all(d, n, cut, nc, &b2, &e2);
		if (r1 != r2 || b1.len != b2.len || (b1.len && memcmp(b1.data, b2.data, b1.len)) || e1.len != e2.len ||
		    (e1.len && memcmp(e1.data, e2.data, e1.len)))
			abort();
		if (r1 == 1) {
			size_t ol;
			char *t = lossy((const uint8_t *)(b1.data ? b1.data : ""), b1.len, &ol);
			json_t *v = t ? mh_srctab_streams(t, ol) : nullptr;
			json_decref(v);
			free(t);
		}
		mh_buf_free(&b1);
		mh_buf_free(&e1);
		mh_buf_free(&b2);
		mh_buf_free(&e2);
		return 0;
	}
	size_t tl;
	char *t = lossy(d, n, &tl);
	if (!t)
		return 0;
	if (mode == 1) {
		mh_strline s;
		const char *fin = memchr(t, '\n', tl);
		if (mh_srctab_parse_str_line(t, fin ? (size_t)(fin - t) : tl, &s)) {
			(void)mh_str_category(&s);
			json_t *annonce = mh_srctab_announcements(t, tl, s.f[1], s.fl[1]);
			json_t *types = json_object_get(annonce, "announced_types");
			json_t *periodes = json_object_get(annonce, "announced_period_ms");
			json_int_t precedent = 0;
			size_t i;
			json_t *type;
			json_array_foreach(types, i, type) {
				json_int_t valeur = json_integer_value(type);
				if (valeur <= precedent || valeur > 4095)
					abort();
				char cle[sizeof "4095"];
				snprintf(cle, sizeof cle, "%u", (unsigned)valeur);
				json_t *ms = json_object_get(periodes, cle);
				if (ms && (!json_is_integer(ms) || json_integer_value(ms) <= 0))
					abort();
				precedent = valeur;
			}
			json_decref(annonce);
		}
		json_decref(mh_srctab_streams(t, tl));
	} else if (mode == 2) {
		/* compte, hôte, liste séparés par des octets nuls */
		char *a = t, *b = memchr(a, 0, tl);
		size_t al = b ? (size_t)(b - a) : tl;
		const char *h = b ? b + 1 : "";
		size_t hl = b ? strnlen(h, tl - al - 1) : 0;
		const char *l = b && al + 1 + hl < tl ? h + hl + 1 : "";
		size_t ll = b && al + 1 + hl < tl ? tl - al - hl - 2 : 0;
		(void)mh_ssr_is_reserved(a, al, h, hl, l, ll);
		(void)mh_ssr_auth_env_ok(t, tl);
	} else if (mode == 3) {
		(void)mh_ref_frame_parse(t, tl);
		(void)mh_ppp_frame_of(t);
	} else {
		ge_antex a = {0};
		if (ge_parse_antex(t, tl, &a) == 0) {
			ge_strings s = {0};
			if (ge_antex_receiver_names(&a, &s) == 0)
				ge_strings_free(&s);
			ge_antex o = {0};
			if (ge_parse_antex(t, tl / 2, &o) == 0) {
				(void)!ge_antex_merge_receivers(&a, &o);
				ge_antex_free(&o);
			}
		}
		ge_antex_free(&a);
	}
	free(t);
	return 0;
}
