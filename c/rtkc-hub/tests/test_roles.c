/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Tableau des droits par rôle et courriel de rappel de la double vérification (src/roles.c,
 * propre au hub C). La concordance du tableau avec les vraies routes est vérifiée de bout en bout
 * par tools/essai_roles.py.
 */
#include <stdio.h>
#include <string.h>

#include "roles.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool valeur(const json_t *v)
{
	const char *s = json_string_value(v);
	return s && (!strcmp(s, "all") || !strcmp(s, "own") || !strcmp(s, "none"));
}

static void tableau(void)
{
	CHECK(mh_droits_n == 9);
	for (size_t i = 0; i < mh_droits_n; i++) {
		const mh_droit *d = &mh_droits[i];
		CHECK(d->cle && d->libelle && d->label);
		/* Un rôle plus haut a au moins les droits d'un rôle plus bas (le lecteur n'est pas
		 * comparé au propriétaire : il voit tout mais ne règle rien). */
		CHECK(d->admin >= d->operateur);
		CHECK(d->operateur >= d->proprietaire);
		CHECK(d->operateur >= d->lecteur);
		CHECK(d->admin == MH_DROIT_TOUT);
		CHECK(d->lecteur != MH_DROIT_SES_BASES); /* un lecteur n'a pas de bases à lui */
		CHECK((d->note == nullptr) == (d->note_en == nullptr));
		for (size_t j = 0; j < i; j++)
			CHECK(strcmp(d->cle, mh_droits[j].cle) != 0);
	}
	CHECK(!strcmp(mh_portee_nom(MH_DROIT_TOUT), "all"));
	CHECK(!strcmp(mh_portee_nom(MH_DROIT_SES_BASES), "own"));
	CHECK(!strcmp(mh_portee_nom(MH_DROIT_NON), "none"));
	CHECK(!strcmp(mh_portee_nom((mh_portee)42), "none"));
}

static void document(void)
{
	json_t *d = mh_roles_json("owner");
	CHECK(d != nullptr);
	if (!d)
		return;
	CHECK(!strcmp(json_string_value(json_object_get(d, "your_role")), "owner"));
	const json_t *roles = json_object_get(d, "roles");
	CHECK(json_array_size(roles) == 4);
	static const char *const ORDRE[] = {"admin", "operator", "owner", "viewer"};
	for (size_t i = 0; i < 4; i++)
		CHECK(!strcmp(json_string_value(json_object_get(json_array_get(roles, i), "key")), ORDRE[i]));
	const json_t *rights = json_object_get(d, "rights");
	CHECK(json_array_size(rights) == mh_droits_n);
	for (size_t i = 0; i < json_array_size(rights); i++) {
		const json_t *r = json_array_get(rights, i);
		CHECK(!strcmp(json_string_value(json_object_get(r, "key")), mh_droits[i].cle));
		for (size_t k = 0; k < 4; k++)
			CHECK(valeur(json_object_get(r, ORDRE[k])));
		CHECK(json_is_string(json_object_get(r, "label_en")));
	}
	/* Gérer les comptes : administrateur seulement ; régler une base : propriétaire pour ses bases. */
	const json_t *comptes = json_array_get(rights, 7), *base = json_array_get(rights, 3);
	CHECK(!strcmp(json_string_value(json_object_get(comptes, "key")), "gerer_comptes"));
	CHECK(!strcmp(json_string_value(json_object_get(comptes, "operator")), "none"));
	CHECK(!strcmp(json_string_value(json_object_get(base, "owner")), "own"));
	CHECK(json_is_string(json_object_get(base, "note")));
	CHECK(json_is_null(json_object_get(json_array_get(rights, 0), "note")));
	const json_t *values = json_object_get(d, "values");
	CHECK(json_object_size(values) == 3);
	json_decref(d);

	d = mh_roles_json(nullptr);
	CHECK(d && json_is_null(json_object_get(d, "your_role")));
	json_decref(d);
}

static void courriel(void)
{
	mh_buf o, c;
	mh_buf_init(&o, 0);
	mh_buf_init(&c, 0);
	CHECK(mh_rappel_mfa_courriel("Réseau essai", &o, &c) == 0);
	CHECK(o.data && strstr(o.data, "double vérification"));
	CHECK(c.data && strstr(c.data, "« Réseau essai »"));
	CHECK(c.data && !strstr(c.data, "http")); /* aucun lien */
	CHECK(c.data && strstr(c.data, "codes de secours"));
	mh_buf_free(&o);
	mh_buf_free(&c);
	/* Sans nom de hub : le nom par défaut. */
	mh_buf_init(&o, 0);
	mh_buf_init(&c, 0);
	CHECK(mh_rappel_mfa_courriel(nullptr, &o, &c) == 0);
	CHECK(c.data && strstr(c.data, "« Hub de RTK Community »"));
	mh_buf_free(&o);
	mh_buf_free(&c);
	/* Tampon plafonné trop petit : erreur rendue, pas de dépassement. */
	mh_buf_init(&o, 8);
	mh_buf_init(&c, 0);
	CHECK(mh_rappel_mfa_courriel("x", &o, &c) == -1);
	mh_buf_free(&o);
	mh_buf_free(&c);
}

int main(void)
{
	tableau();
	document();
	courriel();
	printf("test_roles : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
