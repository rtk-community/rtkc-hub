// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais des totaux de rovers (src/evt/totaux.c, contrat des événements § 4.7) : lecture stricte
// et exacte des GGA (bords des cases, sud et ouest), identité (compte, sinon adresse), une case
// par identité et par période, règle de publication (≥ 5 rovers, regroupement en 0,1°, jamais une
// mère et ses petites cases), attaque par fausses GGA, horloge qui recule, table bornée.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "evt/totaux.h"
#include "harnais.h"

// Phrase GGA avec sa somme de contrôle calculée.
static void gga(const char *corps, char *sortie, size_t n)
{
	unsigned int s = 0;
	for (const char *p = corps; *p != '\0'; p++) {
		s ^= (unsigned char)*p;
	}
	int r = snprintf(sortie, n, "$%s*%02X", corps, s);
	if (r < 0 || (size_t)r >= n) {
		sortie[0] = '\0';
	}
}

[[nodiscard]] static bool lire(const char *corps, int32_t *la, int32_t *lo)
{
	char t[256];
	gga(corps, t, sizeof t);
	return totaux_gga(t, strlen(t), la, lo);
}

static void essai_gga(void)
{
	int32_t la = 0;
	int32_t lo = 0;
	// 48° 07,038' = 48,1173° ; 11° 31' = 11,5167°.
	VERIFIE(lire("GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", &la, &lo));
	VERIFIE(la == 4811 && lo == 1151);
	// Sud et ouest : vers le bas. 33° 51' = 33,85° (case -3385) ; 70° 45' = 70,75°.
	VERIFIE(lire("GNGGA,000000,3351.000,S,07045.000,W,4,12,0.7,500,M,0,M,1.0,0001", &la, &lo));
	VERIFIE(la == -3385 && lo == -7075);
	VERIFIE(lire("GNGGA,000000,3351.0001,S,07045.00000001,W,5,12,0.7,500,M,0,M,,", &la, &lo));
	VERIFIE(la == -3386 && lo == -7076);
	// Bords exacts (relecture M1) : 0° 16,2' = 0,27° → case 27, pas 26 ; 0° 0,6' = 0,01°.
	VERIFIE(lire("GPGGA,1,0016.2000,N,00000.6,E,1,08,0.9,0,M,0,M,,", &la, &lo));
	VERIFIE(la == 27 && lo == 1);
	VERIFIE(lire("GPGGA,1,0016.19999999,N,00000.59999999,W,1,08,0.9,0,M,0,M,,", &la, &lo));
	VERIFIE(la == 26 && lo == -1);
	VERIFIE(lire("GPGGA,1,0000.00000001,S,00000,E,1,08,0.9,0,M,0,M,,", &la, &lo));
	VERIFIE(la == -1 && lo == 0);
	// Pôle et antiméridien : bornes comprises.
	VERIFIE(lire("GPGGA,1,9000.0,N,18000.0,W,1,08,0.9,0,M,0,M,,", &la, &lo));
	VERIFIE(la == 9000 && lo == -18000);
	// Bord exact, toutes les positions au centième de minute d'un degré (9 000 essais à la relecture).
	for (int m = 0; m < 6000; m++) {
		char corps[128];
		int r = snprintf(corps, sizeof corps, "GPGGA,1,00%02d.%02d,N,00000.0,E,1,08,0.9,0,M,0,M,,", m / 100, m % 100);
		VERIFIE(r > 0 && (size_t)r < sizeof corps);
		VERIFIE(lire(corps, &la, &lo) && la == m / 60); // m/100 minutes ; case = m/100/0,6
	}
	// Somme fausse, qualités 0, 6, 7, 8 (pas de position, estimée, saisie, simulateur), champs
	// illisibles : refusés.
	VERIFIE(!totaux_gga("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*00", 66, &la, &lo));
	VERIFIE(!lire("GPGGA,123519,4807.038,N,01131.000,E,0,08,0.9,545.4,M,46.9,M,,", &la, &lo));
	VERIFIE(!lire("GPGGA,123519,4807.038,N,01131.000,E,6,08,0.9,545.4,M,46.9,M,,", &la, &lo));
	VERIFIE(!lire("GPGGA,123519,4807.038,N,01131.000,E,7,08,0.9,545.4,M,46.9,M,,", &la, &lo));
	VERIFIE(!lire("GPGGA,123519,4807.038,N,01131.000,E,8,08,0.9,545.4,M,46.9,M,,", &la, &lo));
	VERIFIE(!lire("GPGGA,123519,,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", &la, &lo));
	VERIFIE(!lire("GPGGA,123519,4807.038,X,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", &la, &lo));
	VERIFIE(!lire("GPGGA,123519,4860.000,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", &la, &lo)); // 60 minutes
	VERIFIE(!lire("GPGGA,123519,9000.001,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", &la, &lo)); // > 90°
	VERIFIE(!lire("GPGGA,123519,4807.038,N,18000.001,E,1,08,0.9,545.4,M,46.9,M,,", &la, &lo)); // > 180°
	VERIFIE(!lire("GPGGA,123519,48a7.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", &la, &lo));
	VERIFIE(!lire("GPGGA,123519,4807.038,N,1131.000,E,1,08,0.9,545.4,M,46.9,M,,", &la, &lo)); // 2 chiffres
	VERIFIE(!lire("GPGGA,123519,4807.,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", &la, &lo));     // point seul
	VERIFIE(!lire("GPGGA,123519,4807.123456789,N,01131.0,E,1,08,0.9,545.4,M,46.9,M,,", &la, &lo)); // 9 déc.
	VERIFIE(!lire("GPGGA,123519,4807.0.3,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", &la, &lo));
	VERIFIE(!lire("GPRMC,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", &la, &lo));
	VERIFIE(!lire("GPGGA,123519,4807.038,N", &la, &lo));
	VERIFIE(!totaux_gga("", 0, &la, &lo));
	char t[256];
	gga("GPGGA,1,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", t, sizeof t);
	VERIFIE(!totaux_gga(t, strlen(t) - 1, &la, &lo)); // somme coupée
}

