/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Position calculée par la Station (src/position_calculee.c, contrat 24) : corps de la Station
 * (champs exacts, valeurs, résultat non retenu sans coordonnée, PRIDE en désaccord jamais
 * appliqué), seuils (rien d'éprouvé sans un fichier complet qui le dit), jugement des voisines.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "position_calculee.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static const char APPLIQUE[] =
	"{\"mountpoint\":\"QVNT\",\"kind\":\"applied\",\"computation_id\":\"calc-1\","
	"\"applied_at_utc\":\"2026-12-28T09:00:00Z\",\"retained\":true,\"point\":\"arp\",\"ref_frame\":\"ETRF2000\","
	"\"ecef_m\":[4231162.779,-332746.923,4745130.681],\"epoch_year\":2026.99,\"observed_day\":\"2026-12-26\","
	"\"duration_h\":24.0,\"sigma_enu_m\":[0.002,0.002,0.005],\"products\":\"rapid\",\"verdict\":\"ok\","
	"\"reasons\":[],\"pride\":{\"status\":\"agreed\",\"reason\":null,\"horizontal_m\":0.003,\"up_m\":0.004},"
	"\"antenna\":{\"igs_type\":\"TRM57971.00\",\"radome\":\"NONE\",\"arp_height_m\":2.043},"
	"\"from_broadcast\":null,\"series\":null,\"software_version\":\"1.0.0\"}";

/* Lit APPLIQUE après y avoir mis `cle` = `valeur` (JSON ; nul : clé retirée). */
static mh_pc_err avec(const char *cle, const char *valeur, const char *cle2, const char *valeur2)
{
	json_t *o = json_loads(APPLIQUE, 0, nullptr);
	const char *c[2] = {cle, cle2}, *x[2] = {valeur, valeur2};
	for (int i = 0; i < 2; i++) {
		if (!c[i])
			continue;
		if (x[i])
			CHECK(json_object_set_new(o, c[i], json_loads(x[i], JSON_DECODE_ANY, nullptr)) == 0);
		else
			CHECK(json_object_del(o, c[i]) == 0);
	}
	char *s = json_dumps(o, JSON_COMPACT);
	json_t *v = nullptr;
	char champ[65];
	mh_pc_err e = mh_pc_lire(s, strlen(s), "QVNT", &v, champ);
	free(s);
	json_decref(v);
	json_decref(o);
	return e;
}

static void corps(void)
{
	json_t *v = nullptr;
	char champ[65];
	CHECK(mh_pc_lire(APPLIQUE, strlen(APPLIQUE), "QVNT", &v, champ) == MH_PC_OK && v);
	json_decref(v);
	CHECK(mh_pc_lire(APPLIQUE, strlen(APPLIQUE), "AUTRE", &v, champ) == MH_PC_E_IDENTITE && !v);
	CHECK(mh_pc_lire("{", 1, "QVNT", &v, champ) == MH_PC_E_JSON);
	CHECK(mh_pc_lire("[]", 2, "QVNT", &v, champ) == MH_PC_E_JSON);
	CHECK(mh_pc_lire(APPLIQUE, MH_PC_CORPS_MAX + 1, "QVNT", &v, champ) == MH_PC_E_TROP_GROS);
	CHECK(avec("extra", "1", nullptr, nullptr) == MH_PC_E_CHAMPS);
	CHECK(avec("series", nullptr, nullptr, nullptr) == MH_PC_E_CHAMPS);
	CHECK(avec("duration_h", "11", nullptr, nullptr) == MH_PC_E_VALEUR);
	CHECK(avec("kind", "\"autre\"", nullptr, nullptr) == MH_PC_E_VALEUR);
	/* « applied » retenu seulement, et jamais avec PRIDE en désaccord. */
	CHECK(avec("retained", "false", "ecef_m", "null") == MH_PC_E_VALEUR);
	CHECK(avec("pride", "{\"status\":\"disagreed\",\"reason\":null,\"horizontal_m\":0.2,\"up_m\":0.1}", nullptr,
		   nullptr) == MH_PC_E_VALEUR);
	CHECK(avec("applied_at_utc", "null", nullptr, nullptr) == MH_PC_E_VALEUR);
	CHECK(avec("ecef_m", "[1,2,3]", nullptr, nullptr) == MH_PC_E_VALEUR);
	CHECK(avec("observed_day", "\"2026-02-30\"", nullptr, nullptr) == MH_PC_E_VALEUR);
	CHECK(avec("ref_frame", "\"WGS84\"", nullptr, nullptr) == MH_PC_E_VALEUR);
	/* Surveillance : non retenu, aucune coordonnée acceptée. */
	json_t *o = json_loads(APPLIQUE, 0, nullptr);
	json_object_set_new(o, "kind", json_string("monitoring"));
	json_object_set_new(o, "applied_at_utc", json_null());
	json_object_set_new(o, "retained", json_false());
	char *s = json_dumps(o, JSON_COMPACT);
	CHECK(mh_pc_lire(s, strlen(s), "QVNT", &v, champ) == MH_PC_E_VALEUR && !strcmp(champ, "ecef_m"));
	free(s);
	json_object_set_new(o, "ecef_m", json_null());
	json_object_set_new(o, "sigma_enu_m", json_null());
	json_object_set_new(o, "verdict", json_string("refuse"));
	json_object_set_new(o, "series", json_pack("{s:i,s:s}", "days", 7, "state", "moved_suspected"));
	s = json_dumps(o, JSON_COMPACT);
	CHECK(mh_pc_lire(s, strlen(s), "QVNT", &v, champ) == MH_PC_OK);
	free(s);
	json_decref(v);
	json_decref(o);
	CHECK(!strcmp(mh_pc_code(MH_PC_E_CHAMPS), "payload_fields") && mh_pc_statut(MH_PC_E_CHAMPS) == 422);
}

static mh_pc_seuils lus(const char *s)
{
	json_t *v = s ? json_loads(s, 0, nullptr) : nullptr;
	mh_pc_seuils r = mh_pc_seuils_lire(v);
	json_decref(v);
	return r;
}

static void seuils_et_jugement(void)
{
	mh_pc_seuils s = lus(nullptr);
	CHECK(!s.eprouve && !s.mouvement_eprouve && s.voisines_min == 2);
	/* Incomplet : « eprouve » ne suffit pas. */
	CHECK(!lus("{\"version\":1,\"eprouve\":true}").eprouve);
	CHECK(!lus("{\"version\":2,\"eprouve\":true,\"voisines\":{\"jusqu_a_km\":30,\"mm\":[10,20],\"voisines_min\":2}}").eprouve);
	s = lus("{\"version\":1,\"eprouve\":false,\"voisines\":{\"jusqu_a_km\":30,\"mm\":[10,20],\"voisines_min\":2}}");
	CHECK(!s.eprouve && fabs(s.plan_m - 0.010) < 1e-9 && fabs(s.haut_m - 0.020) < 1e-9);
	double p[3] = {0.002, 0.004, 0.003}, h[3] = {0.001, -0.002, 0.003}, mp, mh;
	CHECK(mh_pc_juger(&s, p, h, 3, &mp, &mh) == MH_PC_MESURE && fabs(mp - 0.003) < 1e-9);
	s = lus("{\"version\":1,\"eprouve\":true,\"voisines\":{\"jusqu_a_km\":30,\"mm\":[10,20],\"voisines_min\":2}}");
	CHECK(s.eprouve && !s.mouvement_eprouve);
	CHECK(mh_pc_juger(&s, p, h, 3, &mp, &mh) == MH_PC_ACCORD);
	/* Une seule voisine ne décide pas. */
	CHECK(mh_pc_juger(&s, p, h, 1, &mp, &mh) == MH_PC_MESURE);
	double loin[2] = {0.10, 0.11}, zero[2] = {0, 0};
	CHECK(mh_pc_juger(&s, loin, zero, 2, &mp, &mh) == MH_PC_DESACCORD);
	double partage[2] = {0.001, 0.10};
	CHECK(mh_pc_juger(&s, partage, zero, 2, &mp, &mh) == MH_PC_MESURE);
}

int main(void)
{
	corps();
	seuils_et_jugement();
	printf("test_position_calculee : %d vérifications, %d échec(s)\n", checks, failures);
	return failures != 0;
}
