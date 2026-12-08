/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * libFuzzer : fichiers de `gnss-sim flotte` (src/toml_de.c, src/serde_toml.c, src/serde.c,
 * src/sim_flotte_cfg.c), lus sans rien lancer. Premier octet : bit 0 JSON ou TOML, bit 1
 * accord du propriétaire ; le reste est le fichier. Un fichier lu est contrôlé (valider), et
 * s'il compte au plus 2 000 rovers, planifié (planifier). Puis l'en-tête d'une réponse NTRIP et
 * le décodeur (chunked et brut) sur les mêmes octets (src/sim_flotte_client.c).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "buf.h"
#include "sim_flotte.h"
#include "sim_flotte_int.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void rien(void *arg, const fl_trame *t)
{
	size_t *n = arg;
	*n += t ? t->type_msg & 1u : 1u;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	bool json = data[0] & 1, accord = data[0] & 2;
	const char *s = (const char *)data + 1;
	size_t n = size - 1;
	fl_fichier f;
	fl_fichier_init(&f);
	mh_buf err;
	mh_buf_init(&err, 0);
	int rc = json ? fl_depuis_json(s, n, &f, &err) : fl_depuis_toml(s, n, &f, &err);
	if (rc == 0) {
		mh_buf_reset(&err);
		if (fl_valider(&f, accord, &err) == 0 && fl_nombre_rovers(&f) <= 2000) {
			size_t np = 0;
			free(fl_planifier(&f, &np));
		}
	}
	mh_buf_free(&err);
	fl_fichier_free(&f);

	bool chunked = false;
	(void)fl_analyser_entete(s, n, &chunked);
	size_t vus = 0;
	fl_decodeur d;
	fl_decodeur_init(&d, chunked);
	fl_decodeur_pousser(&d, data + 1, n, rien, &vus);
	fl_decodeur_init(&d, !chunked);
	fl_decodeur_pousser(&d, data + 1, n / 2, rien, &vus);
	fl_decodeur_pousser(&d, data + 1 + n / 2, n - n / 2, rien, &vus);
	return 0;
}
