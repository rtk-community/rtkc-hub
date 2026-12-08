/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Page publique /rover : l'application web des rovers dans le style Vigie. Fonctions pures, sans
 * base ni réseau.
 *
 * Seule page publique avec des scripts : la liaison au récepteur (Web Serial, WebUSB, Web Bluetooth)
 * et les corrections (passerelle WebSocket du hub) se font dans le navigateur. Les scripts sont des
 * fichiers du hub (vigie/rover-liaisons.js, vigie/rover.js), intégrés au programme ; rien en ligne.
 * Le serveur écrit l'état de départ (rien de relié, aucune correction, aucune position) ; le script
 * le met à jour avec le même balisage. Aucune position n'est écrite par le serveur : celle du
 * récepteur et les points relevés restent dans le navigateur.
 */
#ifndef MH_PUBLIQUES_ROVER_H
#define MH_PUBLIQUES_ROVER_H

#include "buf.h"
#include "compat.h"
#include "publiques.h"

/* Nom de l'application : « <nom du hub> Rover », « RTKC Rover » quand le nom n'est pas réglé ou
 * qu'il est le nom par défaut (« RTKC Hub », D2). Écrit échappé dans `b`. */
void mh_pub_rover_nom(mh_buf *b, const char *nom_hub);

/* Ce que la page ajoute dans <head> : manifeste, icône et scripts (adresses du hub). */
NODISCARD const char *mh_pub_rover_tete(mh_pub_langue l);

/* Corps de la page, partie dessinée (du titre à la grille des quatre panneaux). */
void mh_pub_rover_page(mh_buf *b, mh_pub_langue l, const mh_pub_donnees *d);

/* Partie ajoutée (fonctions de l'ancien écran sans place dans le dessin), écrite après le pied. */
void mh_pub_rover_ajouts(mh_buf *b, mh_pub_langue l, const mh_pub_donnees *d);

/* Corps de la page « fonction éteinte » servie en 404 quand /rover est éteinte (gabarit des pages
 * publiques autour). */
void mh_pub_rover_eteinte(mh_buf *b, mh_pub_langue l);

/* Manifeste de l'application installable (JSON), au nom du hub. */
void mh_pub_rover_manifeste(mh_buf *b, mh_pub_langue l, const char *nom_hub);

/* Icône de l'application (SVG, couleurs fixes : une icône d'écran d'accueil n'a pas de thème). */
extern const char MH_PUB_ROVER_ICONE[];

#endif
