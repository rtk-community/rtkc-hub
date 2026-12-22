/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fabrique de trames RTCM SSR pour les essais du hub C (jamais livrée) : écrit sur la sortie
 * standard des messages d'orbite et d'horloge (1057/1058 pour GPS, 1240/1241 pour Galileo), encodés
 * par le codec du dépôt, pour des satellites aux âges demandés à l'instant donné.
 *
 *   ssr-fabrique INSTANT_UNIX SPEC...
 *
 * SPEC = SYS:PREMIER-DERNIER:AGE_ORBITE:AGE_HORLOGE, par exemple « G:1-8:0:0 » ou « E:1-6:2:2 » ;
 * un âge négatif omet la correction. Corrections nulles (seuls les âges comptent ici).
 * Code de sortie 0, ou 2 et un message sur la sortie d'erreur.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_ssr.h"
#include "gnss_engine/ge_time.h"

static int ecrire(gc_constellation sys, gc_ssr_kind k, double instant, double age, unsigned premier, unsigned dernier)
{
	ge_epoch e = ge_epoch_from_unix_utc(instant - age, nullptr);
	int64_t semaine = 0;
	double tow = 0;
	ge_epoch_to_gps(e, &semaine, &tow);
	gc_ssr_message m;
	memset(&m, 0, sizeof m);
	m.header.kind = k;
	m.header.constellation = sys;
	m.header.epoch_s = (uint32_t)floor(tow);
	m.header.update_interval = gc_update_interval_index(5.0);
	m.header.iod_ssr = 1;
	m.header.provider_id = 7;
	m.header.solution_id = 1;
	size_t n = dernier - premier + 1;
	gc_orbit_corr orb[64];
	gc_clock_corr hor[64];
	memset(orb, 0, sizeof orb);
	memset(hor, 0, sizeof hor);
	for (size_t i = 0; i < n; i++) {
		orb[i].prn = (uint8_t)(premier + i);
		orb[i].iod = 10;
		hor[i].prn = (uint8_t)(premier + i);
	}
	m.body.kind = k;
	m.body.n = n;
	if (k == GC_SSR_ORBIT)
		m.body.v.orbit = orb;
	else
		m.body.v.clock = hor;
	uint8_t charge[GC_SSR_MAX_LEN], trame[GC_SSR_MAX_LEN + 16];
	size_t lc = 0, lt = 0;
	gc_ssr_encode_error err;
	memset(&err, 0, sizeof err);
	if (gc_encode_ssr_rtcm(&m, charge, sizeof charge, &lc, &err) != GC_OK ||
	    gc_encode_frame(charge, lc, trame, sizeof trame, &lt) != GC_OK) {
		fprintf(stderr, "ssr-fabrique : encodage refusé\n");
		return -1;
	}
	return fwrite(trame, 1, lt, stdout) == lt ? 0 : -1;
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage : ssr-fabrique INSTANT_UNIX SYS:PREMIER-DERNIER:AGE_ORBITE:AGE_HORLOGE...\n");
		return 2;
	}
	char *fin = nullptr;
	double instant = strtod(argv[1], &fin);
	if (!fin || *fin || !isfinite(instant) || instant < 1e9) {
		fprintf(stderr, "ssr-fabrique : instant illisible\n");
		return 2;
	}
	for (int i = 2; i < argc; i++) {
		char s = 0;
		unsigned a = 0, b = 0;
		double ao = 0, ah = 0;
		int lu = 0;
		if (sscanf(argv[i], "%c:%u-%u:%lf:%lf%n", &s, &a, &b, &ao, &ah, &lu) != 5 || (size_t)lu != strlen(argv[i]) ||
		    (s != 'G' && s != 'E') || a < 1 || b < a || b > 36 || b - a >= 64) {
			fprintf(stderr, "ssr-fabrique : spécification illisible : %s\n", argv[i]);
			return 2;
		}
		gc_constellation sys = s == 'G' ? GC_GPS : GC_GALILEO;
		if ((ao >= 0 && ecrire(sys, GC_SSR_ORBIT, instant, ao, a, b) != 0) ||
		    (ah >= 0 && ecrire(sys, GC_SSR_CLOCK, instant, ah, a, b) != 0))
			return 2;
	}
	return fflush(stdout) == 0 ? 0 : 2;
}
