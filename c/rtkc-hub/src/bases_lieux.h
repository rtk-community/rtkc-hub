/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Pays, région et département d'une position (GET /api/v1/bases-extras, PROPRE AU HUB C), gardés
 * en mémoire : chaque fond de carte (statics_carte.h) n'est lu et analysé qu'une fois, et chaque
 * position (lat, lon) n'est localisée qu'une fois. Avant, chaque requête relisait les fonds (monde,
 * pays, départements) et localisait les 1 400 bases d'un gros hub, soit 0,8 s par requête.
 *
 * Même résultat qu'avant (même recherche, bases_region.h). Invalidation :
 *   - une base qui bouge change de (lat, lon) : sa nouvelle position est localisée ;
 *   - des fonds rechargés ou libérés (mh_carte_generation change) : tout est oublié.
 * Mémoire bornée : au plus MH_LIEUX_MAX positions gardées (tout est oublié au-delà, puis
 * reconstruit au fil des requêtes) ; les fonds analysés (5,6 Mo de texte livré) restent jusqu'à
 * mh_lieux_vider. Fils : un seul verrou ; les objets rendus sont neufs (rien de partagé entre
 * requêtes). Aucune donnée de visiteur : seulement les positions des bases.
 */
#ifndef MH_BASES_LIEUX_H
#define MH_BASES_LIEUX_H

#include <jansson.h>

#include "compat.h"

#ifndef MH_LIEUX_MAX
#define MH_LIEUX_MAX 32768 /* réduit par l'essai (tests/test_bases_lieux.c) ; 20 000 bases du banc de charge */
#endif

/* Code à proposer à la création ou à la lecture d'une seule fiche. Chaîne
 * vide si la carte ne suffit pas, notamment sur une côte ou une frontière. */
void mh_lieux_pays(double lat, double lon, char pays[4]);

/* Pays, région, département de (lat, lon) : objets {id, name} neufs (à libérer) ou null JSON
 * (nul si la mémoire manque) ; rid[16] : id de la région (vide si aucune ou id trop long). */
void mh_lieux_localiser(double lat, double lon, json_t **pays, json_t **reg, json_t **dep, char rid[16]);

/* Zone d'un rover pour Vigie (continent, pays, région ; même recherche que zone() de
 * vigie/rovers-commun.js), calculée au centre de sa maille de 0,01° (un kilomètre environ) et gardée :
 * au plus MH_ZONES_MAX mailles (tout est oublié au-delà). Nul : en mer (aucun pays), position
 * illisible, ou mémoire. La zone rendue est partagée et vit jusqu'au prochain rechargement des fonds
 * (mh_lieux_vider ou mh_carte_generation qui change) : ne pas la libérer. Pour la vue « grand réseau »
 * des rovers (routes_grand_reseau.c, propre au hub C). */
#ifndef MH_ZONES_MAX
#define MH_ZONES_MAX 262144
#endif
typedef struct {
	char cont[32];  /* « Europe »… (vide si le fond n'en donne pas) */
	char pays[8];   /* « FRA » */
	char *pays_nom, *pays_en;
	bool a_region;
	char region[24];
	char *reg_nom, *reg_en;
} mh_zone;
const mh_zone *mh_lieux_zone(double lat, double lon);

/* Oublie tout (fonds analysés, positions) : à l'arrêt, après mh_carte_free. */
void mh_lieux_vider(void);

/* Nombre de positions gardées, pour les essais. */
size_t mh_lieux_compte(void);

#endif
