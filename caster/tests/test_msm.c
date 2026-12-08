// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de la conversion MSM7 vers MSM4 (src/rtcm/msm.c) et du filtre RTCM (src/rtcm/filtre.c).
// Vecteurs : tests/donnees/msm7-msm4.txt, enregistrés sur le caster en service en boîte noire
// (trames envoyées par une base, trames reçues par un rover de NEAR4 ; « - » : rien reçu).

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harnais.h"
#include "rtcm/decoupe.h"
#include "rtcm/filtre.h"
#include "rtcm/msm.h"

[[nodiscard]] static int hexa(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	return -1;
}

// Mot hexadécimal de `*p` vers `o` (au plus `max` octets) ; avance `*p`. Rend le nombre d'octets.
[[nodiscard]] static size_t lire_hexa(const char **p, unsigned char *o, size_t max)
{
	size_t n = 0;
	while (hexa((*p)[0]) >= 0 && hexa((*p)[1]) >= 0 && n < max) {
		o[n++] = (unsigned char)(hexa((*p)[0]) * 16 + hexa((*p)[1]));
		*p += 2;
	}
	return n;
}

// Le fichier des vecteurs, terminé par un octet nul (harnais_lire_fichier ne le termine pas).
[[nodiscard]] static char *lire_vecteurs(size_t *taille)
{
	char *brut = harnais_lire_fichier("tests/donnees/msm7-msm4.txt", taille);
	char *texte = brut == nullptr ? nullptr : malloc(*taille + 1);
	if (texte != nullptr) {
		memcpy(texte, brut, *taille);
		texte[*taille] = '\0';
	}
	free(brut);
	return texte;
}

// Lecture et écriture de `nb` bits (au plus 32) à la position `pos` (en bits) d'un message.
[[nodiscard]] static uint32_t bits(const unsigned char *o, size_t pos, unsigned int nb)
{
	uint32_t v = 0;
	for (unsigned int k = 0; k < nb; k++) {
		v = (v << 1) | (uint32_t)((o[(pos + k) >> 3] >> (7 - ((pos + k) & 7))) & 1U);
	}
	return v;
}

static void poser(unsigned char *o, size_t pos, unsigned int nb, uint32_t v)
{
	for (unsigned int k = 0; k < nb; k++) {
		unsigned char b = (unsigned char)(0x80U >> ((pos + k) & 7));
		if ((v >> (nb - 1 - k)) & 1U) {
			o[(pos + k) >> 3] |= b;
		} else {
			o[(pos + k) >> 3] &= (unsigned char)~b;
		}
	}
}

[[nodiscard]] static int64_t signe_essai(uint32_t v, unsigned int nb)
{
	return (v >> (nb - 1)) ? (int64_t)v - (INT64_C(1) << nb) : (int64_t)v;
}

// Arrondi au plus proche, moitié vers le haut : ⌊(2x + d) / 2d⌋ (rtcm-filtre.md § 3.3).
[[nodiscard]] static int64_t arrondi_essai(int64_t x, int64_t d)
{
	int64_t a = 2 * x + d, b = 2 * d;
	return a >= 0 ? a / b : -((-a + b - 1) / b);
}

// Règle de l'actuel (débordement) et règle de ce caster (saturation) pour DF400 et DF401 :
// `nb` bits, `d` le rapport des pas, `invalide` la valeur « invalide » du MSM7.
[[nodiscard]] static uint32_t ancien_signe(int64_t v, int64_t d, unsigned int nb)
{
	return (uint32_t)((uint64_t)arrondi_essai(v, d) & ((UINT64_C(1) << nb) - 1));
}

[[nodiscard]] static uint32_t nouveau_signe(int64_t v, int64_t d, unsigned int nb, int64_t invalide)
{
	int64_t borne = (INT64_C(1) << (nb - 1)) - 1;
	int64_t r = v == invalide ? -borne - 1 : arrondi_essai(v, d);
	r = v != invalide && r > borne ? borne : v != invalide && r < -borne ? -borne : r;
	return (uint32_t)((uint64_t)r & ((UINT64_C(1) << nb) - 1));
}

[[nodiscard]] static uint32_t nouveau_cnr(uint32_t v)
{
	int64_t r = arrondi_essai(v, 16);
	return v == 0 ? 0 : r < 1 ? 1 : r > 63 ? 63 : (uint32_t)r;
}

