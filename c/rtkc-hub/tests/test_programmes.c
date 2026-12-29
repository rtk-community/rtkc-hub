/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* « Programmes utilisés » : le relevé de la machine n'est pas cru (src/programmes.c). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "programmes.h"

static int checks, failures;
#define CHECK(c)                                                              \
	do {                                                                  \
		checks++;                                                     \
		if (!(c)) {                                                   \
			failures++;                                           \
			fprintf(stderr, "%s:%d : échec : %s\n", __FILE__, __LINE__, #c); \
		}                                                             \
	} while (0)

#define T0 1798200000 /* 2026-12-25T12:00:00Z */
#define A_L_HEURE "\"at\":\"2026-12-25T11:55:00Z\""

/* Vue de {"updates": {`corps`}} à T0. */
static json_t *vue(const char *corps)
{
	size_t n = strlen(corps) + 32;
	char *t = malloc(n);
	if (!t)
		abort();
	snprintf(t, n, "{\"updates\":{%s}}", corps);
	json_t *s = json_loads(t, JSON_ALLOW_NUL, nullptr);
	free(t);
	if (!s)
		abort();
	mh_programmes_vue(s, (int64_t)T0 * 1000000000);
	return s;
}

static const json_t *programmes(const json_t *s)
{
	return json_object_get(json_object_get(s, "updates"), "programs");
}

/* Le champ `k` du premier programme (PostgreSQL) relevé comme `item`, en JSON compact. À libérer. */
static char *champ(const char *item, const char *k)
{
	char corps[512];
	snprintf(corps, sizeof corps, A_L_HEURE ",\"programs\":{\"items\":[%s]}", item);
	json_t *s = vue(corps);
	char *r = json_dumps(json_object_get(json_array_get(json_object_get(programmes(s), "items"), 0), k), JSON_ENCODE_ANY);
	json_decref(s);
	return r;
}

static bool est(const char *item, const char *k, const char *attendu)
{
	char *r = champ(item, k);
	bool ok = r && !strcmp(r, attendu);
	if (!ok)
		fprintf(stderr, "%s : %s = %s, attendu %s\n", item, k, r ? r : "(rien)", attendu);
	free(r);
	return ok;
}

int main(void)
{
	json_t *s = vue(A_L_HEURE ",\"hub_rev\":\"abc\",\"programs\":{\"debian_auto\":true,\"secret\":\"x\",\"items\":["
				  "{\"id\":\"vbsd\",\"state\":\"idle\",\"version\":\"081071364d6a\",\"source\":\"planned\",\"by\":\"hub\"},"
				  "{\"id\":\"postgresql\",\"state\":\"on\",\"version\":\"19.0\",\"source\":\"running\",\"by\":\"setting\",\"env\":\"x\"},"
				  "{\"id\":\"autre\",\"state\":\"on\",\"version\":\"1\"},"
				  "{\"id\":\"postgresql\",\"state\":\"off\",\"version\":\"1\"}]}");
	const json_t *p = programmes(s), *l = json_object_get(p, "items");
	CHECK(json_object_size(p) == 3 && json_is_true(json_object_get(p, "debian_auto")));
	CHECK(json_is_false(json_object_get(p, "stale")));
	CHECK(json_array_size(l) == MH_PROGRAMMES_N);
	char *t = json_dumps(json_array_get(l, 0), JSON_COMPACT);
	CHECK(t && !strcmp(t, "{\"id\":\"postgresql\",\"state\":\"on\",\"version\":\"19.0\",\"source\":\"running\",\"by\":\"setting\"}"));
	free(t);
	t = json_dumps(json_array_get(l, 1), JSON_COMPACT); /* absent du relevé : rien n'est deviné */
	CHECK(t && !strcmp(t, "{\"id\":\"mongodb\",\"state\":null,\"version\":null,\"source\":null,\"by\":null}"));
	free(t);
	CHECK(!strcmp(json_string_value(json_object_get(json_array_get(l, 6), "state")), "idle"));
	CHECK(json_is_string(json_object_get(json_object_get(s, "updates"), "hub_rev")));
	json_decref(s);

	/* Relevé absent ou d'une autre forme : la clé disparaît, le reste est gardé. */
	static const char *const ABIMES[] = {"", ",\"programs\":null", ",\"programs\":[]", ",\"programs\":\"<b>\"", ",\"programs\":{}",
					     ",\"programs\":{\"items\":{}}"};
	for (size_t i = 0; i < sizeof ABIMES / sizeof *ABIMES; i++) {
		char corps[128];
		snprintf(corps, sizeof corps, A_L_HEURE "%s", ABIMES[i]);
		s = vue(corps);
		CHECK(!programmes(s) && json_object_size(json_object_get(s, "updates")) == 1);
		json_decref(s);
	}
	mh_programmes_vue(nullptr, 0);
	s = json_pack("{s:n}", "updates");
	mh_programmes_vue(s, 0);
	CHECK(json_is_null(json_object_get(s, "updates")));
	json_decref(s);
	s = vue(A_L_HEURE ",\"programs\":{\"debian_auto\":1,\"items\":[3,null,[],{\"id\":4}]}");
	CHECK(json_array_size(json_object_get(programmes(s), "items")) == MH_PROGRAMMES_N);
	CHECK(json_is_null(json_object_get(programmes(s), "debian_auto")));
	json_decref(s);

	/* Valeurs : seulement les mots et les numéros permis. */
#define PG(k, v) "{\"id\":\"postgresql\",\"" k "\":" v "}"
	CHECK(est(PG("state", "\"paused\""), "state", "\"paused\""));
	CHECK(est(PG("state", "\"restarting\""), "state", "\"restarting\""));
	CHECK(est(PG("by", "\"image\""), "by", "\"image\""));
	CHECK(est(PG("state", "\"off\""), "state", "\"off\""));
	CHECK(est(PG("state", "\"ON\""), "state", "null"));
	CHECK(est(PG("state", "\"on\\u0000x\""), "state", "null"));
	CHECK(est(PG("state", "true"), "state", "null"));
	CHECK(est(PG("by", "\"hub\""), "by", "\"hub\""));
	CHECK(est(PG("by", "\"<b>\""), "by", "null"));
	CHECK(est(PG("source", "\"running\""), "source", "null")); /* sans version, pas de provenance */
	CHECK(est(PG("version", "\"4.1.4\""), "version", "\"4.1.4\""));
	CHECK(est(PG("version", "\"19~beta1+b_2-3\""), "version", "\"19~beta1+b_2-3\""));
	CHECK(est(PG("version", "\"0123456789012345678901234567890123456789\""), "version", "\"0123456789012345678901234567890123456789\""));
	static const char *const FAUSSES[] = {"\"\"", "\"<img src=x>\"", "\"19 0\"", "\"-19\"", "\".\"", "19", "null", "[\"19\"]", "\"19\\u0000\"", "\"19\\n\"",
					      "\"é\"", "\"01234567890123456789012345678901234567890\""};
	for (size_t i = 0; i < sizeof FAUSSES / sizeof *FAUSSES; i++) {
		char item[128];
		snprintf(item, sizeof item, "{\"id\":\"postgresql\",\"version\":%s,\"source\":\"running\"}", FAUSSES[i]);
		CHECK(est(item, "version", "null") && est(item, "source", "null"));
	}

	/* Âge du relevé : une heure au plus, cinq minutes d'avance au plus. */
	static const struct {
		const char *at;
		bool ancien;
	} AGES[] = {{"\"2026-12-25T11:00:00Z\"", false}, {"\"2026-12-25T10:59:59Z\"", true}, {"\"2026-12-25T12:05:00Z\"", false},
		    {"\"2026-12-25T12:05:01Z\"", true},	 {"\"2020-01-01T00:00:00Z\"", true}, {"\"hier\"", true}, {"12", true}, {"null", true}};
	for (size_t i = 0; i < sizeof AGES / sizeof *AGES; i++) {
		char corps[128];
		snprintf(corps, sizeof corps, "\"at\":%s,\"programs\":{\"items\":[]}", AGES[i].at);
		s = vue(corps);
		CHECK(json_is_true(json_object_get(programmes(s), "stale")) == AGES[i].ancien);
		json_decref(s);
	}
	printf("test_programmes : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
