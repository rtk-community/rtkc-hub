// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de la limite des lignes « bad request » (src/journal/refus.c ; journaux.md § 3.1) :
// une ligne par adresse et par minute, refus tus comptés et annoncés, table bornée.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <string.h>

#include "harnais.h"
#include "journal/refus.h"

[[nodiscard]] static struct adresse adresse(const char *texte)
{
	struct adresse a = {};
	VERIFIE(adresse_lire(texte, &a));
	return a;
}

static void essai_une_par_minute(void)
{
	struct limite_refus l = {};
	struct adresse a = adresse("192.0.2.7");
	uint64_t tus = 9;
	uint64_t autres = 9;
	VERIFIE(limite_refus_passer(&l, &a, 1000, &tus, &autres));
	VERIFIE_ENTIERS((long long)tus, 0);
	VERIFIE_ENTIERS((long long)autres, 0);
	// Même adresse, autre port, dans la minute : rien, jusqu'à la dernière seconde.
	a.port = 4000;
	for (time_t h = 1000; h < 1000 + REFUS_PERIODE_S; h++) {
		VERIFIE(!limite_refus_passer(&l, &a, h, &tus, &autres));
	}
	// La minute finie : une ligne, qui annonce les refus tus.
	VERIFIE(limite_refus_passer(&l, &a, 1000 + REFUS_PERIODE_S, &tus, &autres));
	VERIFIE_ENTIERS((long long)tus, REFUS_PERIODE_S);
	VERIFIE_ENTIERS((long long)autres, 0);
	// Le compteur est reparti de zéro.
	VERIFIE(limite_refus_passer(&l, &a, 1000 + 2 * REFUS_PERIODE_S, &tus, &autres));
	VERIFIE_ENTIERS((long long)tus, 0);
}

static void essai_adresses_separees(void)
{
	struct limite_refus l = {};
	struct adresse a = adresse("192.0.2.7");
	struct adresse b = adresse("192.0.2.8");
	uint64_t tus = 0;
	uint64_t autres = 0;
	VERIFIE(limite_refus_passer(&l, &a, 50, &tus, &autres));
	VERIFIE(limite_refus_passer(&l, &b, 50, &tus, &autres));
	VERIFIE(!limite_refus_passer(&l, &a, 51, &tus, &autres));
	VERIFIE(!limite_refus_passer(&l, &b, 51, &tus, &autres));
	// IPv6 : comptée par préfixe /64 ; IPv4 écrite en IPv6 : la même que l'IPv4.
	struct adresse c = adresse("2001:db8::1");
	struct adresse d = adresse("2001:db8::2");
	struct adresse e = adresse("2001:db8:0:1::1");
	struct adresse f = adresse("::ffff:192.0.2.7");
	VERIFIE(limite_refus_passer(&l, &c, 51, &tus, &autres));
	VERIFIE(!limite_refus_passer(&l, &d, 51, &tus, &autres));
	VERIFIE(limite_refus_passer(&l, &e, 51, &tus, &autres));
	VERIFIE(!limite_refus_passer(&l, &f, 51, &tus, &autres));
}

static void essai_horloge_qui_recule(void)
{
	struct limite_refus l = {};
	struct adresse a = adresse("192.0.2.7");
	uint64_t tus = 0;
	uint64_t autres = 0;
	VERIFIE(limite_refus_passer(&l, &a, 5000, &tus, &autres));
	VERIFIE(!limite_refus_passer(&l, &a, 5001, &tus, &autres));
	VERIFIE(limite_refus_passer(&l, &a, 100, &tus, &autres)); // jamais bloqué par un recul
	VERIFIE_ENTIERS((long long)tus, 1);
	VERIFIE(!limite_refus_passer(&l, &a, 101, &tus, &autres));
}

// Plus d'adresses que de cases dans la même minute : les suivantes sont comptées, pas écrites ;
// le compte est annoncé par la ligne suivante, une seule fois ; une case dont la minute est
// finie est reprise, et ses refus tus ne sont pas perdus.
static void essai_table_pleine(void)
{
	struct limite_refus l = {};
	uint64_t tus = 0;
	uint64_t autres = 0;
	for (int k = 0; k < REFUS_CASES; k++) {
		struct adresse a = adresse("10.0.0.1"); // 10.0.(k / 250).(1 + k % 250)
		a.octets[2] = (unsigned char)(k / 250);
		a.octets[3] = (unsigned char)(1 + k % 250);
		VERIFIE(limite_refus_passer(&l, &a, 200, &tus, &autres));
		VERIFIE_ENTIERS((long long)autres, 0);
	}
	struct adresse x = adresse("10.9.9.9");
	struct adresse y = adresse("10.9.9.10");
	VERIFIE(!limite_refus_passer(&l, &x, 201, &tus, &autres));
	VERIFIE(!limite_refus_passer(&l, &y, 201, &tus, &autres));
	VERIFIE(!limite_refus_passer(&l, &x, 202, &tus, &autres));
	// Première adresse, encore dans sa minute : un refus tu de plus, sur sa case.
	struct adresse premiere = adresse("10.0.0.1");
	VERIFIE(!limite_refus_passer(&l, &premiere, 203, &tus, &autres));
	// La minute finie : x reprend une case (celle de la première adresse, avec son refus tu).
	VERIFIE(limite_refus_passer(&l, &x, 200 + REFUS_PERIODE_S, &tus, &autres));
	VERIFIE_ENTIERS((long long)tus, 0);
	VERIFIE_ENTIERS((long long)autres, 3 + 1);
	VERIFIE(limite_refus_passer(&l, &y, 200 + REFUS_PERIODE_S, &tus, &autres));
	VERIFIE_ENTIERS((long long)autres, 0); // annoncé une seule fois
}

// Les compteurs s'arrêtent au plus grand nombre au lieu de repartir de zéro.
static void essai_compteurs_bornes(void)
{
	struct limite_refus l = {};
	struct adresse a = adresse("192.0.2.8");
	uint64_t tus = 0;
	uint64_t autres = 0;
	VERIFIE(limite_refus_passer(&l, &a, 10, &tus, &autres));
	l.cases[0].tus = UINT64_MAX - 1;
	VERIFIE(!limite_refus_passer(&l, &a, 11, &tus, &autres));
	VERIFIE(!limite_refus_passer(&l, &a, 12, &tus, &autres));
	VERIFIE(l.cases[0].tus == UINT64_MAX);
	VERIFIE(limite_refus_passer(&l, &a, 10 + REFUS_PERIODE_S, &tus, &autres));
	VERIFIE(tus == UINT64_MAX);
	// Même borne pour les refus des autres adresses (table pleine).
	struct limite_refus m = {};
	struct adresse x = adresse("198.51.100.0");
	for (size_t k = 0; k < REFUS_CASES; k++) {
		x.octets[3] = (unsigned char)k;
		VERIFIE(limite_refus_passer(&m, &x, 100, &tus, &autres));
	}
	m.tus_autres = UINT64_MAX - 1;
	struct adresse b = adresse("203.0.113.1");
	VERIFIE(!limite_refus_passer(&m, &b, 101, &tus, &autres));
	VERIFIE(m.tus_autres == UINT64_MAX);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_une_par_minute);
	ESSAI(essai_adresses_separees);
	ESSAI(essai_horloge_qui_recule);
	ESSAI(essai_table_pleine);
	ESSAI(essai_compteurs_bornes);
	return harnais_bilan();
}
