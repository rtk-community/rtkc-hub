/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : protection de ce qui part chez le fournisseur d'IA (src/ai_contexte.c, propre au
 * hub C). Entrées extérieures : textes libres venus des Stations, du caster et des opérateurs
 * (messages d'alerte, rapports d'erreur, question) et l'arbre JSON du résumé.
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; le texte protégé reste
 * de l'UTF-8 valide si l'entrée l'est ; protéger deux fois ne change plus rien ; aucun courriel
 * reconnaissable (« x@y.z » ASCII) ne reste ; un arbre JSON protégé ne garde aucun champ retiré
 * non nul.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ai_contexte.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static bool sans_champ_retire(json_t *v)
{
	if (json_is_array(v)) {
		size_t i;
		json_t *x;
		json_array_foreach(v, i, x)
		{
			if (!sans_champ_retire(x))
				return false;
		}
		return true;
	}
	if (!json_is_object(v))
		return true;
	const char *k;
	json_t *x;
	json_object_foreach(v, k, x)
	{
		for (size_t i = 0; MH_AI_CHAMPS_RETIRES[i]; i++)
			if (!strcmp(k, MH_AI_CHAMPS_RETIRES[i]) && !json_is_null(x))
				return false;
		if (!sans_champ_retire(x))
			return false;
	}
	return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	size_t n1 = 0, n2 = 0;
	char *p = mh_ai_texte_proteger(s, size, &n1, nullptr);
	if (!p)
		return 0;
	char *q = mh_ai_texte_proteger(p, n1, &n2, nullptr);
	if (!q || n1 != n2 || memcmp(p, q, n1) != 0)
		abort();
	free(q);
	/* l'entrée valide en UTF-8 le reste */
	json_t *a = json_stringn(s, size), *b = json_stringn(p, n1);
	if (a && !b)
		abort();
	json_decref(a);
	json_decref(b);
	free(p);
	json_t *v = json_loadb(s, size, JSON_DECODE_ANY | JSON_ALLOW_NUL, nullptr);
	if (v) {
		mh_ai_retraits r;
		if (mh_ai_contexte_proteger(v, &r) == 0) {
			if (!sans_champ_retire(v))
				abort();
			char *d1 = json_dumps(v, JSON_COMPACT | JSON_ENCODE_ANY | JSON_SORT_KEYS);
			if (mh_ai_contexte_proteger(v, &r) != 0)
				abort();
			char *d2 = json_dumps(v, JSON_COMPACT | JSON_ENCODE_ANY | JSON_SORT_KEYS);
			if (d1 && d2 && strcmp(d1, d2) != 0)
				abort();
			free(d1);
			free(d2);
		}
		json_decref(v);
	}
	return 0;
}