static void essai_texte(void)
{
	char t[16];
	totaux_texte(4885, 2, t, sizeof t);
	VERIFIE_CHAINES(t, "48.85");
	totaux_texte(-1, 2, t, sizeof t);
	VERIFIE_CHAINES(t, "-0.01");
	totaux_texte(-339, 1, t, sizeof t);
	VERIFIE_CHAINES(t, "-33.9");
	totaux_texte(23, 1, t, sizeof t);
	VERIFIE_CHAINES(t, "2.3");
	totaux_texte(-18000, 2, t, sizeof t);
	VERIFIE_CHAINES(t, "-180.00");
	totaux_texte(4885, 2, t, 5); // trop court : vide, jamais coupé
	VERIFIE_CHAINES(t, "");
}

static void essai_identite(void)
{
	struct adresse a4 = {.famille = AF_INET, .octets = {192, 0, 2, 7}};
	struct adresse b4 = {.famille = AF_INET, .octets = {192, 0, 2, 8}};
	struct adresse v4 = {.famille = AF_INET6, .octets = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 192, 0, 2, 7}};
	struct adresse a6 = {.famille = AF_INET6, .octets = {0x20, 0x01, 0x0d, 0xb8, 0, 1, 0, 0}};
	struct adresse b6 = {.famille = AF_INET6, .octets = {0x20, 0x01, 0x0d, 0xb8, 0, 1, 0xff, 0x12, 1, 2, 3, 4}};
	struct adresse c6 = {.famille = AF_INET6, .octets = {0x20, 0x01, 0x0d, 0xb8, 0, 2}};
	VERIFIE(totaux_identite(nullptr, &a4) != totaux_identite(nullptr, &b4));
	VERIFIE(totaux_identite(nullptr, &a4) == totaux_identite(nullptr, &v4)); // IPv4 vue en IPv6
	VERIFIE(totaux_identite(nullptr, &a6) == totaux_identite(nullptr, &b6)); // même /48 (un /56 entier aussi)
	VERIFIE(totaux_identite(nullptr, &a6) != totaux_identite(nullptr, &c6));
	// Le compte l'emporte sur l'adresse : un compte, cinq adresses, une identité.
	VERIFIE(totaux_identite("carole", &a4) == totaux_identite("carole", &b6));
	VERIFIE(totaux_identite("carole", &a4) != totaux_identite("alice", &a4));
	VERIFIE(totaux_identite("carole", &a4) != totaux_identite(nullptr, &a4));
	VERIFIE(totaux_identite("", &a4) != 0 && totaux_identite(nullptr, &a6) != 0);
}

static void ajouter_n(struct totaux *t, int32_t clat, int32_t clon, uint64_t premier, uint64_t n)
{
	for (uint64_t k = 0; k < n; k++) {
		totaux_ajouter(t, clat, clon, premier + k);
	}
}

[[nodiscard]] static const struct totaux_case *trouver(const struct totaux_case *c, size_t nb, int32_t clat,
							int32_t clon, uint8_t precision)
{
	for (size_t k = 0; k < nb; k++) {
		if (c[k].clat == clat && c[k].clon == clon && c[k].precision == precision) {
			return &c[k];
		}
	}
	return nullptr;
}

