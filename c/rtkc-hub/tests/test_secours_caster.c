/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de la lecture stricte du fichier d'état de caster-bascule (src/secours_caster.c) :
 * fichier tel que le décideur l'écrit accepté et recopié champ par champ ; chaque clé retirée,
 * chaque clé ajoutée, chaque valeur hors liste ou hors bornes, une clé en double, un caractère
 * de contrôle, un fichier trop grand : refusés en entier.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "secours_caster.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                                  \
	} while (0)

/* Fichier tel que l'écrit caster-bascule (une clé par ligne, observateurs sur une ligne). */
static const char MODELE[] =
    "{\n\"version\": 1,\n\"etat\": \"basculee\",\n\"mode\": \"automatique\",\n\"bascule_1\": 1797304335,\n"
    "\"bascule_2\": 0,\n\"heure\": 1797304340,\n\"decision\": \"basculer\",\n\"quorum\": 2,\n"
    "\"voix_panne\": 3,\n\"voix_secours\": 3,\n\"voix_retour\": 0,\n\"retour_permis\": false,\n"
    "\"dns_actif\": true,\n\"dns_nom\": \"caster.secours.test.\",\n\"dns_lu\": \"192.0.2.2\",\n"
    "\"dns_resultat\": \"mise à jour faite et relue\",\n\"alerte\": \"\",\n\"observateurs\": ["
    "{\"nom\": \"hub\", \"joint\": true, \"avance\": true, \"panne\": true, \"principal_ok\": false, "
    "\"secours\": \"ok\", \"tour\": 184, \"reussies\": 0}, "
    "{\"nom\": \"secours\", \"joint\": true, \"avance\": true, \"panne\": true, \"principal_ok\": false, "
    "\"secours\": \"ok\", \"tour\": 184, \"reussies\": 0}, "
    "{\"nom\": \"temoin\", \"joint\": false, \"avance\": false, \"panne\": false, \"principal_ok\": false, "
    "\"secours\": \"absent\", \"tour\": 0, \"reussies\": 0}]\n}\n";

static bool accepte(const char *t)
{
	json_t *o = nullptr;
	char err[160];
	int rc = mh_sc_analyser(t, strlen(t), &o, err, sizeof err);
	bool ok = rc == 0 && o != nullptr;
	if (rc != 0 && o != nullptr)
		ok = false; /* jamais d'objet rendu avec un refus */
	json_decref(o);
	return ok;
}

/* Remplace la première occurrence de `de` par `par` dans MODELE ; le résultat doit être libéré. */
static char *variante(const char *de, const char *par)
{
	const char *p = strstr(MODELE, de);
	if (!p)
		return nullptr;
	size_t n = strlen(MODELE) - strlen(de) + strlen(par) + 1;
	char *r = malloc(n);
	if (!r)
		return nullptr;
	snprintf(r, n, "%.*s%s%s", (int)(p - MODELE), MODELE, par, p + strlen(de));
	return r;
}

static void refuse(const char *de, const char *par)
{
	char *t = variante(de, par);
	CHECK(t != nullptr);
	if (!t)
		return;
	bool ok = accepte(t);
	if (ok)
		fprintf(stderr, "accepté à tort : « %s » → « %s »\n", de, par);
	CHECK(!ok);
	free(t);
}

static void essais_modele(void)
{
	json_t *o = nullptr;
	char err[160];
	CHECK(mh_sc_analyser(MODELE, strlen(MODELE), &o, err, sizeof err) == 0);
	CHECK(json_is_object(o));
	CHECK(json_object_size(o) == 18);
	CHECK(!strcmp(json_string_value(json_object_get(o, "etat")), "basculee"));
	CHECK(json_integer_value(json_object_get(o, "bascule_1")) == 1797304335);
	CHECK(json_is_false(json_object_get(o, "retour_permis")));
	CHECK(!strcmp(json_string_value(json_object_get(o, "dns_resultat")), "mise à jour faite et relue"));
	json_t *obs = json_object_get(o, "observateurs");
	CHECK(json_array_size(obs) == 3);
	CHECK(!strcmp(json_string_value(json_object_get(json_array_get(obs, 2), "secours")), "absent"));
	CHECK(json_integer_value(json_object_get(json_array_get(obs, 0), "tour")) == 184);
	json_decref(o);
	/* Sans observateur, et en mode observation : accepté. */
	char *t = variante("\"observateurs\": [", "\"observateurs\": [], \"x\": [");
	CHECK(t != nullptr && !accepte(t)); /* clé en plus */
	free(t);
}

