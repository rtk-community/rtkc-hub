/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Signe de vie de mh-poller (propre au hub C) : le fichier MH_POLLER_VIE du dossier privé (prive.h),
 * entre mh-poller, qui le tient, et mh-backoffice, qui le lit (poller_relance.h).
 *
 *   - Sa date de modification est le signe de vie, renouvelé toutes les MH_POLLER_VIE_PAS_S secondes
 *     tant qu'aucune boucle courte (sessions, surveillance, diagnostic des bases, envoi des alertes, rovers, appairages) ne
 *     passe plus de MH_POLLER_BOUCLE_S dans un même tour. Les travaux longs (purge et rapports de
 *     l'heure, couverture du VBS, lectures de flux) n'y comptent pas : ils peuvent durer.
 *   - Son verrou n'est tenu que par un programme : jamais deux mh-poller à la fois. Système de fichiers
 *     sans verrous : dit au journal, mh-poller tourne quand même.
 *   - Fichier qui ne s'écrit pas (disque en lecture seule, droits) : son silence ne prouve rien,
 *     mh-poller n'est pas tué ; alerte « hub:archives ».
 *
 * La sonde de santé du conteneur (docker-compose.yml, service backoffice) lit la même date.
 */
#ifndef MH_POLLER_VIE_H
#define MH_POLLER_VIE_H

#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#define MH_POLLER_VIE "mh-poller.vie"
#define MH_POLLER_VIE_PAS_S 5
#define MH_POLLER_BOUCLE_S 600 /* boucle courte dans un même tour : plus de signe de vie */
#define MH_POLLER_MUET_S 120   /* sans signe de vie : bloqué (tué puis relancé) */
#define MH_POLLER_STABLE_S 600 /* en marche depuis ce temps : panne finie, alerte refermée */

/* Durée, en secondes ; réglable (variable `essai`) dans les seuls binaires d'essai. */
static inline int64_t mh_poller_duree_(const char *essai, int64_t s)
{
#ifdef MH_POLLER_ESSAI
	const char *v = getenv(essai);
	if (v && *v)
		return strtoll(v, nullptr, 10);
#else
	(void)essai;
#endif
	return s;
}

static inline int64_t mh_poller_mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

#endif
