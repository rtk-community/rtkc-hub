/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Relevé des violations de la politique de sécurité de contenu (src/csp_releve.c, propre au hub C) :
 * un rapport de navigateur est réduit à quatre mots de listes fermées ; rien de ce qu'il contient
 * d'autre (adresses, extrait de script, référent) ne passe dans la clé ; conservation de 182 jours
 * à borne stricte.
 */
#include <stdio.h>
#include <string.h>

#include "csp_releve.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static const char *cle(const char *corps)
{
	static char k[MH_CSP_CLE_MAX];
	return mh_csp_rapport_cle(corps, strlen(corps), k) ? k : nullptr;
}

#define EST(corps, attendu)                                                                        \
	do {                                                                                       \
		const char *k_ = cle(corps);                                                       \
		CHECK(k_ && !strcmp(k_, attendu));                                                 \
		CHECK(k_ && mh_csp_cle_valide(k_, nullptr));                                       \
	} while (0)

static void rapports(void)
{
	/* Rapport de Chromium (mode bloquant) : script en ligne refusé sur le back-office. */
	EST("{\"csp-report\":{\"document-uri\":\"https://hub.exemple.invalid/\",\"referrer\":\"\","
	    "\"violated-directive\":\"script-src-elem\",\"effective-directive\":\"script-src-elem\","
	    "\"original-policy\":\"default-src 'none'\",\"disposition\":\"enforce\",\"blocked-uri\":\"inline\","
	    "\"line-number\":12,\"source-file\":\"https://hub.exemple.invalid/\",\"status-code\":200,\"script-sample\":\"\"}}",
	    "backoffice|script-src-elem|inline|bloquant");
	/* Mode rapport, page des rovers, script d'un autre site. */
	EST("{\"csp-report\":{\"document-uri\":\"http://127.0.0.1:8080/rover?jeton=FACTICE#x\","
	    "\"effective-directive\":\"script-src-elem\",\"disposition\":\"report\","
	    "\"blocked-uri\":\"https://ailleurs.invalid/x.js\"}}",
	    "rover|script-src-elem|externe|rapport");
	/* Même hôte et même port : « hub » ; autre port : « externe ». */
	EST("{\"csp-report\":{\"document-uri\":\"http://127.0.0.1:8080/aide\",\"effective-directive\":\"img-src\","
	    "\"disposition\":\"enforce\",\"blocked-uri\":\"http://127.0.0.1:8080/x.png\"}}",
	    "aide|img-src|hub|bloquant");
	EST("{\"csp-report\":{\"document-uri\":\"http://127.0.0.1:8080/help\",\"effective-directive\":\"connect-src\","
	    "\"disposition\":\"enforce\",\"blocked-uri\":\"http://127.0.0.1:8081/x\"}}",
	    "help|connect-src|externe|bloquant");
	EST("{\"csp-report\":{\"document-uri\":\"http://h/vie-privee\",\"effective-directive\":\"script-src\","
	    "\"blocked-uri\":\"eval\"}}",
	    "vie-privee|script-src|eval|inconnu");
	EST("{\"csp-report\":{\"document-uri\":\"http://h/rover-sw.js\",\"effective-directive\":\"connect-src\","
	    "\"blocked-uri\":\"data\"}}",
	    "service|connect-src|data|inconnu");
	EST("{\"csp-report\":{\"document-uri\":\"http://h\",\"effective-directive\":\"img-src\","
	    "\"blocked-uri\":\"data:image/png;base64,AAAA\"}}",
	    "backoffice|img-src|data|inconnu");
	EST("{\"csp-report\":{\"document-uri\":\"http://h/\",\"effective-directive\":\"worker-src\","
	    "\"blocked-uri\":\"blob\"}}",
	    "backoffice|worker-src|blob|inconnu");
	EST("{\"csp-report\":{\"document-uri\":\"http://h/\",\"effective-directive\":\"script-src\","
	    "\"blocked-uri\":\"wasm-eval\"}}",
	    "backoffice|script-src|eval|inconnu");
	/* Ancien navigateur : violated-directive seule, suivie de ses sources. */
	EST("{\"csp-report\":{\"document-uri\":\"http://h/\",\"violated-directive\":\"style-src-elem 'self'\","
	    "\"blocked-uri\":\"inline\"}}",
	    "backoffice|style-src-elem|inline|inconnu");
	/* Page, directive, source ou mode inconnus : « autre » ou « inconnu », jamais le texte reçu. */
	EST("{\"csp-report\":{\"document-uri\":\"http://h/api/v1/users/42?secret=FACTICE\","
	    "\"effective-directive\":\"directive-inventee\",\"disposition\":\"jean.dupont@exemple.invalid\","
	    "\"blocked-uri\":\"n'importe quoi\"}}",
	    "autre|autre|autre|inconnu");
	EST("{\"csp-report\":{\"document-uri\":\"pas une adresse\",\"effective-directive\":\"img-src\"}}",
	    "autre|img-src|autre|inconnu");
	EST("{\"csp-report\":{\"document-uri\":\"http://h/aide/\",\"effective-directive\":\"base-uri\","
	    "\"blocked-uri\":\"http://h/\"}}",
	    "autre|base-uri|hub|inconnu");

	/* Rien du rapport ne passe dans la clé : ni hôte, ni chemin, ni requête, ni extrait. */
	const char *k = cle("{\"csp-report\":{\"document-uri\":\"https://hub-prive.exemple.invalid/rover?jeton=FACTICE-123\","
			    "\"referrer\":\"https://webmail.invalid/boite/jean\",\"effective-directive\":\"script-src-elem\","
			    "\"blocked-uri\":\"https://pirate.invalid/vol.js?u=jean\",\"script-sample\":\"motdepasse=FACTICE\","
			    "\"source-file\":\"https://hub-prive.exemple.invalid/rover\",\"disposition\":\"enforce\"}}");
	CHECK(k && !strcmp(k, "rover|script-src-elem|externe|bloquant"));
	CHECK(k && !strstr(k, "invalid") && !strstr(k, "FACTICE") && !strstr(k, "jean") && !strstr(k, "http"));

	/* Ce qui n'est pas un rapport lisible : refusé. */
	char b[MH_CSP_CLE_MAX];
	CHECK(!mh_csp_rapport_cle(nullptr, 0, b) && b[0] == 0);
	CHECK(!mh_csp_rapport_cle("", 0, b));
	CHECK(!cle("pas du JSON"));
	CHECK(!cle("[]"));
	CHECK(!cle("{}"));
	CHECK(!cle("{\"csp-report\":[]}"));
	CHECK(!cle("{\"csp-report\":{}}"));
	CHECK(!cle("{\"csp-report\":{\"document-uri\":\"http://h/\"}}"));
	CHECK(!cle("{\"csp-report\":{\"effective-directive\":\"img-src\"}}"));
	CHECK(!cle("{\"csp-report\":{\"document-uri\":7,\"effective-directive\":\"img-src\"}}"));
	CHECK(!cle("{\"csp-report\":{\"document-uri\":\"http://h/\",\"effective-directive\":null}}"));
	/* Clé en double dans le JSON : refusé (pas de choix entre deux valeurs). */
	CHECK(!cle("{\"csp-report\":{\"document-uri\":\"http://h/\",\"document-uri\":\"http://h/aide\","
		   "\"effective-directive\":\"img-src\"}}"));
	/* Octet nul dans un texte : le rapport entier est refusé. */
	const char nul[] = "{\"csp-report\":{\"document-uri\":\"http://h/\",\"effective-directive\":\"img-src\\u0000x\"}}";
	CHECK(!mh_csp_rapport_cle(nul, sizeof nul - 1, b) && b[0] == 0);
	/* Longueur respectée (le texte n'est pas supposé terminé par un zéro), borne tenue. */
	const char deux[] = "{\"csp-report\":{\"document-uri\":\"http://h/\",\"effective-directive\":\"img-src\"}}TROP";
	CHECK(mh_csp_rapport_cle(deux, sizeof deux - 5, b) && !strcmp(b, "backoffice|img-src|autre|inconnu"));
	CHECK(!mh_csp_rapport_cle(deux, sizeof deux - 1, b));
	static char gros[MH_CSP_RAPPORT_MAX + 2];
	int n = snprintf(gros, sizeof gros, "{\"csp-report\":{\"document-uri\":\"http://h/\",\"effective-directive\":\"img-src\",\"x\":\"");
	memset(gros + n, 'a', sizeof gros - (size_t)n);
	memcpy(gros + MH_CSP_RAPPORT_MAX - 3, "\"}}", 3);
	CHECK(mh_csp_rapport_cle(gros, MH_CSP_RAPPORT_MAX, b));
	memcpy(gros + MH_CSP_RAPPORT_MAX - 3, "aaa", 3);
	memcpy(gros + MH_CSP_RAPPORT_MAX - 2, "\"}}", 3);
	CHECK(!mh_csp_rapport_cle(gros, MH_CSP_RAPPORT_MAX + 1, b));
}

