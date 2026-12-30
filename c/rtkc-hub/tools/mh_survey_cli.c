/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-survey-cli : commandes survey_* de l'oracle Rust (oracle-gnss/src/leve.rs), mêmes paramètres
 * et mêmes réponses, pour tools/compare_survey.py. Une commande par ligne, JSON en hexadécimal :
 *   survey_days JSON      jours couverts et URL de toutes les familles
 *   survey_fetch JSON     téléchargement d'un produit ({url, dest})
 *   survey_find JSON      recherche des produits ({dir, download, a, b, final_only})
 *   survey_manual JSON    dépôt manuel ({dir, a, b})
 *   survey_assemble JSON  résultat publié ({sum, a, b, antenna, arp, kind, bia})
 * Comme l'oracle (build.rs), les familles pointent vers le miroir local : « https:// » devient
 * « http://127.0.0.1:18573/ ».
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "http.h"
#include "json.h"
#include "log.h"
#include "survey.h"
#include "text.h"

#include "mh_common.h"

#define MIROIR "http://127.0.0.1:18573/"
#define N(a) (sizeof(a) / sizeof *(a))

static int hexv(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static json_t *arg_json(const char *h)
{
	size_t n = strlen(h);
	if (n % 2)
		return nullptr;
	char *t = malloc(n / 2 + 1);
	if (!t)
		return nullptr;
	for (size_t i = 0; i < n / 2; i++) {
		int a = hexv(h[2 * i]), b = hexv(h[2 * i + 1]);
		if (a < 0 || b < 0) {
			free(t);
			return nullptr;
		}
		t[i] = (char)(a * 16 + b);
	}
	json_t *j = mh_utf8_valid(t, n / 2) ? mh_json_parse_serde(t, n / 2) : nullptr;
	free(t);
	return j;
}

static bool hd(const json_t *v, mh_hdate *out)
{
	const json_t *s = json_array_get(v, 0), *ns = json_array_get(v, 1);
	if (!json_is_integer(s) || !json_is_integer(ns) || json_integer_value(ns) < 0 ||
	    json_integer_value(ns) > 999999999)
		return false;
	*out = (mh_hdate){.secs = json_integer_value(s), .nanos = (int32_t)json_integer_value(ns)};
	return true;
}

static const char *str_or_null(const json_t *o, const char *k, bool *ok)
{
	const json_t *v = json_object_get(o, k);
	*ok = true;
	if (!v || json_is_null(v))
		return nullptr;
	if (!json_is_string(v) || strlen(json_string_value(v)) != json_string_length(v)) {
		*ok = false;
		return nullptr;
	}
	return json_string_value(v);
}

static void put(const json_t *v)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	if (v && mh_json_dump(v, &b) == 0 && !mh_buf_failed(&b))
		printf("%s\n", b.data);
	else
		printf("skip\n");
	mh_buf_free(&b);
}

/* ------------------------------------------------------------------ familles du miroir */

static mh_survey_family fams[16];
static size_t n_fams;

static const char **mirror_list(const char *const *v, size_t n)
{
	const char **out = calloc(n ? n : 1, sizeof *out);
	if (!out)
		return nullptr;
	for (size_t i = 0; i < n; i++) {
		const char *u = v[i];
		const char *rest = !strncmp(u, "https://", 8) ? u + 8 : u;
		size_t l = strlen(MIROIR) + strlen(rest) + 1;
		char *s = malloc(l);
		if (!s)
			return nullptr;
		snprintf(s, l, "%s%s", !strncmp(u, "https://", 8) ? MIROIR : "", rest);
		out[i] = s;
	}
	return out;
}

static bool mirror_families(void)
{
	size_t n;
	const mh_survey_family *f = mh_survey_families(&n);
	if (n > N(fams))
		return false;
	for (size_t i = 0; i < n; i++) {
		fams[i] = f[i];
		fams[i].orbit = mirror_list(f[i].orbit, f[i].n_orbit);
		fams[i].clock = mirror_list(f[i].clock, f[i].n_clock);
		fams[i].bias = mirror_list(f[i].bias, f[i].n_bias);
		if (!fams[i].orbit || !fams[i].clock || !fams[i].bias)
			return false;
	}
	n_fams = n;
	return true;
}

