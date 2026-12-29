/* SPDX-License-Identifier: AGPL-3.0-or-later
 * La vraie synchronisation, sans fil de suivi, sans serveur et sans réseau.
 * Les appels aux threads ne font qu'enregistrer les décisions du superviseur.
 */
#include <assert.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#include <stdio.h>
#include "log.h"

static size_t starts, joins, comparisons;
static bool fail_start;
static size_t avertissements, sans_adresse;

void mh_log_at(mh_log_level niveau, const char *fichier, const char *fmt, ...)
{
	(void)fichier;
	if (niveau == MH_LOG_WARN && strstr(fmt, "adresse de la base distante absente")) {
		sans_adresse++;
		return;
	}
	assert(niveau == MH_LOG_WARN && strstr(fmt, "mémoire"));
	avertissements++;
}

static int name_cmp(const char *a, const char *b)
{
	comparisons++;
	return strcmp(a, b);
}

static int simulated_create(pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg)
{
	(void)thread;
	(void)attr;
	(void)fn;
	(void)arg;
	starts++;
	return fail_start ? 1 : 0;
}

static int simulated_join(pthread_t thread, void **out)
{
	(void)thread;
	(void)out;
	joins++;
	return 0;
}

void mh_log(mh_log_level level, const char *fmt, ...)
{
	(void)level;
	(void)fmt;
}

static size_t rang, panne;
static void *allouer(size_t n, size_t taille)
{
	return ++rang == panne ? nullptr : calloc(n, taille);
}

static char *copier(const char *texte)
{
	return ++rang == panne ? nullptr : strdup(texte);
}

#define calloc allouer
#define strdup copier
#define strcmp name_cmp
#define main qc_program
#define pthread_create(th, attr, fn, arg) ((void)(fn), simulated_create(th, attr, nullptr, arg))
#define pthread_join simulated_join
#include "../src/qc_main.c"
#undef pthread_join
#undef pthread_create
#undef main
#undef strcmp
#undef calloc
#undef strdup

/* Ce que le fil de suivi donne à l'analyse quand il prend la référence demandée. */
static size_t refs_qc, refs_ciel;
static bool ref_donnee;
static double ref_x;

void mh_qc_set_reference(mh_qc_analyzer *a, const gc_ecef *r)
{
	(void)a;
	refs_qc++;
	ref_donnee = r != nullptr;
	ref_x = r ? r->x : 0;
}

void mh_sky_set_station(mh_sky *a, const double *p)
{
	(void)a;
	assert((p != nullptr) == ref_donnee && (!p || p[0] == ref_x));
	refs_ciel++;
}

/* Le fil au tour suivant : la référence demandée, une seule fois. */
static void prise(target *t, bool attendue, bool has, double x)
{
	static mh_qc_analyzer a;
	static mh_sky ciel;
	refs_qc = refs_ciel = 0;
	assert(prendre_reference(t, &a, &ciel) == attendue);
	assert(refs_qc == attendue && refs_ciel == attendue);
	assert(t->has_ref == has && (!has || t->ref[0] == x));
	assert(!attendue || (ref_donnee == has && ref_x == (has ? x : 0)));
	assert(!prendre_reference(t, &a, &ciel) && refs_qc == attendue);
}

static PGresult *empty(void)
{
	PGresult *r = PQmakeEmptyPGresult(nullptr, PGRES_TUPLES_OK);
	PGresAttDesc a[10] = {0};
	for (int k = 0; k < 10; k++) {
		a[k].name = "col";
		a[k].typid = 25;
		a[k].typlen = -1;
	}
	assert(r && PQsetResultAttrs(r, 10, a));
	return r;
}

static void row(PGresult *r, char *mp, char *origin, char *ref, char *bench)
{
	int i = PQntuples(r);
	char *v[10] = {mp, origin, ref, "2", "3", bench};
	for (int k = 0; k < 10; k++)
		assert(PQsetvalue(r, i, k, v[k], v[k] ? (int)strlen(v[k]) : -1));
}

static void apply(target **list, PGresult *r, size_t add, size_t remove)
{
	starts = joins = 0;
	sync_targets(list, r);
	assert(starts == add && joins == remove);
}

