// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Conversion MSM7 vers MSM4 (msm.h). Champs relus bit à bit ; chaque lecture est bornée par la
// longueur du message, vérifiée d'abord en entier.

#define _POSIX_C_SOURCE 200809L

#include "rtcm/msm.h"

#include <stdint.h>
#include <string.h>

#include "rtcm/decoupe.h"

[[nodiscard]] bool rtcm_msm7_convertible(unsigned int type)
{
	return type == 1077 || type == 1087 || type == 1097 || type == 1107 || type == 1117 || type == 1127;
}

[[nodiscard]] unsigned int rtcm_msm_verrou4(unsigned int df407)
{
	uint64_t ms;
	if (df407 < 64) {
		ms = df407;
	} else if (df407 >= 704) {
		ms = UINT64_C(1) << 26;
	} else {
		// 64 à 703 : par tranches de 32, pas de 2^k ms (k = 1 à 20).
		unsigned int k = (df407 - 32) / 32;
		ms = (UINT64_C(1) << k) * (df407 - 32 * k);
	}
	if (ms < 32) {
		return 0;
	}
	unsigned int k = 0;
	while (k < 15 && ms >= (UINT64_C(1) << (k + 5))) {
		k++;
	}
	return k;
}

// Lecture de `nb` bits (au plus 32) à la position `pos` (en bits) d'un message de `total` bits.
// Hors du message : 0 (n'arrive pas : les longueurs sont vérifiées avant toute lecture).
[[nodiscard]] static uint32_t lire(const unsigned char *o, size_t total, size_t pos, unsigned int nb)
{
	uint32_t v = 0;
	if (pos > total || nb > total - pos) {
		return 0;
	}
	for (unsigned int k = 0; k < nb; k++) {
		size_t p = pos + k;
		v = (v << 1) | (uint32_t)((o[p >> 3] >> (7 - (p & 7))) & 1U);
	}
	return v;
}

[[nodiscard]] static int32_t signe(uint32_t brut, unsigned int nb)
{
	int64_t v = brut;
	if (brut >> (nb - 1)) {
		v -= INT64_C(1) << nb;
	}
	return (int32_t)v;
}

struct ecriture {
	unsigned char *o;
	size_t total; // bits disponibles
	size_t pos;
};

// Écrit les `nb` bits de poids faible de `v` (au plus 32) ; la zone a été mise à zéro.
static void ecrire(struct ecriture *e, uint32_t v, unsigned int nb)
{
	for (unsigned int k = 0; k < nb && e->pos < e->total; k++) {
		if ((v >> (nb - 1 - k)) & 1U) {
			e->o[e->pos >> 3] |= (unsigned char)(0x80U >> (e->pos & 7));
		}
		e->pos++;
	}
}

// Arrondi au plus proche de x / d, moitié vers le haut (d > 0) : partie entière de (2x + d) / 2d.
// C'est la règle de l'actuel, mesurée sur toutes les moitiés (rtcm-filtre.md § 3.3).
[[nodiscard]] static int64_t arrondi(int64_t x, int64_t d)
{
	int64_t a = 2 * x + d;
	int64_t b = 2 * d;
	int64_t q = a / b;
	if (a % b != 0 && a < 0) {
		q--;
	}
	return q;
}

// Valeur arrondie `v` écrite dans un champ signé de `nb` bits dont la valeur la plus basse
// (−2^(nb−1)) est réservée à « invalide » (DF400, DF401). Une mesure valide hors de la plage
// valide (±(2^(nb−1) − 1)) est saturée à la borne la plus proche ; seule une mesure MSM7
// « invalide » (`invalide` vrai) donne la valeur « invalide » du MSM4 (rtcm-filtre.md § 3.3).
[[nodiscard]] static uint32_t champ_signe(int64_t v, unsigned int nb, bool invalide)
{
	int64_t borne = (INT64_C(1) << (nb - 1)) - 1;
	if (invalide) {
		v = -borne - 1;
	} else if (v > borne) {
		v = borne;
	} else if (v < -borne) {
		v = -borne;
	}
	return (uint32_t)((uint64_t)v & ((UINT64_C(1) << nb) - 1));
}

// C/N0 DF408 (2^-4 dBHz, 0 : non calculé) vers DF403 (1 dBHz, 6 bits, 0 : non calculé) : 0 reste
// 0 ; toute mesure est arrondie puis saturée dans la plage valide de DF403, 1 à 63 dBHz
// (rtcm-filtre.md § 3.3).
[[nodiscard]] static uint32_t cnr4(uint32_t df408)
{
	if (df408 == 0) {
		return 0;
	}
	int64_t v = arrondi(df408, 16);
	return (uint32_t)(v < 1 ? 1 : v > 63 ? 63 : v);
}

