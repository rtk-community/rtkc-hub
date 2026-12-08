/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * libFuzzer : exemple diag_base_nulle (exemples/diag_base_nulle.c), lancé sur deux enregistrements
 * RTCM quelconques. Premier octet : réglages (SYS=G, AMB, REPRISE=7, Q=0.01, N=1e9, VRAI décalée) ;
 * puis la taille de l'enregistrement de la base (deux octets, petit-boutiste), la base, le rover.
 * Position de la base : celle du jeu `gnss-sim files` par défaut ; instant : son début. Le
 * programme est inclus tel quel, son main renommé ; sa sortie part dans /dev/null. Une donnée RTCM
 * abîmée n'arrête jamais le programme : toute sortie (exit) est un échec du fuzz.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define main diag_base_nulle_main
#include "../exemples/diag_base_nulle.c"
#undef main

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void ecrire(const char *chemin, const uint8_t *d, size_t n)
{
	FILE *f = fopen(chemin, "wb");
	if (!f)
		abort();
	if (n && fwrite(d, 1, n, f) != n)
		abort();
	fclose(f);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static char base[64], rover[64];
	if (!base[0]) {
		snprintf(base, sizeof base, "/tmp/fuzz-diag-bn-%ld-b.rtcm", (long)getpid());
		snprintf(rover, sizeof rover, "/tmp/fuzz-diag-bn-%ld-r.rtcm", (long)getpid());
		if (!freopen("/dev/null", "w", stdout))
			abort();
	}
	if (size < 3)
		return 0;
	uint8_t o = data[0];
	size_t nb = (size_t)data[1] | (size_t)data[2] << 8;
	data += 3;
	size -= 3;
	if (nb > size)
		nb = size;
	ecrire(base, data, nb);
	ecrire(rover, data + nb, size - nb);
	const char *noms[] = {"SYS", "AMB", "REPRISE", "Q", "N", "VRAI"};
	const char *vals[] = {"G", "1", "7", "0.01", "1e9", "4583282.3,385314.2,4404099.5"};
	for (size_t i = 0; i < 6; i++) {
		if (o >> i & 1)
			setenv(noms[i], vals[i], 1);
		else
			unsetenv(noms[i]);
	}
	char prog[] = "diag_base_nulle";
	char pos[] = "4583281.297020936,385314.2086410765,4404099.525533252";
	char unix_s[] = "1793440800";
	char *argv[] = {prog, base, rover, pos, unix_s, nullptr};
	(void)diag_base_nulle_main(5, argv);
	return 0;
}
