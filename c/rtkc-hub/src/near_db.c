/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* NEAR base par base (near.h) : marques de la sourcetable, posées partout où castercfg.c est lié. */
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>

#include "castercfg.h"
#include "gnss_codec/gc_geo.h"
#include "near.h"
#include "json.h"
#include "log.h"

#include "mh_common.h"

int mh_near_marquer(mh_db *db, mh_buf *st, char *err, size_t el)
{
	PGresult *r = mh_q(db,
			   "SELECT mountpoint FROM (SELECT mountpoint FROM base_near WHERE excluded OR moved_at IS NOT NULL\n"
			   " UNION SELECT mountpoint FROM bases_en_attente) x\n"
			   " ORDER BY mountpoint COLLATE \"C\"",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "bases retirées de NEAR : %s", r ? PQresultErrorMessage(r) : "base injoignable");
		PQclear(r);
		return -1;
	}
	int n = PQntuples(r);
	if (n == 0) {
		PQclear(r);
		return 0;
	}
	mh_buf liste, marquee;
	mh_buf_init(&liste, 0);
	mh_buf_init(&marquee, 0);
	for (int i = 0; i < n; i++)
		mh_buf_putf(&liste, "%s\n", PQgetvalue(r, i, 0));
	PQclear(r);
	int rc = -1;
	if (!mh_buf_failed(&liste)) {
		mh_mark_set_aside(st->data ? st->data : "", st->len, liste.data, liste.len, &marquee);
		if (!mh_buf_failed(&marquee)) {
			mh_buf_reset(st);
			mh_buf_put(st, marquee.data ? marquee.data : "", marquee.len);
			rc = mh_buf_failed(st) ? -1 : 0;
		}
	}
	if (rc)
		snprintf(err, el, "mémoire");
	mh_buf_free(&liste);
	mh_buf_free(&marquee);
	return rc;
}

/* `r` : x, y, z d'une base ; aucune ligne s'il n'y en a pas. */
static int ecart(PGresult *r, double lat, double lon, double *m)
{
	int rc = mh_db_ok(r) ? PQntuples(r) : -1;
	if (rc > 0) {
		gc_llh p = gc_ecef_to_llh((gc_ecef){strtod(PQgetvalue(r, 0, 0), nullptr), strtod(PQgetvalue(r, 0, 1), nullptr),
						    strtod(PQgetvalue(r, 0, 2), nullptr)});
		*m = mh_near_ecart_m(lat, lon, p.lat, p.lon);
	}
	PQclear(r);
	return rc;
}

int mh_near_ecart_1005(mh_db *db, const char *mp, double lat, double lon, double *m)
{
	const char *v[1] = {mp};
	/* base_positions ne reçoit une 1005 que si elle change : la dernière ligne est la position actuelle. */
	return ecart(mh_q(db,
			  "SELECT x, y, z FROM base_positions WHERE mountpoint = $1 AND source = 'rtcm1005'\n"
			  "   AND sqrt(x * x + y * y + z * z) BETWEEN 6300000 AND 6400000 ORDER BY at DESC, id DESC LIMIT 1",
			  1, v, nullptr),
		     lat, lon, m);
}

int mh_near_ecart_reference(mh_db *db, const char *mp, double lat, double lon, double *m)
{
	const char *v[1] = {mp};
	return ecart(mh_q(db,
			  "SELECT ref_x, ref_y, ref_z FROM bases WHERE mountpoint = $1 AND ref_x IS NOT NULL AND ref_y IS NOT NULL\n"
			  "   AND ref_z IS NOT NULL",
			  1, v, nullptr),
		     lat, lon, m);
}

/* Une ligne rendue : la base a changé. */
static int change(PGresult *r)
{
	int rc = mh_db_ok(r) ? PQntuples(r) : -1;
	PQclear(r);
	return rc;
}

