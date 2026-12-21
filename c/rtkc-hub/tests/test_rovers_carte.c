/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Carte de chaleur de GET /api/v1/rovers/stats récrite (rovers_carte_sql.h) : la requête servie
 * (SQL_ROVERS_STATS_CARTE, écrite à la construction) est le texte du Rust, octet pour octet, sauf
 * le seul morceau de la carte ; le remplacement refuse un texte du Rust qui n'est plus celui
 * attendu. Même résultat en base, au bit près : tools/essai_rovers_carte.py (base jetable).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rovers_carte_sql.h"
#include "rovers_stats_carte.h"
#include "sql_rust.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* Copie de SQL_ROVERS_STATS où `de` (une fois) est remplacé par `par`. */
static char *changer(const char *de, const char *par)
{
	const char *p = strstr(SQL_ROVERS_STATS, de);
	if (!p)
		return nullptr;
	size_t a = (size_t)(p - SQL_ROVERS_STATS), n = strlen(SQL_ROVERS_STATS);
	char *r = malloc(n - strlen(de) + strlen(par) + 1);
	if (!r)
		return nullptr;
	memcpy(r, SQL_ROVERS_STATS, a);
	memcpy(r + a, par, strlen(par));
	memcpy(r + a + strlen(par), p + strlen(de), n - a - strlen(de) + 1);
	return r;
}

/* Le remplacement refuse ce texte changé. */
static void refuse(const char *de, const char *par)
{
	char *t = changer(de, par);
	CHECK(t != nullptr);
	char *r = t ? mh_rovers_carte_remplacer(t) : nullptr;
	CHECK(r == nullptr);
	if (r)
		fprintf(stderr, "  accepté à tort : « %s » → « %s »\n", de, par);
	free(r);
	free(t);
}

