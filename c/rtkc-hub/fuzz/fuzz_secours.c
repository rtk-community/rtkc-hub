/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Assistant de la machine de secours (src/secours.c) : corps de PUT /api/v1/bascule/assistant
 * quelconque. L'entrée est coupée en deux au premier octet NUL : réponses déjà gardées, puis
 * demande. Rien ne doit planter ; une demande acceptée rend des réponses que les contrôles
 * acceptent de nouveau telles quelles, et la vue ne dit jamais la bascule automatique active.
 * L'entrée entière est aussi lue comme fichier des essais de bascule du contrôleur.
 */
#include <stdint.h>
#include <string.h>

#include "secours.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	const char *nul = memchr(s, '\0', size);
	size_t n1 = nul ? (size_t)(nul - s) : 0;
	json_t *stock = nul ? json_loadb(s, n1, JSON_REJECT_DUPLICATES, nullptr) : nullptr;
	const char *p = nul ? nul + 1 : s;
	size_t pn = nul ? size - n1 - 1 : size;
	json_t *patch = json_loadb(p, pn, JSON_REJECT_DUPLICATES | JSON_DECODE_ANY, nullptr);
	json_t *red = stock ? json_object_get(stock, "redondance") : nullptr;
	json_t *n = nullptr;
	const char *r = mh_secours_appliquer(stock, patch, 1, "2026-12-13T10:00:00Z", &n);
	if (!r) {
		if (!n)
			__builtin_trap();
		json_t *vue = mh_secours_vue(n, red, nullptr);
		if (vue && !json_is_false(json_object_get(vue, "automatic_failover")))
			__builtin_trap();
		json_decref(vue);
		/* Les réponses acceptées repassent les contrôles. */
		json_t *copie = json_deep_copy(n);
		json_object_del(copie, "reviewed_at");
		json_object_del(copie, "reviewed_by");
		if (copie && json_object_size(copie) > 0) {
			json_t *n2 = nullptr;
			if (mh_secours_appliquer(nullptr, copie, 1, "2026-12-13T10:00:00Z", &n2) != nullptr)
				__builtin_trap();
			json_decref(n2);
		}
		json_decref(copie);
	} else if (n) {
		__builtin_trap();
	}
	/* La même entrée, lue comme fichier des essais du contrôleur (transitions.json) : jamais de
	 * plantage, un état parmi ceux annoncés, et rien de montré quand il est refusé. */
	json_t *es = mh_secours_essais(s, size, nullptr);
	const char *etat = es ? json_string_value(json_object_get(es, "state")) : nullptr;
	if (es && (!etat || (strcmp(etat, "recorded") && strcmp(etat, "none") && strcmp(etat, "invalid"))))
		__builtin_trap();
	if (etat && strcmp(etat, "recorded") && !json_is_null(json_object_get(es, "last")))
		__builtin_trap();
	json_t *vue = mh_secours_vue(stock, red, es);
	if (vue && !json_is_false(json_object_get(vue, "automatic_failover")))
		__builtin_trap();
	json_decref(vue);
	json_decref(es);
	json_decref(n);
	json_decref(patch);
	json_decref(stock);
	return 0;
}