static void cles(void)
{
	char m[4][24];
	CHECK(mh_csp_cle_valide("backoffice|script-src-elem|inline|bloquant", m) && !strcmp(m[0], "backoffice") &&
	      !strcmp(m[1], "script-src-elem") && !strcmp(m[2], "inline") && !strcmp(m[3], "bloquant"));
	CHECK(mh_csp_cle_valide("autre|autre|autre|inconnu", nullptr));
	CHECK(!mh_csp_cle_valide(nullptr, nullptr));
	CHECK(!mh_csp_cle_valide("", nullptr));
	CHECK(!mh_csp_cle_valide("backoffice|script-src|inline", nullptr));
	CHECK(!mh_csp_cle_valide("backoffice|script-src|inline|bloquant|x", nullptr));
	CHECK(!mh_csp_cle_valide("backoffice|script-src|inline|bloquant ", nullptr));
	CHECK(!mh_csp_cle_valide("/rover|script-src|inline|bloquant", nullptr));
	CHECK(!mh_csp_cle_valide("backoffice|jean.dupont@exemple.invalid|inline|bloquant", nullptr));
	CHECK(!mh_csp_cle_valide("backoffice|script-src|https://pirate.invalid|bloquant", nullptr));
	CHECK(!mh_csp_cle_valide("backoffice||inline|bloquant", nullptr));
	CHECK(!mh_csp_cle_valide("backoffice|script-src|inline|enforce", nullptr));
	/* Les mots ne se mélangent pas entre les colonnes. */
	CHECK(!mh_csp_cle_valide("inline|script-src|backoffice|bloquant", nullptr));
}

