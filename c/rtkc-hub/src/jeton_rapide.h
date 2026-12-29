/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Empreinte d'un jeton tiré au hasard par le hub (mh_random_token : 32 caractères parmi 57, environ 186 bits), vérifiée
 * par une seule somme SHA-256 au lieu d'un calcul argon2 à chaque appel. Jamais pour un mot de passe choisi par une
 * personne : lui garde mh_password_hash.
 *
 * La forme écrite reste une chaîne argon2 complète, dont le champ « data » porte la somme rapide :
 *   $argon2id$v=19$m=19456,t=2,p=1,data=<SHA-256>$<sel>$<empreinte argon2 du jeton et de data>
 * Un hub d'avant ce format la vérifie sans rien changer (il fait le calcul argon2) : revenir à la version précédente
 * garde les mêmes jetons.
 *
 * Jetons déjà donnés : ceux des Stations (station_tokens) passent à cette forme à leur premier usage. L'ancien jeton de
 * télémétrie d'une base (bases.api_token_hash) reste accepté sans être converti : il garde le calcul argon2 complet.
 */
#ifndef MH_JETON_RAPIDE_H
#define MH_JETON_RAPIDE_H

#include <stddef.h>

#include "mh_auth.h"

/* Empreinte d'un jeton neuf ; -1 si l'aléa ou argon2 manque. */
NODISCARD int mh_jeton_empreinte(const char *secret, size_t n, char out[MH_PHC_MAX]);

typedef enum {
	MH_JETON_FAUX = 0,
	MH_JETON_BON,
	MH_JETON_BON_ANCIEN, /* juste, mais empreinte d'avant ce format : à convertir */
} mh_jeton_verdict;

/* Compare le secret à l'empreinte lue en base, à temps constant. */
NODISCARD mh_jeton_verdict mh_jeton_verifier(const char *secret, size_t n, const char *empreinte, size_t len);

#endif
