/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Suivi d'une mise à jour du hub (src/maj_suivi.c) : signe de vie, silence, machine redémarrée,
 * valeurs inventées, fichier absent, abîmé, trop long, lien, tube nommé, dossier. La route et les refus sont
 * essayés par tools/essai_maj_suivi.py.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "maj_suivi.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

#define BASE                                                                                                           \
	"{\"v\":1,\"id\":\"2026-12-24T20:36:44Z-1\",\"etat\":\"en_cours\",\"etape\":\"construction\",\"cause\":null,"  \
	"\"debut\":\"2026-12-24T20:36:44Z\",\"fin\":null,\"duree_s\":80,\"duree_precedente_s\":1840,"                  \
	"\"limite_s\":10800,\"action\":\"hub-update@v1.0.1\",\"rev\":\"39f5c25bdedf\",\"caster\":\"reste\","           \
	"\"images\":{\"caster\":[\"assemblage\",2,2],\"backoffice\":[\"compilation\",5,12]},"                          \
	"\"debut_boot\":900.0,\"avance\":950.0,\"battement\":995.0}"

/* Suivi de base, clés de `plus` remplacées. */
static json_t *vue(const char *plus, double boot)
{
	json_t *s = json_loads(BASE, 0, nullptr), *p = json_loads(plus, 0, nullptr);
	CHECK(s && p);
	json_object_update(s, p);
	json_t *v = mh_maj_vue(s, boot);
	json_decref(s);
	json_decref(p);
	return v;
}
static const char *txt(const json_t *o, const char *k)
{
	const char *s = json_string_value(json_object_get(o, k));
	return s ? s : "(null)";
}
static json_int_t ent(const json_t *o, const char *k)
{
	const json_t *v = json_object_get(o, k);
	return json_is_integer(v) ? json_integer_value(v) : -1;
}
static bool dit(const char *plus, double boot, const char *etat)
{
	json_t *v = vue(plus, boot);
	bool ok = !strcmp(txt(v, "etat"), etat);
	if (!ok)
		fprintf(stderr, "%s à %.0f : %s, attendu %s\n", plus, boot, txt(v, "etat"), etat);
	json_decref(v);
	return ok;
}
/* La valeur de `cle` a-t-elle été refusée (null), sans perdre l'état ? */
static bool refusee(const char *plus, const char *cle)
{
	json_t *v = vue(plus, 1000);
	bool ok = !strcmp(txt(v, "etat"), "en_cours") && json_is_null(json_object_get(v, cle));
	if (!ok)
		fprintf(stderr, "%s : %s gardé\n", plus, cle);
	json_decref(v);
	return ok;
}

static char dossier[] = "/tmp/maj-suivi-XXXXXX", chemin[64];
static void poser(const char *s, size_t n)
{
	unlink(chemin);
	FILE *f = fopen(chemin, "wb");
	CHECK(f && fwrite(s, 1, n, f) == n && fclose(f) == 0);
}
static bool lu(const char *etat)
{
	json_t *v = mh_maj_lire(dossier, 1000);
	bool ok = !strcmp(txt(v, "etat"), etat);
	if (!ok)
		fprintf(stderr, "lu : %s, attendu %s\n", txt(v, "etat"), etat);
	json_decref(v);
	return ok;
}

