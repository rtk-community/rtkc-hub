/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : réponse de l’API Messages du fournisseur d’IA (src/ai.c, « Demander à l’assistant IA »).
 * Entrée : 2 octets de statut HTTP (100 + valeur modulo 500), puis le corps reçu.
 * Propriétés : jamais de plantage ; 0 (réponse lue : texte et modèle en UTF-8 valide, modèle non
 * vide) ou -1 (message d'erreur non vide, en UTF-8 valide).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ai.h"
#include "http.h"
#include "text.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 2)
		return 0;
	int status = 100 + (data[0] << 8 | data[1]) % 500;
	mh_ai_answer a;
	mh_buf err;
	mh_buf_init(&err, 0);
	int rc = mh_ai_parse(status, (const char *)data + 2, size - 2, "modele-modele", &a, &err);
	if (rc == 0) {
		if (!a.text || !a.model || !*a.model || !mh_utf8_valid(a.text, strlen(a.text)) ||
		    !mh_utf8_valid(a.model, strlen(a.model)) || err.len)
			abort();
		free(a.text);
		free(a.model);
	} else if (rc == -1) {
		if (!err.len || mh_buf_failed(&err) || !mh_utf8_valid(err.data, err.len))
			abort();
	} else {
		abort();
	}
	mh_buf_free(&err);
	return 0;
}
