/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Faux résolveur des essais de connexion (tests/faux_resolveur.c), lié dans l'exécutable d'essai :
 * il remplace getaddrinfo pour trois noms réservés aux essais, tout autre nom passe au résolveur du
 * système.
 *  - FR_V6_PUIS_V4 : ::1 puis 127.0.0.1, dans cet ordre (le « localhost » des runners GitHub) ;
 *  - FR_REFUS_PUIS_V4 : 127.0.0.2 puis 127.0.0.1 (même cas sans IPv6 : la première adresse refuse,
 *    la seconde écoute) ;
 *  - FR_ABSENT : EAI_NONAME (nom inconnu), sans réseau.
 * Les listes rendues sont celles du système mises bout à bout : freeaddrinfo du système les libère.
 */
#ifndef FAUX_RESOLVEUR_H
#define FAUX_RESOLVEUR_H

#include <stdint.h>

#define FR_V6_PUIS_V4 "v6-puis-v4.essai"
#define FR_REFUS_PUIS_V4 "refus-puis-v4.essai"
#define FR_ABSENT "absent.essai"

/* Prise d'écoute TCP sur 127.0.0.1 (port choisi par le système) : descripteur et *port, ou -1. */
int fr_ecoute_v4(uint16_t *port);
/* Vrai si le système crée des prises IPv6 (sinon ::1 échoue dès la création de la prise). */
bool fr_ipv6(void);
/* Port de 127.0.0.1 réservé sans écoute (connexion refusée) : descripteur à fermer, ou -1. */
int fr_port_refuse(uint16_t *port);

#endif
