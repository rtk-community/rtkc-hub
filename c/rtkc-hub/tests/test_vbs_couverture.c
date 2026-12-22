/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Lecture honnête de la carte de couverture VBS (src/vbs_couverture.c), sans base ni réseau. */
#include "vbs_couverture.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static int echecs;

static void ok(bool c, const char *quoi)
{
	printf("%s %s\n", c ? "ok   " : "ÉCHEC", quoi);
	if (!c)
		echecs++;
}

static const char *s(const json_t *o, const char *k)
{
	const char *v = json_string_value(json_object_get(o, k));
	return v ? v : "(rien)";
}

static json_t *doc(const char *texte)
{
	json_error_t e;
	json_t *d = json_loads(texte, 0, &e);
	if (!d)
		fprintf(stderr, "JSON d'essai illisible : %s\n", e.text);
	assert(d);
	return d;
}

static const json_t *tuile(const json_t *r, const char *id)
{
	size_t i;
	const json_t *t;
	json_array_foreach(json_object_get(r, "tiles"), i, t)
	if (!strcmp(s(t, "tile"), id))
		return t;
	return nullptr;
}

static mh_vbsc_ctx ctx(void)
{
	return (mh_vbsc_ctx){.enabled = true, .bin_ok = true, .runtime_state = "ready", .stale_after_s = 12 * 3600.0};
}

/* Trois tuiles telles que vbsd les décide : servie, refusée, sans base. */
#define TROIS                                                                                                    \
	"[{\"tile\":\"A\",\"clat\":45.0,\"clon\":4.0,\"served\":true,\"reason\":\"R2 SERVE\",\"nearest_km\":5.0,"  \
	"\"master\":\"B1\",\"cluster\":[{\"mp\":\"B1\",\"role\":\"master\"},{\"mp\":\"B2\",\"role\":\"aux\"}]},"     \
	"{\"tile\":\"B\",\"clat\":45.1,\"clon\":4.1,\"served\":false,\"reason\":\"R1 404: already covered\","          \
	"\"nearest_km\":3.0,\"master\":null,\"cluster\":[]},"                                                         \
	"{\"tile\":\"C\",\"clat\":46.0,\"clon\":5.0,\"served\":false,\"reason\":\"R1 404: no bases in range\","        \
	"\"nearest_km\":0,\"master\":null,\"cluster\":[]}]"