// Écart voulu (rtcm-filtre.md § 3.3) : là où l'actuel tronque une mesure hors de la plage MSM4
// (DF400, DF401, DF403), le MSM4 attendu `a` (de l'actuel) est corrigé à la valeur saturée, après
// avoir vérifié que l'actuel y avait bien écrit la valeur tronquée ; le CRC est refait. Tout le
// reste de la trame est comparé tel quel. `compte` : valeurs corrigées par champ.
static void ecart_voulu(const unsigned char *e, unsigned char *a, size_t na, size_t compte[3])
{
	const unsigned char *m = e + 3;
	unsigned char *m4 = a + 3;
	size_t nsat = 0, nsig = 0, ncel = 0;
	for (size_t k = 0; k < 64; k++) {
		nsat += bits(m, 73 + k, 1);
	}
	for (size_t k = 0; k < 32; k++) {
		nsig += bits(m, 137 + k, 1);
	}
	for (size_t k = 0; k < nsat * nsig; k++) {
		ncel += bits(m, RTCM_MSM_ENTETE_BITS + k, 1);
	}
	size_t sat7 = RTCM_MSM_ENTETE_BITS + nsat * nsig;
	size_t cel7 = sat7 + 36 * nsat, cel4 = sat7 + 18 * nsat;
	for (size_t k = 0; k < ncel; k++) {
		int64_t pr = signe_essai(bits(m, cel7 + 20 * k, 20), 20);
		int64_t cp = signe_essai(bits(m, cel7 + 20 * ncel + 24 * k, 24), 24);
		uint32_t cn = bits(m, cel7 + 55 * ncel + 10 * k, 10);
		size_t ppr = cel4 + 15 * k, pcp = cel4 + 15 * ncel + 22 * k, pcn = cel4 + 42 * ncel + 6 * k;
		VERIFIE_ENTIERS(bits(m4, ppr, 15), ancien_signe(pr, 32, 15));
		VERIFIE_ENTIERS(bits(m4, pcp, 22), ancien_signe(cp, 4, 22));
		VERIFIE_ENTIERS(bits(m4, pcn, 6), (uint32_t)arrondi_essai(cn, 16) & 63U);
		uint32_t n = nouveau_signe(pr, 32, 15, -(INT64_C(1) << 19));
		if (n != bits(m4, ppr, 15)) {
			poser(m4, ppr, 15, n);
			compte[0]++;
		}
		n = nouveau_signe(cp, 4, 22, -(INT64_C(1) << 23));
		if (n != bits(m4, pcp, 22)) {
			poser(m4, pcp, 22, n);
			compte[1]++;
		}
		n = nouveau_cnr(cn);
		if (n != bits(m4, pcn, 6)) {
			poser(m4, pcn, 6, n);
			compte[2]++;
		}
	}
	uint32_t crc = rtcm_crc24q(a, na - 3);
	a[na - 3] = (unsigned char)(crc >> 16);
	a[na - 2] = (unsigned char)((crc >> 8) & 0xFFU);
	a[na - 1] = (unsigned char)(crc & 0xFFU);
}

static void essai_vecteurs_actuel(void)
{
	size_t taille;
	char *texte = lire_vecteurs(&taille);
	if (texte == nullptr) {
		return;
	}
	size_t nb = 0, convertis = 0, compte[3] = {0, 0, 0};
	const char *p = texte;
	while (*p != '\0') {
		if (*p == '#') {
			p = strchr(p, '\n');
			p = p == nullptr ? texte + taille : p + 1;
			continue;
		}
		unsigned char entree[RTCM_TRAME_MAX], attendu[RTCM_TRAME_MAX], sortie[RTCM_TRAME_MAX];
		size_t ne = lire_hexa(&p, entree, sizeof entree);
		VERIFIE(*p == ' ');
		p++;
		bool rien = *p == '-';
		size_t na = rien ? 0 : lire_hexa(&p, attendu, sizeof attendu);
		if (rien) {
			p++;
		}
		VERIFIE(*p == '\n');
		p++;
		size_t ns = 0;
		bool ok = rtcm_msm7_vers_msm4(entree, ne, sortie, sizeof sortie, &ns);
		VERIFIE_ENTIERS(ok, !rien);
		if (ok && !rien && na >= 6) {
			ecart_voulu(entree, attendu, na, compte);
			VERIFIE_ENTIERS(ns, na);
			VERIFIE(ns == na && memcmp(sortie, attendu, na) == 0);
			convertis++;
		}
		nb++;
	}
	VERIFIE_ENTIERS(nb, 46);
	VERIFIE_ENTIERS(convertis, 40);
	// Valeurs saturées ici, tronquées par l'actuel (écart voulu, rtcm-filtre.md § 3.3) :
	// pseudo-distance 96 hautes et 48 basses ; phase 128 hautes et 64 basses ; C/N0 165 de
	// 63,5 dBHz et plus et 82 de 0,0625 à 0,4375 dBHz. Rien d'autre ne diffère.
	VERIFIE_ENTIERS(compte[0], 144);
	VERIFIE_ENTIERS(compte[1], 192);
	VERIFIE_ENTIERS(compte[2], 247);
	free(texte);
}

