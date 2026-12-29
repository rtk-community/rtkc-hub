/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Places de connexion par adresse (propre au hub C) : le serveur compte les connexions ouvertes de
 * chaque adresse et n'en accepte pas plus de HUB_MAX_CONNECTIONS_PER_IP. Une adresse IPv6 compte avec
 * son réseau /64 ; « ::ffff:a.b.c.d » compte comme l'IPv4. Un seul fil s'en sert (le fil réseau).
 */
#ifndef MH_PLACES_H
#define MH_PLACES_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

#define MH_PLACES_CASES 1024

typedef struct mh_place mh_place;

typedef struct {
	mh_place *cases[MH_PLACES_CASES];
	unsigned max; /* connexions permises par adresse ; 0 : sans limite */
} mh_places;

/* Une place de plus pour l'adresse `ip` (4 ou 16 octets) : la même pour toutes ses connexions, chacune à
 * rendre avec mh_places_rendre. nullptr si l'adresse a déjà `max` places (ou mémoire). */
NODISCARD mh_place *mh_places_prendre(mh_places *t, const unsigned char *ip, size_t len);
/* Rend la place (nullptr : rien). */
void mh_places_rendre(mh_places *t, mh_place *p);

/* Temps laissé pour `octets` octets : `base_s`, plus une seconde par Kio. Un envoi long légitime
 * (sauvegarde, firmware) a donc un délai à sa taille ; un échange qui n'avance pas est fermé. */
int64_t mh_delai_transfert(unsigned base_s, uint64_t octets);

#endif
