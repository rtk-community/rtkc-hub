/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* « Demander à l’assistant IA » (ai.rs) : lecture de la réponse de l'API Messages. */
#ifndef MH_AI_H
#define MH_AI_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

typedef struct {
	char *text, *model; /* alloués */
	uint32_t in, out;
} mh_ai_answer;

/* Réponse de statut `status` et de corps `body` (octets reçus) : comme ai::ask après `send` —
 * texte avec pertes, serde_json::from_str::<ApiResponse>, statut, blocs « text » joints par « \n »,
 * modèle (celui de la demande si absent ou vide), jetons. 0 et `a` rempli ; -1 et le message
 * d'erreur d'anyhow dans `err` ; -2 si la mémoire manque. */
NODISCARD int mh_ai_parse(int status, const char *body, size_t n, const char *model, mh_ai_answer *a, mh_buf *err);

#endif
