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

/* Tâche locale, sans lecteur NTRIP. Arrêt par le même chemin que le service. */
static void *termine(void *arg)
{
	return arg;
}

static mh_ssr_task *locale(int id)
{
	mh_ssr_task *t = calloc(1, sizeof *t);
	assert(t);
	t->src = (mh_ssr_source){.id = id, .priority = id, .name = strdup(id == 1 ? "A" : "SECOURS"),
				.kind = strdup("ssr"), .failover_group = strdup("GR")};
	assert(!pthread_mutex_init(&t->mu_stats, nullptr));
	assert(!pthread_mutex_init(&t->mu_status, nullptr));
	assert(!pthread_mutex_init(&t->mu_feeder, nullptr));
	ge_feeder_new(&t->feeder);
	t->feeder.ssr.opts.max_age_clock_s = 60;
	t->feeder.ssr.sats = calloc(1, sizeof *t->feeder.ssr.sats);
	assert(t->feeder.ssr.sats);
	t->feeder.ssr.n_sats = 1;
	t->feeder.ssr.sats[0].clock.has = true;
	t->connexion_ms = mono_ms() - 70000;
	snprintf(t->status, sizeof t->status, "up");
	assert(!pthread_create(&t->th, nullptr, termine, nullptr));
	return t;
}

static void etat(const mh_ssr_ctx *x, mh_ssr_loop *lp, int age, int age_b, int elu, int ouvertes, int total)
{
	int64_t now = mh_ssr_now_ms();
	for (mh_ssr_task *t = lp->tasks; t; t = t->next) {
		t->stats.last_rx_ms = now;
		t->feeder.ssr.sats[0].clock.s.epoch = epoch_now(now - (t == lp->tasks ? age : t->src.id == 2 ? age_b : 12) * 1000);
	}
	mh_ssr_stats_tick(x, lp->tasks, now);
	for (int i = 0; i < 2; i++)
		mh_ssr_combine_once(x, &lp->sc, lp->tasks, &lp->pub, &lp->iod, &lp->last_active);
	assert(lp->last_active.n == (elu ? 1u : 0u));
	assert(!elu || lp->last_active.ids[0] == elu);
	mh_db *db = db_get(x);
	PGresult *r = mh_q(db, "SELECT count(*) FILTER(WHERE resolved_at IS NULL),count(*) FROM alerts "
				"WHERE key='ssr:failover:GR'", 0, nullptr, nullptr);
	assert(mh_db_ok(r) && mh_db_i64(r, 0, 0) == ouvertes && mh_db_i64(r, 0, 1) == total);
	PQclear(r);
	mh_db_release(x->pool, db);
}

static void relever(const mh_ssr_ctx *x, mh_ssr_loop *lp, int age, int elu, int ouvertes, int total)
{
	etat(x, lp, age, 12, elu, ouvertes, total);
}

static void groupes(const mh_ssr_ctx *x)
{
	mh_ssr_loop lp;
	mh_ssr_loop_init(&lp);
	lp.tasks = locale(1);
	lp.tasks->next = locale(2);
	mh_db *db = db_get(x);
	assert(mh_alert_raise(db, "ssr:failover:GR", "warning", "ssr", "reprise"));
	resoudre_sources_absentes(db, true);
	mh_db_release(x->pool, db);
	for (int i = 0; i < 4; i++)
		etat(x, &lp, 12, 12, 1, 0, 2);
	etat(x, &lp, 70, 12, 2, 0, 2);
	etat(x, &lp, 70, 12, 2, 1, 3);
	etat(x, &lp, 70, 70, 0, 1, 3);
	etat(x, &lp, 70, 70, 0, 1, 3);
	etat(x, &lp, 70, 12, 2, 1, 3);
	etat(x, &lp, 12, 12, 1, 0, 3);
	lp.tasks->next->next = locale(3);
	etat(x, &lp, 70, 70, 3, 0, 3);
	etat(x, &lp, 70, 70, 3, 1, 4);
	etat(x, &lp, 70, 12, 2, 1, 4);
	etat(x, &lp, 12, 12, 1, 0, 4);
	db = db_get(x);
	assert(mh_alert_raise(db, "ssr:failover:GR", "warning", "ssr", "arrêt"));
	resoudre_sources_absentes(db, false);
	assert(!mh_alert_resolve(db, "ssr:failover:GR"));
	mh_db_release(x->pool, db);
	/* Au rechargement, GR a disparu et GR2 reste actif, même sans élu. */
	db = db_get(x);
	assert(mh_alert_raise(db, "ssr:failover:GR", "warning", "ssr", "ancien"));
	assert(mh_alert_raise(db, "ssr:failover:GR2", "warning", "ssr", "courant"));
	mh_db_release(x->pool, db);
	mh_ssr_source sources[3];
	size_t n = 0;
	for (mh_ssr_task *t = lp.tasks; t; t = t->next) {
		assert(n < 3);
		free(t->src.failover_group);
		t->src.failover_group = strdup("GR2");
		sources[n++] = t->src;
	}
	sync_sources(x, &lp.tasks, sources, n);
	db = db_get(x);
	assert(!mh_alert_resolve(db, "ssr:failover:GR"));
	assert(mh_alert_resolve(db, "ssr:failover:GR2"));
	mh_db_release(x->pool, db);
	mh_ssr_loop_free(&lp);
	puts("SSR : groupe renommé et groupe maintenu");
	puts("SSR : reprise, panne totale, retour partiel à trois sources et arrêt");
}

