// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "net/adresse.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

[[nodiscard]] bool adresse_depuis_sockaddr(const struct sockaddr *sa, socklen_t longueur, struct adresse *a)
{
	*a = (struct adresse){};
	if (sa->sa_family == AF_INET && longueur >= (socklen_t)sizeof(struct sockaddr_in)) {
		struct sockaddr_in s4;
		memcpy(&s4, sa, sizeof s4);
		a->famille = AF_INET;
		memcpy(a->octets, &s4.sin_addr, 4);
		a->port = ntohs(s4.sin_port);
		return true;
	}
	if (sa->sa_family == AF_INET6 && longueur >= (socklen_t)sizeof(struct sockaddr_in6)) {
		struct sockaddr_in6 s6;
		memcpy(&s6, sa, sizeof s6);
		a->famille = AF_INET6;
		memcpy(a->octets, &s6.sin6_addr, 16);
		a->port = ntohs(s6.sin6_port);
		return true;
	}
	return false;
}

[[nodiscard]] bool adresse_lire(const char *texte, struct adresse *a)
{
	*a = (struct adresse){};
	if (inet_pton(AF_INET, texte, a->octets) == 1) {
		a->famille = AF_INET;
		return true;
	}
	if (inet_pton(AF_INET6, texte, a->octets) == 1) {
		a->famille = AF_INET6;
		return true;
	}
	*a = (struct adresse){};
	return false;
}

void adresse_ecrire(const struct adresse *a, char *sortie, size_t n)
{
	char ip[INET6_ADDRSTRLEN] = "?";
	if (inet_ntop(a->famille, a->octets, ip, sizeof ip) == nullptr) {
		snprintf(ip, sizeof ip, "?");
	}
	snprintf(sortie, n, "%s%c%u", ip, a->famille == AF_INET6 ? '.' : ':', (unsigned int)a->port);
}

[[nodiscard]] bool adresse_egale(const struct adresse *a, const struct adresse *b)
{
	size_t l = a->famille == AF_INET ? 4 : 16;
	return a->famille == b->famille && memcmp(a->octets, b->octets, l) == 0;
}

