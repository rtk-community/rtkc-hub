/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Bases qui diffusent maintenant, PROPRE AU HUB C (données des maquettes Vigie, chantier 1) : lecture
 * de la réponse de /adm/api/v1/livesources du caster (instantané, rien n'est gardé).
 *
 * Forme lue (celle que le back-office affiche dans Caster › État) :
 *   { "LOCAL": { "hostname": …, "livesources": { clé: { "mountpoint": "QVNT", "state": "RUNNING", … } } },
 *     "<autre nœud>": { "livesources": { … } } }
 * Une source compte comme diffusant si elle figure dans un `livesources` avec l'état « RUNNING »
 * (ou sans état). Son nom est `mountpoint` s'il est donné, sinon sa clé. Tout le reste est ignoré.
 */
#ifndef MH_BASES_LIVE_H
#define MH_BASES_LIVE_H

#include <stddef.h>

#include "compat.h"

/* Noms des sources qui diffusent, triés et sans doublon, en UTF-8 valide et sans octet nul. */
typedef struct {
	char **v;
	size_t n;
} mh_live_set;

/* 0 et l'ensemble (à libérer), ou -1 si le texte n'est pas un objet JSON (ensemble vide). */
NODISCARD int mh_live_parse(const char *s, size_t n, mh_live_set *out);
/* Vrai si `mp` (de longueur n) est dans l'ensemble. */
NODISCARD bool mh_live_has(const mh_live_set *set, const char *mp, size_t n);
void mh_live_free(mh_live_set *set);

#endif