static void jours(void)
{
	char j[11];
	CHECK(mh_csp_jour(0, j) && !strcmp(j, "1970-01-01"));
	CHECK(mh_csp_jour(1796687999, j) && !strcmp(j, "2026-12-07"));
	CHECK(mh_csp_jour(1796688000, j) && !strcmp(j, "2026-12-08"));
	CHECK(!mh_csp_jour(-1, j) && j[0] == 0);
	CHECK(!mh_csp_jour(INT64_MAX, j));
	/* Borne stricte : 182 jours avant, au jour près (UTC), jamais 183 (décision D1 du 08/12/2026) ;
	 * le 8 décembre 2026 garde depuis le 9 juin. */
	CHECK(MH_CSP_RELEVE_JOURS == 182);
	CHECK(mh_csp_jour_limite(1796688000, j) && !strcmp(j, "2026-06-09"));
	CHECK(strcmp("2026-06-08", j) < 0); /* 183 jours avant : se range avant la borne, purgé */
	CHECK(mh_csp_jour_limite(1796688000 + 86399, j) && !strcmp(j, "2026-06-09"));
	CHECK(mh_csp_jour_limite(1796688000 + 86400, j) && !strcmp(j, "2026-06-10"));
	CHECK(strcmp("2026-06-09", j) < 0); /* un jour plus ancien se range avant la borne : purgé */
	CHECK(!mh_csp_jour_limite(INT64_MIN, j));
	CHECK(!mh_csp_jour_limite(100, j));
}

int main(void)
{
	rapports();
	cles();
	jours();
	if (failures) {
		fprintf(stderr, "test-csp-releve : %d échec(s) sur %d vérifications\n", failures, checks);
		return 1;
	}
	printf("test-csp-releve : %d vérifications réussies (relevé des violations, hub C seulement)\n", checks);
	return 0;
}