// Les durées de verrouillage aux bornes de chaque indicateur MSM4 (norme : DF402 et DF407).
static void essai_verrou(void)
{
	VERIFIE_ENTIERS(rtcm_msm_verrou4(0), 0);
	VERIFIE_ENTIERS(rtcm_msm_verrou4(31), 0);
	VERIFIE_ENTIERS(rtcm_msm_verrou4(32), 1);
	VERIFIE_ENTIERS(rtcm_msm_verrou4(63), 1);
	VERIFIE_ENTIERS(rtcm_msm_verrou4(64), 2);   // 64 ms
	VERIFIE_ENTIERS(rtcm_msm_verrou4(95), 2);   // 126 ms
	VERIFIE_ENTIERS(rtcm_msm_verrou4(96), 3);   // 128 ms
	VERIFIE_ENTIERS(rtcm_msm_verrou4(127), 3);  // 252 ms
	VERIFIE_ENTIERS(rtcm_msm_verrou4(128), 4);  // 256 ms
	VERIFIE_ENTIERS(rtcm_msm_verrou4(447), 13); // 258 048 ms
	VERIFIE_ENTIERS(rtcm_msm_verrou4(448), 14); // 262 144 ms
	VERIFIE_ENTIERS(rtcm_msm_verrou4(479), 14); // 516 096 ms
	VERIFIE_ENTIERS(rtcm_msm_verrou4(480), 15); // 524 288 ms
	VERIFIE_ENTIERS(rtcm_msm_verrou4(703), 15);
	VERIFIE_ENTIERS(rtcm_msm_verrou4(704), 15);
	VERIFIE_ENTIERS(rtcm_msm_verrou4(1023), 15);
	unsigned int avant = 0;
	for (unsigned int v = 0; v < 1024; v++) {
		unsigned int i = rtcm_msm_verrou4(v);
		VERIFIE(i >= avant && i <= 15);
		avant = i;
	}
}

// Premier vecteur converti du fichier (un 1077) : base des essais de bornes.
[[nodiscard]] static size_t premier_msm7(unsigned char *o)
{
	size_t taille;
	char *texte = lire_vecteurs(&taille);
	if (texte == nullptr) {
		return 0;
	}
	const char *p = strstr(texte, "\nd3");
	size_t n = 0;
	if (p != nullptr) {
		p++;
		n = lire_hexa(&p, o, RTCM_TRAME_MAX);
	}
	free(texte);
	return n;
}

[[nodiscard]] static size_t recadrer(const unsigned char *message, size_t n, unsigned char *o)
{
	o[0] = RTCM_PREAMBULE;
	o[1] = (unsigned char)(n >> 8);
	o[2] = (unsigned char)(n & 0xFFU);
	memmove(o + 3, message, n);
	uint32_t crc = rtcm_crc24q(o, n + 3);
	o[n + 3] = (unsigned char)(crc >> 16);
	o[n + 4] = (unsigned char)((crc >> 8) & 0xFFU);
	o[n + 5] = (unsigned char)(crc & 0xFFU);
	return n + 6;
}

