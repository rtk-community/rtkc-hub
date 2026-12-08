// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// SHA-crypt, d'après la description publique de l'algorithme (étapes numérotées comme elle) :
//   B = H(mdp sel mdp) ; A = H(mdp sel, B répété sur la longueur du mot de passe, puis pour
//   chaque bit de cette longueur B ou mdp) ; DP = H(mdp répété) d'où P ; DS = H(sel répété
//   16 + A[0] fois) d'où S ; puis `tours` itérations ; enfin un codage base 64 propre à crypt
//   avec une permutation des octets.

#define _POSIX_C_SOURCE 200809L

#include "acces/shacrypt.h"

#include "acces/xcrypt.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <string.h>

enum { CONDENSE_MAX = 64 };

static const char ALPHABET[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

[[nodiscard]] static bool est_sel(char c)
{
	return c != '\0' && c != '$' && c != ':' && c != '\n' && c != '\r';
}

[[nodiscard]] static bool est_alphabet(char c)
{
	return c != '\0' && strchr(ALPHABET, c) != nullptr;
}

// Fixe le motif du refus (s'il est demandé) ; rend toujours faux.
[[nodiscard]] static bool refus(const char **motif, const char *texte)
{
	if (motif != nullptr) {
		*motif = texte;
	}
	return false;
}

[[nodiscard]] bool shacrypt_lire(const char *texte, size_t longueur, struct shacrypt *e, const char **motif)
{
	*e = (struct shacrypt){};
	if ((longueur >= 4 && memcmp(texte, "$2b$", 4) == 0) || (longueur >= 3 && memcmp(texte, "$y$", 3) == 0)) {
		return xcrypt_lire(texte, longueur, e, motif);
	}
	if (longueur < 4 || longueur > SHACRYPT_EMPREINTE_MAX || texte[0] != '$' || texte[2] != '$') {
		return refus(motif, "forme « $5$… » ou « $6$… » attendue");
	}
	size_t condense;
	if (texte[1] == '5') {
		e->algo = SHACRYPT_SHA256;
		condense = 43;
	} else if (texte[1] == '6') {
		e->algo = SHACRYPT_SHA512;
		condense = 86;
	} else {
		return refus(motif, "forme « $5$… » ou « $6$… » attendue");
	}
	size_t i = 3;
	e->tours = SHACRYPT_TOURS_DEFAUT;
	static const char ROUNDS[] = "rounds=";
	if (longueur - i > sizeof ROUNDS - 1 && memcmp(texte + i, ROUNDS, sizeof ROUNDS - 1) == 0) {
		i += sizeof ROUNDS - 1;
		uint64_t t = 0;
		size_t chiffres = 0;
		if (i < longueur && texte[i] == '0') {
			// « rounds=01000 » : refusé par libxcrypt, ne correspondrait à rien.
			return refus(motif, "tours écrits avec un zéro en tête");
		}
		while (i < longueur && texte[i] >= '0' && texte[i] <= '9') {
			t = t * 10 + (uint64_t)(texte[i] - '0');
			if (++chiffres > 9) {
				return refus(motif, "tours hors de 1000 à 100000");
			}
			i++;
		}
		if (chiffres == 0 || i >= longueur || texte[i] != '$') {
			return refus(motif, "nombre de tours illisible");
		}
		i++;
		if (t < SHACRYPT_TOURS_MIN || t > SHACRYPT_TOURS_MAX) {
			// Sous 1000 : libxcrypt refuse ; au-dessus de 100000 : borne de ce caster.
			return refus(motif, "tours hors de 1000 à 100000");
		}
		e->tours = (uint32_t)t;
		e->tours_explicites = true;
	}
	size_t debut_sel = i;
	while (i < longueur && est_sel(texte[i])) {
		i++;
	}
	size_t sel = i - debut_sel;
	if (sel == 0 || sel > SHACRYPT_SEL_MAX || i >= longueur || texte[i] != '$') {
		return refus(motif, "sel vide, de plus de 16 caractères, ou non terminé par « $ »");
	}
	memcpy(e->sel, texte + debut_sel, sel);
	e->sel[sel] = '\0';
	i++;
	if (longueur - i != condense) {
		return refus(motif, "condensé de longueur invalide");
	}
	for (; i < longueur; i++) {
		if (!est_alphabet(texte[i])) {
			return refus(motif, "caractère hors de l'alphabet de crypt dans le condensé");
		}
	}
	memcpy(e->texte, texte, longueur);
	e->texte[longueur] = '\0';
	return true;
}

// Contexte de condensé : un seul objet, réinitialisé à chaque calcul.
struct condenseur {
	EVP_MD_CTX *ctx;
	const EVP_MD *md;
	bool ok;
};

static void debut(struct condenseur *c)
{
	if (c->ok && EVP_DigestInit_ex(c->ctx, c->md, nullptr) != 1) {
		c->ok = false;
	}
}

static void ajouter(struct condenseur *c, const void *d, size_t n)
{
	if (c->ok && n > 0 && EVP_DigestUpdate(c->ctx, d, n) != 1) {
		c->ok = false;
	}
}

static void finir(struct condenseur *c, unsigned char *sortie)
{
	unsigned int n = 0;
	if (c->ok && EVP_DigestFinal_ex(c->ctx, sortie, &n) != 1) {
		c->ok = false;
	}
}

// Ajoute `n` octets pris en répétant le bloc `bloc` (de `taille` octets).
static void ajouter_repete(struct condenseur *c, const unsigned char *bloc, size_t taille, size_t n)
{
	for (; n >= taille; n -= taille) {
		ajouter(c, bloc, taille);
	}
	ajouter(c, bloc, n);
}

// Trois octets (b2 b1 b0) -> `n` caractères, 6 bits de poids faible d'abord.
static void coder(char **p, unsigned char b2, unsigned char b1, unsigned char b0, int n)
{
	unsigned int w = ((unsigned int)b2 << 16) | ((unsigned int)b1 << 8) | b0;
	for (int k = 0; k < n; k++) {
		*(*p)++ = ALPHABET[w & 0x3FU];
		w >>= 6;
	}
}

static unsigned long nb_calculs; // un seul fil (service) ; compteur pour les essais

[[nodiscard]] unsigned long shacrypt_nb_calculs(void)
{
	return nb_calculs;
}

[[nodiscard]] const char *shacrypt_prefixe(const char *texte, size_t longueur)
{
	static const char *const PREFIXES[] = {"$5$", "$6$", "$2b$", "$y$"};
	for (size_t k = 0; k < sizeof PREFIXES / sizeof PREFIXES[0]; k++) {
		size_t l = strlen(PREFIXES[k]);
		if (longueur >= l && memcmp(texte, PREFIXES[k], l) == 0) {
			return PREFIXES[k];
		}
	}
	return nullptr;
}

void shacrypt_compter_calcul(void)
{
	nb_calculs++;
}

[[nodiscard]] bool shacrypt_calculer(const struct shacrypt *modele, const char *mdp, size_t longueur,
				     char *sortie, size_t taille_sortie)
{
	if (longueur > SHACRYPT_MOT_DE_PASSE_MAX || taille_sortie < SHACRYPT_EMPREINTE_MAX + 1 ||
	    (modele->algo != SHACRYPT_SHA256 && modele->algo != SHACRYPT_SHA512)) {
		return false;
	}
	nb_calculs++;
	struct condenseur c = { .ctx = EVP_MD_CTX_new(), .ok = true };
	if (c.ctx == nullptr) {
		return false;
	}
	c.md = modele->algo == SHACRYPT_SHA512 ? EVP_sha512() : EVP_sha256();
	size_t h = modele->algo == SHACRYPT_SHA512 ? 64 : 32;
	const unsigned char *pw = (const unsigned char *)mdp;
	const unsigned char *sel = (const unsigned char *)modele->sel;
	size_t ls = strlen(modele->sel);
	// Mis à zéro : si une étape de libcrypto échoue, les suivantes ne lisent pas d'octets non
	// écrits (une boucle dépend de A[0] ; relevé par scan-build, essai dans test_auth).
	unsigned char a[CONDENSE_MAX] = {};
	unsigned char b[CONDENSE_MAX] = {};
	unsigned char dp[CONDENSE_MAX] = {};
	unsigned char ds[CONDENSE_MAX] = {};
	unsigned char p[SHACRYPT_MOT_DE_PASSE_MAX > 0 ? SHACRYPT_MOT_DE_PASSE_MAX : 1];
	unsigned char s[SHACRYPT_SEL_MAX];

	// B = H(mdp sel mdp)
	debut(&c);
	ajouter(&c, pw, longueur);
	ajouter(&c, sel, ls);
	ajouter(&c, pw, longueur);
	finir(&c, b);
	// A
	debut(&c);
	ajouter(&c, pw, longueur);
	ajouter(&c, sel, ls);
	ajouter_repete(&c, b, h, longueur);
	for (size_t n = longueur; n > 0; n >>= 1) {
		if ((n & 1U) != 0) {
			ajouter(&c, b, h);
		} else {
			ajouter(&c, pw, longueur);
		}
	}
	finir(&c, a);
	// DP, puis P (longueur du mot de passe)
	debut(&c);
	for (size_t k = 0; k < longueur; k++) {
		ajouter(&c, pw, longueur);
	}
	finir(&c, dp);
	for (size_t k = 0; k < longueur; k++) {
		p[k] = dp[k % h];
	}
	// DS, puis S (longueur du sel)
	debut(&c);
	for (size_t k = 0; k < 16U + a[0]; k++) {
		ajouter(&c, sel, ls);
	}
	finir(&c, ds);
	for (size_t k = 0; k < ls; k++) {
		s[k] = ds[k % h];
	}
	// Tours
	for (uint32_t r = 0; r < modele->tours && c.ok; r++) {
		debut(&c);
		if ((r & 1U) != 0) {
			ajouter(&c, p, longueur);
		} else {
			ajouter(&c, a, h);
		}
		if (r % 3 != 0) {
			ajouter(&c, s, ls);
		}
		if (r % 7 != 0) {
			ajouter(&c, p, longueur);
		}
		if ((r & 1U) != 0) {
			ajouter(&c, a, h);
		} else {
			ajouter(&c, p, longueur);
		}
		finir(&c, a);
	}
	bool ok = c.ok;
	EVP_MD_CTX_free(c.ctx);
	OPENSSL_cleanse(b, sizeof b);
	OPENSSL_cleanse(dp, sizeof dp);
	OPENSSL_cleanse(ds, sizeof ds);
	OPENSSL_cleanse(p, longueur);
	OPENSSL_cleanse(s, sizeof s);
	if (!ok) {
		OPENSSL_cleanse(a, sizeof a);
		return false;
	}

	int n = modele->tours_explicites
			? snprintf(sortie, taille_sortie, "$%d$rounds=%u$%s$", (int)modele->algo,
				   (unsigned)modele->tours, modele->sel)
			: snprintf(sortie, taille_sortie, "$%d$%s$", (int)modele->algo, modele->sel);
	if (n < 0 || (size_t)n + (h == 64 ? 86U : 43U) + 1 > taille_sortie) {
		OPENSSL_cleanse(a, sizeof a);
		return false;
	}
	char *q = sortie + n;
	if (h == 64) {
		static const unsigned char ORDRE[21][3] = {
			{ 0, 21, 42 },  { 22, 43, 1 },  { 44, 2, 23 },  { 3, 24, 45 },  { 25, 46, 4 },
			{ 47, 5, 26 },  { 6, 27, 48 },  { 28, 49, 7 },  { 50, 8, 29 },  { 9, 30, 51 },
			{ 31, 52, 10 }, { 53, 11, 32 }, { 12, 33, 54 }, { 34, 55, 13 }, { 56, 14, 35 },
			{ 15, 36, 57 }, { 37, 58, 16 }, { 59, 17, 38 }, { 18, 39, 60 }, { 40, 61, 19 },
			{ 62, 20, 41 },
		};
		for (size_t k = 0; k < 21; k++) {
			coder(&q, a[ORDRE[k][0]], a[ORDRE[k][1]], a[ORDRE[k][2]], 4);
		}
		coder(&q, 0, 0, a[63], 2);
	} else {
		static const unsigned char ORDRE[10][3] = {
			{ 0, 10, 20 }, { 21, 1, 11 }, { 12, 22, 2 }, { 3, 13, 23 }, { 24, 4, 14 },
			{ 15, 25, 5 }, { 6, 16, 26 }, { 27, 7, 17 }, { 18, 28, 8 }, { 9, 19, 29 },
		};
		for (size_t k = 0; k < 10; k++) {
			coder(&q, a[ORDRE[k][0]], a[ORDRE[k][1]], a[ORDRE[k][2]], 4);
		}
		coder(&q, 0, a[31], a[30], 3);
	}
	*q = '\0';
	OPENSSL_cleanse(a, sizeof a);
	return true;
}

[[nodiscard]] bool shacrypt_verifier(const struct shacrypt *e, const char *mdp, size_t longueur)
{
	if (e->algo == SHACRYPT_BCRYPT || e->algo == SHACRYPT_YESCRYPT) {
		return xcrypt_verifier(e, mdp, longueur);
	}
	char calcul[SHACRYPT_EMPREINTE_MAX + 1];
	if (!shacrypt_calculer(e, mdp, longueur, calcul, sizeof calcul)) {
		return false;
	}
	size_t n = strlen(e->texte);
	bool egal = strlen(calcul) == n && CRYPTO_memcmp(calcul, e->texte, n) == 0;
	OPENSSL_cleanse(calcul, sizeof calcul);
	return egal;
}
