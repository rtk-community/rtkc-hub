// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Résolveur de noms d'essai, chargé devant la libc (LD_PRELOAD) par l'instance « vbs-noms » de
// tests/service.py (et « métriques-vbs » de tests/metriques.py) : il remplace getaddrinfo et freeaddrinfo pour donner aux essais des noms
// qu'aucune machine n'a, sans serveur de noms ni réseau. Jamais dans le caster.
//
// - « vbs-lent.essai » : 127.0.0.1, après CASTER_ESSAI_RESOLUTION_S secondes (3 par défaut) :
//   un serveur de noms lent ;
// - « vbs-double.essai » : 127.0.0.2 puis 127.0.0.1 (deux adresses ; rien n'écoute sur la
//   première) ;
// - « vbs-echec.essai » : une prise Unix qui n'existe pas (la connexion échoue sur-le-champ,
//   sans réseau) ;
// - « vbs-echec-puis.essai » : cette prise Unix, puis 127.0.0.1 (la première échoue sur-le-champ,
//   la seconde est essayée aussitôt) ;
// - une adresse IPv4 ou IPv6 écrite en chiffres : elle-même ; tout autre nom : inconnu.

#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>

struct maillon {
	struct addrinfo ai;
	struct sockaddr_storage adresse;
};

// Ajoute une adresse en fin de liste ; faux si la mémoire manque.
[[nodiscard]] static bool ajouter(struct addrinfo **tete, const void *sa, socklen_t longueur, int famille)
{
	struct maillon *m = calloc(1, sizeof *m);
	if (m == nullptr) {
		return false;
	}
	memcpy(&m->adresse, sa, longueur);
	m->ai.ai_family = famille;
	m->ai.ai_socktype = SOCK_STREAM;
	m->ai.ai_addrlen = longueur;
	m->ai.ai_addr = (struct sockaddr *)&m->adresse;
	struct addrinfo **p = tete;
	while (*p != nullptr) {
		p = &(*p)->ai_next;
	}
	*p = &m->ai;
	return true;
}

[[nodiscard]] static bool ipv4(struct addrinfo **tete, const char *texte, unsigned short port)
{
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
	return inet_pton(AF_INET, texte, &a.sin_addr) == 1 && ajouter(tete, &a, sizeof a, AF_INET);
}

void freeaddrinfo(struct addrinfo *ai)
{
	while (ai != nullptr) {
		struct addrinfo *suivant = ai->ai_next;
		free(ai); // premier champ du maillon
		ai = suivant;
	}
}

int getaddrinfo(const char *restrict nom, const char *restrict service, const struct addrinfo *restrict indice, // nodiscard: non, prototype de la libc
		struct addrinfo **restrict res)
{
	*res = nullptr;
	if (nom == nullptr) {
		return EAI_NONAME;
	}
	unsigned short port = service != nullptr ? (unsigned short)strtoul(service, nullptr, 10) : 0;
	bool numerique = indice != nullptr && (indice->ai_flags & AI_NUMERICHOST);
	bool ok;
	if (ipv4(res, nom, port)) {
		return 0;
	}
	struct sockaddr_in6 a6 = {.sin6_family = AF_INET6, .sin6_port = htons(port)};
	if (inet_pton(AF_INET6, nom, &a6.sin6_addr) == 1) {
		return ajouter(res, &a6, sizeof a6, AF_INET6) ? 0 : EAI_MEMORY;
	}
	if (numerique) {
		return EAI_NONAME;
	}
	if (strcmp(nom, "vbs-lent.essai") == 0) {
		const char *e = getenv("CASTER_ESSAI_RESOLUTION_S");
		struct timespec t = {.tv_sec = e != nullptr ? strtol(e, nullptr, 10) : 3};
		while (nanosleep(&t, &t) != 0 && errno == EINTR) {
		}
		ok = ipv4(res, "127.0.0.1", port);
	} else if (strcmp(nom, "vbs-double.essai") == 0) {
		ok = ipv4(res, "127.0.0.2", port) && ipv4(res, "127.0.0.1", port);
	} else if (strcmp(nom, "vbs-echec.essai") == 0 || strcmp(nom, "vbs-echec-puis.essai") == 0) {
		static const char chemin[] = "/nonexistent/caster-essai-vbs";
		static_assert(sizeof chemin <= sizeof((struct sockaddr_un *)nullptr)->sun_path);
		struct sockaddr_un u = {.sun_family = AF_UNIX};
		memcpy(u.sun_path, chemin, sizeof chemin);
		ok = ajouter(res, &u, sizeof u, AF_UNIX) &&
		     (strcmp(nom, "vbs-echec.essai") == 0 || ipv4(res, "127.0.0.1", port));
	} else {
		return EAI_NONAME;
	}
	if (!ok) {
		freeaddrinfo(*res);
		*res = nullptr;
		return EAI_MEMORY;
	}
	return 0;
}
