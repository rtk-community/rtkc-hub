// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Limite des lignes « bad request » du journal général (docs/contrats/journaux.md § 3.1,
// décision du propriétaire du 06/12/2026, issue 86) : une requête refusée avant le journal
// d'accès laisse une ligne, mais au plus une par adresse et par minute, pour qu'une rafale ne
// remplisse pas le disque. Fonctions pures : l'heure est donnée par l'appelant.

#ifndef CASTER_JOURNAL_REFUS_H
#define CASTER_JOURNAL_REFUS_H

#include <stdint.h>
#include <time.h>

#include "net/adresse.h"

enum {
	REFUS_CASES = 64,     // adresses suivies en même temps ; au-delà : compté, pas écrit
	REFUS_PERIODE_S = 60, // une ligne par adresse dans cette durée
};

struct refus_case {
	struct adresse cle; // adresse_cle() : IPv4 telle quelle, IPv6 réduite à son /64
	time_t debut;       // heure de la dernière ligne écrite pour cette adresse
	uint64_t tus;       // refus non écrits depuis cette ligne
	bool prise;
};

struct limite_refus {
	struct refus_case cases[REFUS_CASES];
	uint64_t tus_autres; // refus non écrits d'adresses sans case, ou dont la case a été reprise
};

// Un refus de l'adresse `a` à l'heure `maintenant`. Vrai : écrire une ligne ; `*tus` reçoit alors
// le nombre de refus de cette adresse non écrits depuis sa ligne précédente, et `*autres` celui
// des refus d'autres adresses jamais annoncés (les deux compteurs repartent de zéro). Faux : ne
// rien écrire (le refus est compté). Une horloge qui recule ne bloque rien : la minute est
// tenue pour finie.
[[nodiscard]] bool limite_refus_passer(struct limite_refus *l, const struct adresse *a, time_t maintenant,
				       uint64_t *tus, uint64_t *autres);

#endif
