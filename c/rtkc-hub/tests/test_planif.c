/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Actions de l'agent hôte planifiées dans une fenêtre de maintenance (src/planif.c, propre au hub
 * C) : désactivé par défaut, désactiver efface, une action par sorte, fenêtre à venir, signature
 * exigée pour hub-update (à la planification et à la transmission), transmission pendant la
 * fenêtre seulement et une seule à la fois, abandon des fenêtres passées. Les routes et le relevé
 * de l'agent sont essayés de bout en bout par tools/essai_planif.py.
 */
#include <stdio.h>
#include <string.h>

#include "planif.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

#define T0 1796385600 /* 2026-12-04T12:00:00Z */
#define DECL(id, debut, fin)                                                                                        \
	"{\"id\": \"" id "\", \"declaree_utc\": \"2026-12-04T12:00:00Z\", \"debut_utc\": \"" debut "\", \"fin_utc\": \"" \
	fin "\", \"type\": \"autre\", \"portee\": \"deux\", \"motif\": \"mise à jour\", \"par\": \"backoffice\"}\n"
#define FA "f-1796386200-aaaa" /* 12:10 à 12:40 */
#define FB "f-1796389800-bbbb" /* 13:10 à 13:40 */
#define FC "f-1796393400-cccc" /* 14:10 à 14:40, annulée à 12:05 */

static const char FICHIER[] = DECL(FA, "2026-12-04T12:10:00Z", "2026-12-04T12:40:00Z")
    DECL(FB, "2026-12-04T13:10:00Z", "2026-12-04T13:40:00Z")
	DECL(FC, "2026-12-04T14:10:00Z", "2026-12-04T14:40:00Z") "{\"id\": \"" FC
								  "\", \"annulee_utc\": \"2026-12-04T12:05:00Z\", "
								  "\"par\": \"backoffice\"}\n";

static const char *ajouter(json_t **s, const mh_fenetres *l, const char *action, const char *fen, int64_t t, bool sig,
			   const char *id)
{
	json_t *n = nullptr;
	const char *r = mh_planif_ajouter(*s, action, strlen(action), fen, strlen(fen), l, t, sig, 3,
					  "2026-12-04T12:00:00Z", id, &n);
	if (!r) {
		CHECK(n != nullptr);
		json_decref(*s);
		*s = n;
	} else {
		CHECK(n == nullptr);
	}
	return r;
}

static size_t nb(const json_t *s)
{
	return json_array_size(json_object_get(s, "planned"));
}

