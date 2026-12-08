// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : relais amont (src/amont/amont.c, docs/extensions/relais-amont.md). Premier
// octet : choix et taille des morceaux.
// - Octet pair : réponse de l'amont lue par amont_reponse_avancer, d'un coup puis par morceaux
//   (taille = octet / 2, 0 : tout d'un coup). Oracles : jamais plus d'octets pris que donnés ;
//   même résultat, même code, même « chunked », mêmes octets pris dans les deux lectures ; un flux
//   a le code 200 et tient dans AMONT_ENTETES_MAX octets ; un refus a un code de 100 à 999 autre
//   que 200 ; « chunked » jamais vrai pour une réponse ICY ; début du flux après « ICY 200 OK »
//   (octets lus en cherchant un en-tête) identique et égal aux octets pris juste avant.
// - Octet impair : le reste est le texte d'un fichier d'identifiants. Oracles : lu seulement s'il
//   a un utilisateur non vide sans « : » et sans caractère de contrôle ; la requête construite
//   avec lui ne contient ni CR ni LF hors des fins de ligne de l'en-tête, finit par une ligne
//   vide, et son Authorization se décode en « utilisateur:mot de passe ».

#define _POSIX_C_SOURCE 200809L

#include <openssl/evp.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "amont/amont.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

[[nodiscard]] static enum amont_lecture lire(const uint8_t *d, size_t n, size_t morceau, size_t *pris_total,
					     struct amont_reponse *r)
{
	amont_reponse_init(r);
	*pris_total = 0;
	enum amont_lecture l = AMONT_ATTENTE;
	size_t k = 0;
	while (k < n && l == AMONT_ATTENTE) {
		size_t m = morceau == 0 || n - k < morceau ? n - k : morceau;
		size_t pris;
		l = amont_reponse_avancer(r, d + k, m, &pris);
		if (pris > m || r->n > sizeof r->ligne || (l == AMONT_ATTENTE && pris != m)) {
			abort();
		}
		*pris_total += pris;
		k += pris;
	}
	return l;
}

static void reponse(const uint8_t *d, size_t n, size_t morceau)
{
	struct amont_reponse a;
	struct amont_reponse b;
	size_t pa;
	size_t pb;
	enum amont_lecture la = lire(d, n, 0, &pa, &a);
	enum amont_lecture lb = lire(d, n, morceau, &pb, &b);
	if (la != lb || pa != pb || a.code != b.code || a.chunked != b.chunked || a.icy != b.icy || pa > n) {
		abort();
	}
	if (la == AMONT_FLUX && (a.code != 200 || a.total > AMONT_ENTETES_MAX)) {
		abort();
	}
	// Début du flux (ICY sans en-têtes) : le même dans les deux lectures, tiré des octets pris
	// juste avant (jamais d'octet perdu ni inventé).
	if (la == AMONT_FLUX && (a.prefixe != b.prefixe || a.prefixe > AMONT_NOM_ICY_MAX || a.prefixe > pa ||
				 memcmp(a.ligne, b.ligne, a.prefixe) != 0 ||
				 memcmp(a.ligne, d + pa - a.prefixe, a.prefixe) != 0 || (a.prefixe > 0 && !a.icy))) {
		abort();
	}
	if (la == AMONT_REFUS && (a.code < 100 || a.code > 999 || a.code == 200)) {
		abort();
	}
	if (a.icy && a.chunked) {
		abort();
	}
}

static void identifiants(const char *t, size_t n)
{
	struct amont_identifiants id;
	struct erreur err;
	if (!amont_identifiants_lire_texte(t, n, &id, &err)) {
		return;
	}
	if (id.utilisateur[0] == '\0' || strchr(id.utilisateur, ':') != nullptr) {
		abort();
	}
	for (const char *p = id.utilisateur; *p != '\0'; p++) {
		if ((unsigned char)*p < 0x20 || *p == 0x7f) {
			abort();
		}
	}
	char q[AMONT_REQUETE_MAX];
	struct amont_demande d = {.hote = "amont.essai", .port = 2101, .montage = "BASE1", .version = 2, .id = &id,
				  .jeton = "0123456789abcdef0123456789abcdef"};
	size_t l = amont_requete(&d, q, sizeof q);
	if (l > 0) {
		if (l < 4 || memcmp(q + l - 4, "\r\n\r\n", 4) != 0 || strlen(q) != l) {
			abort();
		}
		for (size_t k = 0; k < l; k++) {
			bool fin = q[k] == '\r' && q[k + 1] == '\n';
			if ((q[k] == '\r' && !fin) || (q[k] == '\n' && (k == 0 || q[k - 1] != '\r'))) {
				abort();
			}
		}
		const char *a = strstr(q, "Authorization: Basic ");
		if (a == nullptr) {
			abort();
		}
		a += strlen("Authorization: Basic ");
		const char *f = strstr(a, "\r\n");
		unsigned char clair[AMONT_REQUETE_MAX];
		int c = EVP_DecodeBlock(clair, (const unsigned char *)a, (int)(f - a));
		size_t lu = strlen(id.utilisateur);
		size_t lp = strlen(id.mdp);
		// EVP_DecodeBlock garde les octets nuls de remplissage : on compare le début.
		if (c < 0 || (size_t)c < lu + 1 + lp || memcmp(clair, id.utilisateur, lu) != 0 || clair[lu] != ':' ||
		    memcmp(clair + lu + 1, id.mdp, lp) != 0) {
			abort();
		}
	}
	amont_identifiants_liberer(&id);
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille == 0) {
		return 0;
	}
	if ((donnees[0] & 1) == 0) {
		reponse(donnees + 1, taille - 1, donnees[0] / 2);
	} else if (taille - 1 <= AMONT_IDENTIFIANTS_MAX) {
		identifiants((const char *)donnees + 1, taille - 1);
	}
	return 0;
}
