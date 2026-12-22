/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Ginan observé, partie pure (src/ginan_observe_pur.c) : classement, divergence, causes, âges les
 * plus récents. Critères C2 à C6 de docs/hub-c/ssr-observe-criteres.md pour la logique ; le bout
 * en bout est essayé par tools/essai_ginan_observe.py. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ginan_observe.h"

static int n_ok, n_ko;

static void verifier(bool c, const char *quoi)
{
	if (c) {
		n_ok++;
	} else {
		n_ko++;
		printf("ÉCHEC %s\n", quoi);
	}
}

static void classer(void)
{
	verifier(mh_gobs_classer(false, 10, 10) == MH_GOBS_ABSENT, "non connecté : absent");
	verifier(mh_gobs_classer(true, 0, 0) == MH_GOBS_MUET, "connecté sans message SSR : muet");
	verifier(mh_gobs_classer(true, 4, 0) == MH_GOBS_PERIME, "messages SSR, aucun exploitable : périmé");
	verifier(mh_gobs_classer(true, 4, 1) == MH_GOBS_PUBLIE, "un exploitable : publie");
	verifier(!strcmp(mh_gobs_nom(MH_GOBS_ABSENT), "absent") && !strcmp(mh_gobs_nom(MH_GOBS_MUET), "muet") &&
			 !strcmp(mh_gobs_nom(MH_GOBS_PERIME), "perime") && !strcmp(mh_gobs_nom(MH_GOBS_PUBLIE), "publie"),
		 "noms des états");
}

static void divergence(void)
{
	char c[256];
	verifier(mh_gobs_divergence(true, MH_GOBS_PUBLIE, "", c, sizeof c) == nullptr && !c[0], "C2 : demandé et publie : concordent");
	const char *k = mh_gobs_divergence(true, MH_GOBS_ABSENT, "point de montage GINAN0 non servi", c, sizeof c);
	verifier(k && !strcmp(k, "demande_absent") && strstr(c, "absent") && strstr(c, "GINAN0 non servi"),
		 "C3 : demandé et absent : divergence avec la cause du client");
	k = mh_gobs_divergence(true, MH_GOBS_PERIME, "horloge la plus récente 200.0 s", c, sizeof c);
	verifier(k && !strcmp(k, "demande_perime") && strstr(c, "200.0 s"), "C4 : demandé et périmé : divergence disant l'âge");
	k = mh_gobs_divergence(true, MH_GOBS_MUET, "aucun message", c, sizeof c);
	verifier(k && !strcmp(k, "demande_muet"), "demandé et muet : divergence");
	k = mh_gobs_divergence(false, MH_GOBS_PUBLIE, "", c, sizeof c);
	verifier(k && !strcmp(k, "non_demande_publie") && !strcmp(c, "flux publié alors que Ginan est désactivé"),
		 "C5 : non demandé et publie : « flux publié alors que Ginan est désactivé »");
	verifier(mh_gobs_divergence(false, MH_GOBS_ABSENT, "refusé", c, sizeof c) == nullptr, "C6 : non demandé et absent : concordent");
	k = mh_gobs_divergence(false, MH_GOBS_PERIME, "x", c, sizeof c);
	verifier(k && !strcmp(k, "non_demande_perime"), "non demandé et périmé : divergence");
	k = mh_gobs_divergence(false, MH_GOBS_MUET, "x", c, sizeof c);
	verifier(k && !strcmp(k, "non_demande_muet"), "non demandé et muet : divergence");
	k = mh_gobs_divergence(true, MH_GOBS_ABSENT, nullptr, c, sizeof c);
	verifier(k && strstr(c, "cause inconnue"), "cause absente : « cause inconnue »");
	char petit[8];
	k = mh_gobs_divergence(true, MH_GOBS_ABSENT, "une cause bien plus longue que le tampon", petit, sizeof petit);
	verifier(k && strlen(petit) < sizeof petit, "tampon court : cause tronquée, terminée");
}

static void causes(void)
{
	char c[256];
	mh_gobs_cause(MH_GOBS_MUET, 1234, 0, NAN, NAN, 120, 60, 15, c, sizeof c);
	verifier(!strcmp(c, "aucun message SSR reçu en 15 s (1234 octets lus)"), "cause muet");
	mh_gobs_cause(MH_GOBS_PERIME, 0, 36, 300.04, 200.0, 120, 60, 15, c, sizeof c);
	verifier(strstr(c, "36 messages SSR") && strstr(c, "orbite la plus récente 300.0 s") && strstr(c, "horloge la plus récente 200.0 s") &&
			 strstr(c, "seuils 120 s et 60 s"),
		 "cause périmé : âges et seuils");
	mh_gobs_cause(MH_GOBS_PERIME, 0, 3, NAN, 200.0, 120, 60, 15, c, sizeof c);
	verifier(strstr(c, "orbite la plus récente aucune") != nullptr, "cause périmé sans orbite");
	mh_gobs_cause(MH_GOBS_PUBLIE, 0, 3, 1, 1, 120, 60, 15, c, sizeof c);
	verifier(!c[0], "publie : pas de cause");
}

static void plus_recent(void)
{
	ge_ssr_options o;
	ge_ssr_options_default(&o);
	ge_ssr_store st;
	ge_ssr_store_init(&st, &o);
	ge_epoch now = ge_epoch_from_gps(2400, 345600.0);
	double ao, ah;
	mh_gobs_plus_recent(&st, now, &ao, &ah);
	verifier(isnan(ao) && isnan(ah), "magasin vide : aucune");
	st.sats = calloc(3, sizeof *st.sats);
	if (!st.sats) {
		verifier(false, "mémoire");
		return;
	}
	st.n_sats = st.cap_sats = 3;
	double ages_o[3] = {30, 7.5, 90}, ages_h[3] = {12, 50, 3.25};
	for (size_t i = 0; i < 3; i++) {
		st.sats[i].sat = (gc_sat){.sys = GC_GPS, .prn = (uint8_t)(i + 1)};
		st.sats[i].orbit.has = i != 2;
		st.sats[i].orbit.s.epoch = ge_epoch_add_secs(now, -ages_o[i]);
		st.sats[i].clock.has = true;
		st.sats[i].clock.s.epoch = ge_epoch_add_secs(now, -ages_h[i]);
	}
	mh_gobs_plus_recent(&st, now, &ao, &ah);
	verifier(fabs(ao - 7.5) < 1e-9 && fabs(ah - 3.25) < 1e-9, "plus récentes : orbite 7,5 s (sat. 3 sans orbite ignoré), horloge 3,25 s");
	ge_ssr_store_free(&st);
}

int main(void)
{
	classer();
	divergence();
	causes();
	plus_recent();
	printf("test_ginan_observe : %d contrôles, %d échec(s)\n", n_ok + n_ko, n_ko);
	return n_ko ? 1 : 0;
}
