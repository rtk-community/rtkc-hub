/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Côté C de la comparaison de l'AC du hub (src/tls.c) avec l'oracle Rust (oracle-tls, le vrai
 * tls.rs) : même protocole, une commande JSON par ligne sur l'entrée standard, une réponse JSON
 * par ligne (voir oracle-tls/src/main.rs). La commande « x509 » n'a pas d'équivalent ici (elle sert
 * seulement à fabriquer des cas côté Rust).
 */
#include <jansson.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <string.h>

#include "buf.h"
#include "json.h"
#include "log.h"
#include "pem.h"
#include "tls.h"

static json_t *meta_json(const mh_tls_meta *m)
{
	json_t *sans = json_array();
	for (size_t i = 0; i < m->nsans; i++)
		json_array_append_new(sans, json_stringn(m->sans[i], m->sansl[i]));
	return json_pack("{s:o, s:I, s:I, s:I, s:s%}", "sans", sans, "not_after", (json_int_t)m->not_after, "issued_at",
			 (json_int_t)m->issued_at, "profile", (json_int_t)m->profile, "ca_fingerprint_sha256",
			 m->ca_fp ? m->ca_fp : "", m->ca_fpl);
}

static json_t *logs_json(const mh_buf *l)
{
	json_t *a = json_array();
	const char *s = l->data ? l->data : "";
	for (size_t i = 0; i < l->len;) {
		const char *e = memchr(s + i, '\n', l->len - i);
		size_t n = e ? (size_t)(e - (s + i)) : l->len - i;
		if (n) {
			mh_buf x;
			mh_buf_init(&x, 0);
			mh_buf_puts(&x, "INFO ");
			mh_buf_put(&x, s + i, n);
			json_array_append_new(a, json_stringn(x.data, x.len));
			mh_buf_free(&x);
		}
		i += n + 1;
	}
	return a;
}

static json_t *hex(const mh_buf *b)
{
	mh_buf h;
	mh_buf_init(&h, 0);
	for (size_t i = 0; i < b->len; i++)
		mh_buf_putf(&h, "%02x", (unsigned char)b->data[i]);
	json_t *v = json_stringn(h.data ? h.data : "", h.len);
	mh_buf_free(&h);
	return v;
}

int main(void)
{
	mh_log_off();
	char *line = nullptr;
	size_t cap = 0;
	ssize_t got;
	while ((got = getline(&line, &cap, stdin)) > 0) {
		json_error_t je;
		json_t *c = json_loadb(line, (size_t)got, JSON_ALLOW_NUL, &je);
		if (!c)
			continue;
		const char *cmd = json_string_value(json_object_get(c, "cmd"));
		json_t *r = nullptr;
		mh_buf err;
		mh_buf_init(&err, 0);
		const json_t *pv = json_object_get(c, "pem");
		const char *pem = json_string_value(pv);
		size_t pl = json_string_length(pv);
		if (cmd && !strcmp(cmd, "ensure")) {
			const json_t *a = json_object_get(c, "sans");
			size_t n = json_array_size(a);
			char **sans = calloc(n ? n : 1, sizeof *sans);
			for (size_t i = 0; sans && i < n; i++)
				sans[i] = (char *)json_string_value(json_array_get(a, i));
			mh_tls_material m;
			mh_buf logs;
			mh_buf_init(&logs, 0);
			if (sans && mh_tls_ensure(json_string_value(json_object_get(c, "dir")), sans, n, &m, &err, &logs) == 0) {
				r = json_pack("{s:b, s:b, s:s%, s:s, s:s%, s:s%, s:o, s:o}", "ok", true, "renewed", m.renewed,
					      "ca_pem", m.ca_pem, m.ca_len, "fp", m.fp, "cert_pem", m.cert_pem, m.cert_len,
					      "key_pem", m.key_pem, m.key_len, "meta", meta_json(&m.meta), "logs",
					      logs_json(&logs));
				mh_tls_material_free(&m);
			} else {
				r = json_pack("{s:b, s:s%, s:o}", "ok", false, "err", err.data ? err.data : "", err.len, "logs",
					      logs_json(&logs));
			}
			mh_buf_free(&logs);
			free(sans);
		} else if (cmd && !strcmp(cmd, "public")) {
			char *ca;
			size_t cal;
			char fp[100];
			bool has;
			mh_tls_meta m;
			if (mh_tls_public(json_string_value(json_object_get(c, "dir")), &ca, &cal, fp, &has, &m)) {
				r = json_pack("{s:b, s:s%, s:s, s:o}", "some", true, "ca", ca, cal, "fp", fp, "meta",
					      has ? meta_json(&m) : json_null());
				free(ca);
				mh_tls_meta_free(&m);
			} else {
				r = json_pack("{s:b}", "some", false);
			}
		} else if (cmd && !strcmp(cmd, "fingerprint") && pem) {
			char fp[100];
			mh_pem p;
			if (mh_pem_parse(pem, pl, &p, &err) == 0) {
				mh_pem_free(&p);
				if (mh_pem_fingerprint(pem, pl, fp))
					r = json_pack("{s:s}", "ok", fp);
			} else {
				mh_buf e;
				mh_buf_init(&e, 0);
				mh_buf_puts(&e, "certificat illisible : ");
				mh_buf_put(&e, err.data, err.len);
				r = json_pack("{s:s%}", "err", e.data, e.len);
				mh_buf_free(&e);
			}
		} else if (cmd && !strcmp(cmd, "key") && pem) {
			mh_buf raw;
			mh_buf_init(&raw, 0);
			if (mh_tls_key_check(pem, pl, &raw, &err) == 0)
				r = json_pack("{s:o}", "ok", hex(&raw));
			else
				r = json_pack("{s:s%}", "err", err.data ? err.data : "", err.len);
			mh_buf_free(&raw);
		} else {
			r = json_pack("{s:s}", "inconnue", cmd ? cmd : "");
		}
		mh_buf out;
		mh_buf_init(&out, 0);
		if (r && mh_json_dump(r, &out) == 0)
			printf("%.*s\n", (int)out.len, out.data);
		else
			printf("{\"erreur\":\"sortie\"}\n");
		fflush(stdout);
		mh_buf_free(&out);
		mh_buf_free(&err);
		json_decref(r);
		json_decref(c);
	}
	free(line);
	return 0;
}