int main(void)
{
	json_t *v = vue("{}", 1000);
	CHECK(!strcmp(txt(v, "etat"), "en_cours") && !strcmp(txt(v, "etape"), "construction"));
	CHECK(ent(v, "duree_s") == 100 && ent(v, "sans_avance_s") == 50 && ent(v, "silence_s") == 5);
	CHECK(ent(v, "duree_precedente_s") == 1840 && ent(v, "limite_s") == 10800);
	CHECK(!strcmp(txt(v, "action"), "hub-update@v1.0.1") && !strcmp(txt(v, "rev"), "39f5c25bdedf"));
	CHECK(!strcmp(txt(v, "debut"), "2026-12-24T20:36:44Z") && !strcmp(txt(v, "caster"), "reste"));
	CHECK(json_object_size(json_object_get(v, "images")) == 2);
	CHECK(!json_object_get(v, "id") && !json_object_get(v, "battement") && !json_object_get(v, "debut_boot"));
	json_decref(v);

	/* Signe de vie, silence, redémarrage de la machine. */
	CHECK(dit("{}", 995 + 120, "en_cours") && dit("{}", 995 + 121, "sans_nouvelles"));
	CHECK(dit("{}", 992, "en_cours") && dit("{}", 60, "interrompue"));
	v = vue("{}", 60);
	CHECK(json_is_null(json_object_get(v, "duree_s")) && json_is_null(json_object_get(v, "sans_avance_s")));
	json_decref(v);
	CHECK(dit("{\"etat\":\"reussie\",\"battement\":null,\"debut_boot\":null}", 60, "reussie"));
	CHECK(dit("{\"etat\":\"interrompue\",\"cause\":\"redemarrage\",\"debut_boot\":null}", 60, "interrompue"));
	CHECK(dit("{\"etat\":\"deja_a_jour\"}", 60, "deja_a_jour") && dit("{\"etat\":\"echec\"}", 60, "echec"));
	v = vue("{\"etat\":\"echec\"}", 5000);
	CHECK(ent(v, "duree_s") == 80 && json_is_null(json_object_get(v, "silence_s")));
	json_decref(v);

	/* « En cours » sans preuve de vie lisible : illisible, donc jamais un refus. */
	static const char *const DOUTEUX[] = {
		"{\"battement\":null}", "{\"battement\":\"995\"}", "{\"debut_boot\":null}", "{\"debut_boot\":996}",
		"{\"debut_boot\":-1}", "{\"etat\":\"autre\"}", "{\"etat\":7}", "{\"etat\":null}", "{\"v\":2}", "{\"v\":1.0}",
		"{\"v\":true}", nullptr};
	for (int k = 0; DOUTEUX[k]; k++)
		CHECK(dit(DOUTEUX[k], 1000, "illisible"));

	/* Valeurs inventées : retirées une à une. */
	static const char *const FAUX[][2] = {
		{"{\"etape\":\"<b>\"}", "etape"}, {"{\"etape\":[]}", "etape"}, {"{\"cause\":\"x\"}", "cause"},
		{"{\"caster\":\"x\"}", "caster"}, {"{\"debut\":\"2026-12-24 20:36:44\"}", "debut"},
		{"{\"debut\":\"2026-12-24T20:36:4xZ\"}", "debut"}, {"{\"fin\":\"2026-12-24T20:36:44Z<\"}", "fin"},
		{"{\"action\":\"reboot\"}", "action"}, {"{\"action\":\"hub-update@v1;id\"}", "action"},
		{"{\"action\":\"hub-update@\"}", "action"}, {"{\"rev\":\"39F5C25\"}", "rev"}, {"{\"rev\":\"39f5c2\"}", "rev"},
		{"{\"rev\":\"39f5c25 \"}", "rev"}, {"{\"limite_s\":172800}", "limite_s"}, {"{\"limite_s\":1e300}", "limite_s"},
		{"{\"duree_precedente_s\":-3}", "duree_precedente_s"}, {"{\"avance\":2000}", "sans_avance_s"}};
	for (size_t k = 0; k < sizeof FAUX / sizeof *FAUX; k++)
		CHECK(refusee(FAUX[k][0], FAUX[k][1]));
	v = vue("{\"images\":{\"a\":[\"assemblage\",1,2],\"b\":[\"x\",1,2],\"c\":[\"assemblage\",3,2],\"d\":[\"assemblage\",0,2],"
		"\"e\":[\"assemblage\",1,1000],\"f\":[\"assemblage\",1],\"<b>\":[\"assemblage\",1,2],\"\":[\"assemblage\",1,2],"
		"\"g\":[\"assemblage\",1.0,2],\"h\":7,\"i\":[\"assemblage\",1,2,3]}}", 1000);
	CHECK(json_object_size(json_object_get(v, "images")) == 1 && json_object_get(json_object_get(v, "images"), "a"));
	json_decref(v);
	v = vue("{\"images\":[1]}", 1000);
	CHECK(json_is_object(json_object_get(v, "images")));
	json_decref(v);
	v = mh_maj_vue(nullptr, 1000);
	CHECK(!strcmp(txt(v, "etat"), "illisible"));
	json_decref(v);

	/* Fichier. */
	if (!mkdtemp(dossier))
		return 1;
	snprintf(chemin, sizeof chemin, "%s/%s", dossier, MH_MAJ_FICHIER);
	CHECK(lu("aucun"));
	poser(BASE, strlen(BASE));
	CHECK(lu("en_cours"));
	static char gros[MH_MAJ_MAX + 1];
	memset(gros, ' ', sizeof gros);
	memcpy(gros, BASE, strlen(BASE));
	poser(gros, MH_MAJ_MAX);
	CHECK(lu("en_cours"));
	poser(gros, MH_MAJ_MAX + 1);
	CHECK(lu("illisible"));
	poser("", 0);
	CHECK(lu("illisible"));
	poser(BASE, 100);
	CHECK(lu("illisible"));
	poser("[1]", 3);
	CHECK(lu("illisible"));
	char vrai[80];
	snprintf(vrai, sizeof vrai, "%s/vrai", dossier);
	poser(BASE, strlen(BASE));
	CHECK(rename(chemin, vrai) == 0 && symlink(vrai, chemin) == 0 && lu("illisible"));
	CHECK(unlink(chemin) == 0 && mkfifo(chemin, 0600) == 0 && lu("illisible"));
	CHECK(unlink(chemin) == 0 && mkdir(chemin, 0700) == 0 && lu("illisible"));
	CHECK(rmdir(chemin) == 0 && unlink(vrai) == 0 && setenv("HUB_HOST_DIR", dossier, 1) == 0 && !mh_maj_en_cours());
	CHECK(rmdir(dossier) == 0 && lu("aucun") && !mh_maj_en_cours());

	printf("suivi de mise à jour : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
