/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * État de la bascule du caster, PROPRE AU HUB C : lecture seule du fichier d'état écrit par
 * `caster-bascule` (dépôt du caster, docs/bascule.md § 4), que le hub montre au personnel. Le hub
 * ne lance rien, n'écrit rien, ne touche ni au DNS ni au caster.
 *
 * Le fichier vient d'un autre programme : il est relu **strictement** (8192 octets au plus, objet
 * JSON sans clé en double, liste fermée de clés, types et bornes, chaînes sans caractère de
 * contrôle). Toute clé inconnue, manquante ou hors bornes refuse le fichier entier ; le hub ne
 * rend jamais que la copie qu'il a reconstruite, jamais le texte lu.
 */
#ifndef MH_SECOURS_CASTER_H
#define MH_SECOURS_CASTER_H

#include <stddef.h>

#include <jansson.h>

#include "compat.h"

enum {
	MH_SC_FICHIER_MAX = 8192,
	MH_SC_OBSERVATEURS_MAX = 5,
	MH_SC_NOM_MAX = 32,       /* nom d'un observateur : [a-z0-9_-]{1,32} */
	MH_SC_DNS_NOM_MAX = 255,  /* nom DNS en texte */
	MH_SC_ADRESSE_MAX = 45,   /* adresse IPv4 ou IPv6 en texte */
	MH_SC_TEXTE_MAX = 256,    /* dns_resultat, alerte (octets UTF-8) */
};

/* Analyse `texte` (n octets). 0 : *out reçoit un objet neuf, reconstruit clé par clé (à libérer
 * par json_decref) ; -1 : refusé, raison courte dans err. */
NODISCARD int mh_sc_analyser(const char *texte, size_t n, json_t **out, char *err, size_t errn);

#endif
