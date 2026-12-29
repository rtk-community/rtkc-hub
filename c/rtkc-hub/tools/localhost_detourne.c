/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essai du jeton des comptes IA (tools/essai_ia_jeton.py) : « localhost » détourné vers une autre machine,
 * sans réseau. Chargée par LD_PRELOAD :
 *   - getaddrinfo : le nom « localhost » vaut 192.0.2.1 (adresse de documentation, RFC 5737) ;
 *   - connect : une connexion vers 192.0.2.1 est menée à 127.0.0.1, port DETOUR_PORT, où un faux serveur
 *     joue l'autre machine.
 * Tout le reste passe aux fonctions du système.
 */
#include <arpa/inet.h>
#include <dlfcn.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#define AILLEURS "192.0.2.1"

/* Fonction du système, dans `f` (pointeur de fonction) : sans conversion de pointeur (C ISO). RTLD_NEXT
 * demanderait _GNU_SOURCE, qui change le type de connect. */
static void du_systeme(const char *nom, void *f, size_t n)
{
	void *lib = dlopen("libc.so.6", RTLD_NOW), *p = lib ? dlsym(lib, nom) : nullptr;
	if (!p)
		abort();
	memcpy(f, &p, n);
}

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res)
{
	static int (*vrai)(const char *, const char *, const struct addrinfo *, struct addrinfo **);
	if (!vrai)
		du_systeme("getaddrinfo", &vrai, sizeof vrai);
	return vrai(node && strcmp(node, "localhost") == 0 ? AILLEURS : node, service, hints, res);
}

int connect(int fd, const struct sockaddr *a, socklen_t n)
{
	static int (*vrai)(int, const struct sockaddr *, socklen_t);
	if (!vrai)
		du_systeme("connect", &vrai, sizeof vrai);
	struct sockaddr_in v4;
	if (a && a->sa_family == AF_INET && n >= sizeof v4) {
		memcpy(&v4, a, sizeof v4);
		if (v4.sin_addr.s_addr == inet_addr(AILLEURS)) {
			const char *port = getenv("DETOUR_PORT");
			v4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			v4.sin_port = htons((uint16_t)strtoul(port ? port : "0", nullptr, 10));
			return vrai(fd, (const struct sockaddr *)&v4, sizeof v4);
		}
	}
	return vrai(fd, a, n);
}
