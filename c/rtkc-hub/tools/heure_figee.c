/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Heure fixée pour l'oracle Rust (LD_PRELOAD) : tant que la variable MH_HEURE_FIGEE_MS contient un
 * nombre de millisecondes depuis 1970, clock_gettime(CLOCK_REALTIME…) rend cette heure. Sert aux
 * comparaisons de rtk.rs et hybrid.rs (tools/compare_rtk.py), dont le Rust lit Horodate::now() :
 * le programme C reçoit la même heure en paramètre. Outil d'essai seulement.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int clock_gettime(clockid_t clk, struct timespec *ts)
{
	static int (*vrai)(clockid_t, struct timespec *);
	if (clk == CLOCK_REALTIME || clk == CLOCK_REALTIME_COARSE) {
		const char *v = getenv("MH_HEURE_FIGEE_MS");
		if (v && *v) {
			char *end;
			long long ms = strtoll(v, &end, 10);
			if (!*end) {
				long long s = ms / 1000, r = ms % 1000;
				if (r < 0) {
					r += 1000;
					s--;
				}
				ts->tv_sec = (time_t)s;
				ts->tv_nsec = (long)(r * 1000000);
				return 0;
			}
		}
	}
	if (!vrai) {
		void *f = dlsym(RTLD_NEXT, "clock_gettime");
		memcpy(&vrai, &f, sizeof vrai); /* POSIX : un pointeur de dlsym vaut une fonction */
	}
	return vrai ? vrai(clk, ts) : -1;
}
