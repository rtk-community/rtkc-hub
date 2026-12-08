/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Essais du cœur pur des données Système propres au hub C : invitations de comptes
 * (src/invitations.c) et coupure mesurée d'une mise à jour du hub (src/coupure.c). */
#include <jansson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coupure.h"
#include "invitations.h"

static int checks, failures;
#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

#define H1 "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define H2 "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define ID1 "ABCDEFGHJKLM"
#define ID2 "NPQRSTUVWXYZ"
#define T0 1800000000

static json_t *J(const char *s)
{
	json_t *v = json_loads(s, JSON_DECODE_ANY, nullptr);
	if (!v)
		fprintf(stderr, "JSON d'essai illisible : %s\n", s);
	return v;
}

static const char *etat_de(const json_t *liste, size_t i, int64_t now)
{
	return mh_inv_etat(json_array_get(liste, i), now);
}

static void creation_et_refus(void)
{
	json_t *l = mh_inv_liste(nullptr), *aj = nullptr, *c;
	CHECK(json_array_size(l) == 0);
	static const char *const mauvais[] = {
		"[]", "{\"username\":\"\",\"role\":\"viewer\"}", "{\"username\":\" a\",\"role\":\"viewer\"}",
		"{\"username\":\"a\\u0001b\",\"role\":\"viewer\"}", "{\"username\":\"a\",\"role\":\"root\"}",
		"{\"username\":\"a\",\"role\":\"viewer\",\"days\":0}", "{\"username\":\"a\",\"role\":\"viewer\",\"days\":31}",
		"{\"username\":\"a\",\"role\":\"viewer\",\"days\":1.5}", "{\"username\":\"a\",\"role\":\"viewer\",\"x\":1}",
		"{\"username\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"role\":\"viewer\"}"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++) {
		c = J(mauvais[i]);
		CHECK(mh_inv_creer(l, c, 1, T0, H1, ID1, &aj) != nullptr && !aj);
		json_decref(c);
	}
	CHECK(json_array_size(l) == 0);
	c = J("{\"username\":\"marie\",\"role\":\"operator\"}");
	CHECK(mh_inv_creer(l, c, 1, T0, "zz", ID1, &aj) != nullptr); /* empreinte mal formée */
	CHECK(mh_inv_creer(l, c, 1, T0, H1, "court", &aj) != nullptr);
	CHECK(mh_inv_creer(l, c, 1, T0, H1, ID1, &aj) == nullptr && aj);
	CHECK(json_integer_value(json_object_get(aj, "expires_at")) == T0 + 7 * 86400);
	/* même identifiant déjà invité, même id */
	CHECK(mh_inv_creer(l, c, 1, T0 + 1, H2, ID2, &aj) != nullptr);
	json_decref(c);
	c = J("{\"username\":\"paul\",\"role\":\"admin\",\"days\":1}");
	CHECK(mh_inv_creer(l, c, 1, T0, H2, ID1, &aj) != nullptr);
	CHECK(mh_inv_creer(l, c, 1, T0 + 10, H2, ID2, &aj) == nullptr);
	json_decref(c);
	CHECK(json_array_size(l) == 2);
	CHECK(mh_inv_trouver(l, H1, T0 + 100) == 0);
	CHECK(mh_inv_trouver(l, H2, T0 + 100) == 1);
	CHECK(mh_inv_trouver(l, H2, T0 + 10 + 86400) == -1); /* expirée */
	CHECK(!strcmp(etat_de(l, 1, T0 + 10 + 86400), "expired"));
	/* vue : sans empreinte, plus récente d'abord */
	json_t *v = mh_inv_vue(l, T0 + 100);
	char *s = json_dumps(v, JSON_COMPACT);
	CHECK(s && !strstr(s, "token") && !strstr(s, H1));
	CHECK(!strcmp(json_string_value(json_object_get(json_array_get(v, 0), "username")), "paul"));
	CHECK(!strcmp(json_string_value(json_object_get(json_array_get(v, 1), "created_at")), "2027-01-15T08:00:00Z"));
	free(s);
	json_decref(v);
	/* révocation */
	CHECK(mh_inv_revoquer(l, "XXXXXXXXXXXX", 12, T0 + 100) != nullptr);
	CHECK(mh_inv_revoquer(l, ID1, 12, T0 + 100) == nullptr);
	CHECK(!strcmp(etat_de(l, 0, T0 + 100), "revoked"));
	CHECK(mh_inv_revoquer(l, ID1, 12, T0 + 101) != nullptr);
	CHECK(mh_inv_trouver(l, H1, T0 + 101) == -1);
	/* utilisée */
	mh_inv_utilisee(l, 1, T0 + 200, 42);
	CHECK(!strcmp(etat_de(l, 1, T0 + 300), "used"));
	CHECK(mh_inv_trouver(l, H2, T0 + 300) == -1);
	/* stock relu : identique ; un élément abîmé est ignoré */
	json_t *st0 = mh_inv_stock(l), *st = json_deep_copy(st0);
	json_decref(st0);
	json_t *l2 = mh_inv_liste(st);
	CHECK(json_equal(l, l2));
	json_array_append_new(json_object_get(st, "items"), J("{\"id\":\"ABCDEFGHJKLM\",\"username\":\"x\"}"));
	json_array_append_new(json_object_get(st, "items"), json_integer(3));
	json_decref(l2);
	l2 = mh_inv_liste(st);
	CHECK(json_array_size(l2) == 2);
	json_decref(l2);
	json_decref(st);
	/* purge 30 jours après la fin */
	CHECK(mh_inv_purger(l, T0 + 100 + 30 * 86400) == 0);
	CHECK(mh_inv_purger(l, T0 + 101 + 30 * 86400) == 1);
	CHECK(json_array_size(l) == 1);
	CHECK(mh_inv_purger(l, T0 + 201 + 30 * 86400) == 1);
	CHECK(json_array_size(l) == 0);
	json_decref(l);
}