static void essai_bornes(void)
{
	unsigned char t[RTCM_TRAME_MAX], s[RTCM_TRAME_MAX], c[RTCM_TRAME_MAX];
	size_t n = premier_msm7(t);
	size_t l = 0;
	bool ok = n > 30 && rtcm_msm7_vers_msm4(t, n, s, sizeof s, &l) && l >= 6 && l < n;
	VERIFIE(ok);
	if (!ok) {
		return; // la suite lirait une sortie absente
	}
	// Trame de sortie : préambule, longueur, type - 3, CRC juste.
	VERIFIE_ENTIERS(s[0], RTCM_PREAMBULE);
	VERIFIE_ENTIERS(((size_t)(s[1] & 3U) << 8 | s[2]) + 6, l);
	VERIFIE_ENTIERS(((unsigned int)s[3] << 4 | s[4] >> 4) + 3, (unsigned int)t[3] << 4 | t[4] >> 4);
	uint32_t crc = rtcm_crc24q(s, l - 3);
	VERIFIE_ENTIERS((uint32_t)s[l - 3] << 16 | (uint32_t)s[l - 2] << 8 | s[l - 1], crc);
	// Tampon trop petit d'un octet : refus ; juste assez : accepté.
	size_t l2 = 0;
	VERIFIE(!rtcm_msm7_vers_msm4(t, n, s, l - 1, &l2));
	VERIFIE(rtcm_msm7_vers_msm4(t, n, s, l, &l2) && l2 == l);
	// Toute trame raccourcie sous la longueur des champs : refus (le message est plus long que
	// les champs d'au plus 7 bits de bourrage).
	size_t m = n - 6;
	for (size_t k = 0; k < m; k++) {
		size_t nc = recadrer(t + 3, k, c);
		VERIFIE(!rtcm_msm7_vers_msm4(c, nc, s, sizeof s, &l2));
	}
	// Longueur annoncée fausse, préambule faux, trame trop courte, pointeurs nuls.
	memcpy(c, t, n);
	c[2] ^= 1U;
	VERIFIE(!rtcm_msm7_vers_msm4(c, n, s, sizeof s, &l2));
	memcpy(c, t, n);
	c[0] = 0;
	VERIFIE(!rtcm_msm7_vers_msm4(c, n, s, sizeof s, &l2));
	VERIFIE(!rtcm_msm7_vers_msm4(t, 5, s, sizeof s, &l2));
	VERIFIE(!rtcm_msm7_vers_msm4(nullptr, n, s, sizeof s, &l2));
	VERIFIE(!rtcm_msm7_vers_msm4(t, n, nullptr, sizeof s, &l2));
	VERIFIE(!rtcm_msm7_vers_msm4(t, n, s, sizeof s, nullptr));
	// Type changé en 1074, 1137, 1007 : refus.
	const unsigned int autres[] = {1074, 1076, 1137, 1007, 1067};
	for (size_t k = 0; k < sizeof autres / sizeof autres[0]; k++) {
		memcpy(c, t, n);
		c[3] = (unsigned char)(autres[k] >> 4);
		c[4] = (unsigned char)((c[4] & 0x0FU) | ((autres[k] & 0xFU) << 4));
		VERIFIE(!rtcm_msm7_vers_msm4(c, n, s, sizeof s, &l2));
	}
	for (unsigned int k = 1077; k <= 1127; k += 10) {
		VERIFIE(rtcm_msm7_convertible(k));
	}
	VERIFIE(!rtcm_msm7_convertible(1137));
}

// Une valeur MSM7 par cellule (1 satellite, n signaux, n cellules) : pseudo-distance fine `pr`,
// phase fine `cp`, C/N0 `cn` ; convertie, puis DF400, DF401 et DF403 relus dans le MSM4.
struct cellule {
	int32_t pr, cp;
	uint32_t cn;
	int32_t pr4, cp4; // attendus (DF400, DF401)
	uint32_t cn4;     // attendu (DF403)
};