static void changes(void)
{
	target *list = nullptr;
	PGresult *r = empty();
	row(r, "A", "local", "1", "x");
	row(r, "B", "local", nullptr, nullptr);
	row(r, "A", "autre", nullptr, nullptr);
	apply(&list, r, 2, 0);
	assert(list && !strcmp(list->mp, "A") && !strcmp(list->origin, "autre"));
	assert(!list->has_ref && !list->bench && list->next && !strcmp(list->next->mp, "B"));
	target *b = list->next;
	apply(&list, r, 0, 0);
	/* Référence et banc : la même écoute continue, son fil prend la référence au tour suivant. */
	target *fil = list;
	prise(fil, false, false, 0);
	row(r, "A", "autre", "1", nullptr);
	apply(&list, r, 0, 0);
	assert(list == fil && !fil->cancel && fil->next == b && !fil->has_ref);
	prise(fil, true, true, 1);
	row(r, "A", "autre", "4", nullptr);
	apply(&list, r, 0, 0);
	apply(&list, r, 0, 0); /* rien de neuf : la demande en attente n'est pas perdue */
	prise(fil, true, true, 4);
	row(r, "A", "autre", "4", "x");
	apply(&list, r, 0, 0);
	assert(!strcmp(fil->bench, "x"));
	row(r, "A", "autre", "4", "y");
	apply(&list, r, 0, 0);
	assert(!strcmp(fil->bench, "y"));
	prise(fil, false, true, 4);
	row(r, "A", "autre", nullptr, nullptr);
	apply(&list, r, 0, 0);
	assert(list == fil && !fil->cancel && !fil->bench);
	prise(fil, true, false, 0);
	/* Position déjà lue dans le flux : le ciel la garde. */
	row(r, "A", "autre", "4", "y");
	apply(&list, r, 0, 0);
	static mh_qc_analyzer vue = {.has_position = true};
	static mh_sky ciel;
	refs_qc = refs_ciel = 0;
	assert(prendre_reference(fil, &vue, &ciel) && refs_qc == 1 && !refs_ciel && fil->ref[0] == 4);
	/* L'origine change la source : nouvelle écoute, avec la référence relue. */
	row(r, "A", "local", "5", "y");
	apply(&list, r, 1, 1);
	assert(list->has_ref && list->ref[0] == 5 && list->next == b);
	prise(list, false, true, 5);
	row(r, "A", "local", "4", "y");
	apply(&list, r, 0, 0);
	list->done = true;
	apply(&list, r, 1, 1);
	assert(!list->done && list->next == b);
	mh_qc_window w = {.frames = 1, .score = 7, .has_receiver = true};
	memcpy(w.receiver.receiver.s, "xyz", 4);
	w.receiver.receiver.len = 3;
	snap_put("A", &w, mono_ms());
	snap_put("B", &w, mono_ms());
	w.score++;
	snap_put("A", &w, mono_ms());
#ifdef SNAP_BUCKETS
	snap *avant = *snap_slot("A");
	assert(avant);
	int64_t date = avant->date_ms;
	mh_qc_window vide = {0};
	snap_put("A", &vide, date + 1000);
	assert((*snap_slot("A"))->date_ms == date);
	assert((*snap_slot("A"))->score == 8 && !strcmp((*snap_slot("A"))->receiver, "xyz"));
#endif
	PGresult *one = empty();
	row(one, "B", "local", nullptr, nullptr);
	apply(&list, one, 0, 1);
	assert(list == b && !list->next);
#ifdef SNAP_BUCKETS
	assert(!*snap_slot("A") && (*snap_slot("B"))->score == 7);
#endif
	/* L’ancien instantané ne doit pas survivre au démarrage raté du remplaçant. */
	snap_put("A", &w, mono_ms());
	assert(*snap_slot("A"));
	fail_start = true;
	apply(&list, r, 1, 0);
	assert(list == b && !list->next);
	assert(!*snap_slot("A") && (*snap_slot("B"))->score == 7);
	fail_start = false;
	apply(&list, r, 1, 0);
	assert(list->next == b);
	PGresult *none = empty();
	apply(&list, none, 0, 2);
	assert(!list);
#ifdef SNAP_BUCKETS
	assert(!*snap_slot("B"));
#endif
	PQclear(none);
	PQclear(one);
	PQclear(r);
}

