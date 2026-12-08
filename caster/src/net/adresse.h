// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Adresses des clients (IPv4, IPv6), préfixes des mandataires de confiance, ligne PROXY v1
// (docs/contrats/ntrip.md § 5) et écriture « adresse:port » des journaux. Fonctions pures.

#ifndef CASTER_NET_ADRESSE_H
#define CASTER_NET_ADRESSE_H

#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

enum { ADRESSE_TEXTE_MAX = 64 }; // INET6_ADDRSTRLEN (46) + « .65535 » + marge

struct adresse {
	int famille;               // AF_INET ou AF_INET6
	unsigned char octets[16];  // 4 utiles en IPv4
	uint16_t port;
};

struct prefixe {
	int famille;
	unsigned char octets[16];
	unsigned int longueur;
};

// Depuis une adresse de socket ; faux pour une autre famille.
[[nodiscard]] bool adresse_depuis_sockaddr(const struct sockaddr *sa, socklen_t longueur, struct adresse *a);

// Adresse IPv4 ou IPv6 écrite (port 0) ; faux si illisible.
[[nodiscard]] bool adresse_lire(const char *texte, struct adresse *a);

// « 192.0.2.7:4000 » ; IPv6 : « 2001:db8::1.4000 » (forme de l'actuel, sonde p22).
void adresse_ecrire(const struct adresse *a, char *sortie, size_t n);

// Même famille et mêmes octets (le port n'est pas comparé).
[[nodiscard]] bool adresse_egale(const struct adresse *a, const struct adresse *b);
// Vrai si ces 16 octets d'adresse IPv6 sont une adresse IPv4 écrite en IPv6 (« ::ffff:a.b.c.d » :
// dix octets nuls, deux à 0xFF, puis les quatre octets de l'IPv4).
[[nodiscard]] bool adresse_ipv4_en_ipv6(const unsigned char *octets);
// Ramène une adresse IPv4 écrite en IPv6 (« ::ffff:a.b.c.d », annoncée par une ligne PROXY TCP6
// ou un X-Forwarded-For) à l'adresse IPv4 ; le port est gardé ; sans effet sur les autres. À
// faire dès qu'une adresse entre : la liste de blocage, les quotas, le bannissement, les
// journaux et les événements voient alors la même adresse (sans cela, une règle IPv4 de la
// liste de blocage ne s'appliquait pas à la même adresse écrite en IPv6).
void adresse_normaliser(struct adresse *a);
// Clé sous laquelle un client est compté (quota de connexions, bannissement) : adresse IPv4
// telle quelle ; adresse IPv6 réduite à son préfixe /64 (une machine en a des milliards) ;
// « ::ffff:a.b.c.d » ramenée à l'IPv4 ; port 0.
void adresse_cle(const struct adresse *a, struct adresse *cle);

// « a.b.c.d », « a.b.c.d/n », IPv6 de même ; bits d'hôte non nuls refusés. « ::ffff:a.b.c.d/n »
// (n ≥ 96) est rendu comme le préfixe IPv4 « a.b.c.d/(n − 96) », la forme des adresses une fois
// ramenées (adresse_normaliser). Un préfixe IPv6 plus court (« ::/0 ») ne couvre pas les adresses
// IPv4, même écrites en IPv6 : elles sont comparées en IPv4.
[[nodiscard]] bool prefixe_lire(const char *texte, struct prefixe *p);

[[nodiscard]] bool prefixe_contient(const struct prefixe *p, const struct adresse *a);

// Vrai pour un préfixe IPv6 de moins de /96 qui contient « ::ffff:0.0.0.0/96 » (« ::/0 »,
// « ::/8 »…) : qui l'écrit croit peut-être couvrir les IPv4 écrites en IPv6, or elles sont
// ramenées à l'IPv4 et comparées aux seules règles IPv4. À dire au chargement (avertissement).
[[nodiscard]] bool prefixe_ipv6_court(int famille, const unsigned char *octets, unsigned int longueur);

enum proxy_v1 {
	PROXY_ADRESSE,  // ligne valide : `*source` reçoit l'adresse annoncée (port 0)
	PROXY_INCONNU,  // « PROXY UNKNOWN… » : garder l'adresse du pair
	PROXY_ABSENTE,  // la ligne ne commence pas par « PROXY  »
	PROXY_INVALIDE, // commence par « PROXY  » mais mal formée
};

// Ligne PROXY v1 (texte terminé par un octet nul, sans fin de ligne). Forme : « PROXY TCP4|TCP6
// SOURCE DESTINATION PORT PORT », mots séparés par une espace ; l'adresse source doit être de la
// famille annoncée ; les ports ne sont pas lus (l'actuel journalise « :0 »).
[[nodiscard]] enum proxy_v1 proxy_v1_lire(const char *ligne, struct adresse *source);

#endif
