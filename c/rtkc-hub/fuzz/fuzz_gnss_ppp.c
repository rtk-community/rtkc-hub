/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing des commandes outils de gnss-ppp (src/ppp_outils.c) sur ce qui vient de l'extérieur :
 * un enregistrement RTCM quelconque passé à `convert` (types d'observation, canaux GLONASS,
 * écriture RINEX) et à `ppk` (position 1005/1006 de la base, ligne de base), et un fichier
 * RINEX d'observations quelconque passé à `ppk --base-obs` (fenêtre, en-tête, antennes).
 * Propriété vérifiée : pas d'erreur mémoire ni de comportement indéfini ; une erreur a toujours
 * un message.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "log.h"
#include "ppp_cli.h"
#include "ppp_outils.h"

#include "mh_common.h"

static char path[64], path2[64];

static void ecrire(const char *p, const uint8_t *d, size_t n)
{
	FILE *f = fopen(p, "wb");
	if (!f)
		abort();
	if (n && fwrite(d, 1, n, f) != n)
		abort();
	fclose(f);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (!path[0]) {
		mh_log_off();
		snprintf(path, sizeof path, "/tmp/fuzz-gnss-ppp-%ld.bin", (long)getpid());
		snprintf(path2, sizeof path2, "/tmp/fuzz-gnss-ppp-%ld.obs", (long)getpid());
	}
	if (size < 1)
		return 0;
	uint8_t mode = data[0] % 3;
	data++;
	size--;
	char err[MH_CLI_ERR];
	err[0] = '\0';
	int rc = 0;
	if (mode == 0) {
		ecrire(path, data, size);
		char *a[] = {"--rtcm", path, "--obs", "/dev/null", "--nav", "/dev/null", "--marker", "FUZZ"};
		rc = mh_ppp_convert(8, a, err, sizeof err);
	} else if (mode == 1) {
		ecrire(path, data, size);
		char *a[] = {"--base", path, "--rover", path, "--near", "1793440800", "--csv", "/dev/null",
			     "--json", "/dev/null"};
		rc = mh_ppp_ppk(10, a, err, sizeof err);
	} else {
		/* base et rover : le même RINEX ; pas de navigation utile (fichier vide) */
		ecrire(path2, data, size);
		ecrire(path, (const uint8_t *)"", 0);
		char *a[] = {"--base-obs", path2, "--rover-obs", path2, "--nav", path, "--start", "1477000000",
			     "--json", "/dev/null", "--csv", "/dev/null"};
		rc = mh_ppp_ppk(12, a, err, sizeof err);
	}
	if (rc != 0 && !err[0])
		abort();
	return 0;
}
