/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Collectes connues et lecture de leur réglage (voir collecte.h). Sans base ni réseau : essayé par
 * tests/test_donnees_dispo.c et fuzz/fuzz_donnees_dispo.c. Propre au hub C.
 */
#include <jansson.h>
#include <string.h>

#include "collecte.h"

static const mh_collecte_def COLLECTES[] = {
    {"disponibilite", "Disponibilité des bases par quart d’heure",
     "pour chaque base en service et chaque quart d’heure : nombre de relevés et nombre de relevés où elle "
     "diffusait (aucune donnée personnelle)",
     false},
    {"rovers_distincts", "Rovers distincts sur 30 jours",
     "pour chaque jour et chaque base servie : une empreinte de chaque rover (SHA-256 salée de son adresse "
     "et, s’il en a un, de son compte d’appareil ; rien en clair) ; le sel change à chaque extinction",
     true},
    {"rtcm", "Messages RTCM par type",
     "pour chaque base suivie par le contrôle qualité et chaque heure : nombre et octets des messages de "
     "chaque type, et durée observée (aucune donnée personnelle)",
     false},
    {"ssr_ecarts", "Écarts des sources SSR par minute",
     "pour chaque source SSR comparée au combiné et chaque minute : écarts radial, tangentiel, normal et "
     "d’horloge (aucune donnée personnelle)",
     false},
};

size_t mh_collectes_nombre(void)
{
	return sizeof COLLECTES / sizeof COLLECTES[0];
}

const mh_collecte_def *mh_collecte_n(size_t i)
{
	return i < mh_collectes_nombre() ? &COLLECTES[i] : nullptr;
}

const mh_collecte_def *mh_collecte_trouver(const char *nom, size_t n)
{
	if (!nom)
		return nullptr;
	for (size_t i = 0; i < mh_collectes_nombre(); i++)
		if (strlen(COLLECTES[i].nom) == n && !memcmp(COLLECTES[i].nom, nom, n))
			return &COLLECTES[i];
	return nullptr;
}

bool mh_collecte_valeur_lire(const char *txt, size_t n, bool *actif)
{
	if (!txt || n == 0 || n > MH_COLLECTE_VALEUR_MAX || memchr(txt, '\0', n))
		return false;
	json_error_t e;
	json_t *v = json_loadb(txt, n, JSON_REJECT_DUPLICATES, &e);
	bool ok = false;
	if (json_is_object(v)) {
		json_t *a = json_object_get(v, "actif");
		if (json_is_boolean(a)) {
			*actif = json_is_true(a);
			ok = true;
		}
	}
	json_decref(v);
	return ok;
}
