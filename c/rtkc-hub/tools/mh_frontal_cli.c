/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-frontal-cli : src/frontal.c au protocole de l'oracle Rust (oracle-frontal) ; une commande
 * JSON par ligne sur l'entrée standard, une réponse par ligne. La base est remplacée par des
 * bouchons qui notent les appels d'alerte (comme le bouchon d'alerts de l'oracle).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "buf.h"
#include "comptes.h"
#include "db.h"
#include "frontal.h"
#include "log.h"

/* ------------------------------------------------------------------ bouchons de la base */

static json_t *calls;
static char dummy;

mh_db *mh_db_acquire(mh_db_pool *p, int timeout_ms)
{
	(void)p;
	(void)timeout_ms;
	return (mh_db *)&dummy;
}

void mh_db_release(mh_db_pool *p, mh_db *db)
{
	(void)p;
	(void)db;
}

bool mh_alert_raise_data(mh_db *db, const char *key, const char *level, const char *source,
			 const char *mountpoint, const char *message, const char *data)
{
	(void)db;
	json_t *d = data ? json_loads(data, 0, nullptr) : json_null();
	json_t *o = json_pack("{s:s, s:s, s:s, s:s, s:o, s:s, s:o}", "op", "raise", "key", key, "level", level,
			      "source", source, "mountpoint", mountpoint ? json_string(mountpoint) : json_null(),
			      "message", message, "data", d ? d : json_null());
	if (!o || json_array_append_new(calls, o) != 0) {
		fprintf(stderr, "mémoire\n");
		exit(1);
	}
	return true;
}

bool mh_alert_resolve(mh_db *db, const char *key)
{
	(void)db;
	json_t *o = json_pack("{s:s, s:s}", "op", "resolve", "key", key);
	if (!o || json_array_append_new(calls, o) != 0) {
		fprintf(stderr, "mémoire\n");
		exit(1);
	}
	return true;
}

/* ------------------------------------------------------------------ journal */

static json_t *logs;

static void hook(mh_log_level l, const char *file, const char *msg)
{
	(void)file;
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_buf_putf(&b, "%s %s", l == MH_LOG_ERROR ? "ERROR" : "WARN", msg);
	if (mh_buf_failed(&b) || json_array_append_new(logs, json_string(b.data)) != 0) {
		fprintf(stderr, "mémoire\n");
		exit(1);
	}
	mh_buf_free(&b);
}

static int hexval(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0;
}

