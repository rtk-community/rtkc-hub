/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Banc de comparaison des pages publiques (protocole Vigie, huitième amendement) : écrit une page
 * publique avec le MÊME code que le hub (mh_pub_rendre, gabarit publiques_vigie.c), à partir des
 * données d'un jeu tests/vigie/publiques-<page>.json (champ « donnees » : les valeurs de la maquette,
 * données à la place de la base). Outil d'essai, jamais lié au serveur.
 *
 * Usage : pub-banc JEU.json DOSSIER   → DOSSIER/<page>.fr.html et DOSSIER/<page>.en.html
 *
 * Champ « donnees » : {"page": "etat"|"couverture"|"recepteurs"|"bilan", "nom": nom du hub,
 *   "maintenant": secondes Unix du relevé, "reglages": {clé: valeur} (publiques.h), "annee": année
 *   du bilan demandée (0 : la dernière), et les données de la page (voir lire_page)}.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "publiques.h"
#include "publiques_banc.h"

static int ecrire(const char *dossier, const char *page, const char *code, const mh_buf *b)
{
	char chemin[4096];
	snprintf(chemin, sizeof chemin, "%s/%s.%s.html", dossier, page, code);
	FILE *f = fopen(chemin, "wb");
	if (f == nullptr) {
		perror(chemin);
		return -1;
	}
	bool ok = fwrite(b->data, 1, b->len, f) == b->len;
	ok = fclose(f) == 0 && ok;
	return ok ? 0 : -1;
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage : pub-banc JEU.json DOSSIER\n");
		return 2;
	}
	json_error_t err;
	json_t *jeu = json_load_file(argv[1], 0, &err);
	json_t *d = jeu ? json_object_get(jeu, "donnees") : nullptr;
	if (!json_is_object(d)) {
		fprintf(stderr, "%s : champ « donnees » absent (%s)\n", argv[1], jeu ? "objet attendu" : err.text);
		json_decref(jeu);
		return 2;
	}
	mh_pub_banc banc;
	char raison[256];
	if (mh_pub_banc_lire(d, &banc, raison, sizeof raison) != 0) {
		fprintf(stderr, "%s : %s\n", argv[1], raison);
		json_decref(jeu);
		return 2;
	}
	int rc = 0;
	for (int l = 0; l < 2 && rc == 0; l++) {
		mh_buf b;
		mh_buf_init(&b, MH_PUB_PAGE_MAX);
		banc.q.langue = l == 0 ? MH_PUB_FR : MH_PUB_EN;
		if (mh_pub_rendre(&banc.q, &banc.r, &banc.d, &b) != 0 || b.data == nullptr)
			rc = 1;
		else
			rc = ecrire(argv[2], json_string_value(json_object_get(d, "page")), l == 0 ? "fr" : "en", &b) == 0 ? 0 : 1;
		mh_buf_free(&b);
	}
	mh_pub_banc_liberer(&banc);
	json_decref(jeu);
	return rc;
}
