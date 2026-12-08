/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Faux résolveur des essais de connexion : voir faux_resolveur.h. */
#define _GNU_SOURCE 1
#include <arpa/inet.h>
#include <dlfcn.h>
#include <netdb.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "faux_resolveur.h"

typedef int (*gai_fn)(const char *, const char *, const struct addrinfo *, struct addrinfo **);

static gai_fn vrai_gai(void)
{
	static gai_fn vrai;
	if (!vrai) {
		/* Pointeur d'objet vers pointeur de fonction sans conversion (C ISO). */
		void *p = dlsym(RTLD_NEXT, "getaddrinfo");
		memcpy(&vrai, &p, sizeof p);
	}
	return vrai;
}

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res)
{
	gai_fn vrai = vrai_gai();
	if (!vrai)
		return EAI_FAIL;
	if (node && strcmp(node, FR_ABSENT) == 0)
		return EAI_NONAME;
	const char *premiere = node && strcmp(node, FR_V6_PUIS_V4) == 0	? "::1"
			       : node && strcmp(node, FR_REFUS_PUIS_V4) == 0 ? "127.0.0.2"
									  : nullptr;
	if (!premiere)
		return vrai(node, service, hints, res);
	/* Adresses numériques : sans AI_ADDRCONFIG, ::1 est rendue même sans IPv6 configurée. */
	struct addrinfo h = {.ai_socktype = hints ? hints->ai_socktype : 0,
			     .ai_protocol = hints ? hints->ai_protocol : 0,
			     .ai_flags = AI_NUMERICHOST};
	struct addrinfo *a1 = nullptr, *a2 = nullptr;
	int r = vrai(premiere, service, &h, &a1);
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
	q->ai_next = a2;
	*res = a1;
	return 0;
}

static int prise_v4(uint16_t *port, bool ecoute)
{
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	struct sockaddr_in sa = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t sl = sizeof sa;
	if (bind(fd, (struct sockaddr *)&sa, sizeof sa) != 0 || (ecoute && listen(fd, 8) != 0) ||
	    getsockname(fd, (struct sockaddr *)&sa, &sl) != 0) {
		close(fd);
		return -1;
	}
	*port = ntohs(sa.sin_port);
	return fd;
}

bool fr_ipv6(void)
{
	int fd = socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return false;
	close(fd);
	return true;
}

int fr_ecoute_v4(uint16_t *port)
{
	return prise_v4(port, true);
}

int fr_port_refuse(uint16_t *port)
{
	return prise_v4(port, false);
}