static void age_et_moteur(void)
{
	mh_vbsc_ctx x = ctx();
	/* Calcul récent, vbsd en marche : rien de périmé, statuts de vbsd gardés. */
	json_t *d = doc("{\"computed_at\":\"2026-12-22T08:00:00+00:00\",\"age_s\":600.4,\"vbsd_feeds\":0,\"tiles\":" TROIS "}");
	json_t *r = mh_vbsc_evaluer(d, &x);
	assert(r);
	ok(!strcmp(s(r, "computed_at"), "2026-12-22T08:00:00+00:00"), "date du calcul rendue telle quelle");
	ok(json_real_value(json_object_get(r, "age_s")) == 600.0, "âge arrondi à la seconde");
	ok(json_is_false(json_object_get(r, "stale")) && json_is_false(json_object_get(r, "historical")),
	   "calcul de 10 min : ni périmé ni ancien");
	ok(!strcmp(s(r, "engine"), "running"), "rapport du moteur « ready » : vbsd en marche");
	ok(!strcmp(s(tuile(r, "A"), "status"), "vbs") && !strcmp(s(tuile(r, "B"), "status"), "near") &&
		   !strcmp(s(tuile(r, "C"), "status"), "out"),
	   "statuts de vbsd gardés (servie, refusée, sans base)");
	ok(json_integer_value(json_object_get(json_object_get(r, "counts"), "vbs")) == 1 &&
		   json_integer_value(json_object_get(json_object_get(r, "counts"), "out")) == 1,
	   "comptes par statut");
	json_decref(r);
	json_decref(d);

	/* Presque un mois (cas réel constaté) : périmé et montré comme ancien calcul. */
	d = doc("{\"computed_at\":\"2026-11-23T08:00:00+00:00\",\"age_s\":2505600,\"vbsd_feeds\":3,\"tiles\":" TROIS "}");
	r = mh_vbsc_evaluer(d, &x);
	assert(r);
	ok(json_is_true(json_object_get(r, "stale")) && json_is_true(json_object_get(r, "historical")),
	   "calcul de 29 jours : périmé, ancien calcul");
	ok(json_real_value(json_object_get(r, "stale_after_s")) == 43200.0, "seuil rendu (12 h par défaut)");
	json_decref(r);

	/* Seuil juste atteint : pas encore périmé ; juste dépassé : périmé. */
	json_object_set_new(d, "age_s", json_real(43200.0));
	r = mh_vbsc_evaluer(d, &x);
	ok(r && json_is_false(json_object_get(r, "stale")), "âge égal au seuil : pas encore périmé");
	json_decref(r);
	json_object_set_new(d, "age_s", json_real(43201.0));
	r = mh_vbsc_evaluer(d, &x);
	ok(r && json_is_true(json_object_get(r, "stale")), "une seconde de plus : périmé");
	json_decref(r);

	/* vbsd absent : calcul récent, mais ancien calcul (pas le service actuel). */
	json_object_set_new(d, "age_s", json_real(60.0));
	x.bin_ok = false;
	r = mh_vbsc_evaluer(d, &x);
	ok(r && !strcmp(s(r, "engine"), "missing") && json_is_true(json_object_get(r, "historical")) &&
		   json_is_false(json_object_get(r, "stale")),
	   "vbsd absent : « missing », ancien calcul même récent");
	json_decref(r);
	/* VBS éteint : passe avant l'absence du programme. */
	x.enabled = false;
	r = mh_vbsc_evaluer(d, &x);
	ok(r && !strcmp(s(r, "engine"), "disabled") && json_is_true(json_object_get(r, "historical")),
	   "VBS éteint : « disabled », ancien calcul");
	json_decref(r);
	/* Programme là, aucun rapport, aucun flux : pas vu en marche (pas « arrêté » : on ne le sait pas). */
	x = ctx();
	x.runtime_state = "unknown";
	json_object_set_new(d, "vbsd_feeds", json_integer(0));
	r = mh_vbsc_evaluer(d, &x);
	ok(r && !strcmp(s(r, "engine"), "not_observed") && json_is_false(json_object_get(r, "historical")),
	   "ni rapport ni flux : « not_observed », calcul récent gardé");
	json_decref(r);
	/* Rapport périmé mais flux tirés : en marche (le caster le voit). */
	x.runtime_state = "stale";
	json_object_set_new(d, "vbsd_feeds", json_integer(2));
	r = mh_vbsc_evaluer(d, &x);
	ok(r && !strcmp(s(r, "engine"), "running"), "flux tirés : en marche malgré un rapport périmé");
	json_decref(r);
	json_decref(d);

	/* Aucun calcul : ni date ni âge, rien de périmé, aucune tuile. */
	x = ctx();
	d = doc("{\"computed_at\":null,\"age_s\":null,\"vbsd_feeds\":0,\"tiles\":[]}");
	r = mh_vbsc_evaluer(d, &x);
	ok(r && json_is_null(json_object_get(r, "computed_at")) && json_is_null(json_object_get(r, "age_s")) &&
		   json_is_false(json_object_get(r, "stale")) && json_array_size(json_object_get(r, "tiles")) == 0,
	   "aucun calcul : date et âge nuls, rien de périmé");
	json_decref(r);
	json_decref(d);

	/* Entrée abîmée (types inattendus) : pas de plantage, valeurs prudentes. */
	d = doc("{\"computed_at\":5,\"age_s\":\"x\",\"vbsd_feeds\":\"3\",\"tiles\":[{\"tile\":7},{}]}");
	x.runtime_state = nullptr;
	r = mh_vbsc_evaluer(d, &x);
	ok(r && json_is_null(json_object_get(r, "computed_at")) && json_is_null(json_object_get(r, "age_s")) &&
		   !strcmp(s(r, "engine"), "not_observed") && json_array_size(json_object_get(r, "tiles")) == 2,
	   "entrée abîmée : rien d'inventé");
	json_decref(r);
	json_decref(d);
	/* Âge négatif (horloges) : ramené à 0. */
	d = doc("{\"computed_at\":\"x\",\"age_s\":-5,\"tiles\":[]}");
	r = mh_vbsc_evaluer(d, &x);
	ok(r && json_real_value(json_object_get(r, "age_s")) == 0.0, "âge négatif ramené à 0");
	json_decref(r);
	json_decref(d);
}

int main(void)
{
	age_et_moteur();
	printf("%s : %d échec(s)\n", echecs ? "ÉCHEC" : "ok", echecs);
	return echecs ? 1 : 0;
}
