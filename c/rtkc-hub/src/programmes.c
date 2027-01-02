/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Programmes extérieurs du hub : contrôle du relevé de la machine (programmes.h). */
#include "programmes.h"

#include <string.h>

#include "host.h"

static const char *const IDS[MH_PROGRAMMES_N] = {"postgresql", "mongodb", "ginan", "open-meteo",
						 "nginx", "certbot", "vbsd", "mrtklib"};

/* La valeur si c'est l'un des mots permis, sinon null. */
static json_t *mot(const json_t *v, const char *const *permis, size_t n)
{
	const char *s = json_string_value(v);
	for (size_t i = 0; s && i < n; i++)
		if (json_string_length(v) == strlen(permis[i]) && !strcmp(s, permis[i]))
			return json_string(permis[i]);
	return json_null();
}

/* Un numéro de version ou un commit abrégé : 1 à 40 caractères, le premier alphanumérique. */
static json_t *version(const json_t *v)
{
	static const char PERMIS[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.+~_-";
	const char *s = json_string_value(v);
	size_t n = json_string_length(v);
	if (!s || n < 1 || n > 40 || strspn(s, PERMIS) != n || strchr(".+~_-", s[0]))
		return json_null();
	return json_stringn(s, n);
}

bool mh_inventaire_ancien(const json_t *at, int64_t now_ns)
{
	int64_t s;
	int32_t ns;
	if (!json_is_string(at) || !mh_rfc3339_strict(json_string_value(at), json_string_length(at), &s, &ns))
		return true;
	int64_t age = mh_since_secs(now_ns, s, ns);
	return age > MH_PROGRAMMES_ANCIEN_S || age < -300;
}

void mh_programmes_vue(json_t *state, int64_t now_ns)
{
	static const char *const ETATS[] = {"on", "idle", "off", "paused", "restarting"}, *const SOURCES[] = {"running", "planned", "container"},
				 *const PAR[] = {"hub", "setting", "image"};
	json_t *up = json_object_get(state, "updates");
	const json_t *brut = json_object_get(up, "programs"), *liste = json_object_get(brut, "items");
	if (!json_is_object(brut) || !json_is_array(liste)) {
		if (json_is_object(up))
			json_object_del(up, "programs");
		return;
	}
	json_t *items = json_array();
	for (size_t i = 0; i < MH_PROGRAMMES_N; i++) {
		const json_t *lu = nullptr;
		for (size_t k = 0; !lu && k < json_array_size(liste) && k < 4 * MH_PROGRAMMES_N; k++) {
			const json_t *x = json_array_get(liste, k), *id = json_object_get(x, "id");
			if (json_is_string(id) && !strcmp(json_string_value(id), IDS[i]))
				lu = x;
		}
		json_t *v = version(json_object_get(lu, "version"));
		json_t *src = json_is_string(v) ? mot(json_object_get(lu, "source"), SOURCES, sizeof SOURCES / sizeof *SOURCES) : json_null();
		json_array_append_new(items, json_pack("{s:s, s:o, s:o, s:o, s:o}", "id", IDS[i], "state",
						       mot(json_object_get(lu, "state"), ETATS, sizeof ETATS / sizeof *ETATS), "version", v, "source", src,
						       "by", mot(json_object_get(lu, "by"), PAR, sizeof PAR / sizeof *PAR)));
	}
	const json_t *deb = json_object_get(brut, "debian_auto");
	json_t *vue = json_pack("{s:o, s:b, s:o}", "debian_auto", json_is_boolean(deb) ? json_boolean(json_is_true(deb)) : json_null(),
				"stale", mh_inventaire_ancien(json_object_get(up, "at"), now_ns), "items", items);
	/* Mémoire épuisée : rien plutôt que la valeur non contrôlée. */
	if (!vue || json_object_set_new(up, "programs", vue) != 0)
		json_object_del(up, "programs");
}
