/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Surveillance des bases, « ne peut pas juger » (src/watch.c : mh_diagnose_c, propre au hub C) :
 *  - réglage éteint : même verdict, même confiance et même résumé, octet pour octet, que
 *    mh_diagnose, sur une grille d'indices qui passe par toutes les règles ;
 *  - réglage allumé : seuls les « ok » changent ; un « ok » sans assez de positions devient
 *    « uncertain », confiance 0, avec la raison (aucune position, 1 ou 2 solutions, médiane et part
 *    des solutions en désaccord dans un sens ou dans l'autre) ; un « ok » appuyé par 3 solutions
 *    cohérentes reste « ok », identique ;
 *  - bornes exactes des deux seuils (3 solutions, 80 %), qui sont ceux de mh_diagnose ;
 *  - lecture du réglage : absent, illisible ou d'un autre type = éteint.
 * Lancé par make watch-incertain-check (ASan/UBSan) et make watch-incertain-valgrind.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "watch.h"

static int failures, checks;

#define CHECK(cond)                                                                        \
	do {                                                                               \
		checks++;                                                                  \
		if (!(cond)) {                                                             \
			failures++;                                                        \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond); \
		}                                                                          \
	} while (0)

static const mh_watch_config CFG = {.enabled = true, .move_warn_m = 0.05, .move_crit_m = 0.20, .sustain_min = 10};

static mh_optf f(double v)
{
	return (mh_optf){true, v};
}

/* Indices d'une base au flux régulier : 20 satellites, rien d'anormal, aucune position. */
static mh_evidence regulier(void)
{
	return (mh_evidence){.pos_source = "", .sats = f(20.0), .sats_24h = f(21.0), .silent_s = f(2.0),
			     .latency_ms = f(80.0), .latency_ms_24h = f(75.0), .crc_ratio = f(0.0),
			     .epoch_gap_ratio = f(0.0), .state = "active", .origin = "local"};
}

static mh_evidence avec_position(const char *source, int64_t n, double dh, double du, double off)
{
	mh_evidence e = regulier();
	e.pos_source = source;
	e.ppp_n = n;
	e.ppp_dh_med = f(dh);
	e.ppp_du_med = f(du);
	e.ppp_off_ratio = f(off);
	return e;
}

/* Diagnostic avec le réglage `incertain` ; résumé terminé par un octet nul dans `txt`. */
static mh_verdict diag(const mh_evidence *e, bool incertain, double *conf, char *txt, size_t cap)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	*conf = -1.0;
	mh_verdict v = mh_diagnose_c(e, &CFG, 600.0, incertain, conf, &b);
	CHECK(!mh_buf_failed(&b) && b.len < cap);
	txt[0] = 0;
	if (b.data && b.len < cap) {
		memcpy(txt, b.data, b.len);
		txt[b.len] = 0;
	}
	mh_buf_free(&b);
	return v;
}

/* Vrai si mh_diagnose_c(incertain) rend exactement ce que rend mh_diagnose. */
static bool identique(const mh_evidence *e, bool incertain)
{
	mh_buf a, b;
	mh_buf_init(&a, 0);
	mh_buf_init(&b, 0);
	double ca = -1.0, cb = -2.0;
	mh_verdict va = mh_diagnose(e, &CFG, 600.0, &ca, &a);
	mh_verdict vb = mh_diagnose_c(e, &CFG, 600.0, incertain, &cb, &b);
	bool ok = va == vb && memcmp(&ca, &cb, sizeof ca) == 0 && a.len == b.len && !mh_buf_failed(&a) &&
		  !mh_buf_failed(&b) && (a.len == 0 || memcmp(a.data, b.data, a.len) == 0);
	mh_buf_free(&a);
	mh_buf_free(&b);
	return ok;
}

