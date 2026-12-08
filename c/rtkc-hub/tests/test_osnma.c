/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * OSNMA en lecture seule, côté hub (src/osnma_hub.c, propre au hub C) : forme de la clé `osnma` de la
 * télémétrie et alerte déduite. Documents INVENTÉS (aucune donnée réelle).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osnma_hub.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static json_t *doc(const char *t)
{
	json_t *j = json_loads(t, 0, nullptr);
	if (!j) {
		fprintf(stderr, "document d'essai illisible : %s\n", t);
		exit(2);
	}
	return j;
}

static bool valide(const char *t)
{
	json_t *j = doc(t);
	const char *why = nullptr;
	int r = mh_osnma_check(j, &why);
	CHECK((r == 0) == (why == nullptr));
	json_decref(j);
	return r == 0;
}

#define AL_OFF "\"alert\":{\"active\":false,\"reason\":null}"

int main(void)
{
	/* formes valides */
	CHECK(valide("{\"state\":\"non_disponible\"," AL_OFF "}"));
	CHECK(valide("{\"state\":\"en_service\",\"code\":3,\"age_s\":1.0,\"since_s\":40.0,\"authenticated_sats\":[\"E01\",\"E36\"],"
		     "\"spoofed_sats\":[],\"time_delta_s\":0.0021," AL_OFF "}"));
	CHECK(valide("{\"state\":\"echec\",\"code\":4,\"authenticated_sats\":null,\"spoofed_sats\":null,\"time_delta_s\":null,"
		     "\"alert\":{\"active\":true,\"reason\":\"echec\"}}"));
	CHECK(valide("{\"state\":\"perime\",\"code\":null,\"age_s\":null,\"since_s\":null," AL_OFF "}"));
	/* formes refusées */
	CHECK(!valide("[]"));
	CHECK(!valide("{}"));
	CHECK(!valide("{\"state\":\"en_service\"}"));
	CHECK(!valide("{\"state\":\"autre\"," AL_OFF "}"));
	CHECK(!valide("{\"state\":3," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"inconnu\":1," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"code\":256," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"code\":-1," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"code\":1.5," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"age_s\":-1," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"age_s\":1e12," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"time_delta_s\":\"x\"," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"authenticated_sats\":[\"E00\"]," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"authenticated_sats\":[\"E65\"]," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"authenticated_sats\":[\"G01\"]," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"authenticated_sats\":[\"E1\"]," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"authenticated_sats\":[1]," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"authenticated_sats\":\"E01\"," AL_OFF "}"));
	CHECK(!valide("{\"state\":\"en_service\",\"alert\":{\"active\":false}}"));
	CHECK(!valide("{\"state\":\"en_service\",\"alert\":{\"active\":false,\"reason\":\"echec\"}}"));
	CHECK(!valide("{\"state\":\"en_service\",\"alert\":{\"active\":true,\"reason\":null}}"));
	CHECK(!valide("{\"state\":\"en_service\",\"alert\":{\"active\":true,\"reason\":\"autre\"}}"));
	CHECK(!valide("{\"state\":\"en_service\",\"alert\":{\"active\":1,\"reason\":null}}"));
	CHECK(!valide("{\"state\":\"en_service\",\"alert\":{\"active\":false,\"reason\":null,\"x\":1}}"));
	CHECK(!valide("{\"state\":\"en_service\",\"alert\":null}"));
	/* 64 satellites : accepté ; 65 : refusé */
	for (int n = 64; n <= 65; n++) {
		char gros[2048] = "{\"state\":\"en_service\",\"authenticated_sats\":[";
		for (int i = 1; i <= n; i++) {
			char s[16];
			snprintf(s, sizeof s, "%s\"E%02d\"", i > 1 ? "," : "", i > 64 ? 1 : i);
			strcat(gros, s);
		}
		strcat(gros, "]," AL_OFF "}");
		CHECK(valide(gros) == (n == 64));
	}
	/* alerte déduite */
	char msg[400];
	char *data = nullptr;
	json_t *j = doc("{\"state\":\"en_service\"," AL_OFF "}");
	CHECK(mh_osnma_alerte(j, "BASE1", msg, sizeof msg, &data) == MH_OSNMA_NONE && data == nullptr && msg[0] == 0);
	json_decref(j);
	j = doc("{\"state\":\"en_service\",\"spoofed_sats\":[\"E07\",\"E19\"],\"alert\":{\"active\":true,\"reason\":\"usurpation\"}}");
	CHECK(mh_osnma_alerte(j, "BASE1", msg, sizeof msg, &data) == MH_OSNMA_CRITICAL);
	CHECK(strstr(msg, "BASE1") && strstr(msg, "E07 E19") && strstr(msg, "leurrage"));
	CHECK(data && strstr(data, "\"reason\":\"usurpation\"") && strstr(data, "\"osnma\""));
	free(data);
	json_decref(j);
	j = doc("{\"state\":\"echec\",\"alert\":{\"active\":true,\"reason\":\"echec\"}}");
	CHECK(mh_osnma_alerte(j, "BASE2", msg, sizeof msg, &data) == MH_OSNMA_WARNING && strstr(msg, "BASE2"));
	free(data);
	json_decref(j);
	j = doc("{\"state\":\"initialisation\",\"alert\":{\"active\":true,\"reason\":\"non_authentifie\"}}");
	CHECK(mh_osnma_alerte(j, "BASE3", msg, sizeof msg, &data) == MH_OSNMA_WARNING && strstr(msg, "BASE3"));
	free(data);
	json_decref(j);
	/* message tronqué sans débordement */
	char petit[16];
	j = doc("{\"state\":\"echec\",\"alert\":{\"active\":true,\"reason\":\"echec\"}}");
	CHECK(mh_osnma_alerte(j, "UNE_BASE_AU_NOM_LONG", petit, sizeof petit, &data) == MH_OSNMA_WARNING && strlen(petit) < sizeof petit);
	free(data);
	json_decref(j);
	CHECK(mh_osnma_check(nullptr, nullptr) != 0);
	printf("osnma (hub) : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
