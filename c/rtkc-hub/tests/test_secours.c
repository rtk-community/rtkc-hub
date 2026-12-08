/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Assistant de la machine de secours (src/secours.c, propre au hub C) : contrôle des réponses,
 * relecture effacée par tout changement, étapes, bascule automatique toujours coupée. Les routes
 * sont essayées de bout en bout par tools/essai_secours.py.
 */
#include <stdio.h>
#include <string.h>

#include "secours.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

#define AT "2026-12-13T10:00:00Z"

/* Applique `patch` (texte JSON) à `*stock` ; rend le motif du refus ou nullptr (et remplace
 * *stock par le nouvel état). */
static const char *appliquer(json_t **stock, const char *patch)
{
	json_t *p = json_loads(patch, 0, nullptr);
	if (!p)
		return "JSON de l'essai illisible";
	json_t *n = nullptr;
	const char *r = mh_secours_appliquer(*stock, p, 7, AT, &n);
	json_decref(p);
	if (!r) {
		json_decref(*stock);
		*stock = n;
	} else {
		CHECK(n == nullptr);
	}
	return r;
}

static const char *etat_etape(const json_t *vue, int n)
{
	return json_string_value(json_object_get(json_array_get(json_object_get(vue, "steps"), (size_t)n - 1), "state"));
}

static void refus(void)
{
	json_t *s = json_object();
	static const char *const KO[] = {
	    "{}",
	    "[]",
	    "3",
	    "{\"inconnue\": 1}",
	    "{\"standby_host\": \"\"}",
	    "{\"standby_host\": \"-x\"}",
	    "{\"standby_host\": \".x\"}",
	    "{\"standby_host\": \"a..b\"}",
	    "{\"standby_host\": \"a b\"}",
	    "{\"standby_host\": \"a/b\"}",
	    "{\"standby_host\": \"https://a\"}",
	    "{\"standby_host\": \"secours.exemple.invalid:8443\"}",
	    "{\"standby_host\": \"192.0.2.1:22\"}",
	    "{\"standby_host\": \"x:y:z\"}",
	    "{\"standby_host\": \"a\\u0000b\"}",
	    "{\"standby_host\": 3}",
	    "{\"location\": \"lune\"}",
	    "{\"location\": \"autre_pays\\u0000\"}",
	    "{\"isolation\": \"oui\"}",
	    "{\"isolation\": true}",
	    "{\"device_outlet\": 0}",
	    "{\"device_outlet\": 17}",
	    "{\"device_outlet\": 1.5}",
	    "{\"failure_seconds\": 29}",
	    "{\"failure_seconds\": 301}",
	    "{\"failure_seconds\": 30.0}",
	    "{\"failure_seconds\": \"30\"}",
	    "{\"reviewed\": 1}",
	    "{\"reviewed\": true}",
	    "{\"device_host\": \"boitier.local\"}",
	    "{\"isolation\": \"aucun\", \"device_outlet\": 2}",
	};
	for (size_t i = 0; i < sizeof KO / sizeof KO[0]; i++) {
		const char *r = appliquer(&s, KO[i]);
		CHECK(r != nullptr);
		if (!r)
			fprintf(stderr, "  accepté à tort : %s\n", KO[i]);
	}
	CHECK(json_object_size(s) == 0);
	char long_[300], hote[256];
	memset(hote, 'a', 254);
	hote[254] = '\0';
	snprintf(long_, sizeof long_, "{\"standby_host\": \"%s\"}", hote);
	CHECK(appliquer(&s, long_) != nullptr);
	hote[253] = '\0';
	snprintf(long_, sizeof long_, "{\"standby_host\": \"%s\"}", hote);
	CHECK(appliquer(&s, long_) == nullptr);
	json_decref(s);
	s = json_object();
	json_decref(s);
}