static void cycles(const mh_ssr_ctx *x)
{
	mh_ssr_loop lp;
	mh_ssr_loop_init(&lp);
	lp.tasks = locale(1);
	for (int i = 0; i < 5; i++) {
		relever(x, &lp, 12, 1, 0, 0);
		relever(x, &lp, 64, 0, 0, 0);
	}
	relever(x, &lp, 65, 0, 0, 0);
	assert(lp.tasks->perimee);
	lp.tasks->next = locale(2);
	for (int i = 0; i < 5; i++) {
		relever(x, &lp, 12, 1, 0, 0);
		relever(x, &lp, 64, 2, 0, 0);
		assert(!lp.tasks->perimee);
	}
	relever(x, &lp, 65, 2, 1, 1);
	relever(x, &lp, 70, 2, 1, 1);
	relever(x, &lp, 12, 1, 0, 1);
	mh_db *db = db_get(x);
	compter(db, 0, 6);
	assert(mh_alert_raise(db, "ssr:source:A", "warning", "ssr", "A"));
	mh_db_release(x->pool, db);
	sync_sources(x, &lp.tasks, nullptr, 0);
	assert(!lp.tasks);
	db = db_get(x);
	compter(db, 0, 7);
	assert(mh_alert_raise(db, "ssr:source:ANCIEN", "warning", "ssr", "ANCIEN"));
	mh_db_release(x->pool, db);
	assert(!reload(x, &lp) && lp.has_sc && !lp.sc.enabled);
	db = db_get(x);
	compter(db, 0, 8);
	assert(mh_alert_raise(db, "ssr:source:A", "warning", "ssr", "A"));
	mh_db_release(x->pool, db);
	lp.sc.enabled = true;
	lp.tasks = locale(1);
	assert(!reload(x, &lp) && !lp.tasks && !lp.sc.enabled);
	db = db_get(x);
	compter(db, 0, 9);
	mh_db_release(x->pool, db);
	mh_ssr_loop_free(&lp);
	puts("SSR : 5 cycles isolés, 5 avec secours, bascule confirmée, retour, retrait et extinction");
}

int main(void)
{
	const char *url = getenv("MH_PUB_DB_URL");
	assert(url && *url);
	mh_db_pool *pool = mh_db_pool_open(url, 1);
	assert(pool);
	mh_config cfg = {0};
	mh_ssr_ctx ctx = {.pool = pool, .cfg = &cfg};
	mh_db *db = db_get(&ctx);
	assert(db);
	PGresult *r = mh_db_exec_script(db,
		"SET search_path = pg_temp;"
		"CREATE TEMP TABLE alerts (key text,level text,source text,mountpoint text,message text,"
		" data jsonb,resolved_at timestamptz,notified_at timestamptz,resolve_notified_at timestamptz,owner_notified_at timestamptz,"
		" acked_at timestamptz,acked_by text);"
		"CREATE UNIQUE INDEX ON alerts (key) WHERE resolved_at IS NULL;"
		"CREATE TEMP TABLE settings (key text,value jsonb);"
		"CREATE TEMP TABLE ssr_source_state (source_id bigint PRIMARY KEY,status text,detail text,"
		"updated_at timestamptz,since timestamptz,last_rx_at timestamptz,bytes bigint,frames bigint,"
		"messages bigint,msg_counts jsonb,n_sats int,n_orbit int,n_clock int,n_code_bias int,n_phase_bias int,"
		"n_eph int,age_orbit_s float,age_clock_s float,provider_id int,solution_id int,auth_present bool,"
		"crs_announced jsonb,crs_check text,stale_rejected bigint,older_ignored bigint,active bool);"
		"CREATE TEMP TABLE ssr_state (id int,status text,detail text,since timestamptz,updated_at timestamptz,"
		"last_combined_at timestamptz,n_sats int,n_providers int,n_eph int,spread_orbit_m float,spread_clock_m float,"
		"messages_sent bigint,bytes_sent bigint,iod_ssr int,sats jsonb,atmo jsonb);"
		"CREATE TEMP VIEW ssr_config AS SELECT 1 id,false enabled,'SIM' output_mountpoint,'' output_password,"
		"5 update_interval_s,1 max_clock_dev_m,1 max_orbit_dev_m,1 min_providers,NULL phase_bias_from,"
		"1 provider_id,1 solution_id,NULL ppp_mountpoint,5 ppp_interval_s,5 ppp_log_interval_s,1 ppp_offset_warn_m,"
		"false ppp_ar,false atmo_enabled,false ppp_iono_constraint,false eph_enabled,'E' eph_mountpoint,"
		"false ginan_enabled,'G' ginan_mountpoint,NULL ginan_orbit_mountpoint;"
		"CREATE TEMP TABLE ssr_sources (name text,enabled boolean,id serial);"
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
	cycles(&ctx);
	groupes(&ctx);
	mh_db_pool_close(pool);
	return 0;
}
