/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing de la combinaison SSR (ssr_service.c, ssr_db.c) sur ses deux entrées extérieures : le
 * flux reçu d'une source (octets quelconques, coupés en morceaux au hasard, passés au cœur du
 * lecteur mh_ssr_feed_chunk : tramage, magasin, statistiques, repère annoncé) et la colonne
 * `slants` de base_atmo (texte JSON quelconque, mh_ssr_slants_parse). Propriétés vérifiées : pas
 * d'erreur mémoire ni de comportement indéfini, le compte d'octets est exact, les types comptés
 * restent triés et sans doublon, et une lecture de slants rend un tableau cohérent.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ssr_db.h"
#include "ssr_service.h"

static void flux(const uint8_t *d, size_t n)
{
	mh_ssr_task *t = calloc(1, sizeof *t);
	if (!t)
		return;
	pthread_mutex_init(&t->mu_feeder, nullptr);
	pthread_mutex_init(&t->mu_stats, nullptr);
	pthread_mutex_init(&t->mu_status, nullptr);
	ge_feeder_new(&t->feeder);
	gc_framer fr;
	gc_framer_init(&fr);
	/* premier octet : graine des coupures */
	uint32_t g = n ? d[0] : 0;
	size_t i = n ? 1 : 0;
	while (i < n) {
		g = g * 1103515245u + 12345u;
		size_t k = 1 + (g >> 16) % 300;
		if (k > n - i)
			k = n - i;
		gc_announced_crs crs;
		(void)mh_ssr_feed_chunk(t, &fr, d + i, k, &crs);
		i += k;
	}
	mh_ssr_stats s;
	if (mh_ssr_task_stats(t, &s) == 0) {
		if (s.bytes != (n ? n - 1 : 0))
			abort();
		for (size_t j = 1; j < s.n_msg_counts; j++)
			if (s.msg_counts[j - 1].type >= s.msg_counts[j].type)
				abort();
		mh_ssr_stats_free(&s);
	}
	gc_framer_free(&fr);
	ge_feeder_free(&t->feeder);
	mh_ssr_stats_free(&t->stats);
	pthread_mutex_destroy(&t->mu_feeder);
	pthread_mutex_destroy(&t->mu_stats);
	pthread_mutex_destroy(&t->mu_status);
	free(t);
}

static void slants(const uint8_t *d, size_t n)
{
	char *s = malloc(n + 1);
	if (!s)
		return;
	memcpy(s, d, n);
	s[n] = '\0';
	ge_slant_iono *v = nullptr;
	size_t m = 0;
	if (mh_ssr_slants_parse(s, n, &v, &m) == 0 && ((m == 0) != (v == nullptr)))
		abort();
	free(v);
	free(s);
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
	if (n == 0)
		return 0;
	if (d[0] & 1)
		slants(d + 1, n - 1);
	else
		flux(d + 1, n - 1);
	return 0;
}