[[nodiscard]] bool adresse_ipv4_en_ipv6(const unsigned char *octets)
{
	static const unsigned char tete[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
	return memcmp(octets, tete, sizeof tete) == 0;
}

void adresse_normaliser(struct adresse *a)
{
	if (a->famille == AF_INET6 && adresse_ipv4_en_ipv6(a->octets)) {
		unsigned char v4[4];
		memcpy(v4, a->octets + 12, 4);
		memset(a->octets, 0, sizeof a->octets);
		memcpy(a->octets, v4, 4);
		a->famille = AF_INET;
	}
}

void adresse_cle(const struct adresse *a, struct adresse *cle)
{
	*cle = (struct adresse){.famille = a->famille};
	if (a->famille == AF_INET6 && adresse_ipv4_en_ipv6(a->octets)) {
		cle->famille = AF_INET;
		memcpy(cle->octets, a->octets + 12, 4);
	} else if (a->famille == AF_INET6) {
		memcpy(cle->octets, a->octets, 8);
	} else {
		memcpy(cle->octets, a->octets, 4);
	}
}

[[nodiscard]] bool prefixe_lire(const char *texte, struct prefixe *p)
{
	*p = (struct prefixe){};
	char tampon[ADRESSE_TEXTE_MAX];
	size_t l = strlen(texte);
	if (l == 0 || l >= sizeof tampon) {
		return false;
	}
	memcpy(tampon, texte, l + 1);
	char *barre = strchr(tampon, '/');
	long longueur = -1;
	if (barre != nullptr) {
		*barre = '\0';
		const char *c = barre + 1;
		if (*c < '0' || *c > '9' || strlen(c) > 3) {
			return false;
		}
		longueur = 0;
		for (; *c != '\0'; c++) {
			if (*c < '0' || *c > '9') {
				return false;
			}
			longueur = longueur * 10 + (*c - '0');
		}
	}
	struct adresse a;
	if (!adresse_lire(tampon, &a)) {
		return false;
	}
	long max = a.famille == AF_INET ? 32 : 128;
	if (longueur < 0) {
		longueur = max;
	}
	if (longueur > max) {
		return false;
	}
	p->famille = a.famille;
	memcpy(p->octets, a.octets, sizeof p->octets);
	p->longueur = (unsigned int)longueur;
	// Bits d'hôte nuls exigés.
	for (unsigned int bit = p->longueur; bit < (unsigned int)max; bit++) {
		if (p->octets[bit / 8] & (0x80U >> (bit % 8))) {
			return false;
		}
	}
	// « ::ffff:a.b.c.d[/n] » (n ≥ 96) : le préfixe IPv4 « a.b.c.d/(n − 96) ». Le service ramène ces
	// adresses à l'IPv4 dès qu'elles entrent (adresse_normaliser) : gardé en IPv6, ce préfixe ne
	// s'appliquerait plus à rien (mandataire de confiance écrit ainsi : perdu sans un mot).
	if (p->famille == AF_INET6 && p->longueur >= 96 && adresse_ipv4_en_ipv6(p->octets)) {
		unsigned char v4[4];
		memcpy(v4, p->octets + 12, 4);
		memset(p->octets, 0, sizeof p->octets);
		memcpy(p->octets, v4, 4);
		p->famille = AF_INET;
		p->longueur -= 96;
	}
	return true;
}

[[nodiscard]] bool prefixe_ipv6_court(int famille, const unsigned char *octets, unsigned int longueur)
{
	if (famille != AF_INET6 || longueur >= 96) {
		return false;
	}
	struct prefixe p = {.famille = AF_INET6, .longueur = longueur};
	memcpy(p.octets, octets, sizeof p.octets);
	struct adresse a = {.famille = AF_INET6};
	a.octets[10] = 0xFF;
	a.octets[11] = 0xFF;
	return prefixe_contient(&p, &a);
}

[[nodiscard]] bool prefixe_contient(const struct prefixe *p, const struct adresse *a)
{
	if (p->famille != a->famille) {
		return false;
	}
	unsigned int pleins = p->longueur / 8;
	if (memcmp(p->octets, a->octets, pleins) != 0) {
		return false;
	}
	unsigned int reste = p->longueur % 8;
	if (reste == 0) {
		return true;
	}
	unsigned int masque = (0xFFU << (8 - reste)) & 0xFFU;
	return (p->octets[pleins] & masque) == (a->octets[pleins] & masque);
}

[[nodiscard]] enum proxy_v1 proxy_v1_lire(const char *ligne, struct adresse *source)
{
	*source = (struct adresse){};
	if (strncmp(ligne, "PROXY ", 6) != 0) {
		return PROXY_ABSENTE;
	}
	if (strncmp(ligne + 6, "UNKNOWN", 7) == 0 && (ligne[13] == '\0' || ligne[13] == ' ')) {
		return PROXY_INCONNU;
	}
	// Six mots séparés par une espace exactement.
	char tampon[128];
	size_t l = strlen(ligne);
	if (l >= sizeof tampon) {
		return PROXY_INVALIDE;
	}
	memcpy(tampon, ligne, l + 1);
	char *mots[6];
	size_t nb = 0;
	char *debut = tampon;
	for (size_t k = 0; k <= l; k++) {
		if (k == l || tampon[k] == ' ') {
			if (nb >= 6) {
				return PROXY_INVALIDE;
			}
			tampon[k] = '\0';
			mots[nb++] = debut;
			debut = tampon + k + 1;
		}
	}
	if (nb != 6) {
		return PROXY_INVALIDE;
	}
	int famille;
	if (strcmp(mots[1], "TCP4") == 0) {
		famille = AF_INET;
	} else if (strcmp(mots[1], "TCP6") == 0) {
		famille = AF_INET6;
	} else {
		return PROXY_INVALIDE;
	}
	struct adresse a = {.famille = famille};
	if (inet_pton(famille, mots[2], a.octets) != 1) {
		return PROXY_INVALIDE;
	}
	*source = a;
	return PROXY_ADRESSE;
}