static void parcours(void)
{
	json_t *s = json_object();
	json_t *v = mh_secours_vue(s, nullptr);
	CHECK(v && json_is_false(json_object_get(v, "automatic_failover")));
	CHECK(json_integer_value(json_object_get(v, "current_step")) == 1);
	CHECK(!strcmp(etat_etape(v, 1), "current"));
	CHECK(!strcmp(etat_etape(v, 2), "todo"));
	CHECK(!strcmp(etat_etape(v, 5), "outside"));
	CHECK(json_integer_value(json_object_get(v, "failure_seconds")) == 30);
	CHECK(json_real_value(json_object_get(v, "observation_max_seconds")) == 7.5);
	CHECK(!strcmp(json_string_value(json_object_get(json_object_get(v, "controller_proposal"), "fencing_adapter")),
		      "unconfigured"));
	CHECK(json_is_null(json_object_get(json_object_get(v, "copy"), "state")));
	json_decref(v);

	CHECK(appliquer(&s, "{\"standby_host\": \"secours.exemple.invalid\", \"location\": \"autre_pays\"}") == nullptr);
	CHECK(appliquer(&s, "{\"standby_host\": \"2001:db8::1\"}") == nullptr);
	CHECK(appliquer(&s, "{\"standby_host\": \"::ffff:192.0.2.1\"}") == nullptr);
	CHECK(appliquer(&s, "{\"standby_host\": \"198.51.100.7\"}") == nullptr);
	v = mh_secours_vue(s, nullptr);
	CHECK(!strcmp(etat_etape(v, 1), "done"));
	CHECK(json_integer_value(json_object_get(v, "current_step")) == 3);
	json_decref(v);

	/* Boîtier : adresse et sortie nécessaires ; puis passage à « aucun » qui les efface. */
	CHECK(appliquer(&s, "{\"isolation\": \"boitier\"}") == nullptr);
	v = mh_secours_vue(s, nullptr);
	CHECK(!strcmp(etat_etape(v, 3), "current"));
	CHECK(json_is_false(json_object_get(v, "isolation_ready")));
	json_decref(v);
	CHECK(appliquer(&s, "{\"device_host\": \"192.0.2.5\", \"device_outlet\": 2}") == nullptr);
	v = mh_secours_vue(s, nullptr);
	CHECK(!strcmp(etat_etape(v, 3), "done"));
	CHECK(json_is_true(json_object_get(v, "isolation_ready")));
	CHECK(json_is_false(json_object_get(v, "automatic_failover")));
	CHECK(!strcmp(json_string_value(json_object_get(json_object_get(v, "controller_proposal"), "fencing_adapter")),
		      "external"));
	CHECK(json_is_false(json_object_get(json_object_get(v, "controller_proposal"), "enabled")));
	CHECK(json_integer_value(json_object_get(v, "current_step")) == 4);
	json_decref(v);
	CHECK(appliquer(&s, "{\"reviewed\": true}") != nullptr); /* règle sans réponse */
	CHECK(appliquer(&s, "{\"failure_seconds\": 45}") == nullptr);
	CHECK(appliquer(&s, "{\"reviewed\": true}") == nullptr);
	CHECK(!strcmp(json_string_value(json_object_get(s, "reviewed_at")), AT));
	CHECK(json_integer_value(json_object_get(s, "reviewed_by")) == 7);
	v = mh_secours_vue(s, nullptr);
	CHECK(!strcmp(etat_etape(v, 6), "done"));
	CHECK(json_integer_value(json_object_get(v, "current_step")) == 0);
	CHECK(json_integer_value(json_object_get(json_object_get(v, "controller_proposal"), "failure_seconds")) == 45);
	CHECK(json_is_false(json_object_get(v, "automatic_failover")));
	json_decref(v);
	/* Même valeur : la relecture tient ; valeur changée : elle tombe. */
	CHECK(appliquer(&s, "{\"failure_seconds\": 45}") == nullptr);
	CHECK(json_object_get(s, "reviewed_at") != nullptr);
	CHECK(appliquer(&s, "{\"isolation\": \"aucun\"}") == nullptr);
	CHECK(json_object_get(s, "reviewed_at") == nullptr);
	CHECK(json_object_get(s, "device_host") == nullptr && json_object_get(s, "device_outlet") == nullptr);
	v = mh_secours_vue(s, nullptr);
	CHECK(json_is_false(json_object_get(v, "isolation_ready")));
	CHECK(!strcmp(etat_etape(v, 3), "done")); /* « aucun » est une réponse : bascule manuelle */
	CHECK(!strcmp(json_string_value(json_object_get(json_object_get(v, "controller_proposal"), "fencing_adapter")),
		      "unconfigured"));
	json_decref(v);
	/* Relecture puis retrait explicite ; effacement d'une réponse. */
	CHECK(appliquer(&s, "{\"reviewed\": true}") == nullptr);
	CHECK(appliquer(&s, "{\"reviewed\": false}") == nullptr);
	CHECK(json_object_get(s, "reviewed_at") == nullptr);
	CHECK(appliquer(&s, "{\"standby_host\": null}") == nullptr);
	CHECK(json_object_get(s, "standby_host") == nullptr);
	CHECK(appliquer(&s, "{\"reviewed\": true}") != nullptr);
	json_decref(s);
	/* Ligne de `settings` changée à la main : les valeurs irrecevables ne sont pas reprises. */
	s = json_loads("{\"x\": 1, \"failure_seconds\": 10, \"isolation\": \"aucun\", \"reviewed_at\": \"a\"}", 0, nullptr);
	CHECK(appliquer(&s, "{\"location\": \"autre_pays\"}") == nullptr);
	CHECK(json_object_get(s, "x") == nullptr && json_object_get(s, "failure_seconds") == nullptr);
	CHECK(json_object_get(s, "reviewed_at") == nullptr);
	CHECK(!strcmp(json_string_value(json_object_get(s, "isolation")), "aucun"));
	json_decref(s);
}