static void essai_regles(void)
{
	struct totaux t;
	totaux_init(&t, TOTAUX_ROVERS_MAX, 100);
	// Mère (488, 23) : petites cases 4885/235 (5) et 4886/235 (2) → la mère seule, 7.
	ajouter_n(&t, 4885, 235, 1, 5);
	ajouter_n(&t, 4886, 235, 100, 2);
	// Mère (488, 24) : 4885/245 (6) seule et ≥ 5 → publiée en 0,01°.
	ajouter_n(&t, 4885, 245, 200, 6);
	// Mère (450, 48) : 3 rovers → rien.
	ajouter_n(&t, 4500, 480, 300, 3);
	// Mère au sud-ouest (-339, -708) : 5 et 5 → deux petites cases.
	ajouter_n(&t, -3386, -7076, 400, 5);
	ajouter_n(&t, -3381, -7071, 500, 5);
	// Le rover 1 revient dans sa case : compté une fois.
	totaux_ajouter(&t, 4885, 235, 1);
	totaux_ajouter(&t, 4885, 235, 1);
	VERIFIE_ENTIERS(t.nb, 26);
	struct totaux_case *c;
	size_t nb;
	VERIFIE(totaux_calculer(&t, 101, &c, &nb));
	VERIFIE_ENTIERS(nb, 4);
	const struct totaux_case *m = trouver(c, nb, 488, 23, 1);
	VERIFIE(m != nullptr && m->nombre == 7);
	VERIFIE(trouver(c, nb, 4885, 235, 2) == nullptr); // jamais la mère et ses petites cases
	const struct totaux_case *p = trouver(c, nb, 4885, 245, 2);
	VERIFIE(p != nullptr && p->nombre == 6);
	VERIFIE(trouver(c, nb, 450, 48, 1) == nullptr && trouver(c, nb, 4500, 480, 2) == nullptr);
	VERIFIE(trouver(c, nb, -3386, -7076, 2) != nullptr && trouver(c, nb, -3381, -7071, 2) != nullptr);
	VERIFIE(trouver(c, nb, -339, -708, 1) == nullptr);
	for (size_t k = 0; k < nb; k++) {
		VERIFIE(c[k].nombre >= TOTAUX_MIN);
	}
	free(c);
	VERIFIE(t.nb == 0 && t.cap == 0 && t.entrees == nullptr && t.periode == 101); // vidé, mémoire rendue

	// Une identité ne compte que dans la case de sa dernière GGA : un rover passé par deux
	// petites cases de la même mère compte une fois (dans la seconde).
	ajouter_n(&t, 4885, 235, 1, 3);
	ajouter_n(&t, 4886, 235, 1, 3); // les mêmes rovers 1, 2, 3
	ajouter_n(&t, 4886, 235, 10, 2);
	VERIFIE(totaux_calculer(&t, 102, &c, &nb));
	VERIFIE(nb == 1 && c != nullptr && c[0].clat == 4886 && c[0].nombre == 5 && c[0].precision == 2);
	free(c);
	// Période vide.
	VERIFIE(totaux_calculer(&t, 103, &c, &nb));
	VERIFIE(nb == 0 && c == nullptr);
	totaux_liberer(&t);
}

// Relecture B1 : une identité (un compte, plusieurs adresses) envoie de fausses GGA sur les 100
// petites cases d'une mère, pour que chacune atteigne 5 et que « nombre − 5 » révèle les vrais
// rovers. Elle ne compte qu'une fois, dans une seule case.
static void essai_attaque(void)
{
	struct totaux t;
	totaux_init(&t, TOTAUX_ROVERS_MAX, 0);
	struct adresse adresses[5];
	for (int k = 0; k < 5; k++) {
		adresses[k] = (struct adresse){.famille = AF_INET, .octets = {198, 51, 100, (unsigned char)(10 + k)}};
	}
	// Quatre vrais rovers dans la case (4881, 231) : sous le seuil, rien ne doit s'en savoir.
	ajouter_n(&t, 4881, 231, 1000, 4);
	for (int tour = 0; tour < 3; tour++) {
		for (int k = 0; k < 5; k++) {
			for (int32_t i = 0; i < 10; i++) {
				for (int32_t j = 0; j < 10; j++) {
					totaux_ajouter(&t, 4880 + i, 230 + j, totaux_identite("carole", &adresses[k]));
				}
			}
		}
	}
	VERIFIE_ENTIERS(t.nb, 5); // 4 vrais + 1 identité
	struct totaux_case *c;
	size_t nb;
	VERIFIE(totaux_calculer(&t, 1, &c, &nb));
	// Dernière GGA de carole : (4889, 239). Mère (488, 23) : 5 identités, petites cases à 4 et 1
	// → la mère seule, 5. Aucune petite case, et donc rien sur les 4 vrais rovers en 0,01°.
	VERIFIE(nb == 1 && c != nullptr && c[0].precision == 1 && c[0].clat == 488 && c[0].clon == 23 &&
		c[0].nombre == 5);
	free(c);
	totaux_liberer(&t);
}

