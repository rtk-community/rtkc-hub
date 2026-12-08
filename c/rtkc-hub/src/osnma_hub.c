/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* OSNMA en lecture seule, côté hub : voir osnma_hub.h. */
#include "osnma_hub.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool dans(const char *s, const char *const *liste, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (!strcmp(s, liste[i]))
			return true;
	return false;
}

static bool nombre_ok(const json_t *v, double min, double max)
{
	if (json_is_null(v))
		return true;
	if (!json_is_number(v))
		return false;
	double x = json_number_value(v);
	return isfinite(x) && x >= min && x <= max;
}

/* « E01 » à « E64 ». */
static bool sat_ok(const json_t *s)
{
	if (!json_is_string(s) || json_string_length(s) != 3)
		return false;
	const char *p = json_string_value(s);
	if (p[0] != 'E' || p[1] < '0' || p[1] > '9' || p[2] < '0' || p[2] > '9')
		return false;
	int n = (p[1] - '0') * 10 + (p[2] - '0');
	return n >= 1 && n <= 64;
}

static bool sats_ok(const json_t *v)
{
	if (json_is_null(v))
		return true;
	if (!json_is_array(v) || json_array_size(v) > 64)
		return false;
	size_t i;
	json_t *s;
	json_array_foreach(v, i, s)
	{
		if (!sat_ok(s))
			return false;
	}
	return true;
}

static const char *const ETATS[] = {"non_disponible", "desactive", "initialisation", "attente_heure",
				    "en_service",     "echec",	   "inconnu",	    "perime"};
static const char *const RAISONS[] = {"echec", "usurpation", "non_authentifie"};

int mh_osnma_check(const json_t *v, const char **why)
{
	const char *w = "osnma : objet attendu";
	if (!json_is_object(v))
		goto non;
	const char *k;
	json_t *x;
	json_object_foreach((json_t *)v, k, x)
	{
		static const char *const CLES[] = {"state",	      "code",	     "age_s",	     "since_s",
						   "authenticated_sats", "spoofed_sats", "time_delta_s", "alert"};
		if (!dans(k, CLES, sizeof CLES / sizeof *CLES)) {
			w = "osnma : clé inconnue";
			goto non;
		}
	}
	json_t *st = json_object_get(v, "state");
	if (!json_is_string(st) || !dans(json_string_value(st), ETATS, sizeof ETATS / sizeof *ETATS)) {
		w = "osnma : state inconnu";
		goto non;
	}
	json_t *code = json_object_get(v, "code");
	if (code && !json_is_null(code) &&
	    !(json_is_integer(code) && json_integer_value(code) >= 0 && json_integer_value(code) <= 255)) {
		w = "osnma : code de 0 à 255 attendu";
		goto non;
	}
	json_t *a = json_object_get(v, "age_s"), *s = json_object_get(v, "since_s"), *d = json_object_get(v, "time_delta_s");
	if ((a && !nombre_ok(a, 0.0, 1e9)) || (s && !nombre_ok(s, 0.0, 1e9)) || (d && !nombre_ok(d, -1e6, 1e6))) {
		w = "osnma : durée hors bornes";
		goto non;
	}
	json_t *au = json_object_get(v, "authenticated_sats"), *sp = json_object_get(v, "spoofed_sats");
	if ((au && !sats_ok(au)) || (sp && !sats_ok(sp))) {
		w = "osnma : satellites : liste de E01 à E64 (64 au plus) attendue";
		goto non;
	}
	json_t *al = json_object_get(v, "alert");
	if (!json_is_object(al) || json_object_size(al) != 2) {
		w = "osnma : alert {active, reason} attendu";
		goto non;
	}
	json_t *ac = json_object_get(al, "active"), *re = json_object_get(al, "reason");
	if (!json_is_boolean(ac) || !re ||
	    (json_is_true(ac) ? !(json_is_string(re) && dans(json_string_value(re), RAISONS, sizeof RAISONS / sizeof *RAISONS))
			      : !json_is_null(re))) {
		w = "osnma : alert incohérente";
		goto non;
	}
	return 0;
non:
	if (why)
		*why = w;
	return -1;
}

mh_osnma_niveau mh_osnma_alerte(const json_t *osnma, const char *mountpoint, char *msg, size_t msg_n, char **data)
{
	*data = nullptr;
	if (msg_n)
		msg[0] = 0;
	const json_t *al = json_object_get(osnma, "alert");
	if (!json_is_true(json_object_get(al, "active")))
		return MH_OSNMA_NONE;
	const char *raison = json_string_value(json_object_get(al, "reason"));
	if (!raison)
		return MH_OSNMA_NONE;
	char sats[256] = "";
	const json_t *sp = json_object_get(osnma, "spoofed_sats");
	size_t i;
	json_t *s;
	json_array_foreach(sp, i, s)
	{
		size_t l = strlen(sats);
		if (l + 5 < sizeof sats)
			snprintf(sats + l, sizeof sats - l, "%s%s", l ? " " : "", json_string_value(s));
	}
	mh_osnma_niveau niv = MH_OSNMA_WARNING;
	if (!strcmp(raison, "usurpation")) {
		niv = MH_OSNMA_CRITICAL;
		snprintf(msg, msg_n, "OSNMA sur %s : le récepteur refuse des satellites Galileo (%s) ; brouillage ou leurrage possible",
			 mountpoint, sats[0] ? sats : "non précisés");
	} else if (!strcmp(raison, "echec")) {
		snprintf(msg, msg_n, "OSNMA sur %s : le récepteur n'arrive pas à authentifier la navigation Galileo (échec)", mountpoint);
	} else {
		snprintf(msg, msg_n, "OSNMA sur %s : aucune authentification Galileo depuis plus longtemps que le délai réglé", mountpoint);
	}
	json_t *d = json_pack("{s:s, s:O}", "reason", raison, "osnma", osnma);
	if (d) {
		*data = json_dumps(d, JSON_COMPACT | JSON_SORT_KEYS);
		json_decref(d);
	}
	return niv;
}