static void free_list(const char *const *v, size_t n)
{
	for (size_t i = 0; i < n; i++)
		free((void *)(uintptr_t)v[i]);
	free((void *)(uintptr_t)v);
}

static void free_families(void)
{
	for (size_t i = 0; i < n_fams; i++) {
		free_list(fams[i].orbit, fams[i].n_orbit);
		free_list(fams[i].clock, fams[i].n_clock);
		free_list(fams[i].bias, fams[i].n_bias);
	}
}

/* ------------------------------------------------------------------ commandes */

static json_t *paths_json(const mh_paths *p)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < p->n; i++)
		json_array_append_new(a, json_string(p->v[i]));
	return a;
}

static json_t *products_json(const mh_survey_products *p)
{
	return json_pack("{s:s, s:s, s:o, s:o, s:o}", "family", p->family, "kind", p->kind, "sp3",
			 paths_json(&p->sp3), "clk", paths_json(&p->clk), "bia", paths_json(&p->bia));
}

static mh_survey_day *days_of(const json_t *j, size_t *n)
{
	mh_hdate a, b;
	if (!hd(json_object_get(j, "a"), &a) || !hd(json_object_get(j, "b"), &b))
		return nullptr;
	return mh_survey_days(a, b, n);
}

static void cmd_days(const json_t *j)
{
	size_t n;
	mh_survey_day *ds = days_of(j, &n);
	if (!ds) {
		put(nullptr);
		return;
	}
	json_t *arr = json_array();
	for (size_t i = 0; arr && i < n; i++) {
		json_t *urls = json_array();
		for (size_t f = 0; urls && f < n_fams; f++) {
			const char *const *lists[3] = {fams[f].orbit, fams[f].clock, fams[f].bias};
			size_t nl[3] = {fams[f].n_orbit, fams[f].n_clock, fams[f].n_bias};
			for (int s = 0; s < 3; s++)
				for (size_t t = 0; t < nl[s]; t++) {
					mh_buf u;
					mh_buf_init(&u, 0);
					mh_survey_fill(&ds[i], lists[s][t], &u);
					if (!mh_buf_failed(&u))
						json_array_append_new(urls, json_string(u.data));
					mh_buf_free(&u);
				}
		}
		json_array_append_new(arr, json_pack("{s:I, s:I, s:I, s:o}", "year", (json_int_t)ds[i].year, "doy",
						      (json_int_t)ds[i].doy, "week", (json_int_t)ds[i].week, "urls",
						      urls));
	}
	free(ds);
	json_t *names = json_array();
	for (size_t f = 0; names && f < n_fams; f++)
		json_array_append_new(names, json_pack("[s, s]", fams[f].name, fams[f].kind));
	mh_hdate a;
	(void)hd(json_object_get(j, "a"), &a);
	mh_survey_day da = mh_survey_day_of(a);
	json_t *r = json_pack("{s:o, s:o, s:[I, I, I]}", "days", arr, "families", names, "of_a", (json_int_t)da.year,
			      (json_int_t)da.doy, (json_int_t)da.week);
	put(r);
	json_decref(r);
}

static void cmd_fetch(const json_t *j)
{
	bool o1, o2;
	const char *url = str_or_null(j, "url", &o1), *dest = str_or_null(j, "dest", &o2);
	if (!o1 || !o2 || !url || !dest) {
		put(nullptr);
		return;
	}
	char err[2048];
	int rc = mh_survey_fetch(url, dest, err, sizeof err);
	json_t *r = rc < 0 ? json_pack("{s:s}", "err", err) : json_pack("{s:b}", "ok", rc == 1);
	put(r);
	json_decref(r);
}

static void set_env(const char *k, const char *v)
{
	if (v)
		setenv(k, v, 1);
	else
		unsetenv(k);
}