// Le seuil vaut 5 (note des modules § 1, règle 7). Aucun essai ne fixait ce nombre lui-même : avec
// un seuil de 4, tous passaient (mutation de la relecture du 02/12/2026). Quatre rovers seuls dans
// leur mère ne sont publiés ni en 0,01° ni en 0,1° ; cinq le sont.
static void essai_seuil(void)
{
	struct totaux t;
	struct totaux_case *c;
	size_t nb;
	VERIFIE_ENTIERS(TOTAUX_MIN, 5); // seuil de publication des totaux : 5 rovers (règle 7)
	totaux_init(&t, TOTAUX_ROVERS_MAX, 0);
	ajouter_n(&t, 4885, 235, 1, 4);
	VERIFIE(totaux_calculer(&t, 1, &c, &nb));
	VERIFIE(nb == 0 && c == nullptr);
	ajouter_n(&t, 4885, 235, 1, 5);
	VERIFIE(totaux_calculer(&t, 2, &c, &nb));
	VERIFIE(nb == 1 && c != nullptr && c[0].precision == 2 && c[0].clat == 4885 && c[0].clon == 235 &&
		c[0].nombre == 5);
	free(c);
	// 4 et 4 dans deux petites cases d'une même mère : la mère seule, 8.
	ajouter_n(&t, 4885, 235, 1, 4);
	ajouter_n(&t, 4886, 235, 10, 4);
	VERIFIE(totaux_calculer(&t, 3, &c, &nb));
	VERIFIE(nb == 1 && c != nullptr && c[0].precision == 1 && c[0].clat == 488 && c[0].clon == 23 &&
		c[0].nombre == 8);
	free(c);
	// 4 et 4 dans deux mères voisines : rien (pas de regroupement au-delà de 0,1°).
	ajouter_n(&t, 4889, 239, 1, 4);
	ajouter_n(&t, 4890, 240, 10, 4);
	VERIFIE(totaux_calculer(&t, 4, &c, &nb));
	VERIFIE(nb == 0 && c == nullptr);
	totaux_liberer(&t);
}

static void essai_periode_et_table(void)
{
	struct totaux t;
	totaux_init(&t, 256, 100);
	// Horloge qui recule (relecture I2) : jamais une fin de période, donc jamais une période
	// republiée ; la période en cours reste ouverte.
	VERIFIE(!totaux_periode_finie(&t, 99));
	VERIFIE(!totaux_periode_finie(&t, 100));
	VERIFIE(totaux_periode_finie(&t, 101));
	VERIFIE(totaux_periode_finie(&t, 5000));
	// Table pleine : 256 identités, puis les nouvelles sont comptées comme débordées ; une identité
	// déjà là change toujours de case (relecture I3 : un rover qui alterne ne remplit rien).
	ajouter_n(&t, 1, 1, 1, 300);
	VERIFIE(t.nb == 256 && t.debordes == 44 && t.cap <= 512);
	for (int k = 0; k < 10000; k++) {
		totaux_ajouter(&t, k % 2, 0, 1);
	}
	VERIFIE(t.nb == 256 && t.debordes == 44);
	struct totaux_case *c;
	size_t nb;
	VERIFIE(totaux_calculer(&t, 101, &c, &nb));
	VERIFIE(nb == 1 && c != nullptr && c[0].clat == 0 && c[0].clon == 0 && c[0].precision == 1 && c[0].nombre == 256);
	free(c);
	VERIFIE(t.debordes == 0 && t.periode == 101);
	// Identité 0 (place libre) : ramenée à 1, jamais perdue.
	totaux_ajouter(&t, 5, 5, 0);
	VERIFIE_ENTIERS(t.nb, 1);
	totaux_liberer(&t);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_gga);
	ESSAI(essai_texte);
	ESSAI(essai_identite);
	ESSAI(essai_regles);
	ESSAI(essai_attaque);
	ESSAI(essai_seuil);
	ESSAI(essai_periode_et_table);
	return harnais_bilan();
}
