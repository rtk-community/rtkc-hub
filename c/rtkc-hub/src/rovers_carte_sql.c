/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Carte de chaleur de GET /api/v1/rovers/stats, récrite (rovers_carte_sql.h). */
#include <stdlib.h>
#include <string.h>

#include "rovers_carte_sql.h"

/* Sessions de rs (api/rovers.rs : stats), blancs ramenés à une espace. */
#define RS_SESSIONS                                                                                                   \
	"SELECT s.id FROM sessions s JOIN rover_sessions r ON r.session_id = s.id WHERE s.kind = 'client' AND "     \
	"s.started_at > now() - make_interval(days => $1) AND ($2::text IS NULL OR s.mountpoint = $2 OR "            \
	"s.virtual_mountpoint = $2)"

/* Fin de la définition de rs dans la requête du Rust : mêmes tables, mêmes conditions que
 * RS_SESSIONS. */
static const char RS_FIN[] = "FROM sessions s JOIN rover_sessions r ON r.session_id = s.id WHERE s.kind = 'client' "
			     "AND s.started_at > now() - make_interval(days => $1) AND ($2::text IS NULL OR "
			     "s.mountpoint = $2 OR s.virtual_mountpoint = $2)) SELECT json_build_object(";

/* Morceau de la carte du Rust. */
static const char ANCIEN[] =
	"'heatmap', COALESCE((SELECT json_agg(c) FROM ( SELECT round(g.lat::numeric, 1) AS lat, round(g.lon::numeric, "
	"1) AS lon, count(DISTINCT g.session_id) AS sessions FROM gga_points g WHERE g.session_id IN (SELECT id FROM rs) "
	"GROUP BY 1, 2 HAVING count(DISTINCT g.session_id) >= 3) c), '[]'::json)";

static const char NOUVEAU[] = "'heatmap', " MH_CARTE_SQL(RS_SESSIONS, "");

static bool blanc(char c)
{
	return c == ' ' || c == '\n' || c == '\t' || c == '\r';
}

/* Le motif m commence-t-il en s (chaque espace de m : une suite d'au moins un blanc dans s) ?
 * Écrit dans *n la longueur prise dans s. */
static bool correspond(const char *s, const char *m, size_t *n)
{
	const char *p = s;
	for (; *m; m++) {
		if (*m == ' ') {
			if (!blanc(*p))
				return false;
			while (blanc(*p))
				p++;
			continue;
		}
		if (*p != *m)
			return false;
		p++;
	}
	*n = (size_t)(p - s);
	return true;
}

/* Seul endroit de sql où commence le motif m (son premier mot est cherché tel quel) ; nul s'il
 * n'y est pas ou s'il y est plusieurs fois. */
static const char *unique(const char *sql, const char *m, size_t *n)
{
	char tete[32];
	size_t t = strcspn(m, " ");
	if (t == 0 || t >= sizeof tete)
		return nullptr;
	memcpy(tete, m, t);
	tete[t] = 0;
	const char *trouve = nullptr;
	for (const char *p = strstr(sql, tete); p; p = strstr(p + 1, tete)) {
		size_t k;
		if (!correspond(p, m, &k))
			continue;
		if (trouve)
			return nullptr;
		trouve = p, *n = k;
	}
	return trouve;
}

/* Le mot m est-il dans [d, f) ? */
static bool entre(const char *d, const char *f, const char *m)
{
	size_t n = strlen(m);
	for (const char *p = d; p + n <= f; p++)
		if (!memcmp(p, m, n))
			return true;
	return false;
}

char *mh_rovers_carte_remplacer(const char *sql)
{
	size_t lg, lr;
	if (!sql || strncmp(sql, "WITH rs AS (", 12) != 0)
		return nullptr;
	/* rs : la seule CTE, sans autre table ni autre condition que RS_FIN. */
	const char *fin = unique(sql, RS_FIN, &lr);
	if (!fin || entre(sql + 12, fin, "WHERE") || entre(sql + 12, fin, "JOIN") || entre(sql + 12, fin, " AS ("))
		return nullptr;
	const char *trouve = unique(sql, ANCIEN, &lg);
	if (!trouve)
		return nullptr;
	size_t avant = (size_t)(trouve - sql), apres = strlen(trouve + lg);
	char *r = malloc(avant + sizeof NOUVEAU - 1 + apres + 1);
	if (!r)
		return nullptr;
	memcpy(r, sql, avant);
	memcpy(r + avant, NOUVEAU, sizeof NOUVEAU - 1);
	memcpy(r + avant + sizeof NOUVEAU - 1, trouve + lg, apres + 1);
	return r;
}
