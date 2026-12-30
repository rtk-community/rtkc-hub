/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne (src/interne_dossiers.c) : alertes, noms de bases et données de Station quelconques. Une ligne
 * par fait :
 *     h <bases suivies> <démarrage du hub, en secondes>
 *     b <état, 0 à 5> <vue il y a> <position bonne, 0 ou 1> <nom>
 *     a <clé>|<base>|<niveau>|<ouverte depuis>|<fermée depuis, -2 : ouverte>|<vue : 0, 1 ou 1:il y a>|<données JSON>
 * Une clé « @N:reste » est la ligne N de la table, « * » remplacée par « reste ». Rien ne doit planter, tout
 * ce que dit tests/interne_invariants.h doit rester vrai, et l'ordre d'arrivée ne doit rien changer.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../tests/interne_invariants.h"
#include "interne_dossiers.h"

#include "mh_common.h"

enum { ALERTES = 80, BASES = 40 };

static char *champ(char **s, char sep)
{
	char *d = *s, *f = strchr(d, sep);
	if (f)
		*f = '\0';
	*s = f ? f + 1 : d + strlen(d);
	return d;
}

/* Clé écrite en clair, ou « @N:reste ». */
static void cle(const char *s, char out[128])
{
	char *fin;
	size_t n;
	const mh_interne_regle *r = mh_interne_regles(&n);
	if (*s != '@') {
		snprintf(out, 128, "%s", s);
		return;
	}
	const char *f = r[strtoul(s + 1, &fin, 10) % n].forme;
	size_t l = strlen(f);
	bool etoile = f[l - 1] == '*';
	snprintf(out, 128, "%.*s%s", (int)(l - etoile), f, etoile && *fin ? fin + 1 : "");
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static char cles[ALERTES][128];
	mh_interne_alerte a[ALERTES] = {0}, m[ALERTES];
	mh_interne_base b[BASES] = {0}, mb[BASES];
	json_t *j[ALERTES];
	size_t n = 0, nb = 0;
	mh_interne_hub h = {.bases_suivies = 5, .demarre_s = MH_ITN_ABSENT};
	char *copie = malloc(size + 1), *s = copie;
	if (!copie)
		return 0;
	memcpy(copie, data, size);
	copie[size] = '\0';
	while (*s) {
		char *l = champ(&s, '\n');
		if (*l == 'h' && l[1]) {
			h.bases_suivies = (uint32_t)strtoul(l + 1, &l, 10);
			h.demarre_s = strtoll(l, nullptr, 10);
		} else if (*l == 'b' && l[1] && nb < BASES) {
			b[nb].etat = (mh_interne_etat)(strtoul(l + 1, &l, 10) % 6);
			b[nb].vue_s = strtoll(l, &l, 10);
			b[nb].position_bonne = strtol(l, &l, 10) != 0;
			b[nb].nom = *l ? l + 1 : l;
			bool double_ = false;
			for (size_t i = 0; i < nb; i++)
				double_ = double_ || !strcmp(b[i].nom, b[nb].nom);
			nb += !double_;
		} else if (*l == 'a' && l[1] && n < ALERTES) {
			l += 2;
			cle(champ(&l, '|'), cles[n]);
			a[n].id = (int64_t)n;
			a[n].cle = cles[n];
			a[n].base = champ(&l, '|');
			a[n].niveau = champ(&l, '|');
			a[n].ouverte_s = strtoll(champ(&l, '|'), nullptr, 10);
			a[n].fermee_s = strtoll(champ(&l, '|'), nullptr, 10);
			const char *vue = champ(&l, '|');
			a[n].vue = *vue == '1';
			a[n].vue_s = a[n].vue && vue[1] == ':' ? strtoll(vue + 2, nullptr, 10) : 0;
			a[n].donnees = j[n] = json_loads(l, JSON_DECODE_ANY | JSON_ALLOW_NUL, nullptr);
			n++;
		}
	}
	for (size_t i = 0; i < n; i++)
		m[i] = a[n - 1 - i];
	for (size_t i = 0; i < nb; i++)
		mb[i] = b[nb - 1 - i];
	mh_interne_dossiers d, e;
	if (mh_interne_ranger(a, n, b, nb, &h, &d) == 0) {
		const char *faute = inv_controler(a, n, &h, &d);
		if (!faute && inv_groupe_oublie(a, n, b, nb, &h, &d))
			faute = "une panne de groupe oubliée";
		if (!faute && mh_interne_ranger(m, n, mb, nb, &h, &e) == 0) {
			if (!inv_pareil(a, &d, m, &e))
				faute = "l'ordre d'arrivée change la réponse";
			mh_interne_dossiers_free(&e);
		}
		if (faute) {
			fprintf(stderr, "faux : %s\n", faute);
			abort();
		}
		mh_interne_dossiers_free(&d);
	}
	for (size_t i = 0; i < n; i++)
		json_decref(j[i]);
	free(copie);
	return 0;
}
