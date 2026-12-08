/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Nom du hub affiché en tête de chaque page (interface Vigie), PROPRE AU HUB C : réglage
 * « hub:name » de la table settings, changé par l'administrateur (décision du propriétaire du
 * 15/12/2026 : « nom paramétrable dans le hub » ; page Système › Serveur, « Titre affiché »,
 * vide = « RTKC Hub »). Sans réglage : MH_NOM_HUB_DEFAUT.
 *
 * Cœur pur (ni base ni réseau), essayé par tests/test_nom_hub.c et fuzz/fuzz_nom_hub.c : le texte
 * proposé est nettoyé puis vérifié avant d'être gardé. Rien de personnel : c'est un nom de service.
 */
#ifndef MH_NOM_HUB_H
#define MH_NOM_HUB_H

#include <stddef.h>

#define MH_NOM_HUB_DEFAUT "RTKC Hub"
#define MH_NOM_HUB_CLE "hub:name"
/* Longueur maximale, en caractères (points de code), après nettoyage. */
#define MH_NOM_HUB_MAX 60

typedef enum {
	MH_NOM_OK = 0,     /* *out : nom nettoyé (alloué), non vide */
	MH_NOM_VIDE,       /* rien après nettoyage : retour au nom par défaut, *out nul */
	MH_NOM_TROP_LONG,  /* plus de MH_NOM_HUB_MAX caractères */
	MH_NOM_INVALIDE,   /* UTF-8 invalide, ou caractère refusé (voir nom_hub.c) */
	MH_NOM_MEMOIRE,
} mh_nom_res;

/* Nettoie `s` (n octets) : caractères de contrôle (Cc) ôtés, blancs Unicode retirés au début et à
 * la fin, suites de blancs réduites à une espace. Refuse l'UTF-8 invalide, les séparateurs de
 * ligne et de paragraphe (U+2028, U+2029) et les contrôles de direction du texte (U+200E, U+200F,
 * U+202A à U+202E, U+2066 à U+2069), qui permettraient d'afficher un nom trompeur. */
[[nodiscard]] mh_nom_res mh_nom_hub_nettoyer(const char *s, size_t n, char **out);

/* Message en français pour un refus (jamais nul). */
const char *mh_nom_hub_raison(mh_nom_res r);

#endif