[[nodiscard]] bool rtcm_msm7_vers_msm4(const unsigned char *trame, size_t n, unsigned char *sortie, size_t taille,
				       size_t *longueur)
{
	if (trame == nullptr || sortie == nullptr || longueur == nullptr || n < 6 || trame[0] != RTCM_PREAMBULE) {
		return false;
	}
	size_t octets = ((size_t)(trame[1] & 0x03U) << 8) | trame[2];
	if (octets != n - 6) {
		return false;
	}
	const unsigned char *m = trame + 3;
	size_t total = octets * 8;
	if (total < RTCM_MSM_ENTETE_BITS) {
		return false;
	}
	unsigned int type = lire(m, total, 0, 12);
	if (!rtcm_msm7_convertible(type)) {
		return false;
	}
	size_t nsat = 0;
	for (size_t k = 0; k < 64; k++) {
		nsat += lire(m, total, 73 + k, 1);
	}
	size_t nsig = 0;
	for (size_t k = 0; k < 32; k++) {
		nsig += lire(m, total, 137 + k, 1);
	}
	size_t nmasque = nsat * nsig;
	if (nmasque > RTCM_MSM_CELLULES_MAX || total - RTCM_MSM_ENTETE_BITS < nmasque) {
		return false;
	}
	size_t ncel = 0;
	for (size_t k = 0; k < nmasque; k++) {
		ncel += lire(m, total, RTCM_MSM_ENTETE_BITS + k, 1);
	}
	// MSM7 : 36 bits par satellite (8 + 4 + 10 + 14), 80 par cellule (20 + 24 + 10 + 1 + 10 + 15).
	size_t sat7 = RTCM_MSM_ENTETE_BITS + nmasque;
	size_t cel7 = sat7 + 36 * nsat;
	if (cel7 + 80 * ncel > total) {
		return false;
	}
	// MSM4 : 18 bits par satellite (8 + 10), 48 par cellule (15 + 22 + 4 + 1 + 6).
	size_t bits4 = sat7 + 18 * nsat + 48 * ncel;
	size_t octets4 = (bits4 + 7) / 8;
	if (octets4 > RTCM_TRAME_MAX - 6 || taille < octets4 + 6) {
		return false;
	}
	memset(sortie, 0, octets4 + 6);
	sortie[0] = RTCM_PREAMBULE;
	sortie[1] = (unsigned char)(octets4 >> 8);
	sortie[2] = (unsigned char)(octets4 & 0xFFU);
	struct ecriture e = {.o = sortie + 3, .total = octets4 * 8, .pos = 0};
	ecrire(&e, type - 3, 12);
	// Reste de l'en-tête et masques : recopiés tels quels (bits réservés compris).
	for (size_t p = 12; p < sat7; p += 32) {
		unsigned int nb = sat7 - p < 32 ? (unsigned int)(sat7 - p) : 32;
		ecrire(&e, lire(m, total, p, nb), nb);
	}
	// Satellites : millisecondes entières (DF397) puis fraction (DF398) ; l'information étendue et
	// la vitesse grossière de phase (DF399) n'existent pas en MSM4.
	for (size_t k = 0; k < nsat; k++) {
		ecrire(&e, lire(m, total, sat7 + 8 * k, 8), 8);
	}
	for (size_t k = 0; k < nsat; k++) {
		ecrire(&e, lire(m, total, sat7 + 12 * nsat + 10 * k, 10), 10);
	}
	// Cellules : pseudo-distance fine 2^-29 ms (DF405) vers 2^-24 ms (DF400), phase fine 2^-31 ms
	// (DF406) vers 2^-29 ms (DF401), verrouillage DF407 vers DF402, demi-cycle (DF420) recopié,
	// rapport signal sur bruit 2^-4 dBHz (DF408) vers 1 dBHz (DF403) ; DF404 n'existe pas en MSM4.
	// Une mesure hors de la plage MSM4 est saturée, jamais tronquée (écart voulu, § 3.3).
	size_t pr = cel7, cp = pr + 20 * ncel, ve = cp + 24 * ncel, de = ve + 10 * ncel, cn = de + ncel;
	for (size_t k = 0; k < ncel; k++) {
		int32_t v = signe(lire(m, total, pr + 20 * k, 20), 20);
		ecrire(&e, champ_signe(arrondi(v, 32), 15, v == -(INT32_C(1) << 19)), 15);
	}
	for (size_t k = 0; k < ncel; k++) {
		int32_t v = signe(lire(m, total, cp + 24 * k, 24), 24);
		ecrire(&e, champ_signe(arrondi(v, 4), 22, v == -(INT32_C(1) << 23)), 22);
	}
	for (size_t k = 0; k < ncel; k++) {
		ecrire(&e, rtcm_msm_verrou4(lire(m, total, ve + 10 * k, 10)), 4);
	}
	for (size_t k = 0; k < ncel; k++) {
		ecrire(&e, lire(m, total, de + k, 1), 1);
	}
	for (size_t k = 0; k < ncel; k++) {
		ecrire(&e, cnr4(lire(m, total, cn + 10 * k, 10)), 6);
	}
	uint32_t crc = rtcm_crc24q(sortie, octets4 + 3);
	sortie[octets4 + 3] = (unsigned char)(crc >> 16);
	sortie[octets4 + 4] = (unsigned char)((crc >> 8) & 0xFFU);
	sortie[octets4 + 5] = (unsigned char)(crc & 0xFFU);
	*longueur = octets4 + 6;
	return true;
}
