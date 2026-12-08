// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : ligne PROXY v1, adresses et préfixes écrits (mandataires de confiance),
// adresse ramenée à l'IPv4 et clé de compte d'un client.

#define _POSIX_C_SOURCE 200809L

#include <netinet/in.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "net/adresse.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

// Adresse annoncée par un mandataire (ligne PROXY, X-Forwarded-For) : ramenée à l'IPv4 si elle
// est écrite « ::ffff:a.b.c.d », puis clé de compte du client (quota, bannissement). Propriétés :
// ramener deux fois ne change plus rien ; il ne reste jamais d'adresse « ::ffff: » ; le port est
// gardé ; l'adresse et sa forme ramenée ont la même clé ; la clé a le port 0, une famille connue,
// rien après le /64 en IPv6 ni après les 4 octets en IPv4, et elle est sa propre clé.
static void verifier_normalisation(const struct adresse *lue)
{
	static const unsigned char zeros[16] = {};
	struct adresse n = *lue;
	adresse_normaliser(&n);
	struct adresse n2 = n;
	adresse_normaliser(&n2);
	if (n2.famille != n.famille || memcmp(n2.octets, n.octets, sizeof n.octets) != 0 || n.port != lue->port) {
		abort();
	}
	if (n.famille == AF_INET6 && adresse_ipv4_en_ipv6(n.octets)) {
		abort();
	}
	if (n.famille == AF_INET && memcmp(n.octets + 4, zeros, 12) != 0) {
		abort();
	}
	if (n.famille != lue->famille && !(lue->famille == AF_INET6 && adresse_ipv4_en_ipv6(lue->octets))) {
		abort();
	}
	struct adresse c1;
	struct adresse c2;
	struct adresse c3;
	adresse_cle(lue, &c1);
	adresse_cle(&n, &c2);
	adresse_cle(&c1, &c3);
	if (!adresse_egale(&c1, &c2) || !adresse_egale(&c1, &c3) || c1.port != 0 || c1.famille != n.famille) {
		abort();
	}
	if (memcmp(c1.octets + (c1.famille == AF_INET6 ? 8 : 4), zeros, c1.famille == AF_INET6 ? 8 : 12) != 0) {
		abort();
	}
	if (memcmp(c1.octets, n.octets, c1.famille == AF_INET6 ? 8 : 4) != 0) {
		abort();
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	char *t = malloc(taille + 1);
	if (t == nullptr) {
		return 0;
	}
	memcpy(t, donnees, taille);
	t[taille] = '\0';
	struct adresse a;
	char ecrit[ADRESSE_TEXTE_MAX];
	enum proxy_v1 p = proxy_v1_lire(t, &a);
	if (p == PROXY_ADRESSE) {
		if ((a.famille != AF_INET && a.famille != AF_INET6) || a.port != 0) {
			abort();
		}
		adresse_ecrire(&a, ecrit, sizeof ecrit);
		verifier_normalisation(&a);
	}
	if (adresse_lire(t, &a)) {
		verifier_normalisation(&a);
		adresse_ecrire(&a, ecrit, sizeof ecrit);
		struct adresse b;
		// Relire l'adresse écrite (sans le port) redonne la même adresse.
		char *sep = strrchr(ecrit, a.famille == AF_INET6 ? '.' : ':');
		if (sep == nullptr) {
			abort();
		}
		*sep = '\0';
		if (!adresse_lire(ecrit, &b) || !adresse_egale(&a, &b)) {
			abort();
		}
	}
	struct prefixe pr;
	if (prefixe_lire(t, &pr)) {
		struct adresse c = {.famille = pr.famille};
		memcpy(c.octets, pr.octets, sizeof c.octets);
		if (!prefixe_contient(&pr, &c)) {
			abort();
		}
	}
	free(t);
	return 0;
}
