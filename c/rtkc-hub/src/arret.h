/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Arrêt borné (propre au hub C). Une requête sur une base qui ne répond plus ne finit pas : le fil qui
 * l'attend, et tout ce qui attend ce fil, retiendraient l'arrêt sans fin. Passé son délai, le programme
 * s'arrête quand même et le dit. Rien n'est perdu de plus qu'avec le SIGKILL de Docker, qui viendrait
 * ensuite : PostgreSQL annule les transactions ouvertes.
 *
 * Les délais s'emboîtent, le dernier étant stop_grace_period (docker-compose.yml, service backoffice) ;
 * tools/essai_arret_base_muette.py vérifie leur ordre et l'arrêt lui-même.
 */
#ifndef MH_ARRET_H
#define MH_ARRET_H

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "compat.h"

#define MH_ARRET_POLLER_S 30	    /* mh-poller, à partir de son SIGTERM */
#define MH_ARRET_ATTENTE_POLLER_S 35 /* attente de mh-poller par mh-backoffice, puis SIGKILL */
#define MH_ARRET_HUB_S 50	    /* mh-backoffice, à partir de son SIGTERM */

struct mh_arret {
	unsigned secondes;
	const char *programme;
	const _Atomic pid_t *enfant; /* programme à tuer avec celui-ci (0 : aucun), ou nullptr */
};

static inline void *mh_arret_garde_(void *arg)
{
	const struct mh_arret a = *(struct mh_arret *)arg;
	free(arg);
	struct timespec reste = {.tv_sec = (time_t)a.secondes};
	while (nanosleep(&reste, &reste) != 0)
		;
	/* ni mh_error ni exit : un verrou peut être tenu par le fil bloqué */
	char m[200];
	int n = snprintf(m, sizeof m,
			 "%s : arrêt forcé après %u s, un travail ne finit pas (base de données qui ne répond plus ?)\n",
			 a.programme, a.secondes);
	if (n > 0)
		(void)!write(STDERR_FILENO, m, strnlen(m, sizeof m));
	const pid_t enfant = a.enfant ? *a.enfant : 0;
	if (enfant > 0)
		(void)kill(enfant, SIGKILL);
	_exit(1);
}

/* À appeler quand l'arrêt est demandé : le programme sera fini dans `secondes` au plus. -1 si la garde
 * n'a pas pu être lancée (l'arrêt n'est alors pas borné). `enfant` doit rester valable. */
NODISCARD static inline int mh_arret_borner(unsigned secondes, const char *programme, const _Atomic pid_t *enfant)
{
	struct mh_arret *a = malloc(sizeof *a);
	pthread_t th;
	if (!a)
		return -1;
	*a = (struct mh_arret){secondes, programme, enfant};
	if (pthread_create(&th, nullptr, mh_arret_garde_, a) != 0) {
		free(a);
		return -1;
	}
	(void)pthread_detach(th);
	return 0;
}

#endif
