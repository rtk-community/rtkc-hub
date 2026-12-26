/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/host : champs propres à l'agent du hub C (data.clock, containers[].image_version,
 * storage.disks[].transport) montrés seulement avec le paramètre « detail=c » (src/host.c).
 */
#include <stdio.h>
#include <string.h>

#include <jansson.h>

#include "host.h"

static int checks, failures;
#define CHECK(c)                                                              \
	do {                                                                  \
		checks++;                                                     \
		if (!(c)) {                                                   \
			failures++;                                           \
			fprintf(stderr, "%s:%d : échec : %s\n", __FILE__, __LINE__, #c); \
		}                                                             \
	} while (0)

static bool detail(const char *q)
{
	return mh_host_detail_c(q, q ? strlen(q) : 0);
}

int main(void)
{
	CHECK(!detail(nullptr));
	CHECK(!detail(""));
	CHECK(detail("detail=c"));
	CHECK(detail("a=1&detail=c"));
	CHECK(detail("detail=c&b=2"));
	CHECK(!detail("detail=cc"));
	CHECK(!detail("detail=true"));
	CHECK(!detail("xdetail=c"));
	CHECK(!detail("detail=C"));
	CHECK(!detail("detail"));
	CHECK(mh_host_detail_c("detail=cX", 8)); /* longueur donnée, pas le zéro final */

	json_error_t e;
	json_t *last = json_loads(
		"{\"at\":\"x\",\"data\":{\"cpu_pct\":1,\"clock\":{\"synchronized\":false},"
		"\"containers\":[{\"name\":\"a\",\"image_version\":\"1.2\"},{\"name\":\"b\",\"image_version\":null},3],"
		"\"storage\":{\"disks\":[{\"device\":\"sda\",\"transport\":\"usb\"},{\"device\":\"nvme0n1\"}],\"volumes\":[]}}}",
		0, &e);
	CHECK(last != nullptr);
	mh_host_sans_detail_c(last);
	char *s = json_dumps(last, JSON_SORT_KEYS | JSON_COMPACT);
	CHECK(s && !strcmp(s, "{\"at\":\"x\",\"data\":{\"containers\":[{\"name\":\"a\"},{\"name\":\"b\"},3],\"cpu_pct\":1,"
			       "\"storage\":{\"disks\":[{\"device\":\"sda\"},{\"device\":\"nvme0n1\"}],\"volumes\":[]}}}"));
	free(s);
	json_decref(last);
	/* Relevé sans data, ou data d'une autre forme : rien ne casse, rien n'est inventé. */
	json_t *x = json_pack("{s:s}", "at", "y");
	mh_host_sans_detail_c(x);
	CHECK(json_object_size(x) == 1);
	json_decref(x);
	x = json_pack("{s:[]}", "data");
	mh_host_sans_detail_c(x);
	CHECK(json_is_array(json_object_get(x, "data")));
	json_decref(x);
	mh_host_sans_detail_c(nullptr);
	json_t *liste = json_pack("[{s:s},{s:s},{s:s},{s:s}]", "title", "Processeur", "title", "Défaut SMART",
				  "title", "Avertissement SMART", "title", "Nouveau conseil");
	CHECK(liste && json_array_size(liste) == 4);
	mh_host_codes(liste);
	const char *attendus[] = {"processeur", "stockage_smart", "stockage_smart"};
	for (size_t i = 0; i < 3; i++) {
		const char *code = json_string_value(json_object_get(json_array_get(liste, i), "code"));
		CHECK(code && !strcmp(code, attendus[i]));
	}
	CHECK(!json_object_get(json_array_get(liste, 3), "code"));
	CHECK(json_array_size(liste) == 4);
	json_decref(liste);
	printf("test_host_detail : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
