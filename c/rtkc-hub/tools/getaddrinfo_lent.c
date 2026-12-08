/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essai P-07 (tools/essai_appels_sortants.py) : résolution de nom lente, sans réseau. Chargée par
 * LD_PRELOAD, elle remplace getaddrinfo : le nom « caster-lent » attend 5 s puis vaut 127.0.0.1 ;
 * le nom « caster-double » vaut 127.0.0.2 (refusée : le caster d'essai n'écoute que sur 127.0.0.1)
 * puis 127.0.0.1, comme « localhost » = ::1 puis 127.0.0.1 sur les runners GitHub ; tout autre
 * nom passe au getaddrinfo du système.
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
	if (node && strcmp(node, "caster-double") == 0) {
		struct addrinfo h = {.ai_socktype = hints ? hints->ai_socktype : 0,
				     .ai_protocol = hints ? hints->ai_protocol : 0,
				     .ai_flags = AI_NUMERICHOST};
		struct addrinfo *a1 = nullptr, *a2 = nullptr;
		int r = vrai("127.0.0.2", service, &h, &a1);
		if (r != 0)
			return r;
		r = vrai("127.0.0.1", service, &h, &a2);
		if (r != 0) {
			freeaddrinfo(a1);
			return r;
		}
		struct addrinfo *q = a1;
		while (q->ai_next)
			q = q->ai_next;
		q->ai_next = a2; /* listes du système bout à bout : son freeaddrinfo les libère */
		*res = a1;
		return 0;
	}
	if (node && strcmp(node, "caster-lent") == 0) {
		struct timespec t = {5, 0};
		while (nanosleep(&t, &t) != 0)
			;
		node = "127.0.0.1";
	}
	return vrai(node, service, hints, res);
}
