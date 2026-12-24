/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_ATTENTES_H
#define MH_ATTENTES_H

#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

/* Compteurs par processus, depuis son démarrage. Aucun chemin, identifiant
 * ni détail de requête conservé. Lecture indépendante de chaque compteur. */
typedef struct {
	_Atomic uint64_t en_cours, termines, total_us, max_us, sans_duree;
} mh_attente;

typedef struct {
	mh_attente file, traitement, rappel, station, attente_calcul, calcul;
	_Atomic uint64_t refus_calcul;
} mh_attentes_http;

typedef struct {
	mh_attente acquisition, possession;
	_Atomic uint64_t refus;
} mh_attentes_sql;

static inline uint64_t mh_attentes_us(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t))
		return 0;
	return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000;
}

static inline void mh_entree(mh_attente *a)
{
	atomic_fetch_add_explicit(&a->en_cours, 1, memory_order_relaxed);
}

static inline void mh_sortie(mh_attente *a, uint64_t debut, uint64_t fin)
{
	atomic_fetch_sub_explicit(&a->en_cours, 1, memory_order_relaxed);
	if (!debut || fin < debut) {
		atomic_fetch_add_explicit(&a->sans_duree, 1, memory_order_relaxed);
		return;
	}
	uint64_t duree = fin - debut;
	atomic_fetch_add_explicit(&a->total_us, duree, memory_order_relaxed);
	uint64_t max = atomic_load_explicit(&a->max_us, memory_order_relaxed);
	while (max < duree && !atomic_compare_exchange_weak_explicit(
		       &a->max_us, &max, duree, memory_order_relaxed, memory_order_relaxed)) {
	}
	atomic_fetch_add_explicit(&a->termines, 1, memory_order_relaxed);
}

#endif