static void convertir_cellules(const struct cellule *c, size_t n)
{
	unsigned char m[RTCM_TRAME_MAX] = {0}, t[RTCM_TRAME_MAX], s[RTCM_TRAME_MAX];
	poser(m, 0, 12, 1077);
	poser(m, 12, 12, 2003);
	poser(m, 73, 1, 1); // satellite 1
	for (size_t k = 0; k < n; k++) {
		poser(m, 137 + k, 1, 1); // signaux 1 à n
		poser(m, RTCM_MSM_ENTETE_BITS + k, 1, 1);
	}
	size_t cel7 = RTCM_MSM_ENTETE_BITS + n + 36;
	poser(m, RTCM_MSM_ENTETE_BITS + n, 8, 70); // millisecondes entières
	for (size_t k = 0; k < n; k++) {
		poser(m, cel7 + 20 * k, 20, (uint32_t)c[k].pr & 0xFFFFFU);
		poser(m, cel7 + 20 * n + 24 * k, 24, (uint32_t)c[k].cp & 0xFFFFFFU);
		poser(m, cel7 + 44 * n + 10 * k, 10, 500); // verrouillage
		poser(m, cel7 + 55 * n + 10 * k, 10, c[k].cn);
	}
	size_t nt = recadrer(m, (cel7 + 80 * n + 7) / 8, t);
	size_t l = 0;
	bool ok = rtcm_msm7_vers_msm4(t, nt, s, sizeof s, &l);
	VERIFIE(ok);
	if (!ok) {
		return;
	}
	const unsigned char *m4 = s + 3;
	size_t cel4 = RTCM_MSM_ENTETE_BITS + n + 18;
	for (size_t k = 0; k < n; k++) {
		VERIFIE_ENTIERS(signe_essai(bits(m4, cel4 + 15 * k, 15), 15), c[k].pr4);
		VERIFIE_ENTIERS(signe_essai(bits(m4, cel4 + 15 * n + 22 * k, 22), 22), c[k].cp4);
		VERIFIE_ENTIERS(bits(m4, cel4 + 42 * n + 6 * k, 6), c[k].cn4);
		VERIFIE_ENTIERS(bits(m4, cel4 + 37 * n + 4 * k, 4), rtcm_msm_verrou4(500));
	}
}

// Aux bornes de chaque champ MSM4 : juste en dessous, à la borne, au-dessus, valeur extrême du
// MSM7. Une mesure hors de la plage MSM4 est saturée (rtcm-filtre.md § 3.3) ; les valeurs
// « invalides » (−2^19, −2^23) et « non calculé » (C/N0 0) gardent leur sens.
static void essai_saturation(void)
{
	const struct cellule c[] = {
		// pseudo-distance fine (2^-29 ms) vers DF400 (2^-24 ms, ±16 383, −16 384 « invalide »)
		{524271, 0, 640, 16383, 0, 40},    // 16 383,47 : juste en dessous de la borne
		{524272, 0, 640, 16383, 0, 40},    // 16 383,5 : arrondie à 16 384, hors du champ
		{524287, 0, 640, 16383, 0, 40},    // maximum MSM7
		{-524272, 0, 640, -16383, 0, 40},  // −16 383,5 : arrondie à −16 383, la borne
		{-524273, 0, 640, -16383, 0, 40},  // arrondie à −16 384 (« invalide ») : saturée
		{-524287, 0, 640, -16383, 0, 40},  // minimum valide du MSM7
		{-524288, 0, 640, -16384, 0, 40},  // « invalide » MSM7 : « invalide » MSM4
		// phase fine (2^-31 ms) vers DF401 (2^-29 ms, ±2 097 151, −2 097 152 « invalide »)
		{0, 8388605, 640, 0, 2097151, 40},   // 2 097 151,25 : juste en dessous
		{0, 8388606, 640, 0, 2097151, 40},   // 2 097 151,5 : arrondie à 2 097 152, hors du champ
		{0, 8388607, 640, 0, 2097151, 40},   // maximum MSM7
		{0, -8388606, 640, 0, -2097151, 40}, // la borne basse
		{0, -8388607, 640, 0, -2097151, 40}, // arrondie à « invalide » : saturée
		{0, -8388608, 640, 0, -2097152, 40}, // « invalide » MSM7 : « invalide » MSM4
		// C/N0 (2^-4 dBHz) vers DF403 (1 dBHz, 1 à 63, 0 « non calculé »)
		{0, 0, 1007, 0, 0, 63}, // 62,94 dBHz : juste en dessous
		{0, 0, 1015, 0, 0, 63}, // 63,44 dBHz : la borne
		{0, 0, 1016, 0, 0, 63}, // 63,5 dBHz : arrondi à 64, hors du champ (l'actuel : 0)
		{0, 0, 1017, 0, 0, 63}, // au-dessus
		{0, 0, 1023, 0, 0, 63}, // maximum MSM7 (63,94 dBHz)
		{0, 0, 0, 0, 0, 0},     // « non calculé » : reste 0
		{0, 0, 1, 0, 0, 1},     // 0,0625 dBHz : arrondi à 0 (« non calculé »), saturé à 1
		{0, 0, 7, 0, 0, 1},     // 0,4375 dBHz : idem
		{0, 0, 8, 0, 0, 1},     // 0,5 dBHz : arrondi à 1, la borne basse
		{0, 0, 24, 0, 0, 2},    // 1,5 dBHz : arrondi à 2
	};
	convertir_cellules(c, sizeof c / sizeof c[0]);
	// Toutes les valeurs de chaque champ : la sortie est la valeur arrondie, bornée à la plage.
	for (int32_t v = -524288; v < 524288; v += 1 + (v > -524250 && v < 524250) * 997) {
		struct cellule u = {v, 0, 0, 0, 0, 0};
		int64_t r = arrondi_essai(v, 32);
		u.pr4 = v == -524288 ? -16384 : r > 16383 ? 16383 : r < -16383 ? -16383 : (int32_t)r;
		convertir_cellules(&u, 1);
	}
	for (int32_t v = -8388608; v < 8388608; v += 1 + (v > -8388550 && v < 8388550) * 65521) {
		struct cellule u = {0, v, 0, 0, 0, 0};
		int64_t r = arrondi_essai(v, 4);
		u.cp4 = v == -8388608 ? -2097152 : r > 2097151 ? 2097151 : r < -2097151 ? -2097151 : (int32_t)r;
		convertir_cellules(&u, 1);
	}
	for (uint32_t v = 0; v < 1024; v++) {
		struct cellule u = {0, 0, v, 0, 0, nouveau_cnr(v)};
		VERIFIE(u.cn4 <= 63 && (v == 0) == (u.cn4 == 0));
		convertir_cellules(&u, 1);
	}
}

