/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* NEAR base par base (near.h) : marques de la sourcetable, posées partout où castercfg.c est lié. */
#include <stdio.h>
#include <stdatomic.h>

#include "castercfg.h"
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
