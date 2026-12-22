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
	return (mh_vbsc_ctx){
		.enabled = true, .bin_ok = true, .runtime_state = "ready", .stale_after_s = 12 * 3600.0, .live_after_s = 180};
}

/* Trois tuiles telles que vbsd les décide : servie, refusée, sans base. */
#define TROIS                                                                                                    \
	"[{\"tile\":\"A\",\"clat\":45.0,\"clon\":4.0,\"served\":true,\"reason\":\"R2 SERVE\",\"nearest_km\":5.0,"  \
	"\"master\":\"B1\",\"cluster\":[{\"mp\":\"B1\",\"role\":\"master\"},{\"mp\":\"B2\",\"role\":\"aux\"}]},"     \
	"{\"tile\":\"B\",\"clat\":45.1,\"clon\":4.1,\"served\":false,\"reason\":\"R1 404: already covered\","          \
	"\"nearest_km\":3.0,\"master\":null,\"cluster\":[]},"                                                         \
	"{\"tile\":\"C\",\"clat\":46.0,\"clon\":5.0,\"served\":false,\"reason\":\"R1 404: no bases in range\","        \
	"\"nearest_km\":0,\"master\":null,\"cluster\":[]}],"                                                 \
	"\"bases\":[{\"mountpoint\":\"B1\",\"state\":\"active\",\"lat\":45.0,\"lon\":4.05,\"silent_s\":2},"        \
	"{\"mountpoint\":\"B2\",\"state\":\"active\",\"lat\":45.05,\"lon\":3.95,\"silent_s\":3}]"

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

static const json_t *base_de(const json_t *r, const char *mp)
{
	size_t i;
	const json_t *b;
	json_array_foreach(json_object_get(r, "bases"), i, b)
	if (!strcmp(s(b, "mp"), mp))
		return b;
	return nullptr;
}