static void cmd_find(const json_t *j)
{
	bool o1, o2;
	const char *dir = str_or_null(j, "dir", &o1), *dl = str_or_null(j, "download", &o2);
	const json_t *fo = json_object_get(j, "final_only");
	if (!o1 || !o2 || !json_is_boolean(fo)) {
		put(nullptr);
		return;
	}
	set_env("SURVEY_DIR", dir);
	set_env("SURVEY_DOWNLOAD", dl);
	size_t n;
	mh_survey_day *ds = days_of(j, &n);
	if (!ds) {
		put(nullptr);
		return;
	}
	mh_survey_products p;
	char err[2048];
	int rc = mh_survey_find_products_in(fams, n_fams, ds, n, json_is_true(fo), &p, err, sizeof err);
	free(ds);
	json_t *r = rc < 0 ? json_pack("{s:s}", "err", err) : rc == 0 ? json_null() : products_json(&p);
	if (rc == 1)
		mh_survey_products_free(&p);
	put(r);
	json_decref(r);
}

static void cmd_manual(const json_t *j)
{
	bool o1;
	const char *dir = str_or_null(j, "dir", &o1);
	size_t n;
	mh_survey_day *ds = o1 && dir ? days_of(j, &n) : nullptr;
	if (!ds) {
		put(nullptr);
		return;
	}
	mh_survey_products p;
	int rc = mh_survey_manual_products(dir, ds, n, &p);
	free(ds);
	if (rc < 0) {
		put(nullptr);
		return;
	}
	json_t *r = rc == 0 ? json_null() : products_json(&p);
	if (rc == 1)
		mh_survey_products_free(&p);
	put(r);
	json_decref(r);
}

static void cmd_assemble(const json_t *j)
{
	bool o1, o2, o3;
	const char *ant = str_or_null(j, "antenna", &o1), *arp = str_or_null(j, "arp", &o2),
		   *kind = str_or_null(j, "kind", &o3);
	const json_t *nb = json_object_get(j, "bia");
	mh_survey_input in = {.tag = "x", .antenna = ant};
	if (!o1 || !o2 || !o3 || !kind || !json_is_integer(nb) || json_integer_value(nb) < 0 ||
	    json_integer_value(nb) > 64 || !hd(json_object_get(j, "a"), &in.starts_at) ||
	    !hd(json_object_get(j, "b"), &in.ends_at)) {
		put(nullptr);
		return;
	}
	if (arp) {
		char *end;
		uint64_t u = strtoull(arp, &end, 16);
		if (*end || !*arp) {
			put(nullptr);
			return;
		}
		in.has_arp_height = true;
		memcpy(&in.arp_height_m, &u, sizeof u);
	}
	mh_survey_products p = {.family = "famille d'essai", .kind = !strcmp(kind, "rapid") ? "rapid" : "final"};
	bool ok = true;
	for (json_int_t i = 0; i < json_integer_value(nb); i++) {
		char name[32];
		snprintf(name, sizeof name, "b%" PRId64, (int64_t)i);
		if (mh_paths_push(&p.bia, name) != 0)
			ok = false;
	}
	json_t *sum = json_object_get(j, "sum");
	json_t *r = ok ? mh_survey_assemble(sum ? sum : json_null(), &in, &p) : nullptr;
	mh_survey_products_free(&p);
	if (!ok) {
		put(nullptr);
		return;
	}
	if (r) {
		mh_survey_sans_propres(r);
		put(r);
		json_decref(r);
	} else {
		printf("null\n");
	}
}

static bool is_cmd(const char *line, const char *sp, const char *c)
{
	return (size_t)(sp - line) == strlen(c) && !strncmp(line, c, strlen(c));
}

int main(void)
{
	mh_log_off(); /* l'oracle n'installe pas de journal */
	if (!mirror_families()) {
		fprintf(stderr, "mémoire\n");
		return 1;
	}
	char *line = nullptr;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, stdin)) > 0) {
		while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
			line[--n] = '\0';
		char *sp = strchr(line, ' ');
		json_t *j = sp ? arg_json(sp + 1) : nullptr;
		if (!j)
			printf("skip\n");
		else if (is_cmd(line, sp, "survey_days"))
			cmd_days(j);
		else if (is_cmd(line, sp, "survey_fetch"))
			cmd_fetch(j);
		else if (is_cmd(line, sp, "survey_find"))
			cmd_find(j);
		else if (is_cmd(line, sp, "survey_manual"))
			cmd_manual(j);
		else if (is_cmd(line, sp, "survey_assemble"))
			cmd_assemble(j);
		else
			printf("skip\n");
		json_decref(j);
		fflush(stdout);
	}
	free(line);
	free_families();
	return 0;
}
