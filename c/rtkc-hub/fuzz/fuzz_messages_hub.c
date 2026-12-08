/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : reconnaissance des messages du hub (src/messages_hub.c, propre au hub C). Les
 * textes viennent de la table des alertes ; certains reprennent un texte venu de l'extérieur (nom
 * d'une Station, erreur d'un flux). Propriétés : jamais de plantage, de lecture hors du tampon ni
 * de fuite ; un résultat porte un code de la table et une liste de paramètres.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "messages_hub.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size > 4096)
		return 0;
	json_t *r = mh_msg_reconnaitre((const char *)data, size);
	if (r) {
		const char *c = json_string_value(json_object_get(r, "msg_code"));
		bool connu = false;
		for (size_t i = 0; c && i < mh_msg_ngabarits && !connu; i++)
			connu = !strcmp(mh_msg_gabarits[i].code, c);
		if (!connu || !json_is_array(json_object_get(r, "params")))
			abort();
		json_decref(r);
	}
	return 0;
}