static void plafond_des_invitations(void)
{
	json_t *l = json_array(), *aj;
	static const char AL[] = "ABCDEFGHJKLMNPQRSTUVWXYZ";
	char nom[64], id[16], h[65];
	memset(h, 'c', 64);
	h[64] = 0;
	for (int i = 0; i < MH_INV_MAX; i++) {
		snprintf(nom, sizeof nom, "{\"username\":\"n%d\",\"role\":\"viewer\"}", i);
		snprintf(id, sizeof id, "AAAAAAAA%c%c%c%c", AL[i / 24 % 24], AL[i % 24], 'B', 'C');
		json_t *c = J(nom);
		CHECK(mh_inv_creer(l, c, 1, T0, h, id, &aj) == nullptr);
		json_decref(c);
	}
	json_t *c = J("{\"username\":\"trop\",\"role\":\"viewer\"}");
	CHECK(mh_inv_creer(l, c, 1, T0, h, "ZZZZZZZZZZZZ", &aj) != nullptr);
	json_decref(c);
	json_decref(l);
}

static void corps_acceptation(void)
{
	const char *j, *m;
	size_t jl, ml;
	static const char *const mauvais[] = {
		"null", "{}", "{\"token\":\"x\",\"password\":\"0123456789\"}",
		"{\"token\":\"ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnop0\",\"password\":\"0123456789\"}",
		"{\"token\":\"ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopq\",\"password\":\"court\"}",
		"{\"token\":\"ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopq\",\"password\":\"0123456789\",\"x\":1}",
		"{\"token\":1,\"password\":\"0123456789\"}"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++) {
		json_t *c = J(mauvais[i]);
		CHECK(mh_inv_corps_acceptation(c, &j, &jl, &m, &ml) != nullptr && !j && !m);
		json_decref(c);
	}
	json_t *c = J("{\"token\":\"ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopq\",\"password\":\"0123456789\"}");
	CHECK(mh_inv_corps_acceptation(c, &j, &jl, &m, &ml) == nullptr && jl == 40 && ml == 10);
	json_decref(c);
}

static void coupure_mesuree(void)
{
	/* relevés toutes les 30 s, trou de 95 s pendant la mise à jour */
	double t[] = {1060, 1000, 1030, 1155, 1185, 1215, 1245};
	json_t *o = mh_coupure_mesurer(t, 7, 1050, 1150, 30, 2000);
	CHECK(!strcmp(json_string_value(json_object_get(o, "state")), "measured"));
	CHECK(json_real_value(json_object_get(o, "gap_s")) == 95.0);
	CHECK(json_real_value(json_object_get(o, "lower_s")) == 65.0);
	CHECK(json_integer_value(json_object_get(o, "reports")) == 7);
	json_decref(o);
	/* pas de relevé après la fin : en attente, puis impossible */
	double u[] = {1000, 1030};
	o = mh_coupure_mesurer(u, 2, 1050, 1150, 30, 1200);
	CHECK(!strcmp(json_string_value(json_object_get(o, "state")), "pending"));
	json_decref(o);
	o = mh_coupure_mesurer(u, 2, 1050, 1150, 30, 1150 + MH_COUPURE_APRES_S + 1);
	CHECK(!strcmp(json_string_value(json_object_get(o, "state")), "no_reports"));
	json_decref(o);
	/* bornes absurdes */
	o = mh_coupure_mesurer(u, 2, 1150, 1050, 30, 2000);
	CHECK(!strcmp(json_string_value(json_object_get(o, "state")), "no_reports"));
	json_decref(o);
	o = mh_coupure_mesurer(nullptr, 0, 1050, 1150, 0, 2000);
	CHECK(!strcmp(json_string_value(json_object_get(o, "state")), "no_reports"));
	json_decref(o);
	/* coupure plus courte que l'intervalle : au plus 30 s, au moins 0 */
	double w[] = {1000, 1030, 1060, 1090, 1120, 1150, 1180};
	o = mh_coupure_mesurer(w, 7, 1040, 1100, 30, 2000);
	CHECK(json_real_value(json_object_get(o, "upper_s")) == 30.0 &&
	      json_real_value(json_object_get(o, "lower_s")) == 0.0);
	json_decref(o);
}

int main(void)
{
	creation_et_refus();
	plafond_des_invitations();
	corps_acceptation();
	coupure_mesuree();
	printf("test_systeme_c : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
