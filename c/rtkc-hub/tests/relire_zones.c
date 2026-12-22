// SPDX-License-Identifier: AGPL-3.0-or-later
/* Relit chaque ligne d'un fichier de zones avec le contrôle du hub (mêmes règles que vbsd) : les tracés
 * de pays calculés par vigie/vbs-trace.js doivent tous être acceptés. */
#include <stdio.h>
#include <string.h>

#include "../src/vbs_zones.h"

int main(int argc, char **argv)
{
	FILE *f = argc == 2 ? fopen(argv[1], "r") : nullptr;
	if (!f)
		return 2;
	char ligne[MH_VBSZ_LIGNE_MAX + 2], err[256];
	int n = 0, refus = 0;
	while (fgets(ligne, sizeof ligne, f)) {
		mh_vbsz_zones z;
		n++;
		if (mh_vbsz_lire(ligne, strlen(ligne), &z, err, sizeof err) != 0) {
			printf("REFUS %.12s : %s\n", ligne, err);
			refus++;
			continue;
		}
		mh_vbsz_free(&z);
	}
	fclose(f);
	printf("relire_zones : %d tracés relus, %d refus\n", n, refus);
	return n < 200 || refus ? 1 : 0;
}
