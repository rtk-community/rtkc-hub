/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Codes stables des messages du hub (alertes, causes, résumés de la surveillance), PROPRE AU HUB C :
 * le texte français que le hub écrit reste tel quel (compatibilité avec le hub Rust) ; ce module le
 * reconnaît d'après les gabarits de la table et rend un code et ses paramètres, que l'interface
 * Vigie traduit (vigie/messages.js, français et anglais). Un texte qu'aucun gabarit ne décrit
 * n'a pas de code : la page montre alors le texte du hub. Documentation : docs/hub-c/suivi.md.
 *
 * Gabarits : texte exact du hub, avec des emplacements {n} (n de 0 à 9, dans l'ordre) :
 *   {n}   texte tel quel ;
 *   {n*}  message reconnu si possible (objet {msg_code, params}), sinon texte ;
 *   {n!}  message qui doit être reconnu ;
 *   {n;}  liste séparée par « ; », {n,} liste séparée par « , » (tableau, chaque élément reconnu
 *         si possible).
 */
#ifndef MH_MESSAGES_HUB_H
#define MH_MESSAGES_HUB_H

#include <jansson.h>
#include <stddef.h>

#include "compat.h"

typedef struct {
	const char *code, *fr;
} mh_msg_gabarit;

/* Table des gabarits, dans l'ordre où ils sont essayés (le plus de texte fixe d'abord). */
extern const mh_msg_gabarit mh_msg_gabarits[];
extern const size_t mh_msg_ngabarits;

/* Objet {"msg_code": code, "params": [...]} si le texte (UTF-8, n octets) est reconnu, sinon nullptr. */
NODISCARD json_t *mh_msg_reconnaitre(const char *texte, size_t n);

/* Pour chaque objet du tableau `items` dont le champ `champ` est un texte reconnu, ajoute les
 * champs `code` (le code) et `params` (ses paramètres). Rien n'est changé pour les autres. */
void mh_msg_annoter(json_t *items, const char *champ, const char *code, const char *params);

/* Paramètre « codes » d'une route : codes joints seulement s'il vaut « true » ou « 1 ». Tout autre
 * valeur, ou son absence, laisse la réponse identique à celle du hub Rust (qui ignore ce champ). */
bool mh_msg_codes_demandes(bool present, const char *v, size_t n);

#endif
