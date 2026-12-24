/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lectures en base de la passerelle WebSocket des rovers, hors du fil réseau (propre au hub C).
 *
 * Un seul fil, lancé à la première demande, sert toutes les sessions sur une connexion à lui, hors
 * du groupe des routes : un groupe épuisé ou une base muette ne retient ni le fil réseau ni les
 * fils de travail. Connexion et requêtes sont abandonnées après MH_RWB_DELAI_S ; les demandes déjà
 * en file échouent alors toutes ensemble (la session redemande à son tic suivant). Le fil ferme sa
 * connexion et s'arrête après une minute sans demande.
 */
#ifndef MH_ROVER_WS_BASE_H
#define MH_ROVER_WS_BASE_H

#include <event2/event.h>
#include <jansson.h>
#include <stdint.h>

#include "compat.h"

#define MH_RWB_DELAI_S 5

typedef struct mh_rwb_demande mh_rwb_demande;

typedef enum {
	MH_RWB_CURSEUR,    /* dernier événement de l'appareil */
	MH_RWB_EVENEMENTS, /* événements après `apres` */
} mh_rwb_sorte;

typedef struct {
	bool ok;
	mh_rwb_sorte sorte;
	int64_t curseur;
	json_t *evenements; /* tableau, prêté le temps du rappel */
} mh_rwb_reponse;

/* Demande une lecture ; `rappel(arg, …)` est appelé une fois, dans la boucle `base` (le fil réseau),
 * sauf annulation. La demande n'est plus à toucher une fois le rappel commencé. NULL si la demande
 * n'a pas pu partir (aucun rappel). À appeler dans le fil réseau, comme mh_rwb_annuler. */
NODISCARD mh_rwb_demande *mh_rwb_demander(const char *url, struct event_base *base, const char *appareil,
					  mh_rwb_sorte sorte, int64_t apres,
					  void (*rappel)(void *arg, const mh_rwb_reponse *r), void *arg);
/* La session s'en va : plus de rappel. La demande est libérée, ici ou par le fil. */
void mh_rwb_annuler(mh_rwb_demande *d);
/* Arrêt du hub, avant de libérer la boucle et une fois toutes les demandes annulées : le fil est
 * prévenu, et attendu une seconde au plus (il n'emploie rien du reste du hub). */
void mh_rwb_arreter(void);

#endif
