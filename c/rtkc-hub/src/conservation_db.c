/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages de conservation lus en base (voir conservation_db.h). Propre au hub C.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "conservation_db.h"

/* Valeur texte d'une clé de `settings` passée à `lire` ; *val = 0 si absente, *illisible si refusée. */
static int cle(mh_db *db, const char *k, bool (*lire)(const char *, size_t, int32_t *), int32_t *val,
	       bool *illisible, char *err, size_t el)
{
	*val = 0;
	*illisible = false;
	const char *v[1] = {k};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
		const char *s = PQgetvalue(r, 0, 0);
		int32_t j;
		if (lire(s, strlen(s), &j))
			*val = j;
		else
			*illisible = true;
	}
	PQclear(r);
	return 0;
}

int mh_db_conservation_series(mh_db *db, int32_t *jours, bool *illisible, char *err, size_t el)
{
	return cle(db, MH_CONSERVATION_SERIES_CLE, mh_conservation_series_lire, jours, illisible, err, el);
}

int mh_db_conservation(mh_db *db, int64_t retention_days, mh_conservation *out, int32_t *reglage, bool *illisible,
		       char *err, size_t el)
{
	if (cle(db, MH_CONSERVATION_CLE, mh_conservation_reglage_lire, reglage, illisible, err, el) != 0)
		return -1;
	int32_t series;
	bool series_illisible;
	if (mh_db_conservation_series(db, &series, &series_illisible, err, el) != 0)
		return -1;
	mh_conservation_calculer(mh_conservation_r(retention_days, series), *reglage, out);
	out->r_reglage = series > 0;
	return 0;
}

int mh_db_positions_bases(mh_db *db, int32_t *jours, bool *regle, bool *illisible, char *err, size_t el)
{
	*jours = MH_POSITIONS_BASES_DEFAUT_JOURS;
	*regle = false;
	*illisible = false;
	const char *v[1] = {MH_POSITIONS_BASES_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
		const char *s = PQgetvalue(r, 0, 0);
		int32_t j;
		if (mh_positions_bases_reglage_lire(s, strlen(s), &j)) {
			*jours = j;
			*regle = true;
		} else {
			*illisible = true;
		}
	}
	PQclear(r);
	return 0;
}

/* Commande : lignes touchées ajoutées à *n ; 0 ou -1. Prend `r`. */
static int compter(PGresult *r, uint64_t *n, char *err, size_t el)
{
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
		PQclear(r);
		return -1;
	}
	*n += strtoull(PQcmdTuples(r), nullptr, 10);
	PQclear(r);
	return 0;
}

/* Même règle que la lecture du mouvement (routes_bases_mouvement.c) et le protocole, § 1 : jours UTC
 * terminés, lignes aux x, y, z présents et au rayon de 6 300 à 6 400 km, 12 lignes au moins. Un jour
 * déjà résumé n'est pas relu (ni changé : ON CONFLICT DO NOTHING si deux purges se croisent). */
int mh_db_positions_bases_resumer(mh_db *db, uint64_t *n, char *err, size_t el)
{
	return compter(mh_q(db,
			    "INSERT INTO base_position_daily (mountpoint, day, rows, x, y, z)\n"
			    "SELECT p.mountpoint, (p.at AT TIME ZONE 'UTC')::date, count(*),\n"
			    "       percentile_cont(0.5) WITHIN GROUP (ORDER BY p.x), percentile_cont(0.5) WITHIN GROUP (ORDER BY p.y),\n"
			    "       percentile_cont(0.5) WITHIN GROUP (ORDER BY p.z)\n"
			    "  FROM base_ppp p\n"
			    " WHERE p.x IS NOT NULL AND p.y IS NOT NULL AND p.z IS NOT NULL\n"
			    "   AND sqrt(p.x * p.x + p.y * p.y + p.z * p.z) BETWEEN 6300000 AND 6400000\n"
			    "   AND p.at < (date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC')\n"
			    "   AND NOT EXISTS (SELECT 1 FROM base_position_daily d\n"
			    "                    WHERE d.mountpoint = p.mountpoint AND d.day = (p.at AT TIME ZONE 'UTC')::date)\n"
			    " GROUP BY 1, 2 HAVING count(*) >= 12\n"
			    "ON CONFLICT (mountpoint, day) DO NOTHING",
			    0, nullptr, nullptr),
		       n, err, el);
}

int mh_db_positions_bases_purger(mh_db *db, int32_t jours, uint64_t *n, char *err, size_t el)
{
	if (!mh_positions_bases_jours_valides(jours)) {
		snprintf(err, el, "positions journalières des bases : %d jours hors de %d à %d", (int)jours,
			 MH_POSITIONS_BASES_MIN_JOURS, MH_POSITIONS_BASES_MAX_JOURS);
		return -1;
	}
	char d[16];
	snprintf(d, sizeof d, "%" PRId32, jours);
	const char *v[1] = {d};
	static const unsigned t[1] = {23};
	return compter(mh_qt(db,
			     "DELETE FROM base_position_daily\n"
			     " WHERE day < (now() AT TIME ZONE 'UTC')::date - 1 - $1::int",
			     1, v, nullptr, t),
		       n, err, el);
}

