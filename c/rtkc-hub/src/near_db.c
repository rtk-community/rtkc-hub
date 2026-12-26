/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* NEAR base par base (near.h) : marques de la sourcetable, posées partout où castercfg.c est lié. */
#include <stdio.h>

#include "castercfg.h"
#include "near.h"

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
