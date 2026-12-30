/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Levé absolu par les seules sources communes au hub et à la Station (mk/leve_partage.mk), `post` compris dans le
 * même processus :
 *
 *   leve-seul mesures.obs orbites.sp3 horloges.clk biais.bia|- hauteur|- début fin sortie.json [antenne]
 *
 * `début` et `fin` : secondes depuis 1970. Avec `antenne` (vide : aucune), le levé est aussi jugé par la règle N, comme
 * le fait le hub : « mesures_n » reste dans le résultat, et l'avis s'écrit sur la sortie. Outil d'essai, jamais livré.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "leve_adoption_texte.h"
#include "leve_calcul.h"
#include "ppp_cli.h"

static int leve(char **a, char *err, size_t el)
{
	const char *source[2] = {"--obs", a[0]};
	mh_survey_input in = {.tag = "seul", .source = source, .n_source = 2, .antenna = a[8], .controles = a[8] != nullptr,
			      .antenne_confirmee = MH_LEVE_NON, .voisine = MH_LEVE_SANS_OBJET, .autonome = MH_LEVE_SANS_OBJET};
	mh_survey_products p = {.family = "fournis", .kind = "final"};
	json_t *r = nullptr, *principal = nullptr;
	int rc = -1;
	if (mh_paths_push(&p.sp3, a[1]) != 0 || mh_paths_push(&p.clk, a[2]) != 0 ||
	    (strcmp(a[3], "-") != 0 && mh_paths_push(&p.bia, a[3]) != 0)) {
		mh_cli_ioerr(ENOMEM, err, el);
		goto fin;
	}
	in.has_arp_height = strcmp(a[4], "-") != 0;
	if (in.has_arp_height && mh_cli_f64(a[4], &in.arp_height_m, err, el) != 0)
		goto fin;
	in.starts_at.secs = strtoll(a[5], nullptr, 10);
	in.ends_at.secs = strtoll(a[6], nullptr, 10);
	if (mh_survey_compute(mh_survey_post_direct, nullptr, &in, &p, &r, &principal, err, el) != 0)
		goto fin;
	if (in.controles) {
		mh_leve_mesures m = mh_leve_lire(r);
		mh_leve_decision d = mh_leve_controler(&m);
		json_t *avis = mh_leve_avis(&m, &d);
		if (mh_cli_print_pretty(avis) != 0)
			fputs("avis illisible\n", stderr);
		json_decref(avis);
	} else
		mh_survey_sans_propres(r);
	mh_buf t;
	mh_buf_init(&t, SIZE_MAX / 4);
	rc = mh_json_dump_pretty(r, &t) == 0 && !mh_buf_failed(&t) ? mh_cli_write(a[7], t.data, t.len, err, el) : -1;
	mh_buf_free(&t);
fin:
	json_decref(r);
	json_decref(principal);
	mh_survey_products_free(&p);
	return rc;
}

int main(int argc, char **argv)
{
	if (argc != 9 && argc != 10) {
		fputs("usage : leve-seul obs sp3 clk bia|- hauteur|- début fin sortie.json [antenne]\n", stderr);
		return 2;
	}
	char err[MH_CLI_ERR] = "";
	if (leve(argv + 1, err, sizeof err) != 0) {
		fprintf(stderr, "Error: %s\n", err);
		return 1;
	}
	return 0;
}