static void essai_filtre(void)
{
	struct rtcm_filtre *f = rtcm_filtre_creer("NEAR4");
	VERIFIE(f != nullptr);
	if (f == nullptr) {
		return;
	}
	rtcm_filtre_regle(f, 1005, RTCM_PASSER);
	rtcm_filtre_regle(f, 1077, RTCM_PASSER);
	rtcm_filtre_regle(f, 1077, RTCM_EN_MSM4); // déjà gardé : reste PASSER
	rtcm_filtre_regle(f, 1087, RTCM_EN_MSM4);
	rtcm_filtre_regle(f, 1097, RTCM_EN_MSM3);
	rtcm_filtre_regle(f, 0, RTCM_PASSER);
	rtcm_filtre_regle(f, 4096, RTCM_PASSER);
	unsigned char o[8] = {RTCM_PREAMBULE};
	struct rtcm_paquet p = {.octets = o, .longueur = sizeof o, .genre = RTCM_TRAME, .type = 1005};
	VERIFIE_ENTIERS(rtcm_filtre_action(f, &p), RTCM_PASSER);
	p.genre = RTCM_TRAME_CRC_FAUX;
	VERIFIE_ENTIERS(rtcm_filtre_action(f, &p), RTCM_PASSER);
	p.type = 1087;
	VERIFIE_ENTIERS(rtcm_filtre_action(f, &p), RTCM_JETER);
	p.genre = RTCM_TRAME;
	VERIFIE_ENTIERS(rtcm_filtre_action(f, &p), RTCM_EN_MSM4);
	p.type = 1097;
	VERIFIE_ENTIERS(rtcm_filtre_action(f, &p), RTCM_EN_MSM3);
	p.type = 1077;
	VERIFIE_ENTIERS(rtcm_filtre_action(f, &p), RTCM_PASSER);
	p.type = 1074;
	VERIFIE_ENTIERS(rtcm_filtre_action(f, &p), RTCM_JETER);
	p.type = 0;
	VERIFIE_ENTIERS(rtcm_filtre_action(f, &p), RTCM_JETER);
	p.type = 1005;
	p.genre = RTCM_HORS_TRAME;
	VERIFIE_ENTIERS(rtcm_filtre_action(f, &p), RTCM_JETER);
	VERIFIE_CHAINES(f->apply, "NEAR4");
	rtcm_filtre_prendre(f);
	rtcm_filtre_lacher(f);
	VERIFIE_ENTIERS(f->refs, 1);
	rtcm_filtre_lacher(f);
	rtcm_filtre_lacher(nullptr);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_vecteurs_actuel);
	ESSAI(essai_verrou);
	ESSAI(essai_bornes);
	ESSAI(essai_saturation);
	ESSAI(essai_filtre);
	return harnais_bilan();
}