/* Grille : chaque règle de mh_diagnose, et les cas « ok » que le réglage change. */
static size_t grille(mh_evidence *g, size_t cap)
{
	size_t n = 0;
	static const char *const SRC[3] = {"ppp", "rtk", "réseau"};
	static const int64_t N[6] = {0, 1, 2, 3, 4, 40};
	static const double DH[5] = {0.0, 0.004, 0.05, 0.051, 0.9};
	static const double DU[4] = {0.0, -0.03, 0.06, -0.5};
	static const double OFF[6] = {0.0, 0.3, 0.5, 0.79, 0.8, 1.0};
	for (size_t s = 0; s < 3; s++)
		for (size_t i = 0; i < 6; i++)
			for (size_t j = 0; j < 5; j++)
				for (size_t k = 0; k < 4; k++)
					for (size_t l = 0; l < 6 && n < cap; l++)
						g[n++] = avec_position(N[i] ? SRC[s] : "", N[i], DH[j], DU[k], OFF[l]);
	mh_evidence e = regulier(); /* muette */
	e.silent_s = f(7200.0);
	g[n++] = e;
	e = regulier(); /* position déclarée (1005) loin de la référence */
	e.pos1005_dev_m = f(3.0);
	g[n++] = e;
	e = regulier(); /* accès internet */
	e.reconnects_1h = 6;
	e.latency_ms = f(2500.0);
	g[n++] = e;
	e = regulier(); /* équipement */
	e.crc_ratio = f(0.04);
	g[n++] = e;
	e = regulier(); /* satellites en baisse */
	e.sats = f(6.0);
	g[n++] = e;
	g[n++] = (mh_evidence){.pos_source = "", .state = "active", .origin = "proxy"}; /* aucun indice */
	return n;
}