static void copie(void)
{
	json_t *s = json_object();
	static const struct {
		const char *red;
		bool fait;
	} CAS[] = {
	    {"{\"state\":\"unconfigured\",\"age_seconds\":null,\"report\":null,\"control_available\":false}", false},
	    {"{\"state\":\"stale\",\"age_seconds\":90,\"report\":null,\"control_available\":false}", false},
	    {"{\"state\":\"recent\",\"age_seconds\":1,\"report\":{\"hub\":{\"role\":\"active\",\"generation\":3,"
	     "\"authority_revoked\":false,\"peer_healthy\":true,\"replication_lag_seconds\":0.4}}}",
	     true},
	    {"{\"state\":\"recent\",\"age_seconds\":1,\"report\":{\"hub\":{\"role\":\"active\",\"generation\":3,"
	     "\"authority_revoked\":false,\"peer_healthy\":false,\"replication_lag_seconds\":0.4}}}",
	     false},
	    {"{\"state\":\"recent\",\"age_seconds\":1,\"report\":{\"hub\":{\"role\":\"active\",\"generation\":3,"
	     "\"authority_revoked\":false,\"peer_healthy\":true,\"replication_lag_seconds\":null}}}",
	     false},
	    {"[]", false},
	};
	for (size_t i = 0; i < sizeof CAS / sizeof CAS[0]; i++) {
		json_t *r = json_loads(CAS[i].red, 0, nullptr);
		CHECK(r != nullptr);
		json_t *v = mh_secours_vue(s, r);
		CHECK(v != nullptr);
		CHECK(!strcmp(etat_etape(v, 2), CAS[i].fait ? "done" : "todo"));
		CHECK(json_integer_value(json_object_get(v, "current_step")) == 1); /* la copie n'est pas une question */
		json_decref(v);
		json_decref(r);
	}
	json_t *r = json_loads(CAS[2].red, 0, nullptr);
	json_t *v = mh_secours_vue(s, r);
	const json_t *c = json_object_get(v, "copy");
	CHECK(json_real_value(json_object_get(c, "lag_seconds")) == 0.4);
	CHECK(!strcmp(json_string_value(json_object_get(c, "role")), "active"));
	json_decref(v);
	json_decref(r);
	json_decref(s);
}

int main(void)
{
	refus();
	parcours();
	copie();
	printf("test_secours : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
