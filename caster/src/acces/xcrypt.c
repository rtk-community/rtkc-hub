// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "acces/xcrypt.h"

#include <crypt.h>
#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>

// Alphabet de crypt (itoa64) : sert aussi à lire les paramètres de yescrypt.
static const char ALPHABET[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

[[nodiscard]] static int rang(char c)
{
	const char *p = c != '\0' ? strchr(ALPHABET, c) : nullptr;
	return p != nullptr ? (int)(p - ALPHABET) : -1;
}

[[nodiscard]] static bool refus(const char **motif, const char *texte)
{
	if (motif != nullptr) {
		*motif = texte;
	}
	return false;
}

[[nodiscard]] static bool alphabet_seul(const char *t, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (rang(t[i]) < 0) {
			return false;
		}
	}
	return true;
}

// « $2b$NN$ » + 22 caractères de sel + 31 de condensé (60 en tout).
[[nodiscard]] static bool lire_bcrypt(const char *t, size_t n, struct shacrypt *e, const char **motif)
{
	if (n != 60 || t[6] != '$' || t[4] < '0' || t[4] > '9' || t[5] < '0' || t[5] > '9') {
		return refus(motif, "forme « $2b$NN$ » + 53 caractères attendue");
	}
	int cout = (t[4] - '0') * 10 + (t[5] - '0');
	if (cout < XCRYPT_BCRYPT_COUT_MIN || cout > XCRYPT_BCRYPT_COUT_MAX) {
		return refus(motif, "coût bcrypt hors de 04 à 11");
	}
	if (!alphabet_seul(t + 7, 53)) {
		return refus(motif, "caractère hors de l'alphabet de bcrypt");
	}
	e->algo = SHACRYPT_BCRYPT;
	e->tours = (uint32_t)cout;
	return true;
}

// « $y$ » + paramètres « j » N r (trois caractères, sans paramètre de plus) + « $ » + sel (1 à
// 64 caractères) + « $ » + condensé de 43 caractères.
[[nodiscard]] static bool lire_yescrypt(const char *t, size_t n, struct shacrypt *e, const char **motif)
{
	if (n < 8 || t[3] != 'j' || t[6] != '$') {
		return refus(motif, "forme « $y$jNr$sel$condensé » attendue (paramètres j, N, r seulement)");
	}
	int rn = rang(t[4]);
	int rr = rang(t[5]);
	if (rn < 0 || rr < 0 || rn > XCRYPT_YESCRYPT_N_MAX || rr > XCRYPT_YESCRYPT_R_MAX) {
		return refus(motif, "coût yescrypt au-delà de N = 2^14, r = 32");
	}
	if (rn < 1) {
		return refus(motif, "coût yescrypt nul (N illisible par libxcrypt)");
	}
	const char *sel = t + 7;
	const char *fin_sel = memchr(sel, '$', n - 7);
	if (fin_sel == nullptr || fin_sel == sel || fin_sel - sel > 64 || !alphabet_seul(sel, (size_t)(fin_sel - sel))) {
		return refus(motif, "sel yescrypt vide, trop long ou hors de l'alphabet");
	}
	size_t reste = n - (size_t)(fin_sel + 1 - t);
	if (reste != 43 || !alphabet_seul(fin_sel + 1, reste)) {
		return refus(motif, "condensé yescrypt de longueur invalide ou hors de l'alphabet");
	}
	// Le sel n'est pas essayé par libxcrypt au chargement (31 µs par empreinte : 1,7 s pour
	// 58 000 comptes, relecture de la PR 7). Un sel que libxcrypt ne sait pas décoder (règles de
	// fin du codage base 64 de yescrypt, propres au dernier caractère) donne une empreinte lue
	// mais qui ne correspond à aucun mot de passe : refus à la vérification (crypt_rn échoue).
	e->algo = SHACRYPT_YESCRYPT;
	e->tours = (uint32_t)(rn * 64 + rr); // classe de coût (choix de l'empreinte factice)
	return true;
}

[[nodiscard]] bool xcrypt_lire(const char *texte, size_t longueur, struct shacrypt *e, const char **motif)
{
	*e = (struct shacrypt){};
	if (longueur > SHACRYPT_EMPREINTE_MAX || memchr(texte, '\0', longueur) != nullptr) {
		return refus(motif, "empreinte trop longue");
	}
	bool ok;
	if (longueur >= 4 && memcmp(texte, "$2b$", 4) == 0) {
		ok = lire_bcrypt(texte, longueur, e, motif);
	} else if (longueur >= 3 && memcmp(texte, "$y$", 3) == 0) {
		ok = lire_yescrypt(texte, longueur, e, motif);
	} else {
		return refus(motif, "forme « $2b$… » ou « $y$… » attendue");
	}
	if (!ok) {
		*e = (struct shacrypt){};
		return false;
	}
	memcpy(e->texte, texte, longueur);
	e->texte[longueur] = '\0';
	return true;
}

[[nodiscard]] bool xcrypt_verifier(const struct shacrypt *e, const char *mdp, size_t longueur)
{
	if ((e->algo != SHACRYPT_BCRYPT && e->algo != SHACRYPT_YESCRYPT) || longueur > SHACRYPT_MOT_DE_PASSE_MAX ||
	    memchr(mdp, '\0', longueur) != nullptr) {
		return false;
	}
	shacrypt_compter_calcul();
	char phrase[SHACRYPT_MOT_DE_PASSE_MAX + 1];
	memcpy(phrase, mdp, longueur);
	phrase[longueur] = '\0';
	struct crypt_data *travail = calloc(1, sizeof *travail);
	bool egal = false;
	if (travail != nullptr) {
		const char *r = crypt_rn(phrase, e->texte, travail, (int)sizeof *travail);
		size_t n = strlen(e->texte);
		egal = r != nullptr && r[0] != '*' && strlen(r) == n && CRYPTO_memcmp(r, e->texte, n) == 0;
		OPENSSL_cleanse(travail, sizeof *travail); // contient le mot de passe et l'état du calcul
		free(travail);
	}
	OPENSSL_cleanse(phrase, sizeof phrase);
	return egal;
}