int main(void)
{
	static mh_evidence g[3 * 6 * 5 * 4 * 6 + 8];
	size_t n = grille(g, sizeof g / sizeof g[0] - 8);
	char t[512];
	double conf;

	/* Un redémarrage du Hub ou de la Station peut aussi rompre la liaison. */
	mh_buf message;
	mh_buf_init(&message, 0);
	mh_evidence lien = regulier();
	lien.reconnects_1h = 3;
	CHECK(mh_diagnose_publie(&lien, &CFG, 600.0, false, &conf, &message) == MH_V_OK);
	mh_buf_reset(&message);
	lien.reconnects_1h = 4;
	CHECK(mh_diagnose_publie(&lien, &CFG, 600.0, false, &conf, &message) == MH_V_NETWORK && conf == 0.65);
	mh_buf_putc(&message, 0);
	CHECK(!mh_buf_failed(&message) && !strcmp(message.data, "liaison instable, cause à vérifier — 4 connexions en une heure"));
	mh_buf_reset(&message);
	lien.reconnects_1h = 0;
	lien.latency_ms = f(2501.0);
	CHECK(mh_diagnose_publie(&lien, &CFG, 600.0, true, &conf, &message) == MH_V_NETWORK && conf == 0.65);
	mh_buf_putc(&message, 0);
	CHECK(!mh_buf_failed(&message) && !strcmp(message.data, "liaison instable, cause à vérifier — latence 2501 ms (habituellement 75 ms)"));

	mh_buf_reset(&message);
	lien.silent_s = f(720.0);
	lien.reconnects_1h = 3;
	CHECK(mh_diagnose_publie(&lien, &CFG, 600.0, true, &conf, &message) == MH_V_SILENT && conf == 0.8);
	mh_buf_putc(&message, 0);
	CHECK(!mh_buf_failed(&message) && !strcmp(message.data,
	      "station hors ligne depuis 12 min : connexions répétées avant le silence, cause à vérifier"));
	mh_buf_free(&message);

	/* 1. Réglage éteint : mh_diagnose, octet pour octet. Allumé : tout ce qui n'est pas « ok »
	 *    reste identique, et un « ok » ne devient jamais autre chose que « ok » ou « uncertain ». */
	size_t changes = 0, ok_gardes = 0;
	for (size_t i = 0; i < n; i++) {
		CHECK(identique(&g[i], false));
		mh_buf b;
		mh_buf_init(&b, 0);
		double c0 = 0;
		mh_verdict rust = mh_diagnose(&g[i], &CFG, 600.0, &c0, &b);
		mh_buf_free(&b);
		mh_verdict c = diag(&g[i], true, &conf, t, sizeof t);
		if (rust != MH_V_OK) {
			CHECK(c == rust);
			CHECK(identique(&g[i], true));
		} else if (c == MH_V_UNCERTAIN) {
			changes++;
			CHECK(conf == 0.0);
			CHECK(!strncmp(t, "ne peut pas juger : ", strlen("ne peut pas juger : ")));
			CHECK(mh_watch_incertitude_de(&g[i], &CFG) != MH_WI_JUGE);
		} else {
			ok_gardes++;
			CHECK(c == MH_V_OK);
			CHECK(identique(&g[i], true));
			CHECK(mh_watch_incertitude_de(&g[i], &CFG) == MH_WI_JUGE);
			CHECK(g[i].ppp_n >= 3);
		}
	}
	CHECK(changes > 0 && ok_gardes > 0);

	/* 2. Aucune position : le hub Rust dit « ok », confiance 0,9 ; allumé, « ne peut pas juger ». */
	mh_evidence e = regulier();
	CHECK(diag(&e, false, &conf, t, sizeof t) == MH_V_OK);
	CHECK(conf == 0.9 && !strcmp(t, "flux régulier, pas de signe de déplacement"));
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_UNCERTAIN);
	CHECK(conf == 0.0);
	CHECK(!strcmp(t, "ne peut pas juger : flux régulier, mais aucune position assez précise n'a été calculée "
			 "(PPP, RTK ou réseau)"));
	CHECK(!strcmp(mh_verdict_str(MH_V_UNCERTAIN), "uncertain"));
	CHECK(!strcmp(mh_verdict_str(MH_V_OK), "ok") && !strcmp(mh_verdict_str(MH_V_UNKNOWN), "unknown"));

	/* 3. Une ou deux solutions, même à 5 m : le hub Rust dit « stable », confiance 0,9. */
	e = avec_position("ppp", 2, 5.0, -1.25, 1.0);
	CHECK(diag(&e, false, &conf, t, sizeof t) == MH_V_OK);
	CHECK(conf == 0.9 && !strcmp(t, "stable : écart PPP 5.000 m (horizontal) / -1.250 m (vertical)"));
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_UNCERTAIN);
	CHECK(conf == 0.0);
	CHECK(!strcmp(t, "ne peut pas juger : 2 solution(s) PPP seulement, il en faut 3 au moins (écart 5.000 m "
			 "(horizontal) / -1.250 m (vertical))"));
	e = avec_position("rtk", 1, 0.002, 0.001, 0.0);
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_UNCERTAIN);
	CHECK(!strcmp(t, "ne peut pas juger : 1 solution(s) RTK seulement, il en faut 3 au moins (écart 0.002 m "
			 "(horizontal) / +0.001 m (vertical))"));
	/* Borne : 3 solutions cohérentes suffisent (seuil de mh_diagnose), le verdict reste « ok ». */
	e = avec_position("rtk", 3, 0.004, 0.009, 0.0);
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_OK);
	CHECK(conf == 0.9 && !strcmp(t, "stable : écart RTK 0.004 m (horizontal) / +0.009 m (vertical)"));
	CHECK(MH_WI_SOLUTIONS_MIN == 3 && MH_WI_PART_MIN == 0.8);

	/* 4. Médiane au-delà du seuil d'alerte (5 cm), mais moins de 80 % des solutions au-delà. */
	e = avec_position("ppp", 12, 0.080, 0.010, 0.6);
	CHECK(diag(&e, false, &conf, t, sizeof t) == MH_V_OK);
	CHECK(!strcmp(t, "stable : écart PPP 0.080 m (horizontal) / +0.010 m (vertical)"));
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_UNCERTAIN);
	CHECK(conf == 0.0);
	CHECK(!strcmp(t, "ne peut pas juger : écart PPP 0.080 m (horizontal) / +0.010 m (vertical) au-delà du seuil, "
			 "mais pour 60 % des solutions seulement (il en faut 80 %)"));
	e.ppp_off_ratio = f(0.8); /* borne : 80 % atteints, c'est la règle « antenne déplacée » */
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_MOVED);
	e = avec_position("ppp", 12, 0.010, -0.070, 0.79); /* à la verticale seule */
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_UNCERTAIN);
	CHECK(mh_watch_incertitude_de(&e, &CFG) == MH_WI_PARTAGE);
	e = avec_position("ppp", 12, 0.050, 0.050, 0.4); /* borne : égal au seuil n'est pas au-delà */
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_OK);

	/* 5. L'inverse : médiane sous le seuil, 80 % des solutions ou plus au-delà. */
	e = avec_position("ppp", 20, 0.030, 0.020, 0.9);
	CHECK(diag(&e, false, &conf, t, sizeof t) == MH_V_OK);
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_UNCERTAIN);
	CHECK(!strcmp(t, "ne peut pas juger : écart PPP 0.030 m (horizontal) / +0.020 m (vertical) sous le seuil, mais "
			 "90 % des solutions au-delà"));
	e.ppp_off_ratio = f(0.79);
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_OK);

	/* 5 bis. Source « réseau » : la « part » n'est pas une part de solutions, c'est 1 si le contrôle
	 *        du réseau dit « déplacée », 0 sinon (watch_db.c). La raison ne donne aucun pourcentage. */
	e = avec_position("réseau", 12, 0.080, 0.010, 0.0);
	CHECK(diag(&e, false, &conf, t, sizeof t) == MH_V_OK);
	CHECK(!strcmp(t, "stable : écart réseau 0.080 m (horizontal) / +0.010 m (vertical)"));
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_UNCERTAIN);
	CHECK(conf == 0.0);
	CHECK(!strcmp(t, "ne peut pas juger : écart réseau 0.080 m (horizontal) / +0.010 m (vertical) au-delà du seuil, "
			 "mais le contrôle du réseau ne dit pas que l'antenne a bougé"));
	e = avec_position("réseau", 12, 0.030, -0.020, 1.0);
	CHECK(diag(&e, false, &conf, t, sizeof t) == MH_V_OK);
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_UNCERTAIN);
	CHECK(conf == 0.0);
	CHECK(!strcmp(t, "ne peut pas juger : écart réseau 0.030 m (horizontal) / -0.020 m (vertical) sous le seuil, "
			 "alors que le contrôle du réseau dit que l'antenne a bougé"));
	e = avec_position("réseau", 12, 0.080, 0.010, 1.0); /* les deux d'accord : déplacée */
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_MOVED);
	e = avec_position("réseau", 12, 0.004, 0.009, 0.0); /* les deux d'accord : stable */
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_OK);
	for (size_t i = 0; i < n; i++) /* sur toute la grille : jamais de « % » pour la source « réseau » */
		if (!strcmp(g[i].pos_source, "réseau") && diag(&g[i], true, &conf, t, sizeof t) == MH_V_UNCERTAIN)
			CHECK(!strchr(t, '%') && !strstr(t, "solutions"));

	/* 5 ter. Alertes : « ne peut pas juger » garde l'alerte « antenne déplacée » ouverte, et elle
	 *        seule ; tout autre verdict (dont « ok », donc réglage éteint) ne garde rien. */
	static const mh_verdict TOUS[7] = {MH_V_OK,	MH_V_MOVED,   MH_V_NETWORK,  MH_V_EQUIPMENT,
					   MH_V_SILENT, MH_V_UNKNOWN, MH_V_UNCERTAIN};
	for (size_t i = 0; i < 7; i++)
		for (size_t j = 0; j < 7; j++)
			CHECK(mh_watch_alerte_gardee(TOUS[i], TOUS[j]) ==
			      (TOUS[i] == MH_V_UNCERTAIN && TOUS[j] == MH_V_MOVED));

	/* 6. Les anomalies passent avant : une base muette sans position reste « silent ». */
	e = regulier();
	e.silent_s = f(7200.0);
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_SILENT);
	e = (mh_evidence){.pos_source = "", .state = "active", .origin = "proxy"};
	CHECK(diag(&e, true, &conf, t, sizeof t) == MH_V_UNKNOWN);

	/* 7. Lecture du réglage : seul {"enabled": true} allume. */
	bool a = true;
	CHECK(mh_watch_incertain_lire("{\"enabled\": true}", 17, &a) && a);
	CHECK(mh_watch_incertain_lire("{\"enabled\": false}", 18, &a) && !a);
	static const char *const ILLISIBLES[] = {"", "{}", "true", "{\"enabled\": \"oui\"}", "{\"enabled\": 1}",
						 "{\"enabled\": true", "[true]", "{\"enabled\": null}",
						 "{\"enabled\": true, \"enabled\": false}"};
	for (size_t i = 0; i < sizeof ILLISIBLES / sizeof ILLISIBLES[0]; i++) {
		a = true;
		CHECK(!mh_watch_incertain_lire(ILLISIBLES[i], strlen(ILLISIBLES[i]), &a));
		CHECK(!a);
	}
	a = true;
	CHECK(!mh_watch_incertain_lire(nullptr, 0, &a) && !a);
	a = true;
	CHECK(!mh_watch_incertain_lire("{\"enabled\": true}\0x", 19, &a) && !a); /* octet nul */
	char gros[300];
	memset(gros, ' ', sizeof gros);
	memcpy(gros, "{\"enabled\": true}", 17);
	a = true;
	CHECK(!mh_watch_incertain_lire(gros, sizeof gros, &a) && !a); /* plus de 256 octets */
	CHECK(!strcmp(MH_WATCH_INCERTAIN_CLE, "surveillance:incertitude"));

	printf("test_watch_incertain : %d vérifications, %d échec(s), %zu indices, %zu « ok » devenus « ne peut pas "
	       "juger », %zu « ok » gardés\n",
	       checks, failures, n, changes, ok_gardes);
	return failures ? 1 : 0;
}
