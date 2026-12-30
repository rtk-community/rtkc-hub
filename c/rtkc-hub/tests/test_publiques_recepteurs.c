/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de la liste des récepteurs des pages publiques (src/publiques_recepteurs.c) : refus de
 * tout ce qui est mal formé (rien n'est rendu), nettoyage, historique daté sans nom de personne
 * (première publication, ajout, retrait, changement de compatibilité ou de remarque), plafonds de
 * la liste et de l'historique, rien d'écrit quand rien ne change.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "publiques_recepteurs.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

/* Applique la demande écrite en JSON ; rend le résultat (ou nul) et la raison. */
static json_t *appliquer(const json_t *avant, const char *demande, int64_t t, mh_pubr_bilan *b, char *raison)
{
	json_error_t e;
	json_t *d = json_loads(demande, 0, &e);
	json_t *apres = (json_t *)0x1;
	mh_pubr_bilan bb;
	int rc = mh_pubr_appliquer(avant, d, t, &apres, b != nullptr ? b : &bb, raison, 256);
	json_decref(d);
	if (rc != 0) {
		CHECK(apres == nullptr);
		return nullptr;
	}
	CHECK(apres != nullptr);
	return apres;
}

static bool refuse(const char *demande, const char *morceau)
{
	char raison[256] = "";
	json_t *a = appliquer(nullptr, demande, 1, nullptr, raison);
	bool ok = a == nullptr && raison[0] != 0 && (morceau == nullptr || strstr(raison, morceau) != nullptr);
	if (!ok)
		fprintf(stderr, "  demande %s : raison « %s »\n", demande, raison);
	json_decref(a);
	return ok;
}

static const char *histo(const json_t *doc, size_t i, const char *champ)
{
	return json_string_value(json_object_get(json_array_get(json_object_get(doc, "history"), i), champ));
}

static void t_refus(void)
{
	CHECK(refuse("[]", "attendu"));
	CHECK(refuse("{}", "attendu"));
	CHECK(refuse("{\"receivers\": {}}", "attendu"));
	CHECK(refuse("{\"receivers\": [], \"x\": 1}", "attendu"));
	CHECK(refuse("{\"receivers\": [1]}", "objet"));
	CHECK(refuse("{\"receivers\": [{\"brand\": \"A\", \"compat\": \"compatible\"}]}", "marque"));
	CHECK(refuse("{\"receivers\": [{\"brand\": \"  \", \"model\": \"B\", \"compat\": \"compatible\"}]}", "marque"));
	CHECK(refuse("{\"receivers\": [{\"brand\": \"A\", \"model\": \"B\", \"compat\": \"oui\"}]}", "compatibilité"));
	CHECK(refuse("{\"receivers\": [{\"brand\": \"A\", \"model\": \"B\"}]}", "compatibilité"));
	CHECK(refuse("{\"receivers\": [{\"brand\": \"A\", \"model\": \"B\", \"compat\": \"none\", \"owner\": \"x\"}]}",
		     "owner"));
	CHECK(refuse("{\"receivers\": [{\"brand\": 3, \"model\": \"B\", \"compat\": \"none\"}]}", "brand"));
	CHECK(refuse("{\"receivers\": [{\"brand\": \"A\\u0007\", \"model\": \"B\", \"compat\": \"none\"}]}", "commande"));
	CHECK(refuse("{\"receivers\": [{\"brand\": \"A\", \"model\": \"B\\u0085\", \"compat\": \"none\"}]}", "commande"));
	CHECK(refuse("{\"receivers\": [{\"brand\": \"A\", \"model\": \"B\", \"compat\": \"none\", \"note_fr\": \"a\\nb\"}]}",
		     "remarque"));
	CHECK(refuse("{\"receivers\": [{\"brand\": \"A\", \"model\": \"B\", \"compat\": \"none\"},"
		     " {\"brand\": \"a\", \"model\": \"b \", \"compat\": \"partial\"}]}",
		     "déjà"));
	/* longueurs : 80 octets permis, 81 refusés ; 300 et 301 pour une remarque */
	char d[2048], l80[81], l81[82], n300[301], n301[302];
	memset(l80, 'x', 80), l80[80] = 0;
	memset(l81, 'x', 81), l81[81] = 0;
	memset(n300, 'y', 300), n300[300] = 0;
	memset(n301, 'y', 301), n301[301] = 0;
	snprintf(d, sizeof d, "{\"receivers\": [{\"brand\": \"%s\", \"model\": \"B\", \"compat\": \"none\"}]}", l81);
	CHECK(refuse(d, "marque"));
	snprintf(d, sizeof d, "{\"receivers\": [{\"brand\": \"A\", \"model\": \"B\", \"compat\": \"none\", \"note_en\": \"%s\"}]}",
		 n301);
	CHECK(refuse(d, "remarque"));
	snprintf(d, sizeof d,
		 "{\"receivers\": [{\"brand\": \"%s\", \"model\": \"%s\", \"compat\": \"none\", \"note_fr\": \"%s\"}]}", l80, l80,
		 n300);
	char raison[256];
	json_t *a = appliquer(nullptr, d, 1, nullptr, raison);
	CHECK(a != nullptr);
	json_decref(a);
	/* 2000 lignes permises, 2001 refusées */
	json_t *liste = json_array();
	for (int i = 0; i <= MH_PUBR_MAX; i++) {
		char m[16];
		snprintf(m, sizeof m, "M%d", i);
		json_array_append_new(liste, json_pack("{s:s, s:s, s:s}", "brand", "Marque", "model", m, "compat", "compatible"));
	}
	json_t *dem = json_pack("{s:O}", "receivers", liste);
	json_t *apres = nullptr;
	mh_pubr_bilan b;
	CHECK(mh_pubr_appliquer(nullptr, dem, 1, &apres, &b, raison, sizeof raison) == -1 && apres == nullptr);
	CHECK(b.ajoutes == 0 && b.retires == 0 && b.changes == 0);
	json_array_remove(liste, MH_PUBR_MAX);
	json_decref(dem);
	dem = json_pack("{s:O}", "receivers", liste);
	CHECK(mh_pubr_appliquer(nullptr, dem, 1, &apres, &b, raison, sizeof raison) == 0 && b.ajoutes == MH_PUBR_MAX);
	CHECK(json_array_size(json_object_get(apres, "receivers")) == MH_PUBR_MAX);
	CHECK(json_array_size(json_object_get(apres, "history")) == 1);
	json_decref(apres);
	json_decref(dem);
	json_decref(liste);
	CHECK(mh_pubr_appliquer(nullptr, nullptr, 1, &apres, &b, raison, sizeof raison) == -1 && apres == nullptr);
}

static void t_historique(void)
{
	char raison[256];
	mh_pubr_bilan b;
	/* liste vide au départ : rien à noter */
	json_t *v0 = appliquer(nullptr, "{\"receivers\": []}", 100, &b, raison);
	CHECK(v0 != nullptr && json_array_size(json_object_get(v0, "history")) == 0);
	/* première publication : une seule ligne, nettoyage, remarque vide omise */
	json_t *v1 = appliquer(v0,
			       "{\"receivers\": [{\"brand\": \" Septentrio \", \"model\": \"mosaic-X5\", \"compat\": \"compatible\","
			       " \"note_fr\": \"\", \"note_en\": null}, {\"brand\": \"u-blox\", \"model\": \"ZED-F9P\", \"compat\": "
			       "\"partial\", \"note_fr\": \"Sans Galileo E6\", \"note_en\": \"No Galileo E6\"}]}",
			       200, &b, raison);
	CHECK(v1 != nullptr && b.ajoutes == 2 && b.retires == 0 && b.changes == 0);
	const json_t *r0 = json_array_get(json_object_get(v1, "receivers"), 0);
	CHECK(strcmp(json_string_value(json_object_get(r0, "brand")), "Septentrio") == 0);
	CHECK(json_object_get(r0, "note_fr") == nullptr && json_object_get(r0, "note_en") == nullptr);
	CHECK(json_array_size(json_object_get(v1, "history")) == 1);
	CHECK(strcmp(histo(v1, 0, "text_fr"), "Première publication de la liste.") == 0);
	CHECK(strcmp(histo(v1, 0, "text_en"), "List first published.") == 0);
	CHECK(json_integer_value(json_object_get(json_array_get(json_object_get(v1, "history"), 0), "at")) == 200);
	/* ajout, changement de compatibilité, remarque changée, retrait ; le plus récent en premier */
	json_t *v2 = appliquer(v1,
			       "{\"receivers\": [{\"brand\": \"u-blox\", \"model\": \"ZED-F9P\", \"compat\": \"compatible\","
			       " \"note_fr\": \"Sans Galileo E6\", \"note_en\": \"No Galileo E6\"},"
			       " {\"brand\": \"Unicore\", \"model\": \"UM980\", \"compat\": \"none\"}]}",
			       300, &b, raison);
	CHECK(v2 != nullptr && b.ajoutes == 1 && b.retires == 1 && b.changes == 1);
	CHECK(json_array_size(json_object_get(v2, "history")) == 4);
	CHECK(strcmp(histo(v2, 0, "text_fr"), "u-blox ZED-F9P : passe de « compatible en partie » à « compatible ».") == 0);
	CHECK(strcmp(histo(v2, 0, "text_en"), "u-blox ZED-F9P: moved from “partly compatible” to “compatible”.") == 0);
	CHECK(strcmp(histo(v2, 1, "text_fr"), "Unicore UM980 ajouté.") == 0);
	CHECK(strcmp(histo(v2, 2, "text_en"), "Septentrio mosaic-X5 removed.") == 0);
	CHECK(strcmp(histo(v2, 3, "text_en"), "List first published.") == 0);
	/* remarque changée seulement */
	json_t *v3 = appliquer(v2,
			       "{\"receivers\": [{\"brand\": \"u-blox\", \"model\": \"ZED-F9P\", \"compat\": \"compatible\"},"
			       " {\"brand\": \"Unicore\", \"model\": \"UM980\", \"compat\": \"none\"}]}",
			       400, &b, raison);
	CHECK(v3 != nullptr && b.changes == 1 && b.ajoutes == 0 && b.retires == 0);
	CHECK(strcmp(histo(v3, 0, "text_fr"), "u-blox ZED-F9P : remarque changée.") == 0);
	/* rien ne change : rien n'est noté */
	json_t *v4 = appliquer(v3,
			       "{\"receivers\": [{\"brand\": \"Unicore\", \"model\": \"UM980\", \"compat\": \"none\"},"
			       " {\"brand\": \"U-BLOX\", \"model\": \"zed-f9p\", \"compat\": \"compatible\"}]}",
			       500, &b, raison);
	CHECK(v4 != nullptr && b.changes == 0 && b.ajoutes == 0 && b.retires == 0);
	CHECK(json_array_size(json_object_get(v4, "history")) == 5);
	/* aucun nom de personne : les seuls champs sont la date et les deux textes */
	size_t i;
	const json_t *h;
	json_array_foreach(json_object_get(v4, "history"), i, h)
		CHECK(json_object_size(h) == 3);
	/* tout retirer */
	json_t *v5 = appliquer(v4, "{\"receivers\": []}", 600, &b, raison);
	CHECK(v5 != nullptr && b.retires == 2 && json_array_size(json_object_get(v5, "receivers")) == 0);
	json_decref(v0), json_decref(v1), json_decref(v2), json_decref(v3), json_decref(v4), json_decref(v5);
}

static void t_plafond_historique(void)
{
	char raison[256];
	json_t *v = appliquer(nullptr, "{\"receivers\": [{\"brand\": \"A\", \"model\": \"0\", \"compat\": \"none\"}]}", 1,
			      nullptr, raison);
	for (int i = 0; v != nullptr && i < MH_PUBR_HISTO_MAX + 20; i++) {
		char d[200];
		snprintf(d, sizeof d, "{\"receivers\": [{\"brand\": \"A\", \"model\": \"0\", \"compat\": \"%s\"}]}",
			 i % 2 == 0 ? "partial" : "none");
		json_t *w = appliquer(v, d, 2 + i, nullptr, raison);
		json_decref(v);
		v = w;
	}
	CHECK(v != nullptr && json_array_size(json_object_get(v, "history")) == MH_PUBR_HISTO_MAX);
	CHECK(json_integer_value(json_object_get(json_array_get(json_object_get(v, "history"), 0), "at")) ==
	      2 + MH_PUBR_HISTO_MAX + 19);
	json_decref(v);
	/* un historique gardé mal formé (édité hors du hub) n'empêche rien */
	json_t *avant = json_loads("{\"receivers\": 3, \"history\": \"x\"}", 0, nullptr);
	json_t *w = appliquer(avant, "{\"receivers\": [{\"brand\": \"A\", \"model\": \"0\", \"compat\": \"none\"}]}", 9,
			      nullptr, raison);
	CHECK(w != nullptr && json_array_size(json_object_get(w, "history")) == 1);
	json_decref(w);
	json_decref(avant);
	/* une ligne gardée mal formée est laissée de côté, les autres restent */
	avant = json_loads("{\"receivers\": [], \"history\": [null, {\"at\": 1}, {\"at\": \"x\", \"text_fr\": \"a\", \"text_en\": \"b\"},"
			   " {\"at\": 1, \"text_fr\": \"a\", \"text_en\": \"b\"}]}",
			   0, nullptr);
	w = appliquer(avant, "{\"receivers\": []}", 9, nullptr, raison);
	CHECK(w != nullptr && json_array_size(json_object_get(w, "history")) == 1);
	CHECK(json_integer_value(json_object_get(json_array_get(json_object_get(w, "history"), 0), "at")) == 1);
	json_decref(w);
	json_decref(avant);
	CHECK(mh_pubr_compat("compatible") == 0 && mh_pubr_compat("partial") == 1 && mh_pubr_compat("none") == 2);
	CHECK(mh_pubr_compat("Compatible") == -1 && mh_pubr_compat(nullptr) == -1);
}

int main(void)
{
	t_refus();
	t_historique();
	t_plafond_historique();
	printf("test_publiques_recepteurs : %d vérifications, %d échec(s)\n", checks, failures);
	return failures != 0;
}