int mh_near_attendre(mh_db *db, const char *mp, const char *motif, const char *acteur)
{
	const char *v[3] = {mp, motif, acteur};
	return change(mh_q(db,
			   "WITH n AS (INSERT INTO base_near AS b (mountpoint, excluded, reason, excluded_at)\n"
			   "           SELECT mountpoint, true, $2, now() FROM bases WHERE mountpoint = $1 AND origin = 'local'\n"
			   "           ON CONFLICT (mountpoint) DO UPDATE SET excluded = true, reason = EXCLUDED.reason,\n"
			   "              excluded_at = EXCLUDED.excluded_at\n"
			   "              WHERE NOT b.excluded OR (b.reason = '" MH_NEAR_A_CONFIRMER "' AND b.reason <> $2)\n"
			   "           RETURNING mountpoint)\n"
			   "INSERT INTO moderation_log (actor, action, target, reason, details)\n"
			   "SELECT $3::bigint, 'base_near_pending', mountpoint, $2, '{\"automatic\": true}'::jsonb FROM n RETURNING target",
			   3, v, nullptr));
}

int mh_near_confirmee(mh_db *db, const char *mp, const char *motif, const char *acteur)
{
	const char *v[3] = {mp, motif, acteur};
	int rc = change(mh_q(db,
			     "WITH n AS (UPDATE base_near SET excluded = false, reason = NULL, excluded_at = NULL\n"
			     "            WHERE mountpoint = $1 AND excluded AND reason = $2 RETURNING mountpoint)\n"
			     "INSERT INTO moderation_log (actor, action, target, details)\n"
			     "SELECT $3::bigint, 'base_near_confirmed', mountpoint, '{\"automatic\": true}'::jsonb FROM n RETURNING target",
			     3, v, nullptr));
	if (rc <= 0)
		return rc;
	/* Antenne aussi jugée déplacée : la ligne reste, pour cette seule raison. */
	PGresult *r = mh_q(db, "DELETE FROM base_near WHERE mountpoint = $1 AND NOT excluded AND moved_at IS NULL", 1, v, nullptr);
	rc = mh_db_ok(r) ? 1 : -1;
	PQclear(r);
	return rc;
}

int mh_near_lire(mh_db *db, double origine, mh_near_reglage *r)
{
	*r = (mh_near_reglage){.actif = true, .km = origine};
	PGresult *q = mh_q(db, "SELECT value::text FROM settings WHERE key='" MH_NEAR_REG "'", 0, nullptr, nullptr);
	if (!mh_db_ok(q)) {
		PQclear(q);
		mh_warn("NEAR : lecture des réglages impossible");
		return -1;
	}
	if (PQntuples(q)) {
		json_t *v = mh_json_parse_serde(PQgetvalue(q, 0, 0), (size_t)PQgetlength(q, 0, 0));
		const json_t *e = json_object_get(v, "enabled"), *a = json_object_get(v, "hysteresis_m"),
			     *k = json_object_get(v, "alert_km");
		if (!json_is_object(v) || (e && !json_is_boolean(e)))
			mh_warn("NEAR : état illisible, état d'origine conservé");
		else if (e)
			r->actif = json_is_true(e);
		if (a) {
			if (json_is_number(a) && mh_near_valide(json_number_value(a), true, origine))
				r->avance = json_number_value(a);
			else
				mh_warn("NEAR : avance non reconnue, valeur du fichier conservée");
		}
		if (origine > 0 && k) {
			if (json_is_number(k) && mh_near_valide(json_number_value(k), false, origine)) {
				r->km = json_number_value(k);
				r->km_enregistre = true;
			} else {
				static atomic_bool averti;
				if (!atomic_exchange(&averti, true))
					mh_warn("NEAR : distance non reconnue, distance d'origine conservée");
			}
		}
		json_decref(v);
	}
	PQclear(q);
	return 0;
}

bool mh_near_actif(mh_db *db)
{
	mh_near_reglage r;
	return !mh_near_lire(db, 0, &r) && r.actif;
}

double mh_near_alerte_km(mh_db *db, const mh_config *cfg)
{
	mh_near_reglage r;
	return mh_near_lire(db, cfg->rover_max_distance_km, &r) ? cfg->rover_max_distance_km : r.km;
}