static json_t *one(json_t *c)
{
	const char *cmd = json_string_value(json_object_get(c, "cmd"));
	const char *addr = json_string_value(json_object_get(c, "addr"));
	const char *name = json_string_value(json_object_get(c, "name"));
	if (!cmd)
		return json_pack("{s:s}", "err", "commande inconnue");
	if (!strcmp(cmd, "peer")) {
		mh_frontal_cert ce;
		mh_buf err;
		mh_buf_init(&err, 0);
		int r = mh_frontal_peer_cert(addr ? addr : "", name ? name : "", nullptr, &ce, &err);
		json_t *o;
		if (r == 0) {
			o = json_pack("{s:{s:I, s:s#, s:s#, s:b}}", "ok", "not_after_unix", (json_int_t)ce.not_after_unix,
				      "issuer", ce.issuer, ce.issuer_len, "subject", ce.subject, ce.subject_len, "self_signed", ce.self_signed);
			mh_frontal_cert_free(&ce);
		} else
			o = json_pack("{s:s}", "err", err.data ? err.data : "");
		mh_buf_free(&err);
		return o;
	}
	if (!strcmp(cmd, "x509")) {
		const char *h = json_string_value(json_object_get(c, "der"));
		size_t n = h ? strlen(h) / 2 : 0;
		unsigned char *d = malloc(n ? n : 1);
		if (!d)
			exit(1);
		for (size_t i = 0; i < n; i++)
			d[i] = (unsigned char)(hexval(h[2 * i]) << 4 | hexval(h[2 * i + 1]));
		mh_frontal_cert ce;
		int r = mh_frontal_cert_from_der(d, n, &ce);
		free(d);
		if (r != 0)
			return json_pack("{s:s}", "err", "certificat illisible");
		json_t *o = json_pack("{s:{s:I, s:s#, s:s#}}", "ok", "not_after_unix", (json_int_t)ce.not_after_unix,
				      "issuer", ce.issuer, ce.issuer_len, "subject", ce.subject, ce.subject_len);
		mh_frontal_cert_free(&ce);
		return o;
	}
	if (!strcmp(cmd, "verdict")) {
		mh_frontal_cert ce = {.not_after_unix = json_integer_value(json_object_get(c, "not_after")),
				      .self_signed = json_is_true(json_object_get(c, "self_signed"))};
		mh_buf m;
		mh_buf_init(&m, 0);
		const char *lv = mh_frontal_verdict(&ce, json_integer_value(json_object_get(c, "now")),
						    json_is_true(json_object_get(c, "late")), &m);
		json_t *o = lv ? json_pack("{s:s, s:s}", "level", lv, "msg", m.data ? m.data : "")
			       : json_pack("{s:b}", "none", 1);
		mh_buf_free(&m);
		return o;
	}
	if (!strcmp(cmd, "targets")) {
		json_t *env = json_object_get(c, "env");
		const char *k;
		json_t *v;
		json_object_foreach(env, k, v)
		{
			if (json_is_string(v)) {
				const char *h = json_string_value(v);
				size_t n = strlen(h) / 2;
				char *s = malloc(n + 1);
				if (!s)
					exit(1);
				for (size_t i = 0; i < n; i++)
					s[i] = (char)(hexval(h[2 * i]) << 4 | hexval(h[2 * i + 1]));
				s[n] = 0;
				if (setenv(k, s, 1) != 0)
					exit(1);
				free(s);
			} else if (unsetenv(k) != 0)
				exit(1);
		}
		char *a, *names[2];
		size_t n;
		if (!mh_frontal_targets(&a, names, &n))
			return json_pack("{s:b}", "none", 1);
		json_t *arr = json_array();
		for (size_t i = 0; i < n; i++) {
			json_array_append_new(arr, json_string(names[i]));
			free(names[i]);
		}
		json_t *o = json_pack("{s:s, s:o}", "addr", a, "names", arr);
		free(a);
		return o;
	}
	if (!strcmp(cmd, "check")) {
		json_t *ns = json_object_get(c, "names");
		size_t n = json_array_size(ns);
		char **names = calloc(n ? n : 1, sizeof *names);
		if (!names)
			exit(1);
		for (size_t i = 0; i < n; i++)
			names[i] = (char *)json_string_value(json_array_get(ns, i));
		calls = json_array();
		logs = json_array();
		mh_frontal_check_once(nullptr, addr ? addr : "", names, n, json_is_true(json_object_get(c, "late")),
				      nullptr);
		free(names);
		return json_pack("{s:o, s:o}", "calls", calls, "logs", logs);
	}
	return json_pack("{s:s}", "err", "commande inconnue");
}

int main(void)
{
	mh_log_off();
	mh_log_set_hook(hook);
	char *line = nullptr;
	size_t cap = 0;
	ssize_t len;
	while ((len = getline(&line, &cap, stdin)) > 0) {
		json_t *c = json_loadb(line, (size_t)len, 0, nullptr);
		if (!c)
			continue;
		json_t *r = one(c);
		json_decref(c);
		char *s = r ? json_dumps(r, JSON_COMPACT) : nullptr;
		json_decref(r);
		if (!s || puts(s) < 0 || fflush(stdout) != 0) {
			free(s);
			free(line);
			return 1;
		}
		free(s);
	}
	free(line);
	return 0;
}
