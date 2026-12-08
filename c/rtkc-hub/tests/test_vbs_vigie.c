/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Vigie du VBS (src/vbs_vigie.c, propre au hub C) : lecture du réglage (éteint par défaut, toute
 * valeur douteuse refusée), copie d'une décision de vbsd, cache borné des
 * décisions (clé, durée de vie, fichiers de vbsd changés, plafond, effacement). Le côté routes
 * (journal, effacement à l'extinction) est essayé de bout en bout par
 * tools/essai_vbs_vigie.py.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vbs_vigie.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool lit(const char *s, bool *a)
{
	return mh_vbsv_reglage_lire(s, strlen(s), a);
}

static void reglage(void)
{
	bool a = false;
	CHECK(lit("{\"enabled\": true}", &a) && a);
	CHECK(lit("{\"enabled\":false}", &a) && !a);
	CHECK(lit(" { \"enabled\" : true , \"autre\" : [1] } ", &a) && a);
	const char *mauvais[] = {"",	     "{}",	"[]",	"true",	 "null", "{\"enabled\": 1}", "{\"enabled\": \"true\"}",
				 "{\"enabled\": null}", "{\"enabled\": true, \"enabled\": false}", "{\"enabled\": true",
				 "{\"Enabled\": true}"};
	for (size_t i = 0; i < sizeof mauvais / sizeof mauvais[0]; i++) {
		a = true;
		CHECK(!lit(mauvais[i], &a) && a);
	}
	/* octet nul et taille au-delà du plafond refusés */
	a = true;
	CHECK(!mh_vbsv_reglage_lire("{\"enabled\": false}\0", 19, &a) && a);
	char gros[MH_VBSV_REGLAGE_MAX + 40];
	int n = snprintf(gros, sizeof gros, "{\"enabled\": false, \"x\": \"%0*d\"}", MH_VBSV_REGLAGE_MAX, 0);
	CHECK(n > MH_VBSV_REGLAGE_MAX && !mh_vbsv_reglage_lire(gros, (size_t)n, &a) && a);
	CHECK(!mh_vbsv_reglage_lire(nullptr, 0, &a));
}

static mh_vbs_decision decision(const char *tile, const char *rule, const char *reason, bool served)
{
	mh_vbs_decision d = {0};
	d.tile = (char *)tile;
	d.rule = (char *)rule;
	d.reason = (char *)reason;
	d.served = served;
	d.has_staid = true;
	d.staid = 1234;
	d.has_clat = d.has_clon = true;
	d.centre_lat = 47.21234;
	d.centre_lon = -1.55321;
	d.has_nearest = true;
	d.nearest_km = 18.4;
	return d;
}

static void copie(void)
{
	mh_vbsv_cell c;
	mh_vbs_decision d = decision("H0412C0233", "R2", "homogeneous UM980 at 18.4 km", true);
	CHECK(mh_vbsv_cell_from_decision(&d, &c) == 0);
	CHECK(!strcmp(c.tile, "H0412C0233") && !strcmp(c.rule, "R2") && c.served && c.has_staid && c.staid == 1234);
	CHECK(c.has_centre && c.clat == 47.21234 && c.clon == -1.55321 && c.has_nearest && c.nearest_km == 18.4);
	mh_vbsv_cell_free(&c);
	/* sans nom de cellule : refusée */
	d = decision("", "R0", "no bases in range", false);
	CHECK(mh_vbsv_cell_from_decision(&d, &c) != 0 && c.tile == nullptr);
	/* centre hors bornes : écarté, jamais deviné */
	d = decision("T0001C0001", "R0", "x", false);
	d.centre_lat = 123.0;
	CHECK(mh_vbsv_cell_from_decision(&d, &c) == 0 && !c.has_centre && c.clat == 0.0);
	mh_vbsv_cell_free(&c);
	/* motif coupé à un caractère entier (é = 2 octets) */
	char *lng = malloc(MH_VBSV_TEXTE_MAX + 10);
	CHECK(lng != nullptr);
	if (!lng)
		return;
	memset(lng, 'a', MH_VBSV_TEXTE_MAX - 1);
	memcpy(lng + MH_VBSV_TEXTE_MAX - 1, "\xc3\xa9zzzzzz", 9);
	d = decision("H0001C0001", "R1", lng, false);
	CHECK(mh_vbsv_cell_from_decision(&d, &c) == 0 && strlen(c.reason) == MH_VBSV_TEXTE_MAX - 1);
	mh_vbsv_cell_free(&c);
	free(lng);
	/* règle et motif absents : textes vides */
	d = decision("H0001C0002", nullptr, nullptr, false);
	CHECK(mh_vbsv_cell_from_decision(&d, &c) == 0 && !strcmp(c.rule, "") && !strcmp(c.reason, ""));
	mh_vbsv_cell copy;
	CHECK(mh_vbsv_cell_copy(&c, &copy) == 0 && !strcmp(copy.tile, "H0001C0002") && copy.tile != c.tile);
	mh_vbsv_cell_free(&copy);
	mh_vbsv_cell_free(&c);
	mh_vbsv_cell_free(nullptr);
}

static void cache(void)
{
	mh_vbsv_gen g = {{1, 2, 3, 4, 5, 6, 7, 8, 9}}, g2 = g;
	g2.v[0] = 99;
	mh_vbsv_cell c, o;
	mh_vbs_decision d = decision("H0412C0233", "R2", "homogeneous UM980 at 18.4 km", true);
	CHECK(mh_vbsv_cell_from_decision(&d, &c) == 0);
	CHECK(mh_vbsv_cache_count() == 0);
	CHECK(!mh_vbsv_cache_get(47.2, -1.5, &g, 1000, &o));
	CHECK(mh_vbsv_cache_put(mh_vbsv_cache_epoque(), 47.2, -1.5, &g, 1000, &c) == 0 && mh_vbsv_cache_count() == 1);
	/* même position à 6 décimales près : trouvée ; autre position : non */
	CHECK(mh_vbsv_cache_get(47.2000001, -1.5000002, &g, 2000, &o) && !strcmp(o.tile, "H0412C0233"));
	mh_vbsv_cell_free(&o);
	CHECK(!mh_vbsv_cache_get(47.20001, -1.5, &g, 2000, &o));
	/* position invalide : ni rangée ni trouvée */
	CHECK(mh_vbsv_cache_put(mh_vbsv_cache_epoque(), 91.0, 0.0, &g, 1000, &c) == 0 && mh_vbsv_cache_count() == 1);
	CHECK(!mh_vbsv_cache_get(91.0, 0.0, &g, 1000, &o));
	/* fichiers de vbsd changés : décision effacée */
	CHECK(!mh_vbsv_cache_get(47.2, -1.5, &g2, 2000, &o) && mh_vbsv_cache_count() == 0);
	/* durée de vie : gardée jusqu'à MH_VBSV_TTL_S, effacée au-delà */
	CHECK(mh_vbsv_cache_put(mh_vbsv_cache_epoque(), 47.2, -1.5, &g, 1000, &c) == 0);
	CHECK(mh_vbsv_cache_get(47.2, -1.5, &g, 1000 + MH_VBSV_TTL_S * 1000, &o));
	mh_vbsv_cell_free(&o);
	CHECK(!mh_vbsv_cache_get(47.2, -1.5, &g, 1001 + MH_VBSV_TTL_S * 1000, &o) && mh_vbsv_cache_count() == 0);
	/* horloge qui recule : jamais servie */
	CHECK(mh_vbsv_cache_put(mh_vbsv_cache_epoque(), 47.2, -1.5, &g, 5000, &c) == 0 && !mh_vbsv_cache_get(47.2, -1.5, &g, 4000, &o));
	/* plafond : la moins récemment servie part */
	for (int i = 0; i < MH_VBSV_CACHE_MAX; i++)
		CHECK(mh_vbsv_cache_put(mh_vbsv_cache_epoque(), 40.0 + i * 0.001, 2.0, &g, 10000 + i, &c) == 0);
	CHECK(mh_vbsv_cache_count() == MH_VBSV_CACHE_MAX);
	CHECK(mh_vbsv_cache_get(40.0, 2.0, &g, 20000, &o)); /* la plus ancienne, servie à l'instant */
	mh_vbsv_cell_free(&o);
	CHECK(mh_vbsv_cache_put(mh_vbsv_cache_epoque(), 10.0, 10.0, &g, 20001, &c) == 0 && mh_vbsv_cache_count() == MH_VBSV_CACHE_MAX);
	CHECK(mh_vbsv_cache_get(40.0, 2.0, &g, 20002, &o)); /* gardée */
	mh_vbsv_cell_free(&o);
	CHECK(!mh_vbsv_cache_get(40.001, 2.0, &g, 20002, &o)); /* partie à sa place */
	/* même clé : remplacée, pas doublée */
	CHECK(mh_vbsv_cache_put(mh_vbsv_cache_epoque(), 10.0, 10.0, &g, 20003, &c) == 0 && mh_vbsv_cache_count() == MH_VBSV_CACHE_MAX);
	/* effacement (réglage éteint) */
	CHECK(mh_vbsv_cache_clear() == MH_VBSV_CACHE_MAX && mh_vbsv_cache_count() == 0);
	CHECK(!mh_vbsv_cache_get(10.0, 10.0, &g, 20004, &o));
	CHECK(mh_vbsv_cache_clear() == 0);
	/* extinction pendant une requête (relecture, défaut 3) : l'époque lue au début de la requête ne
	 * vaut plus après le vidage, la décision n'est pas remise dans le cache */
	uint64_t ep = mh_vbsv_cache_epoque();
	CHECK(mh_vbsv_cache_put(ep, 47.2, -1.5, &g, 30000, &c) == 0 && mh_vbsv_cache_count() == 1);
	CHECK(mh_vbsv_cache_clear() == 1 && mh_vbsv_cache_epoque() != ep);
	CHECK(mh_vbsv_cache_put(ep, 47.2, -1.5, &g, 30001, &c) == 1 && mh_vbsv_cache_count() == 0);
	CHECK(!mh_vbsv_cache_get(47.2, -1.5, &g, 30002, &o));
	/* vidage sans entrée : l'époque avance quand même */
	ep = mh_vbsv_cache_epoque();
	CHECK(mh_vbsv_cache_clear() == 0 && mh_vbsv_cache_put(ep, 47.2, -1.5, &g, 30003, &c) == 1);
	CHECK(mh_vbsv_cache_count() == 0);
	/* nouvelle époque lue après le vidage : rangée de nouveau */
	CHECK(mh_vbsv_cache_put(mh_vbsv_cache_epoque(), 47.2, -1.5, &g, 30004, &c) == 0 && mh_vbsv_cache_count() == 1);
	CHECK(mh_vbsv_cache_clear() == 1);
	mh_vbsv_cell_free(&c);
}

int main(void)
{
	reglage();
	copie();
	cache();
	printf("test_vbs_vigie : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
