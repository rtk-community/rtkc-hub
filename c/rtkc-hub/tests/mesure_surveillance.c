/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Appelé par tools/mesure_surveillance_heures.py dans une base jetable. */
#include "watch.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>

int main(void)
{
	const char *url = getenv("MH_PUB_DB_URL");
	if (!url)
		return 2;
	mh_db *db = mh_db_connect_single(url);
	if (!db)
		return 1;
	PGresult *r = mh_q(db, "SELECT count(*) FROM bases WHERE current_database()='mesure_heures' "
				"AND inet_server_addr()=inet '127.0.0.1' AND to_regclass('stream_qc')='mesure.stream_qc'::regclass",
			   0, nullptr, nullptr);
	int64_t n = mh_db_ok(r) ? mh_db_i64(r, 0, 0) : 0;
	PQclear(r);
	if (n != 1500 && n != 5000 && n != 10000) {
		mh_db_close_single(db);
		return 2;
	}
	mh_common_mode mode = {0};
	mh_watch_change *ch = nullptr;
	size_t nch = 0;
	bool near = false;
	char err[512] = {0};
	struct timespec a, b;
	if (clock_gettime(CLOCK_MONOTONIC, &a))
		return 1;
	int rc = mh_watch_run_once(db, 120, &mode, &ch, &nch, &near, err, sizeof err);
	if (clock_gettime(CLOCK_MONOTONIC, &b))
		return 1;
	mh_watch_changes_free(ch, nch);
	if (rc || near || nch)
		fprintf(stderr, "surveillance inattendue : %s\n", err);
	r = mh_q(db, "SELECT count(*) FROM base_watch", 0, nullptr, nullptr);
	bool complet = mh_db_ok(r) && mh_db_i64(r, 0, 0) == n;
	PQclear(r);
	mh_db_close_single(db);
	if (rc || near || nch || !complet)
		return 1;
	printf("%lld bases, lecture et application en %.3f s\n", (long long)n,
	       (double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9);
	return 0;
}
