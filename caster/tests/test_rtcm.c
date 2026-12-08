// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du découpage RTCM (src/rtcm/decoupe.c) : cas de la sonde p20 et du banc 08.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harnais.h"
#include "rtcm/decoupe.h"

// Trame RTCM valide (même charge que banc/banc.py, trame_rtcm).
[[nodiscard]] static size_t trame(unsigned int type, size_t longueur, unsigned int graine, unsigned char *sortie)
{
	sortie[0] = RTCM_PREAMBULE;
	sortie[1] = (unsigned char)((longueur >> 8) & 3U);
	sortie[2] = (unsigned char)(longueur & 0xFFU);
	unsigned char *c = sortie + 3;
	c[0] = (unsigned char)((type >> 4) & 0xFFU);
	c[1] = (unsigned char)(((type & 0xFU) << 4) | (graine & 0xFU));
	for (size_t i = 2; i < longueur; i++) {
		c[i] = (unsigned char)((graine * 31U + i * 7U) & 0xFFU);
	}
	uint32_t crc = rtcm_crc24q(sortie, longueur + 3);
	sortie[longueur + 3] = (unsigned char)(crc >> 16);
	sortie[longueur + 4] = (unsigned char)(crc >> 8);
	sortie[longueur + 5] = (unsigned char)crc;
	return longueur + 6;
}

struct paquets {
	size_t nb;
	size_t longueurs[64];
	enum rtcm_genre genres[64];
	unsigned int types[64];
	unsigned char octets[8192];
	size_t total;
};

static void decouper(struct rtcm_decoupe *d, const unsigned char *e, size_t n, struct paquets *r)
{
	while (n > 0) {
		size_t pris;
		struct rtcm_paquet p;
		bool complet = rtcm_decoupe_avancer(d, e, n, &pris, &p);
		e += pris;
		n -= pris;
		if (complet && r->nb < 64) {
			r->longueurs[r->nb] = p.longueur;
			r->genres[r->nb] = p.genre;
			r->types[r->nb] = p.type;
			r->nb++;
			memcpy(r->octets + r->total, p.octets, p.longueur);
			r->total += p.longueur;
		}
	}
}

static void essai_crc(void)
{
	// Valeur de référence : crc24q() de banc/banc.py sur « 123456789 ».
	VERIFIE_ENTIERS(rtcm_crc24q((const unsigned char *)"123456789", 9), 0xCDE703);
	VERIFIE_ENTIERS(rtcm_crc24q((const unsigned char *)"", 0), 0);
	unsigned char b[64];
	size_t n = trame(1077, 10, 1, b);
	VERIFIE_ENTIERS(n, 16);
	// Valeurs relevées dans la transcription du banc 08 (« \xb4cJ » pour la graine 0).
	n = trame(1077, 10, 0, b);
	VERIFIE_ENTIERS(n, 16);
	VERIFIE_ENTIERS(b[13], 0xB4);
	VERIFIE_ENTIERS(b[14], 'c');
	VERIFIE_ENTIERS(b[15], 'J');
}

static void essai_trames(void)
{
	unsigned char b[4096];
	size_t n = trame(1077, 40, 1, b);
	n += trame(1005, 19, 2, b + n);
	n += trame(1077, 1023, 3, b + n); // longueur maximale
	n += trame(4094, 0, 0, b + n);    // longueur 0 (p20 G)
	struct rtcm_decoupe d;
	rtcm_decoupe_init(&d);
	struct paquets *r = calloc(1, sizeof *r);
	if (r == nullptr) {
		VERIFIE(false);
		return;
	}
	decouper(&d, b, n, r);
	VERIFIE_ENTIERS(r->nb, 4);
	VERIFIE_ENTIERS(r->longueurs[0], 46);
	VERIFIE_ENTIERS(r->types[0], 1077);
	VERIFIE_ENTIERS(r->types[1], 1005);
	VERIFIE_ENTIERS(r->longueurs[2], 1029);
	VERIFIE_ENTIERS(r->longueurs[3], 6);
	VERIFIE_ENTIERS(r->types[3], 0);
	for (size_t k = 0; k < 4; k++) {
		VERIFIE_ENTIERS(r->genres[k], RTCM_TRAME);
	}
	VERIFIE(r->total == n && memcmp(r->octets, b, n) == 0);
	// Octet par octet : mêmes paquets.
	struct paquets *r1 = calloc(1, sizeof *r1);
	if (r1 == nullptr) {
		free(r);
		VERIFIE(false);
		return;
	}
	for (size_t k = 0; k < n; k++) {
		decouper(&d, b + k, 1, r1);
	}
	VERIFIE_ENTIERS(r1->nb, 4);
	VERIFIE(r1->total == n && memcmp(r1->octets, b, n) == 0);
	free(r);
	free(r1);
}