/* L'adresse et les identifiants sont propres aux bases distantes. */
static void distance(void)
{
	target *list = nullptr;
	PGresult *r = empty();
	row(r, "D", "remote", "1", "x");
	char *initial[] = {"serveur", "2101", "usager", "essai"};
	char *autre[] = {"deux", "2102", "nouveau", "autre"};
	for (int k = 0; k < 4; k++)
		assert(PQsetvalue(r, 0, 6 + k, initial[k], (int)strlen(initial[k])));
	apply(&list, r, 1, 0);
	/* Les quatre copies de la source suivent deux tableaux, la cible et trois chaînes. */
	target *avant = list;
	for (size_t k = 7; k <= 10; k++) {
		rang = 0;
		panne = k;
		apply(&list, r, 0, 0);
		assert(avertissements == k - 6 && list == avant && !list->cancel);
	}
	rang = panne = avertissements = 0;
	for (int k = 0; k < 4; k++) {
		apply(&list, r, 0, 0);
		assert(PQsetvalue(r, 0, 6 + k, autre[k], (int)strlen(autre[k])));
		apply(&list, r, 1, 1);
	}
	assert(PQsetvalue(r, 0, 2, "6", 1) && PQsetvalue(r, 0, 6, "trois", 5));
	apply(&list, r, 1, 1);
	prise(list, false, true, 6);
	assert(PQsetvalue(r, 0, 2, "7", 1));
	apply(&list, r, 0, 0);
	prise(list, true, true, 7);
	assert(PQsetvalue(r, 0, 9, nullptr, -1));
	apply(&list, r, 1, 1);
	assert(PQsetvalue(r, 0, 9, "", 0));
	apply(&list, r, 1, 1);
	assert(PQsetvalue(r, 0, 6, nullptr, -1));
	apply(&list, r, 0, 1);
	assert(!list && sans_adresse == 1 && !avertissements);
	assert(PQsetvalue(r, 0, 1, "local", 5));
	apply(&list, r, 1, 0);
	assert(PQsetvalue(r, 0, 6, "ignore", 6));
	apply(&list, r, 0, 0);
	PQclear(r);
	r = empty();
	apply(&list, r, 0, 1);
	PQclear(r);
}

static void pannes(void)
{
	PGresult *initial = empty(), *nouveau = empty(), *fin = empty();
	row(initial, "A", "local", "1", "x");
	row(nouveau, "A", "autre", "2", "y");
	row(nouveau, "B", "local", "1", "z");
	target *liste = nullptr;
	apply(&liste, initial, 1, 0);
	target *ancien = liste;
	mh_qc_window w = {.frames = 1, .score = 9};
	snap_put("A", &w, mono_ms());
	/* Deux tableaux et, pour chacune des deux lignes, la cible et trois chaînes. */
	for (size_t i = 1; i <= 10; i++) {
		rang = 0;
		panne = i;
		apply(&liste, nouveau, 0, 0);
		assert(avertissements == i);
		assert(rang >= i && liste == ancien && !liste->next && !liste->cancel);
		assert(!strcmp(liste->bench, "x") && (*snap_slot("A"))->score == 9);
	}
	rang = panne = 0;
	apply(&liste, nouveau, 2, 1);
	assert(rang == 10 && !strcmp(liste->bench, "z") && !strcmp(liste->next->bench, "y"));
	apply(&liste, fin, 0, 2);
	PQclear(initial);
	PQclear(nouveau);
	PQclear(fin);
}

static void sample(int count, bool timing)
{
	target *list = nullptr;
	PGresult *r = empty();
	for (int i = 0; i < count; i++) {
		char key[32];
		snprintf(key, sizeof key, "QC-%d", i);
		row(r, key, "local", "1", nullptr);
	}
	apply(&list, r, (size_t)count, 0);
	mh_qc_window w = {.frames = 1, .score = 42};
	for (target *t = list; t; t = t->next)
		snap_put(t->mp, &w, mono_ms());
	comparisons = 0;
	struct timespec a, b;
	clock_gettime(CLOCK_MONOTONIC, &a);
	apply(&list, r, 0, 0);
	clock_gettime(CLOCK_MONOTONIC, &b);
	printf("%d bases, %zu comparaisons, %.3f ms\n", count, comparisons,
	       1000.0 * (double)(b.tv_sec - a.tv_sec) + 1e-6 * (double)(b.tv_nsec - a.tv_nsec));
	fflush(stdout);
	/* Le temps n'est jamais un critère d'acceptation. */
	if (!timing)
		assert(comparisons < (size_t)count * 40);
	PQclear(r);
	r = empty();
	apply(&list, r, 0, (size_t)count);
	PQclear(r);
}

int main(int argc, char **argv)
{
	changes();
	distance();
	pannes();
	bool timing = argc == 2 && !strcmp(argv[1], "--mesure");
	for (int n = 100; n <= 10000; n *= 10)
		sample(n, timing);
	puts("Suivi QC : synchronisation et instantanés conformes");
	return 0;
}