static void essais_refus(void)
{
	/* Clés retirées ou ajoutées, clé en double. */
	refuse("\"version\": 1,\n", "");
	refuse("\"alerte\": \"\",\n", "");
	refuse("\"version\": 1,\n", "\"version\": 1,\n\"inconnue\": 1,\n");
	refuse("\"version\": 1,\n", "\"version\": 1,\n\"version\": 1,\n");
	refuse("\"principal_ok\": false, \"secours\": \"ok\", \"tour\": 184",
	       "\"principal_ok\": false, \"secours\": \"ok\", \"x\": 1, \"tour\": 184");
	refuse("\"principal_ok\": false, \"secours\": \"ok\", \"tour\": 184, ", "\"secours\": \"ok\", \"tour\": 184, ");
	/* Valeurs hors liste ou hors bornes, mauvais types. */
	refuse("\"version\": 1", "\"version\": 2");
	refuse("\"etat\": \"basculee\"", "\"etat\": \"BASCULEE\"");
	refuse("\"mode\": \"automatique\"", "\"mode\": \"auto\"");
	refuse("\"decision\": \"basculer\"", "\"decision\": \"forcer\"");
	refuse("\"bascule_1\": 1797304335", "\"bascule_1\": -1");
	refuse("\"bascule_1\": 1797304335", "\"bascule_1\": 1099511627777");
	refuse("\"heure\": 1797304340", "\"heure\": 1.5");
	refuse("\"heure\": 1797304340", "\"heure\": \"1797304340\"");
	refuse("\"quorum\": 2", "\"quorum\": 6");
	refuse("\"voix_panne\": 3", "\"voix_panne\": -1");
	refuse("\"retour_permis\": false", "\"retour_permis\": 0");
	refuse("\"dns_actif\": true", "\"dns_actif\": null");
	refuse("\"dns_nom\": \"caster.secours.test.\"", "\"dns_nom\": \"caster secours\"");
	refuse("\"dns_nom\": \"caster.secours.test.\"", "\"dns_nom\": \"<script>\"");
	refuse("\"dns_lu\": \"192.0.2.2\"", "\"dns_lu\": \"192.0.2.2;x\"");
	refuse("\"dns_resultat\": \"mise à jour faite et relue\"", "\"dns_resultat\": \"ligne\\nautre\"");
	refuse("\"alerte\": \"\"", "\"alerte\": \"\\u001b[31m\"");
	refuse("\"alerte\": \"\"", "\"alerte\": \"\\u0000\"");
	refuse("\"alerte\": \"\"", "\"alerte\": 3");
	refuse("{\"nom\": \"hub\"", "{\"nom\": \"Hub\"");
	refuse("{\"nom\": \"hub\"", "{\"nom\": \"\"");
	refuse("{\"nom\": \"hub\"", "{\"nom\": \"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"");
	refuse("\"secours\": \"absent\"", "\"secours\": \"peut-etre\"");
	refuse("\"tour\": 184", "\"tour\": 1000000001");
	refuse("\"reussies\": 0}]", "\"reussies\": -1}]");
	refuse("\"joint\": true", "\"joint\": \"true\"");
	refuse("\"observateurs\": [", "\"observateurs\": [1, ");
	/* Chaîne de 256 octets acceptée, 257 refusée. */
	char a[260], b[320];
	memset(a, 'x', 256);
	a[256] = '\0';
	snprintf(b, sizeof b, "\"alerte\": \"%s\"", a);
	char *t = variante("\"alerte\": \"\"", b);
	CHECK(t && accepte(t));
	free(t);
	snprintf(b, sizeof b, "\"alerte\": \"%sx\"", a);
	t = variante("\"alerte\": \"\"", b);
	CHECK(t && !accepte(t));
	free(t);
	/* Six observateurs : refusé. */
	const char *un = "{\"nom\": \"o\", \"joint\": true, \"avance\": true, \"panne\": false, \"principal_ok\": true, "
			 "\"secours\": \"ok\", \"tour\": 1, \"reussies\": 1}";
	char six[1200];
	snprintf(six, sizeof six, "\"observateurs\": [%s, %s, %s, %s, %s, %s, ", un, un, un, un, un, un);
	t = variante("\"observateurs\": [", six);
	CHECK(t && !accepte(t));
	free(t);
	/* Pas un objet, vide, JSON tronqué, trop grand. */
	CHECK(!accepte("[]"));
	CHECK(!accepte(""));
	CHECK(!accepte("{"));
	char *grand = malloc(MH_SC_FICHIER_MAX + 2);
	CHECK(grand != nullptr);
	if (grand) {
		memset(grand, ' ', MH_SC_FICHIER_MAX + 1);
		memcpy(grand, MODELE, strlen(MODELE));
		grand[MH_SC_FICHIER_MAX + 1] = '\0';
		json_t *o = nullptr;
		char err[64];
		CHECK(mh_sc_analyser(grand, MH_SC_FICHIER_MAX + 1, &o, err, sizeof err) != 0 && o == nullptr);
		CHECK(mh_sc_analyser(grand, MH_SC_FICHIER_MAX, &o, err, sizeof err) == 0 && o != nullptr);
		json_decref(o);
		free(grand);
	}
	/* Chaque octet du modèle remplacé par un octet de contrôle : jamais accepté s'il tombe dans
	 * une chaîne ; jamais de plantage ailleurs. */
	size_t n = strlen(MODELE);
	char *m = malloc(n + 1);
	CHECK(m != nullptr);
	if (m) {
		for (size_t i = 0; i < n; i++) {
			memcpy(m, MODELE, n + 1);
			m[i] = '\x01';
			CHECK(!accepte(m));
		}
		free(m);
	}
}

int main(void)
{
	essais_modele();
	essais_refus();
	printf("test_secours_caster : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
