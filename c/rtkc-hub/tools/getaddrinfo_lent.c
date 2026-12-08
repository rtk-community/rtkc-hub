/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essai P-07 (tools/essai_appels_sortants.py) : résolution de nom lente, sans réseau. Chargée par
 * LD_PRELOAD, elle remplace getaddrinfo : le nom « caster-lent » attend 5 s puis vaut 127.0.0.1 ;
 * tout autre nom passe au getaddrinfo du système.
 */
#define _GNU_SOURCE 1
#include <dlfcn.h>
#include <netdb.h>
#include <string.h>
#include <time.h>

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res)
{
	static int (*vrai)(const char *, const char *, const struct addrinfo *, struct addrinfo **);
	if (!vrai) {
		/* Pointeur d'objet vers pointeur de fonction sans conversion (C ISO). */
		void *p = dlsym(RTLD_NEXT, "getaddrinfo");
		memcpy(&vrai, &p, sizeof p);
	}
	if (node && strcmp(node, "caster-lent") == 0) {
		struct timespec t = {5, 0};
		while (nanosleep(&t, &t) != 0)
			;
		node = "127.0.0.1";
	}
	return vrai(node, service, hints, res);
}
