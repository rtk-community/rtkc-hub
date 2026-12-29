/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Partage des places de l'appairage entre les demandeurs : en tout, par adresse et par réseau d'adresses.
 *   adresse : l'adresse IPv4, ou le réseau IPv6 /64 (un même équipement change d'adresse dans son /64) ;
 *   réseau  : IPv4 /24, IPv6 /48 (ce qu'un fournisseur donne à un client ou à un site).
 * Un réseau prend au plus la moitié des places : les autres demandeurs gardent le reste.
 */
#ifndef MH_APPAIRAGE_PLACES_H
#define MH_APPAIRAGE_PLACES_H

#include <libpq-fe.h>
#include <stdint.h>

#include "compat.h"

typedef enum {
	MH_PROCHE_NON = 0,
	MH_PROCHE_RESEAU,
	MH_PROCHE_ADRESSE,
} mh_proche;

/* Deux adresses écrites en texte. Illisibles : même adresse seulement si les textes sont identiques. */
NODISCARD mh_proche mh_adresses_proches(const char *a, const char *b);

typedef struct {
	int64_t tout, adresse, reseau;
	int64_t cle; /* de la même clé de Station ; rempli par l'appelant */
} mh_places;

/* Lignes (peer_ip, nombre) d'un relevé groupé par adresse. */
NODISCARD mh_places mh_places_compter(const PGresult *r, const char *ip);

/* Au plus cette part des places pour un même réseau ; jamais moins que la part d'une adresse. */
NODISCARD int64_t mh_places_reseau(int64_t tout, int64_t par_adresse);

typedef enum {
	MH_PLACE_LIBRE = 0,
	MH_PLACE_ADRESSE,
	MH_PLACE_RESEAU,
	MH_PLACE_TOUT,
} mh_place_refus;

/* Une demande de plus est-elle possible ? `connue` : Station déjà reliée à ce hub. Elle n'est comptée ni par adresse ni par
 * réseau et dispose de places en plus (un dixième de `tout`), que les autres demandes ne prennent pas. Cela vaut pour
 * `par_adresse` demandes de sa clé (`p.cle`) : à l'ouverture, la clé est annoncée, pas encore prouvée par une signature.
 * Au-delà, sa demande suit les règles d'une Station inconnue. */
NODISCARD mh_place_refus mh_place_libre(mh_places p, int64_t tout, int64_t par_adresse, bool connue);

#endif