int main(void)
{
	/* 1. La requête servie est celle que donne le remplacement sur le texte du Rust. */
	char *r = mh_rovers_carte_remplacer(SQL_ROVERS_STATS);
	CHECK(r != nullptr);
	if (!r)
		return 1;
	CHECK(strcmp(r, SQL_ROVERS_STATS_CARTE) == 0);
	CHECK(strlen(SQL_ROVERS_STATS_CARTE) + 1 == sizeof SQL_ROVERS_STATS_CARTE);

	/* 2. Tout le reste est le texte du Rust, octet pour octet : même début jusqu'à 'heatmap', même
	 * fin depuis 'flags'. */
	const char *h0 = strstr(SQL_ROVERS_STATS, "'heatmap'"), *h1 = strstr(r, "'heatmap'");
	const char *f0 = strstr(SQL_ROVERS_STATS, "'flags'"), *f1 = strstr(r, "'flags'");
	CHECK(h0 && h1 && f0 && f1);
	if (h0 && h1 && f0 && f1) {
		CHECK(h0 - SQL_ROVERS_STATS == h1 - r);
		CHECK(memcmp(SQL_ROVERS_STATS, r, (size_t)(h0 - SQL_ROVERS_STATS)) == 0);
		CHECK(strcmp(f0, f1) == 0);
		/* Une seule carte, une seule fin de liste des drapeaux. */
		CHECK(strstr(h1 + 1, "'heatmap'") == nullptr && strstr(f1 + 1, "'flags'") == nullptr);
		/* Entre les deux : la carte récrite, puis le séparateur du Rust. */
		const char attendu[] = "'heatmap', " MH_CARTE_CASES_SQL(
			"SELECT s.id FROM sessions s JOIN rover_sessions r ON r.session_id = s.id WHERE s.kind = "
			"'client' AND s.started_at > now() - make_interval(days => $1) AND ($2::text IS NULL OR "
			"s.mountpoint = $2 OR s.virtual_mountpoint = $2)");
		CHECK(strncmp(h1, attendu, sizeof attendu - 1) == 0);
		CHECK(strspn(h1 + sizeof attendu - 1, ", \n") == (size_t)(f1 - h1) - (sizeof attendu - 1));
		/* Plus de count(DISTINCT … session_id) ni de CTE rs dans la carte, ni de lecture des points :
		 * la carte compte les lignes de gga_cases (migration 0181). */
		char *carte = strndup(h1, (size_t)(f1 - h1));
		CHECK(carte && !strstr(carte, "count(DISTINCT") && !strstr(carte, "FROM rs"));
		CHECK(carte && !strstr(carte, "gga_points") && strstr(carte, "FROM gga_cases g"));
		free(carte);
	}
	free(r);

	/* 2 bis. Lecture en deux temps (part=summary, part=heatmap) : sans la carte, le texte du Rust à la
	 * seule carte près (remplacée par NULL::json) ; la carte seule, exactement l'expression servie. */
	char *res = mh_rovers_carte_resume(SQL_ROVERS_STATS);
	CHECK(res != nullptr);
	if (res) {
		CHECK(strcmp(res, SQL_ROVERS_STATS_RESUME) == 0);
		const char *h2 = strstr(res, "'heatmap'"), *f2 = strstr(res, "'flags'");
		CHECK(h0 && f0 && h2 && f2);
		if (h0 && f0 && h2 && f2) {
			CHECK(h2 - res == h0 - SQL_ROVERS_STATS && memcmp(res, SQL_ROVERS_STATS, (size_t)(h2 - res)) == 0);
			CHECK(strcmp(f2, f0) == 0);
			CHECK(strncmp(h2, "'heatmap', NULL::json", 21) == 0 && strspn(h2 + 21, ", \n") == (size_t)(f2 - h2) - 21);
		}
		CHECK(!strstr(res, "gga_points"));
	}
	free(res);
	{
		const char *cs = SQL_ROVERS_STATS_CARTE, *hc = strstr(cs, "'heatmap', "), *fc = strstr(cs, "'flags'");
		const char *hs = strstr(MH_SQL_ROVERS_CARTE_SEULE, "'heatmap', ");
		CHECK(hc && fc && hs);
		if (hc && fc && hs) {
			/* Même expression que dans la requête servie, jusqu'à la fin de la carte. */
			size_t n = strlen(MH_SQL_ROVERS_CARTE_SEULE) - (size_t)(hs - MH_SQL_ROVERS_CARTE_SEULE) - 1;
			CHECK(strncmp(hs, hc, n) == 0 && MH_SQL_ROVERS_CARTE_SEULE[strlen(MH_SQL_ROVERS_CARTE_SEULE) - 1] == ')');
			CHECK(strspn(hc + n, ", \n") == (size_t)(fc - hc) - n);
		}
		CHECK(strncmp(MH_SQL_ROVERS_CARTE_SEULE, "SELECT json_build_object('days', $1, 'mountpoint', $2::text, 'heatmap', ", 72) == 0);
	}
	CHECK(mh_rovers_carte_resume(nullptr) == nullptr);

	/* 3. Le remplacement est insensible aux blancs (retours à la ligne, tabulations)… */
	char *t = changer("GROUP BY 1, 2\n", "GROUP BY 1,\t2  \n\n ");
	char *u = t ? mh_rovers_carte_remplacer(t) : nullptr;
	CHECK(t && u);
	free(u);
	free(t);
	/* … mais refuse tout autre changement de la carte ou de rs (rien n'est remplacé en silence). */
	refuse("count(DISTINCT g.session_id) AS sessions", "count(g.session_id) AS sessions");
	refuse(">= 3) c), '[]'::json),\n           'flags'", ">= 2) c), '[]'::json),\n           'flags'");
	refuse("round(g.lat::numeric, 1) AS lat", "round(g.lat::numeric, 2) AS lat");
	refuse("WHERE g.session_id IN (SELECT id FROM rs)", "WHERE g.session_id IN (SELECT id FROM rs WHERE true)");
	refuse("GROUP BY 1, 2", "GROUP BY 1,2"); /* espace exigée là où le Rust en met une */
	refuse("WHERE s.kind = 'client' AND s.started_at", "WHERE s.kind = 'source' AND s.started_at");
	refuse("make_interval(days => $1)\n", "make_interval(hours => $1)\n");
	refuse("FROM sessions s JOIN rover_sessions r ON", "FROM sessions s LEFT JOIN rover_sessions r ON");
	refuse("WITH rs AS (", "WITH x AS (SELECT 1), rs AS (");
	refuse("r.fix_losses, r.distance_max_km, r.gga_count",
	       "r.fix_losses, r.distance_max_km, r.gga_count FROM bases WHERE false UNION SELECT s.id, s.ip");
	/* Carte en double : on ne sait pas laquelle remplacer. */
	const char *c0 = strstr(SQL_ROVERS_STATS, "'heatmap'"), *c1 = strstr(SQL_ROVERS_STATS, "'flags'");
	if (c0 && c1) {
		char *morceau = strndup(c0, (size_t)(c1 - c0));
		size_t n = strlen(morceau) * 2 + 1;
		char *deux = morceau ? malloc(n) : nullptr;
		if (deux) {
			snprintf(deux, n, "%s%s", morceau, morceau);
			refuse(morceau, deux);
		}
		free(deux);
		free(morceau);
	}
	CHECK(mh_rovers_carte_remplacer(nullptr) == nullptr);
	CHECK(mh_rovers_carte_remplacer("") == nullptr);

	printf("test_rovers_carte : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