int main(void)
{
	mh_fenetres l = {0};
	CHECK(mh_fen_analyser(FICHIER, strlen(FICHIER), &l) == 0 && l.n == 3);

	CHECK(mh_planif_action_connue("prune", 5) && mh_planif_action_connue("reboot", 6) &&
	      mh_planif_action_connue("hub-update", 10));
	CHECK(!mh_planif_action_connue("upgrade", 7) && !mh_planif_action_connue("prune2", 6) &&
	      !mh_planif_action_connue("prun", 4) && !mh_planif_action_connue("", 0));
	json_t *u = json_loads("{\"hub_signature\": \"valid\"}", 0, nullptr);
	CHECK(mh_planif_signature_ok(u));
	json_decref(u);
	u = json_loads("{\"hub_signature\": \"VALID\", \"hub_behind\": 3}", 0, nullptr);
	CHECK(!mh_planif_signature_ok(u) && !mh_planif_signature_ok(nullptr));
	json_decref(u);

	/* Désactivé par défaut : rien ne se planifie, rien ne se transmet. */
	json_t *s = nullptr;
	CHECK(!mh_planif_active(s));
	CHECK(ajouter(&s, &l, "prune", FA, T0, true, "p-00000001") != nullptr);
	json_t *liv, *ab, *n;
	json_t *force = json_loads("{\"enabled\": false, \"planned\": [{\"id\": \"p-1\", \"action\": \"prune\", "
				   "\"window\": \"" FA "\"}]}",
				   0, nullptr);
	CHECK(mh_planif_echeances(force, &l, T0 + 900, true, false, &liv, &ab, &n) == 0 && !liv && !ab && !n);
	json_decref(force);

	/* Activation. */
	CHECK(mh_planif_regler(s, true, 3, "2026-12-04T12:00:00Z", &n) == 0);
	json_decref(s);
	s = n;
	CHECK(mh_planif_active(s) && json_integer_value(json_object_get(s, "changed_by")) == 3);

	/* Refus. */
	CHECK(ajouter(&s, &l, "upgrade", FA, T0, true, "p-1") != nullptr);
	CHECK(ajouter(&s, &l, "prune", "f-1", T0, true, "p-1") != nullptr);
	CHECK(ajouter(&s, &l, "prune", "f-1796386200-ffff", T0, true, "p-1") != nullptr); /* inconnue */
	CHECK(ajouter(&s, &l, "prune", FC, T0, true, "p-1") != nullptr);                  /* annulée */
	CHECK(ajouter(&s, &l, "prune", FA, T0 + 600, true, "p-1") != nullptr);            /* commencée */
	CHECK(ajouter(&s, &l, "prune", FA, T0 + 3000, true, "p-1") != nullptr);           /* finie */
	const char *r = ajouter(&s, &l, "hub-update", FA, T0, false, "p-1");
	CHECK(r && strstr(r, "signature"));
	CHECK(nb(s) == 0);

	/* Planification. */
	CHECK(ajouter(&s, &l, "hub-update", FA, T0, true, "p-0000000a") == nullptr);
	CHECK(ajouter(&s, &l, "reboot", FA, T0, true, "p-0000000b") == nullptr);
	CHECK(ajouter(&s, &l, "prune", FB, T0, true, "p-0000000c") == nullptr);
	CHECK(ajouter(&s, &l, "prune", FB, T0, true, "p-0000000d") != nullptr); /* une par sorte */
	CHECK(nb(s) == 3);

	/* Avant la fenêtre : rien. */
	CHECK(mh_planif_echeances(s, &l, T0 + 300, true, false, &liv, &ab, &n) == 0 && !liv && !ab && !n);
	/* Pendant : signature perdue entre-temps, hub-update gardé ; reboot transmis à sa place. */
	CHECK(mh_planif_echeances(s, &l, T0 + 900, false, false, &liv, &ab, &n) == 0);
	CHECK(liv && !strcmp(json_string_value(json_object_get(liv, "action")), "reboot") && !ab && n && nb(n) == 2);
	json_decref(liv);
	json_decref(n);
	/* Demande déjà en attente chez l'agent : rien de plus. */
	CHECK(mh_planif_echeances(s, &l, T0 + 900, true, true, &liv, &ab, &n) == 0 && !liv && !ab && !n);
	/* Signature vérifiée : la première de la fenêtre, une seule à la fois. */
	CHECK(mh_planif_echeances(s, &l, T0 + 900, true, false, &liv, &ab, &n) == 0);
	CHECK(liv && !strcmp(json_string_value(json_object_get(liv, "id")), "p-0000000a") && n && nb(n) == 2);
	json_decref(liv);
	json_decref(s);
	s = n;
	CHECK(mh_planif_echeances(s, &l, T0 + 900, true, false, &liv, &ab, &n) == 0);
	CHECK(liv && !strcmp(json_string_value(json_object_get(liv, "action")), "reboot") && n && nb(n) == 1);
	json_decref(liv);
	json_decref(n);
	/* Fenêtre A passée sans transmission : reboot abandonné ; prune (fenêtre B) gardé. */
	CHECK(mh_planif_echeances(s, &l, T0 + 2500, true, true, &liv, &ab, &n) == 0);
	CHECK(!liv && ab && json_array_size(ab) == 1 && n && nb(n) == 1);
	CHECK(!strcmp(json_string_value(json_object_get(json_array_get(json_object_get(n, "planned"), 0), "action")),
		      "prune"));
	json_decref(ab);
	json_decref(n);
	/* Fenêtre disparue du fichier : abandon. */
	mh_fenetres vide = {0};
	CHECK(mh_planif_echeances(s, &vide, T0, true, false, &liv, &ab, &n) == 0);
	CHECK(!liv && ab && json_array_size(ab) == 2 && n && nb(n) == 0);
	json_decref(ab);
	json_decref(n);

	/* Retrait. */
	CHECK(mh_planif_retirer(s, "p-inconnu", 9, &n) == 0 && !n);
	CHECK(mh_planif_retirer(s, "p-0000000b", 10, &n) == 0 && n && nb(n) == 1);
	json_decref(s);
	s = n;

	/* Désactiver efface les actions planifiées ; réactiver ne les fait pas revenir. */
	int e = mh_planif_regler(s, false, 4, "2026-12-04T12:01:00Z", &n);
	CHECK(e == 1 && n && !mh_planif_active(n) && nb(n) == 0);
	json_decref(s);
	s = n;
	CHECK(mh_planif_regler(s, true, 4, "2026-12-04T12:02:00Z", &n) == 0 && nb(n) == 0);
	json_decref(n);
	json_decref(s);
	mh_fenetres_free(&l);

	printf("test_planif : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