/* Bases du calcul : dessinées avec leur état ; une station virtuelle sans base active n'est plus couverte. */
static void bases_du_calcul(void)
{
	mh_vbsc_ctx x = ctx();
	json_t *d = doc(
		"{\"computed_at\":\"t\",\"age_s\":60,\"vbsd_feeds\":1,\"tiles\":["
		/* V1 : maître actif, auxiliaire muet : reste station virtuelle. */
		"{\"tile\":\"V1\",\"clat\":45,\"clon\":4,\"served\":true,\"reason\":\"R2\",\"nearest_km\":4,\"master\":\"ACT\","
		"\"cluster\":[{\"mp\":\"ACT\",\"role\":\"master\"},{\"mp\":\"MUE\",\"role\":\"aux\"},"
		"{\"mp\":\"LOIN\",\"role\":\"GATED: too far (40 km)\"}]},"
		/* V2 : maître muet, auxiliaire archivé : plus couverte. */
		"{\"tile\":\"V2\",\"clat\":45.2,\"clon\":4.2,\"served\":true,\"reason\":\"R2\",\"nearest_km\":4,\"master\":\"MUE\","
		"\"cluster\":[{\"mp\":\"MUE\",\"role\":\"master\"},{\"mp\":\"ARC\",\"role\":\"aux\"}]},"
		/* V3 : grappe vide, maître disparu de la table : plus couverte, base « inconnue ». */
		"{\"tile\":\"V3\",\"clat\":45.4,\"clon\":4.4,\"served\":true,\"reason\":\"R2\",\"nearest_km\":4,\"master\":\"PARTIE\","
		"\"cluster\":null},"
		/* V4 : maître en quarantaine, auxiliaire actif par les coordonnées de vbsd. */
		"{\"tile\":\"V4\",\"clat\":45.6,\"clon\":4.6,\"served\":true,\"reason\":\"R2\",\"nearest_km\":4,\"master\":\"QUA\","
		"\"cluster\":[{\"mp\":\"QUA\",\"role\":\"master\"},{\"mp\":\"XYZ\",\"role\":\"aux\"}]},"
		/* N1 : refusée par vbsd, bases muettes : reste « near » (pas de raison ajoutée). */
		"{\"tile\":\"N1\",\"clat\":45.8,\"clon\":4.8,\"served\":false,\"reason\":\"R1 404\",\"nearest_km\":4,\"master\":null,"
		"\"cluster\":[{\"mp\":\"MUE\",\"role\":\"candidate\"}]}],"
		"\"bases\":["
		"{\"mountpoint\":\"ACT\",\"state\":\"active\",\"lat\":45.01,\"lon\":4.01,\"silent_s\":1.5},"
		"{\"mountpoint\":\"MUE\",\"state\":\"active\",\"lat\":45.1,\"lon\":4.1,\"silent_s\":181},"
		"{\"mountpoint\":\"ARC\",\"state\":\"archived\",\"lat\":45.3,\"lon\":4.3,\"silent_s\":5},"
		"{\"mountpoint\":\"QUA\",\"state\":\"quarantine\",\"lat\":45.5,\"lon\":4.5,\"silent_s\":5},"
		"{\"mountpoint\":\"XYZ\",\"state\":\"active\",\"lat\":null,\"lon\":null,\"x_m\":4506586.25,\"y_m\":315131.21,"
		"\"z_m\":4487348.41,\"silent_s\":0},"
		"{\"mountpoint\":\"JAMAIS\",\"state\":\"active\",\"lat\":44,\"lon\":3,\"silent_s\":null},"
		"{\"mountpoint\":\"LOIN\",\"state\":\"active\",\"lat\":44.5,\"lon\":3.5,\"silent_s\":1}]}");
	json_t *r = mh_vbsc_evaluer(d, &x);
	assert(r);
	ok(!strcmp(s(tuile(r, "V1"), "status"), "vbs") && json_is_null(json_object_get(tuile(r, "V1"), "why")),
	   "maître actif, auxiliaire muet : station virtuelle gardée");
	ok(json_array_size(json_object_get(tuile(r, "V1"), "used")) == 2, "bases du calcul : maître et auxiliaire (pas la base écartée)");
	ok(!strcmp(s(tuile(r, "V2"), "status"), "near") && !strcmp(s(tuile(r, "V2"), "why"), "bases_inactive") &&
		   !strcmp(s(tuile(r, "V2"), "engine_status"), "vbs"),
	   "maître muet, auxiliaire archivé : plus couverte (near, bases_inactive), décision de vbsd gardée à côté");
	ok(!strcmp(s(tuile(r, "V3"), "status"), "near") && !strcmp(s(tuile(r, "V3"), "why"), "bases_inactive"),
	   "maître disparu de la table : plus couverte");
	ok(!strcmp(s(tuile(r, "V4"), "status"), "vbs"), "auxiliaire actif : station virtuelle gardée");
	ok(!strcmp(s(tuile(r, "N1"), "status"), "near") && json_is_null(json_object_get(tuile(r, "N1"), "why")) &&
		   !json_object_get(tuile(r, "N1"), "used"),
	   "tuile refusée : rien d'ajouté (aucune base du calcul)");
	ok(!strcmp(s(base_de(r, "ACT"), "state"), "active") && !strcmp(s(base_de(r, "MUE"), "state"), "silent") &&
		   !strcmp(s(base_de(r, "ARC"), "state"), "archived") && !strcmp(s(base_de(r, "QUA"), "state"), "quarantine") &&
		   !strcmp(s(base_de(r, "PARTIE"), "state"), "unknown"),
	   "état de chaque base du calcul (active, muette, archivée, quarantaine, inconnue)");
	ok(json_integer_value(json_object_get(base_de(r, "MUE"), "tiles")) == 2 &&
		   json_integer_value(json_object_get(base_de(r, "PARTIE"), "tiles")) == 1,
	   "nombre de tuiles servies par base");
	ok(!base_de(r, "JAMAIS") && !base_de(r, "LOIN"), "bases qui n'ont servi à aucune tuile : pas dans la liste");
	ok(json_is_null(json_object_get(base_de(r, "PARTIE"), "lat")), "base inconnue : pas de position inventée");
	double la = json_real_value(json_object_get(base_de(r, "XYZ"), "lat")), lo = json_real_value(json_object_get(base_de(r, "XYZ"), "lon"));
	ok(fabs(la - 45.0) < 0.01 && fabs(lo - 4.0) < 0.01, "position tirée des coordonnées de vbsd (ECEF)");
	ok(json_real_value(json_object_get(base_de(r, "ARC"), "lat")) == 45.3, "base archivée : position de la table");
	json_decref(r);
	/* Muette : seuil VBS_LIVE_AFTER_S compris. */
	x.live_after_s = 181;
	r = mh_vbsc_evaluer(d, &x);
	ok(r && !strcmp(s(base_de(r, "MUE"), "state"), "active") && !strcmp(s(tuile(r, "V2"), "status"), "vbs"),
	   "dernière donnée à 181 s, seuil 181 s : active, tuile servie");
	json_decref(r);
	json_decref(d);
}

int main(void)
{
	age_et_moteur();
	bases_du_calcul();
	printf("%s : %d échec(s)\n", echecs ? "ÉCHEC" : "ok", echecs);
	return echecs ? 1 : 0;
}