static void essai_hors_trame(void)
{
	// Banc 08 : « texte avant la trame\r\n » puis une trame : 22 octets hors trame, puis la trame.
	unsigned char b[256];
	static const char texte[] = "texte avant la trame\r\n";
	memcpy(b, texte, sizeof texte - 1);
	size_t n = sizeof texte - 1 + trame(1077, 40, 10, b + sizeof texte - 1);
	struct rtcm_decoupe d;
	rtcm_decoupe_init(&d);
	struct paquets r = {};
	decouper(&d, b, n, &r);
	VERIFIE_ENTIERS(r.nb, 2);
	VERIFIE_ENTIERS(r.genres[0], RTCM_HORS_TRAME);
	VERIFIE_ENTIERS(r.longueurs[0], 22);
	VERIFIE_ENTIERS(r.genres[1], RTCM_TRAME);
	// p20 K : « ab », puis D3 00 05 « cd » complétée par la trame suivante (CRC faux), puis 10
	// octets hors trame (la fin de la trame avalée).
	struct paquets k = {};
	rtcm_decoupe_init(&d);
	static const unsigned char debut[] = {'a', 'b', 0xD3, 0x00, 0x05, 'c', 'd'};
	decouper(&d, debut, sizeof debut, &k);
	VERIFIE_ENTIERS(k.nb, 1);
	VERIFIE_ENTIERS(k.longueurs[0], 2);
	unsigned char t[64];
	size_t lt = trame(1077, 10, 6, t);
	decouper(&d, t, lt, &k);
	VERIFIE_ENTIERS(k.nb, 3);
	VERIFIE_ENTIERS(k.longueurs[1], 11);
	VERIFIE_ENTIERS(k.genres[1], RTCM_TRAME_CRC_FAUX);
	VERIFIE_ENTIERS(k.longueurs[2], 10);
	VERIFIE_ENTIERS(k.genres[2], RTCM_HORS_TRAME);
	// Texte seul : rendu tout de suite (p20 D, J).
	struct paquets j = {};
	rtcm_decoupe_init(&d);
	decouper(&d, (const unsigned char *)"xyz", 3, &j);
	VERIFIE_ENTIERS(j.nb, 1);
	VERIFIE_ENTIERS(j.longueurs[0], 3);
}

static void essai_crc_faux_et_bits_reserves(void)
{
	unsigned char b[64];
	size_t n = trame(1077, 10, 5, b);
	b[n - 1] ^= 1U; // p20 I
	struct rtcm_decoupe d;
	rtcm_decoupe_init(&d);
	struct paquets r = {};
	decouper(&d, b, n, &r);
	VERIFIE_ENTIERS(r.nb, 1);
	VERIFIE_ENTIERS(r.genres[0], RTCM_TRAME_CRC_FAUX);
	VERIFIE_ENTIERS(r.longueurs[0], 16);
	// p20 F : D3 FC 05 + 8 octets : bits réservés ignorés, longueur 5, trame de 11 octets.
	static const unsigned char f[] = {0xD3, 0xFC, 0x05, 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x'};
	struct paquets rf = {};
	decouper(&d, f, sizeof f, &rf);
	VERIFIE_ENTIERS(rf.nb, 1);
	VERIFIE_ENTIERS(rf.longueurs[0], 11);
	VERIFIE_ENTIERS(rf.genres[0], RTCM_TRAME_CRC_FAUX);
	// Banc 08 : trame de zéros coupée en deux envois (D3 00 28 puis le reste) : une seule trame.
	static const unsigned char tete[] = {0xD3, 0x00, 0x28};
	unsigned char reste[43] = {0x43, 0xF0};
	struct paquets rz = {};
	decouper(&d, tete, sizeof tete, &rz);
	VERIFIE_ENTIERS(rz.nb, 0);
	decouper(&d, reste, sizeof reste, &rz);
	VERIFIE_ENTIERS(rz.nb, 1);
	VERIFIE_ENTIERS(rz.longueurs[0], 46);
	VERIFIE_ENTIERS(rz.genres[0], RTCM_TRAME_CRC_FAUX);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_crc);
	ESSAI(essai_trames);
	ESSAI(essai_hors_trame);
	ESSAI(essai_crc_faux_et_bits_reserves);
	return harnais_bilan();
}
