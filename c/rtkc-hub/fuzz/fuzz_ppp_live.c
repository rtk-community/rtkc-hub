/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing du service `gnss-ppp live` (ppp_live.c) sur son entrée extérieure propre : le flux de
 * corrections SSR reçu du caster (octets quelconques, coupés en morceaux au hasard, passés au
 * cœur du lecteur mh_live_ssr_feed : tramage, familles SSR et IGS SSR, décodage, magasin), puis
 * l'écart de temps entre observations et corrections (mh_live_ssr_time_gap) à des instants tirés.
 * Propriétés vérifiées : pas d'erreur mémoire ni de comportement indéfini ; le compte de messages
 * ne recule pas ; un écart signalé dépasse l'âge maximal (à 0,1 s près) et n'est jamais NaN.
 * Les flux d'observations des bases passent par le moteur (Feeder, fuzz du moteur et du hub).
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ppp_live.h"

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
	ge_ssr_options o;
	ge_ssr_options_default(&o);
	ge_ssr_store store;
	ge_ssr_store_init(&store, &o);
	gc_framer fr;
	gc_framer_init(&fr);
	pthread_rwlock_t lock;
	pthread_rwlock_init(&lock, nullptr);
	_Atomic uint64_t msgs = 0;
	_Atomic int64_t rx = 0;
	mh_live_clock_fix(1793440830000);
	ge_epoch now = ge_epoch_from_unix_utc(1793440830.0, nullptr);
	/* premier octet : graine des coupures */
	uint32_t g = n ? d[0] : 0;
	size_t i = n ? 1 : 0;
	uint64_t before = 0;
	while (i < n) {
		g = g * 1103515245u + 12345u;
		size_t k = 1 + (g >> 16) % 300;
		if (k > n - i)
			k = n - i;
		(void)mh_live_ssr_feed(&fr, &store, (g & 1) ? &lock : nullptr, d + i, k, now, &msgs, &rx);
		if (msgs < before || (msgs && rx != 1793440830000))
			abort();
		before = msgs;
		i += k;
	}
	for (int k = -3; k <= 3; k++) {
		double gap, max;
		ge_epoch t = ge_epoch_add_secs(now, (double)k * 40.0);
		if (mh_live_ssr_time_gap(&store, t, &gap, &max) && (isnan(gap) || !(fabs(gap) > max - 0.1)))
			abort();
	}
	pthread_rwlock_destroy(&lock);
	gc_framer_free(&fr);
	ge_ssr_store_free(&store);
	mh_live_clock_fix(0);
	return 0;
}
