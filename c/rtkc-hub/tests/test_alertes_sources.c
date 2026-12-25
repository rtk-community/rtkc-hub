// SPDX-License-Identifier: AGPL-3.0-or-later
/* Même chemin d'écriture que le service, sans lancer de connexion à une source. */
#include <assert.h>
#include "../src/ssr_service.c"

static void compter(mh_db *db, int64_t ouvertes, int64_t total)
{
	PGresult *r = mh_q(db, "SELECT count(*) FILTER (WHERE resolved_at IS NULL), count(*)"
			   " FROM alerts WHERE key LIKE 'ssr:source:%'", 0, nullptr, nullptr);
	assert(mh_db_ok(r));
	assert(mh_db_i64(r, 0, 0) == ouvertes && mh_db_i64(r, 0, 1) == total);
	PQclear(r);
}

int main(void)
{
	const char *url = getenv("MH_PUB_DB_URL");
	assert(url && *url);
	mh_db_pool *pool = mh_db_pool_open(url, 1);
	assert(pool);
	mh_ssr_ctx ctx = {.pool = pool};
	mh_db *db = db_get(&ctx);
	assert(db);
	PGresult *r = mh_db_exec_script(db,
		"SET search_path = pg_temp;"
		"CREATE TEMP TABLE alerts (key text,level text,source text,mountpoint text,message text,"
		" data jsonb,resolved_at timestamptz,notified_at timestamptz,owner_notified_at timestamptz);"
		"CREATE UNIQUE INDEX ON alerts (key) WHERE resolved_at IS NULL;"
		"CREATE TEMP TABLE ssr_sources (name text,enabled boolean);"
		"INSERT INTO ssr_sources VALUES ('A',true),('B',false),('NOUVEAU',true);");
	assert(mh_db_ok(r));
	PQclear(r);
	mh_db_release(pool, db);
	mh_ssr_task t = {.src.name = "A", .connexion_ms = 100};
	t.feeder.ssr.opts.max_age_clock_s = 60;
	mh_ssr_stats st = {.has_age_clock = true, .age_clock_s = 120};
	char status[16] = "up";
	suivre_horloge(&ctx, &t, &st, 60101, status);
	assert(!t.perimee);
	suivre_horloge(&ctx, &t, &st, 60102, status);
	assert(t.perimee && !strcmp(status, "stale"));
	suivre_horloge(&ctx, &t, &st, 60103, status);
	db = db_get(&ctx);
	compter(db, 1, 1);
	mh_db_release(pool, db);
	st.age_clock_s = 1;
	suivre_horloge(&ctx, &t, &st, 60104, status);
	db = db_get(&ctx);
	compter(db, 0, 1);
	assert(mh_alert_raise(db, "ssr:source:A", "warning", "ssr", "A"));
	assert(mh_alert_raise(db, "ssr:source:B", "warning", "ssr", "B"));
	assert(mh_alert_raise(db, "ssr:source:ANCIEN", "warning", "ssr", "ANCIEN"));
	compter(db, 3, 4);
	resoudre_sources_absentes(db, true);
	compter(db, 1, 4);
	assert(!mh_alert_resolve(db, "ssr:source:B"));
	assert(!mh_alert_resolve(db, "ssr:source:ANCIEN"));
	resoudre_sources_absentes(db, false);
	compter(db, 0, 4);
	mh_db_release(pool, db);
	mh_db_pool_close(pool);
	return 0;
}