int mh_db_ia_demandes_reglage(mh_db *db, int32_t *reglage, bool *illisible, char *err, size_t el)
{
	return cle(db, MH_IA_DEMANDES_CLE, mh_ia_demandes_reglage_lire, reglage, illisible, err, el);
}

/* Le texte part d'abord : une ligne qui garde ses chiffres ne garde rien d'autre. Une demande qui ne
 * compte pas dans le mois (refusée, ou en échec avant d'être partie) part avec son texte. */
int mh_db_ia_demandes_purger(mh_db *db, int32_t jours, uint64_t *textes, uint64_t *lignes, char *err, size_t el)
{
	if (!mh_ia_demandes_jours_valides(jours)) {
		snprintf(err, el, "demandes à l'assistant IA : %d jours hors de %d à %d", (int)jours, MH_IA_DEMANDES_MIN_JOURS,
			 MH_IA_DEMANDES_MAX_JOURS);
		return -1;
	}
	char d[16], dl[16];
	snprintf(d, sizeof d, "%" PRId32, jours);
	snprintf(dl, sizeof dl, "%" PRId32, mh_ia_demandes_ligne_jours(jours));
	const char *v[2] = {d, dl};
	static const unsigned t[2] = {23, 23};
	if (compter(mh_qt(db,
			  "DELETE FROM ai_requests\n"
			  " WHERE created_at < now() - make_interval(days => $2)\n"
			  "    OR (created_at < now() - make_interval(days => $1) AND NOT " MH_IA_SQL_COMPTEE ")",
			  2, v, nullptr, t),
		    lignes, err, el) != 0)
		return -1;
	return compter(mh_qt(db,
			     "UPDATE ai_requests SET question = '', answer = NULL, error = NULL, mountpoint = NULL,\n"
			     "       created_by = NULL, context_sha256 = NULL\n"
			     " WHERE created_at < now() - make_interval(days => $1)\n"
			     "   AND (question <> '' OR answer IS NOT NULL OR error IS NOT NULL OR mountpoint IS NOT NULL\n"
			     "        OR created_by IS NOT NULL OR context_sha256 IS NOT NULL)",
			     1, v, nullptr, t),
		       textes, err, el);
}

int mh_db_ia_demandes_abandonner(mh_db *db, uint64_t *n, char *err, size_t el)
{
	return compter(mh_q(db,
			    "UPDATE ai_requests SET status = 'failed', cost_eur = NULL, cost_usd = NULL, finished_at = now(),\n"
			    "       error = 'demande restée sans réponse plus de " MH_IA_EN_COURS_MAX
			    " : abandonnée (le hub a été arrêté ou coupé pendant l''appel)'\n"
			    " WHERE " MH_IA_SQL_ABANDONNEE,
			    0, nullptr, nullptr),
		       n, err, el);
}

int mh_db_traces_rovers(mh_db *db, int32_t *heures, mh_traces_origine *origine, bool *illisible, char *err, size_t el)
{
	*heures = 0;
	*origine = MH_TRACES_DEFAUT;
	*illisible = false;
	const char *v[1] = {MH_TRACES_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
		PQclear(r);
		return -1;
	}
	bool present = PQntuples(r) > 0 && !PQgetisnull(r, 0, 0), lisible = false;
	int32_t reglage = 0;
	if (present) {
		const char *s = PQgetvalue(r, 0, 0);
		lisible = mh_traces_reglage_lire(s, strlen(s), &reglage);
	}
	PQclear(r);
	bool env_lue = false, env_illisible = false;
	int32_t env = mh_traces_env(getenv(MH_TRACES_ENV), &env_lue, &env_illisible);
	*heures = mh_traces_resoudre(present, lisible, reglage, env_lue, env, origine);
	*illisible = present ? !lisible : env_illisible;
	return 0;
}

int mh_db_traces_rovers_purger(mh_db *db, int32_t heures, uint64_t *n, char *err, size_t el)
{
	if (!mh_traces_heures_valides(heures)) {
		snprintf(err, el, "traces des rovers : %d heures hors de 0 à %d", (int)heures, MH_TRACES_MAX_HEURES);
		return -1;
	}
	if (heures == 0)
		return compter(mh_q(db, "DELETE FROM gga_points", 0, nullptr, nullptr), n, err, el);
	char h[16];
	snprintf(h, sizeof h, "%" PRId32, heures);
	const char *v[1] = {h};
	static const unsigned t[1] = {23};
	return compter(mh_qt(db, "DELETE FROM gga_points WHERE at < now() - make_interval(hours => $1)", 1, v, nullptr, t),
		       n, err, el);
}
