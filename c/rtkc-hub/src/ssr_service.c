/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Service de combinaison SSR : port de crates/hub/src/bin/gnss_ssr.rs (voir ssr_service.h).
 */
#include "ssr_service.h"
#include "choix_ssr.h"

#include <inttypes.h>
#include <math.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "ginan_db.h"
#include "json.h"
#include "log.h"
#include "ppp.h"
#include "ssr_ages.h"
#include "text.h"
#include "gnss_codec/gc_crs.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_ssr.h"
#include "gnss_engine/ge_atmo.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ outils */

static _Atomic int64_t fixed_now_ms;

void mh_ssr_clock_fix(int64_t ms)
{
	fixed_now_ms = ms;
}

int64_t mh_ssr_now_ms(void)
{
	int64_t f = fixed_now_ms;
	if (f)
		return f;
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static bool stopped(const mh_ssr_task *t)
{
	return (t->ctx->stop && *t->ctx->stop) || t->cancel;
}

/* Attente interrompue par l'arrêt ; faux si arrêté. */
static bool pause_ms(const mh_ssr_task *t, int64_t ms)
{
	int64_t end = mono_ms() + ms;
	while (!stopped(t)) {
		int64_t left = end - mono_ms();
		if (left <= 0)
			return true;
		if (left > 200)
			left = 200;
		struct timespec ts = {(time_t)(left / 1000), (long)(left % 1000) * 1000000};
		nanosleep(&ts, nullptr);
	}
	return false;
}

/* streams::jitter : recul × uniforme[0,5 ; 1,0], jamais moins de 2 s. */
static int64_t jitter(int64_t backoff_ms)
{
	uint64_t u = 0;
	if (RAND_bytes((unsigned char *)&u, sizeof u) != 1)
		u = UINT64_MAX;
	double f = 0.5 + 0.5 * ((double)u / 18446744073709551615.0);
	int64_t d = (int64_t)((double)backoff_ms * f);
	return d < 2000 ? 2000 : d;
}

static ge_epoch epoch_now(int64_t ms)
{
	return ge_epoch_from_unix_utc((double)ms / 1000.0, nullptr);
}

static mh_db *db_get(const mh_ssr_ctx *x)
{
	return mh_db_acquire(x->pool, 30000);
}

static void alert(const mh_ssr_ctx *x, bool raise, const char *key, const char *mp, const char *msg)
{
	mh_db *db = db_get(x);
	if (!db)
		return;
	if (raise)
		(void)mh_alert_raise_data(db, key, "warning", "ssr", mp, msg, nullptr);
	else
		(void)mh_alert_resolve(db, key);
	mh_db_release(x->pool, db);
}

static void set_source_status(const mh_ssr_ctx *x, int64_t id, const char *status, const char *detail)
{
	mh_db *db = db_get(x);
	if (!db)
		return;
	mh_ssr_set_source_status(db, id, status, detail);
	mh_db_release(x->pool, db);
}

static void set_status(mh_ssr_task *t, const char *s)
{
	pthread_mutex_lock(&t->mu_status);
	snprintf(t->status, sizeof t->status, "%s", s);
	pthread_mutex_unlock(&t->mu_status);
}

void mh_ssr_task_status(mh_ssr_task *t, char out[16])
{
	pthread_mutex_lock(&t->mu_status);
	memcpy(out, t->status, 16);
	pthread_mutex_unlock(&t->mu_status);
}

int mh_ssr_task_stats(mh_ssr_task *t, mh_ssr_stats *out)
{
	pthread_mutex_lock(&t->mu_stats);
	int rc = mh_ssr_stats_copy(&t->stats, out);
	pthread_mutex_unlock(&t->mu_stats);
	return rc;
}

/* ------------------------------------------------------------------ lecture d'une source */

/* note_crs : repère annoncé retenu, alerte s'il n'est pas IGS20 (ITRF2020). */
static void note_crs(mh_ssr_task *t, const gc_announced_crs *c)
{
	const char *check;
	switch (gc_crs_family_of(c->name, c->name_len)) {
	case GC_CRS_ITRF2020:
		check = "ok";
		break;
	case GC_CRS_UNKNOWN:
		check = "inconnu";
		break;
	default:
		check = "different";
	}
	char *name = strndup(c->name, c->name_len);
	if (!name)
		return;
	pthread_mutex_lock(&t->mu_stats);
	bool changed = !t->stats.crs_announced || strcmp(t->stats.crs_announced, name) != 0;
	char *keep = strdup(name);
	if (keep) {
		free(t->stats.crs_announced);
		t->stats.crs_announced = keep;
	}
	t->stats.crs_check = check;
	pthread_mutex_unlock(&t->mu_stats);
	if (!changed) {
		free(name);
		return;
	}
	char key[512];
	snprintf(key, sizeof key, "ssr:crs:%s", t->src.name);
	if (!strcmp(check, "ok")) {
		mh_info("source SSR %s : repère annoncé %s (attendu)", t->src.name, name);
		alert(t->ctx, false, key, nullptr, nullptr);
	} else {
		mh_warn("source SSR %s : repère annoncé %s (%s)", t->src.name, name, check);
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_putf(&m,
			    "source SSR %s : repère annoncé « %s », alors que le hub suppose IGS20 (ITRF2020) pour les "
			    "corrections SSR",
			    t->src.name, name);
		if (!mh_buf_failed(&m))
			alert(t->ctx, true, key, nullptr, m.data);
		mh_buf_free(&m);
	}
	free(name);
}

bool mh_ssr_feed_chunk(mh_ssr_task *t, gc_framer *framer, const uint8_t *buf, size_t n, gc_announced_crs *crs)
{
	int64_t now_ms = mh_ssr_now_ms();
	ge_epoch now = epoch_now(now_ms);
	bool has_crs = false;
	pthread_mutex_lock(&t->mu_feeder);
	ge_feed_stats before = t->feeder.stats;
	/* Comptage par type avant distribution (le Feeder ne garde pas le détail). */
	uint16_t *counts = nullptr;
	size_t nc = 0, cc = 0;
	if (gc_framer_push(framer, buf, n) == GC_OK) {
		gc_frame fr;
		while (gc_framer_next_frame(framer, &fr) == GC_OK) {
			size_t off, pl;
			gc_frame_payload(fr.raw, fr.len, &off, &pl);
			uint16_t ty = gc_msg_type(fr.raw + off, pl);
			if (ty == GC_MSG_SERVICE_CRS || ty == GC_MSG_RTCM_CRS) {
				gc_announced_crs c;
				if (gc_decode_crs(fr.raw + off, pl, &c) == GC_OK) {
					*crs = c;
					has_crs = true;
				}
			}
			if (nc == cc) {
				size_t ncap = cc ? cc * 2 : 64;
				uint16_t *v = realloc(counts, ncap * sizeof *v);
				if (!v)
					continue;
				counts = v;
				cc = ncap;
			}
			counts[nc++] = ty;
		}
	}
	ge_epoch_obs *eo = nullptr;
	size_t neo = 0;
	(void)ge_feeder_push(&t->feeder, buf, n, now, &eo, &neo);
	for (size_t i = 0; i < neo; i++)
		ge_epoch_obs_free(&eo[i]);
	free(eo);
	ge_feed_stats after = t->feeder.stats;
	pthread_mutex_lock(&t->mu_stats);
	mh_ssr_stats *s = &t->stats;
	s->bytes += n;
	s->frames += after.frames - before.frames;
	s->messages += (after.ssr - before.ssr) + (after.ephemerides - before.ephemerides);
	for (size_t i = 0; i < nc; i++)
		(void)mh_ssr_stats_count(s, counts[i]);
	if (after.ssr > before.ssr || after.ephemerides > before.ephemerides)
		s->last_rx_ms = mh_ssr_now_ms();
	pthread_mutex_unlock(&t->mu_stats);
	pthread_mutex_unlock(&t->mu_feeder);
	free(counts);
	return has_crs;
}

/* Une session connectée : lit jusqu'à la fin, une erreur ou le silence. */
static void read_session(mh_ssr_task *t, mh_ntrip *c)
{
	uint8_t *buf = malloc(16 * 1024);
	if (!buf)
		return;
	/* Tramage propre au comptage et au repère annoncé : persistant, pour ne pas perdre les trames
	 * à cheval sur deux lectures. */
	gc_framer framer;
	gc_framer_init(&framer);
	/* Nouvelle session : un paquet entamé sur l'ancienne ne doit pas être complété par celle-ci. */
	pthread_mutex_lock(&t->mu_feeder);
	ge_feeder_reset_framing(&t->feeder);
	pthread_mutex_unlock(&t->mu_feeder);
	int64_t silent_s = t->ctx->cfg->silent_after_s > 30 ? t->ctx->cfg->silent_after_s : 30;
	for (;;) {
		size_t n = 0;
		char err[1024] = "";
		int rc = mh_ntrip_read(c, buf, 16 * 1024, mono_ms() + silent_s * 1000, &n, err, sizeof err);
		if (stopped(t))
			break;
		if (rc == 1 && n > 0) {
			gc_announced_crs crs;
			if (mh_ssr_feed_chunk(t, &framer, buf, n, &crs))
				note_crs(t, &crs);
			continue;
		}
		if (rc == 1 || rc == 0) {
			mh_warn("source SSR %s : fin de flux", t->src.name);
		} else if (rc == 2) {
			mh_warn("source SSR %s : muette depuis %" PRId64 " s", t->src.name, silent_s);
			set_status(t, "silent");
		} else {
			mh_warn("source SSR %s : %s", t->src.name, err);
		}
		break;
	}
	gc_framer_free(&framer);
	free(buf);
}

static void *reader(void *arg)
{
	mh_ssr_task *t = arg;
	int64_t backoff = 2000;
	char key[512];
	snprintf(key, sizeof key, "ssr:source:%s", t->src.name);
	while (!stopped(t)) {
		/* Compte réservé à une autre machine : jamais de connexion. */
		if (mh_ssr_uses_reserved_account(&t->src)) {
			set_status(t, "reserved");
			set_source_status(t->ctx, t->src.id, "reserved",
					  "compte réservé à une autre machine (SSR_RESERVED_ACCOUNTS) : aucune connexion");
			if (!pause_ms(t, 60000))
				break;
			continue;
		}
		set_status(t, "connecting");
		set_source_status(t->ctx, t->src.id, "connecting", nullptr);
		mh_ssr_ep e;
		char err[2048] = "";
		mh_ntrip *c = nullptr;
		if (mh_ssr_endpoint(&t->src, t->ctx->cfg->caster_host, t->ctx->cfg->caster_port, &e) == 0) {
			mh_ntrip_ep ep = {.host = e.host,
					  .port = e.port,
					  .user = e.password ? e.user : nullptr,
					  .password = e.password,
					  .agent = t->ctx->agent,
					  .cancel = &t->cancel,
					  .tls = e.tls,
					  .ca_file = e.has_ca ? e.ca_file : nullptr};
			c = mh_ntrip_connect(&ep, t->src.mountpoint, err, sizeof err);
			mh_ssr_ep_free(&e);
		} else {
			snprintf(err, sizeof err, "mémoire");
		}
		if (stopped(t)) {
			if (c)
				mh_ntrip_close(c);
			break;
		}
		if (c) {
			backoff = 2000;
			atomic_store(&t->connexion_ms, mono_ms());
			set_status(t, "up");
			alert(t->ctx, false, key, nullptr, nullptr);
			read_session(t, c);
			mh_ntrip_close(c);
			if (stopped(t))
				break;
		} else {
			mh_debug("source SSR %s : connexion impossible (%s)", t->src.name, err);
			set_status(t, "down");
			set_source_status(t->ctx, t->src.id, "down", err);
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_putf(&m, "source SSR %s injoignable : %s", t->src.name, err);
			if (!mh_buf_failed(&m))
				alert(t->ctx, true, key, nullptr, m.data);
			mh_buf_free(&m);
		}
		if (!pause_ms(t, jitter(backoff)))
			break;
		backoff = backoff * 2 > 60000 ? 60000 : backoff * 2;
	}
	t->done = true;
	return nullptr;
}

mh_ssr_task *mh_ssr_task_start(const mh_ssr_ctx *ctx, const mh_ssr_source *s)
{
	mh_ssr_task *t = calloc(1, sizeof *t);
	if (!t)
		return nullptr;
	if (mh_ssr_source_copy(s, &t->src) != 0) {
		free(t);
		return nullptr;
	}
	t->ctx = ctx;
	pthread_mutex_init(&t->mu_feeder, nullptr);
	pthread_mutex_init(&t->mu_stats, nullptr);
	pthread_mutex_init(&t->mu_status, nullptr);
	ge_feeder_new(&t->feeder);
	snprintf(t->status, sizeof t->status, "connecting");
	if (pthread_create(&t->th, nullptr, reader, t) != 0) {
		ge_feeder_free(&t->feeder);
		pthread_mutex_destroy(&t->mu_feeder);
		pthread_mutex_destroy(&t->mu_stats);
		pthread_mutex_destroy(&t->mu_status);
		mh_ssr_source_free(&t->src);
		free(t);
		return nullptr;
	}
	return t;
}

void mh_ssr_task_stop(mh_ssr_task *t)
{
	if (!t)
		return;
	t->cancel = true;
	pthread_join(t->th, nullptr);
	ge_feeder_free(&t->feeder);
	mh_ssr_stats_free(&t->stats);
	mh_ssr_source_free(&t->src);
	pthread_mutex_destroy(&t->mu_feeder);
	pthread_mutex_destroy(&t->mu_stats);
	pthread_mutex_destroy(&t->mu_status);
	free(t);
}

/* ------------------------------------------------------------------ statistiques */

/* Âge minimal (fold(None, min)) des corrections d'orbite (orbit) ou d'horloge (!orbit). */
static bool min_age(const ge_ssr_store *st, ge_epoch now, bool orbit, double *out)
{
	bool has = false;
	double m = 0.0;
	for (size_t i = 0; i < st->n_sats; i++) {
		const ge_ssr_sat *x = &st->sats[i];
		bool h = orbit ? x->orbit.has : x->clock.has;
		if (!h)
			continue;
		double a = ge_epoch_diff(now, orbit ? x->orbit.s.epoch : x->clock.s.epoch);
		m = has ? fmin(m, a) : a;
		has = true;
	}
	*out = m;
	return has;
}

void mh_ssr_refresh_stats(mh_ssr_task *t, ge_epoch now)
{
	pthread_mutex_lock(&t->mu_feeder);
	pthread_mutex_lock(&t->mu_stats);
	const ge_ssr_store *ss = &t->feeder.ssr;
	mh_ssr_stats *s = &t->stats;
	s->n_sats = ss->n_sats;
	s->n_orbit = s->n_clock = s->n_code_bias = s->n_phase_bias = 0;
	for (size_t i = 0; i < ss->n_sats; i++) {
		s->n_orbit += ss->sats[i].orbit.has;
		s->n_clock += ss->sats[i].clock.has;
		s->n_code_bias += ss->sats[i].n_code_bias > 0;
		s->n_phase_bias += ss->sats[i].n_phase_bias > 0;
	}
	s->n_eph = ge_nav_store_len(&t->feeder.nav);
	s->has_provider_id = ss->has_provider_id;
	s->provider_id = ss->provider_id;
	s->stale_rejected = ss->stale_rejected;
	s->older_ignored = ss->older_ignored;
	s->has_solution_id = ss->has_solution_id;
	s->solution_id = ss->solution_id;
	s->has_age_orbit = min_age(ss, now, true, &s->age_orbit_s);
	s->has_age_clock = min_age(ss, now, false, &s->age_clock_s);
	pthread_mutex_unlock(&t->mu_stats);
	pthread_mutex_unlock(&t->mu_feeder);
}

/* Âges des corrections par constellation (PROPRE AU HUB C, docs/hub-c/ssr-observe.md) : réglage
 * « ssr:ages_detail » allumé (éteint par défaut, ou illisible : rien d'écrit). */
static bool ages_allumes(const mh_ssr_ctx *ctx)
{
	mh_db *db = db_get(ctx);
	if (!db)
		return false;
	const char *v[1] = {MH_SSR_AGES_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	bool on = false;
	if (mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) &&
	    !mh_ssr_ages_reglage_lire(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), &on))
		on = false;
	PQclear(r);
	mh_db_release(ctx->pool, db);
	return on;
}

/* Âges de la source `t` écrits dans ssr_source_ages, seulement si le réglage est toujours allumé
 * au moment de l'écriture (l'extinction efface la table : rien n'y revient ensuite). */
static void ages_ecrire(const mh_ssr_ctx *ctx, mh_ssr_task *t, ge_epoch now)
{
	pthread_mutex_lock(&t->mu_feeder);
	const ge_ssr_store *ss = &t->feeder.ssr;
	json_t *d = mh_ssr_ages_json(ss, now, ss->opts.max_age_orbit_s, ss->opts.max_age_clock_s);
	pthread_mutex_unlock(&t->mu_feeder);
	char *txt = d ? json_dumps(d, JSON_COMPACT) : nullptr;
	json_decref(d);
	if (!txt) {
		mh_warn("âges de la source %s : mémoire", t->src.name);
		return;
	}
	char id[24];
	snprintf(id, sizeof id, "%" PRId64, t->src.id);
	mh_db *db = db_get(ctx);
	if (db) {
		const char *v[3] = {id, txt, MH_SSR_AGES_CLE};
		PGresult *r = mh_q(db,
				   "INSERT INTO ssr_source_ages (source_id, ages, updated_at)\n"
				   "SELECT $1::bigint, $2::jsonb, now()\n"
				   " WHERE EXISTS (SELECT 1 FROM settings WHERE key = $3 AND value->'enabled' = 'true'::jsonb)\n"
				   "   AND EXISTS (SELECT 1 FROM ssr_sources WHERE id = $1::bigint)\n"
				   "ON CONFLICT (source_id) DO UPDATE SET ages = EXCLUDED.ages, updated_at = now()",
				   3, v, nullptr);
		if (!mh_db_ok(r))
			mh_warn("âges de la source %s : %s", t->src.name, PQresultErrorMessage(r));
		PQclear(r);
		mh_db_release(ctx->pool, db);
	}
	free(txt);
}

static void suivre_horloge(const mh_ssr_ctx *ctx, mh_ssr_task *t, const mh_ssr_stats *st,
			   int64_t maintenant, char status[16])
{
	char key[512];
	snprintf(key, sizeof key, "ssr:source:%s", t->src.name);
	if (retard_confirme(t, st, maintenant)) {
		char motif[640];
		snprintf(motif, sizeof motif, "source SSR %s : corrections d’horloge périmées", t->src.name);
		snprintf(status, 16, "stale");
		alert(ctx, true, key, nullptr, motif);
		t->perimee = true;
	} else if (t->perimee) {
		alert(ctx, false, key, nullptr, nullptr);
		t->perimee = false;
	}
}

void mh_ssr_stats_tick(const mh_ssr_ctx *ctx, mh_ssr_task *tasks, int64_t now_ms)
{
	ge_epoch now = epoch_now(now_ms);
	int64_t silent_ms = (ctx->cfg->silent_after_s > 30 ? ctx->cfg->silent_after_s : 30) * 1000;
	bool ages = tasks && ages_allumes(ctx);
	for (mh_ssr_task *t = tasks; t; t = t->next) {
		mh_ssr_refresh_stats(t, now);
		char status[16];
		mh_ssr_task_status(t, status);
		mh_ssr_stats st;
		if (mh_ssr_task_stats(t, &st) != 0)
			continue;
		if (!strcmp(status, "up") && st.last_rx_ms > 0 && now_ms - st.last_rx_ms > silent_ms)
			snprintf(status, sizeof status, "silent");
		if (!strcmp(status, "up") && !strcmp(t->src.kind, "ssr") && st.last_rx_ms > 0) {
			suivre_horloge(ctx, t, &st, mono_ms(), status);
		} else {
			t->perimees = 0;
		}
		mh_db *db = db_get(ctx);
		if (db) {
			mh_buf err;
			mh_buf_init(&err, 0);
			if (mh_ssr_store_source_stats(db, &t->src, status, &st, &err) != 0)
				mh_warn("état de la source %s : %s", t->src.name, err.data ? err.data : "");
			mh_buf_free(&err);
			mh_db_release(ctx->pool, db);
		}
		/* Une mesure par relevé des statistiques, même si plusieurs combinaisons se succèdent. */
		if (fresh(t, now_ms))
			t->indisponibles = 0;
		else if (t->indisponibles < 2)
			t->indisponibles++;
		if (ages && t->src.kind && !strcmp(t->src.kind, "ssr"))
			ages_ecrire(ctx, t, now);
		mh_ssr_stats_free(&st);
	}
}

/* ------------------------------------------------------------------ combinaison */

void mh_ssr_publisher_free(mh_ssr_publisher *p)
{
	if (p->conn)
		mh_ntrip_close(p->conn);
	free(p->mountpoint);
	if (p->password)
		mh_wipe(p->password, strlen(p->password));
	free(p->password);
	*p = (mh_ssr_publisher){0};
}

void mh_ssr_iod_free(mh_ssr_iod *i)
{
	free(i->set);
	i->set = nullptr;
	i->n_set = 0;
}

void mh_ssr_active_free(mh_ssr_active *a)
{
	free(a->ids);
	*a = (mh_ssr_active){0};
}

int mh_ssr_publisher_send(const mh_ssr_ctx *x, mh_ssr_publisher *p, uint8_t update_interval,
			  const uint8_t *b, size_t n, char *err, size_t el)
{
	mh_ntrip *conn = p->conn;
	p->conn = nullptr;
	/* IGS SSR v1.00, tableau 7 : IDF004 est constant sur une transmission. */
	if (conn && n && p->has_update_interval && p->update_interval != update_interval) {
		mh_ntrip_close(conn);
		conn = nullptr;
	}
	if (!conn) {
		p->has_update_interval = false;
		mh_ntrip_ep ep = {.host = x->cfg->caster_host,
				  .port = x->cfg->caster_port,
				  .user = "hub",
				  .password = p->password,
				  .agent = x->agent,
				  .cancel = x->stop};
		conn = mh_ntrip_source_connect(&ep, p->mountpoint, err, el);
		if (!conn)
			return -1;
	}
	/* Connexion gardée seulement si l'envoi réussit : la suivante se reconnecte. */
	if (mh_ntrip_source_send(conn, b, n, err, el) != 0) {
		mh_ntrip_close(conn);
		p->has_update_interval = false;
		return -1;
	}
	p->conn = conn;
	if (n) {
		p->update_interval = update_interval;
		p->has_update_interval = true;
	}
	p->sent_bytes += n;
	return 0;
}

/* Éphémérides de toutes les sources réunies. */
static int merged_nav(mh_ssr_task *tasks, ge_nav_store *nav)
{
	ge_nav_store_new(nav);
	int rc = 0;
	for (mh_ssr_task *t = tasks; t && rc == 0; t = t->next) {
		pthread_mutex_lock(&t->mu_feeder);
		size_t total = 0;
		(void)ge_nav_store_sats(&t->feeder.nav, nullptr, 0, &total);
		gc_sat *sats = total ? calloc(total, sizeof *sats) : nullptr;
		if (total && !sats) {
			rc = -1;
		} else {
			size_t ns = ge_nav_store_sats(&t->feeder.nav, sats, total, &total);
			for (size_t i = 0; i < ns && rc == 0; i++) {
				const ge_ephemeris *e;
				for (size_t k = 0; (e = ge_nav_store_all(&t->feeder.nav, sats[i], k)) && rc == 0; k++) {
					bool added;
					if (ge_nav_store_insert(nav, e, &added) != GC_OK)
						rc = -1;
				}
			}
		}
		free(sats);
		pthread_mutex_unlock(&t->mu_feeder);
	}
	return rc;
}

static int sat_cmp(const void *a, const void *b)
{
	const gc_sat *x = a, *y = b;
	if (x->sys != y->sys)
		return x->sys < y->sys ? -1 : 1;
	return (x->prn > y->prn) - (x->prn < y->prn);
}

static char sys_letter(gc_constellation s)
{
	switch (s) {
	case GC_GPS:
		return 'G';
	case GC_GLONASS:
		return 'R';
	case GC_GALILEO:
		return 'E';
	case GC_BEIDOU:
		return 'C';
	case GC_QZSS:
		return 'J';
	default:
		return 'S';
	}
}

static const char *sys_debug(gc_constellation s)
{
	static const char *const n[] = {"Gps", "Glonass", "Galileo", "Sbas", "Qzss", "Beidou", "Navic"};
	return s >= 0 && (int)s < 7 ? n[s] : "";
}

static void set_state(const mh_ssr_ctx *x, const char *status, const char *detail, const mh_ssr_combined_state *st)
{
	mh_db *db = db_get(x);
	if (!db)
		return;
	mh_ssr_set_state(db, status, detail, st);
	mh_db_release(x->pool, db);
}

/* f64::to_degrees */
static double deg(double r)
{
	return r * (180.0 / 3.141592653589793);
}

/* Champ atmosphérique : message ajouté à msgs, JSON de l'état dans *json (alloué, ou nullptr). */
static void atmo(const mh_ssr_ctx *x, ge_epoch now, const ge_combine_config *ccfg, uint8_t iod, ge_ssr_messages *msgs,
		 char **json)
{
	*json = nullptr;
	mh_db *db = db_get(x);
	if (!db)
		return;
	ge_station_atmo *st = nullptr;
	size_t n = 0;
	mh_buf err;
	mh_buf_init(&err, 0);
	int rc = mh_ssr_fresh_station_atmo(db, 90.0, &st, &n, &err);
	mh_db_release(x->pool, db);
	if (rc != 0) {
		mh_warn("atmosphère des bases : %s", err.data ? err.data : "");
		mh_buf_free(&err);
		return;
	}
	mh_buf_free(&err);
	mh_buf o;
	mh_buf_init(&o, 0);
	if (!n) {
		mh_buf_puts(&o, "{\"detail\":\"aucune base fixée récente (suivi PPP et extraction activés ?)\","
				"\"n_stations\":0}");
	} else {
		ge_regional_model model = {0};
		if (ge_atmo_fit(st, n, 100.0, &model) == GC_OK) {
			model.t = now;
			if (msgs->n == msgs->cap) {
				size_t cap = msgs->cap ? msgs->cap * 2 : 8;
				gc_ssr_message *v = realloc(msgs->v, cap * sizeof *v);
				if (v) {
					msgs->v = v;
					msgs->cap = cap;
				}
			}
			if (msgs->n < msgs->cap && ge_atmo_to_message(&model, ccfg, iod, &msgs->v[msgs->n]) == GC_OK)
				msgs->n++;
			double zwd0 = 0.0;
			bool has_zwd = ge_regional_zwd_at(&model, model.lat0, model.lon0, model.h0, &zwd0) == GC_OK;
			bool has_sig = false;
			double sig = 0.0;
			for (size_t i = 0; i < model.n_zwd_nodes; i++) {
				sig = has_sig ? fmax(sig, model.zwd_nodes[i].sigma) : model.zwd_nodes[i].sigma;
				has_sig = true;
			}
			/* json!({…}) : clés triées (Map de serde_json) */
			mh_buf_puts(&o, "{\"grad_lat_tecu_deg\":");
			mh_json_put_f64(model.a[1], &o);
			mh_buf_puts(&o, ",\"grad_lon_tecu_deg\":");
			mh_json_put_f64(model.a[2], &o);
			mh_buf_puts(&o, ",\"h0\":");
			mh_json_put_f64(model.h0, &o);
			mh_buf_puts(&o, ",\"lat0\":");
			mh_json_put_f64(deg(model.lat0), &o);
			mh_buf_puts(&o, ",\"lon0\":");
			mh_json_put_f64(deg(model.lon0), &o);
			mh_buf_putf(&o, ",\"n_obs\":%zu,\"n_stations\":%zu,\"sigma_tecu\":", model.n_obs, n);
			mh_json_put_f64(model.sigma_vtec, &o);
			mh_buf_puts(&o, ",\"station_bias\":[");
			for (size_t i = 0; i < model.n_station_bias; i++) {
				const ge_station_bias *sb = &model.station_bias[i];
				mh_buf_puts(&o, i ? ",{\"station\":" : "{\"station\":");
				mh_json_put_str(sb->station.s ? sb->station.s : "", sb->station.len, &o);
				const char *sn = sys_debug(sb->sys);
				mh_buf_puts(&o, ",\"sys\":");
				mh_json_put_str(sn, strlen(sn), &o);
				mh_buf_puts(&o, ",\"tecu\":");
				mh_json_put_f64(sb->bias, &o);
				mh_buf_putc(&o, '}');
			}
			mh_buf_puts(&o, "],\"stations\":[");
			for (size_t i = 0; i < n; i++) {
				if (i)
					mh_buf_putc(&o, ',');
				mh_json_put_str(st[i].station.s ? st[i].station.s : "", st[i].station.len, &o);
			}
			mh_buf_puts(&o, "],\"vtec_tecu\":");
			mh_json_put_f64(model.a[0], &o);
			mh_buf_puts(&o, ",\"zwd_m\":");
			if (has_zwd)
				mh_json_put_f64(zwd0, &o);
			else
				mh_buf_puts(&o, "null");
			mh_buf_puts(&o, ",\"zwd_sigma_m\":");
			if (has_sig)
				mh_json_put_f64(sig, &o);
			else
				mh_buf_puts(&o, "null");
			mh_buf_putf(&o, ",\"zwd_stations\":%zu}", model.n_zwd_nodes);
			ge_regional_model_free(&model);
		}
	}
	for (size_t i = 0; i < n; i++)
		ge_station_atmo_free(&st[i]);
	free(st);
	if (o.len && !mh_buf_failed(&o))
		*json = mh_buf_steal(&o, nullptr);
	mh_buf_free(&o);
}

static void alerte_bascule(const mh_ssr_ctx *x, mh_ssr_task *t, const char *g, bool active)
{
	mh_buf k, m;
	mh_buf_init(&k, 0);
	mh_buf_init(&m, 0);
	mh_buf_putf(&k, "ssr:failover:%s", g);
	if (active)
		mh_buf_putf(&m, "source SSR %s hors service : bascule dans le groupe %s", t->src.name, g);
	if (!mh_buf_failed(&k) && !mh_buf_failed(&m)) {
		alert(x, active, k.data, nullptr, m.data);
	}
	mh_buf_free(&k);
	mh_buf_free(&m);
}

/* Le choix du flux est immédiat. Seule l'annonce attend deux relevés.
 * Les groupes et les élus sont encore dans le même ordre, avant le tri. */
static void suivre_bascules(const mh_ssr_ctx *x, mh_ssr_task *tasks, mh_ssr_task **ord, char **groups, size_t no)
{
	/* La clé appartient au groupe. Sans élu, ou sur un seul relevé manqué,
	 * conserver la dernière décision, même lors d'une panne totale. */
	for (size_t i = 0; i < no; i++) {
		mh_ssr_task *perdue = nullptr;
		bool incertain = false;
		for (mh_ssr_task *t = tasks; t; t = t->next) {
			if (strcmp(t->src.kind, "ssr") || t->src.priority > ord[i]->src.priority ||
			    (t->src.priority == ord[i]->src.priority && t->src.id >= ord[i]->src.id))
				continue;
			char *g = mh_ssr_group(&t->src);
			if (!g) {
				incertain = true;
				continue;
			}
			bool meme = !strcmp(groups[i], g);
			free(g);
			if (!meme)
				continue;
			incertain = true;
			if (t->indisponibles >= 2 && (!perdue || t->src.priority < perdue->src.priority ||
			    (t->src.priority == perdue->src.priority && t->src.id < perdue->src.id)))
				perdue = t;
		}
		if (perdue || !incertain)
			alerte_bascule(x, perdue, groups[i], perdue != nullptr);
	}
}

/* Source dont les horloges arrivent si lentement qu'elle est quittée entre deux envois : elle ne reprend la place d'une
 * autre source du groupe qu'après une minute de bonne cadence, pour ne pas aller et venir. */
static bool trop_lente(const mh_ssr_task *t, int64_t now_ms)
{
	return t->lente_ms > 0 && now_ms - t->lente_ms < 60000;
}

void mh_ssr_combine_once(const mh_ssr_ctx *x, const mh_ssr_config *sc, mh_ssr_task *tasks, mh_ssr_publisher *p,
			 mh_ssr_iod *iod, mh_ssr_active *last_active)
{
	int64_t now_ms = mh_ssr_now_ms();
	ge_epoch now = epoch_now(now_ms);
	/* Bascule : par groupe, la source la plus prioritaire qui reçoit (données < 30 s). */
	size_t nt = 0;
	for (mh_ssr_task *t = tasks; t; t = t->next)
		nt++;
	mh_ssr_task **ord = calloc(nt + 1, sizeof *ord);
	char **groups = calloc(nt + 1, sizeof *groups);
	int64_t *ids = calloc(nt + 1, sizeof *ids);
	size_t no = 0;
	if (!ord || !groups || !ids)
		goto out;
	for (mh_ssr_task *t = tasks; t; t = t->next) {
		if (strcmp(t->src.kind, "ssr") != 0)
			continue;
		mh_ssr_refresh_stats(t, now);
		if (!fresh(t, now_ms))
			continue;
		char *g = mh_ssr_group(&t->src);
		if (!g)
			goto out;
		size_t k = 0;
		while (k < no && strcmp(groups[k], g) != 0)
			k++;
		if (k == no) {
			groups[no] = g;
			ord[no++] = t;
			continue;
		}
		free(g);
		mh_ssr_task *b = ord[k];
		bool lt = trop_lente(t, now_ms), lb = trop_lente(b, now_ms);
		if (lt != lb ? lb : t->src.priority < b->src.priority || (t->src.priority == b->src.priority && t->src.id < b->src.id))
			ord[k] = t;
	}
	suivre_bascules(x, tasks, ord, groups, no);
	/* tri par identifiant */
	for (size_t i = 1; i < no; i++)
		for (size_t j = i; j > 0 && ord[j - 1]->src.id > ord[j]->src.id; j--) {
			mh_ssr_task *tmp = ord[j];
			ord[j] = ord[j - 1];
			ord[j - 1] = tmp;
		}
	for (size_t i = 0; i < no; i++)
		ids[i] = ord[i]->src.id;
	bool same = last_active->n == no;
	for (size_t i = 0; same && i < no; i++)
		same = last_active->ids[i] == ids[i];
	if (!same) {
		mh_buf names;
		mh_buf_init(&names, 0);
		for (size_t i = 0; i < no; i++)
			mh_buf_putf(&names, "%s%s", i ? ", " : "", ord[i]->src.name);
		mh_info("sources SSR combinées : %s", names.data ? names.data : "");
		mh_buf_free(&names);
		int64_t *keep = no ? malloc(no * sizeof *keep) : nullptr;
		if (no && !keep)
			goto out;
		if (no)
			memcpy(keep, ids, no * sizeof *keep);
		free(last_active->ids);
		last_active->ids = keep;
		last_active->n = no;
	}
	{
		mh_db *db = db_get(x);
		if (db) {
			mh_ssr_set_active(db, ids, no);
			mh_db_release(x->pool, db);
		}
	}
	const mh_ssr_source **srcs = calloc(no + 1, sizeof *srcs);
	if (!srcs)
		goto out;
	for (size_t i = 0; i < no; i++)
		srcs[i] = &ord[i]->src;
	ge_combine_config ccfg;
	mh_ssr_combine_config(sc, srcs, no, &ccfg);
	free(srcs);
	ge_nav_store nav;
	if (merged_nav(tasks, &nav) != 0) {
		ge_nav_store_free(&nav);
		goto out;
	}
	if (!no) {
		set_state(x, "waiting", "aucune source SSR active", nullptr);
		ge_nav_store_free(&nav);
		goto out;
	}
	if (!ge_nav_store_len(&nav)) {
		set_state(x, "waiting", "aucune éphéméride : ajouter une source de genre « eph » (flux d'une base)", nullptr);
		ge_nav_store_free(&nav);
		goto out;
	}
	/* Magasins verrouillés le temps de la combinaison. */
	ge_provider_input *inputs = calloc(no, sizeof *inputs);
	if (!inputs) {
		ge_nav_store_free(&nav);
		goto out;
	}
	for (size_t i = 0; i < no; i++) {
		pthread_mutex_lock(&ord[i]->mu_feeder);
		inputs[i] = (ge_provider_input){.name = ord[i]->src.name,
						.name_len = strlen(ord[i]->src.name),
						.store = &ord[i]->feeder.ssr,
						/* Ginan qui part des orbites combinées : comparé seulement. */
						.weight = mh_ssr_ginan_echo(sc, &ord[i]->src) ? 0.0 : fmax(ord[i]->src.weight, 0.0)};
	}
	ge_combine_result res = {0};
	ge_code_biases code = {0};
	ge_phase_entries phase = {0};
	int crc = ge_combine(now, &nav, inputs, no, &ccfg, &res);
	int brc = crc == GC_OK ? ge_combine_biases(now, inputs, no, &ccfg, 1.0, &code, &phase) : crc;
	for (size_t i = 0; i < no; i++)
		pthread_mutex_unlock(&ord[i]->mu_feeder);
	free(inputs);
	if (crc != GC_OK || brc != GC_OK) {
		ge_combine_result_free(&res);
		ge_code_biases_free(&code);
		ge_phase_entries_free(&phase);
		ge_nav_store_free(&nav);
		goto out;
	}
	{
		mh_db *db = db_get(x);
		for (size_t i = 0; db && i < res.n_providers && i < no; i++) {
			const ge_provider_stat *ps = &res.providers[i];
			mh_ssr_store_source_comparison(db, ord[i]->src.id, ps->clock_offset_m, ps->n_clock_offset, ps->rms,
						       ps->n_used, ps->n_rejected, ps->n_compared, now_ms);
		}
		if (db)
			mh_db_release(x->pool, db);
	}
	ge_ssr_messages msgs = {0};
	uint8_t *bytes = nullptr;
	char *atmo_json = nullptr;
	mh_buf sats;
	mh_buf_init(&sats, 0);
	if (!res.n_sats) {
		set_state(x, "waiting",
			  "aucun satellite combiné : corrections absentes, périmées ou sans éphéméride correspondante",
			  nullptr);
		goto fin;
	}
	/* IOD SSR : change quand le jeu de satellites change. */
	{
		gc_sat *set = calloc(res.n_sats, sizeof *set);
		if (!set)
			goto fin;
		for (size_t i = 0; i < res.n_sats; i++)
			set[i] = res.sats[i].sat;
		qsort(set, res.n_sats, sizeof *set, sat_cmp);
		size_t ns = 0;
		for (size_t i = 0; i < res.n_sats; i++)
			if (!ns || sat_cmp(&set[ns - 1], &set[i]) != 0)
				set[ns++] = set[i];
		/* comparaison champ par champ (les octets de remplissage de gc_sat ne comptent pas) */
		bool eq = ns == iod->n_set;
		for (size_t i = 0; eq && i < ns; i++)
			eq = sat_cmp(&set[i], &iod->set[i]) == 0;
		if (!eq) {
			iod->iod = (uint8_t)(iod->iod % 15 + 1);
			free(iod->set);
			iod->set = set;
			iod->n_set = ns;
		} else {
			free(set);
		}
	}
	if (ge_combine_to_messages(&res, &nav, &code, &phase, &ccfg, iod->iod, &msgs) != GC_OK)
		goto fin;
	/* Atmosphère régionale : champ VTEC ajusté sur les bases fixées (lignes fraîches < 90 s). */
	if (sc->atmo_enabled)
		atmo(x, now, &ccfg, iod->iod, &msgs, &atmo_json);
	size_t nb = 0, cap = 0;
	uint64_t n_msgs = 0;
	uint8_t update_interval = 0;
	for (size_t i = 0; i < msgs.n; i++) {
		/* Satellite hors plage écarté, message découpé si besoin : jamais de valeur repliée. */
		gc_ssr_encoded enc;
		if (gc_encode_ssr_igs_split(&msgs.v[i], &enc) != GC_OK)
			goto fin;
		for (size_t k = 0; k < gc_ssr_encoded_n_problems(&enc); k++) {
			char e[512];
			gc_ssr_encode_error_format(gc_ssr_encoded_problem(&enc, k), e, sizeof e);
			mh_warn("SSR combiné : %s", e);
		}
		size_t need = 0;
		for (size_t k = 0; k < enc.n_payloads; k++)
			need += enc.payload_lens[k] + 6;
		if (nb + need > cap) {
			size_t nc = cap ? cap : 4096;
			while (nc < nb + need)
				nc *= 2;
			uint8_t *v = realloc(bytes, nc);
			if (!v) {
				gc_ssr_encoded_free(&enc);
				goto fin;
			}
			bytes = v;
			cap = nc;
		}
		size_t w = 0;
		if (need && gc_ssr_encoded_frames(&enc, bytes + nb, cap - nb, &w) != GC_OK) {
			gc_ssr_encoded_free(&enc);
			goto fin;
		}
		/* Les messages du lot partagent la configuration du combiné, y compris le VTEC. */
		if (!nb && w)
			update_interval = msgs.v[i].header.update_interval;
		nb += w;
		n_msgs += enc.n_payloads;
		gc_ssr_encoded_free(&enc);
	}
	double spread_o = 0.0, spread_c = 0.0;
	mh_buf_putc(&sats, '[');
	for (size_t i = 0; i < res.n_sats; i++) {
		const ge_combined_sat *s = &res.sats[i];
		spread_o = fmax(spread_o, s->spread_orbit);
		spread_c = fmax(spread_c, s->spread_clock);
		/* json!({…}) : clés triées */
		mh_buf_putf(&sats, "%s{\"iode\":%" PRIu32 ",\"n\":%zu,\"sat\":\"%c%02u\",\"spread_clock\":", i ? "," : "",
			    s->iode, s->n_providers, sys_letter(s->sat.sys), (unsigned)s->sat.prn);
		mh_json_put_f64(s->spread_clock, &sats);
		mh_buf_puts(&sats, ",\"spread_orbit\":");
		mh_json_put_f64(s->spread_orbit, &sats);
		mh_buf_putc(&sats, '}');
	}
	mh_buf_putc(&sats, ']');
	if (mh_buf_failed(&sats))
		goto fin;
	char err[2048] = "";
	bool sent = mh_ssr_publisher_send(x, p, update_interval, bytes ? bytes : (const uint8_t *)"", nb, err,
					  sizeof err) == 0;
	p->sent_msgs += sent ? n_msgs : 0;
	mh_ssr_combined_state st = {.n_sats = res.n_sats,
				    .n_providers = no,
				    .n_eph = ge_nav_store_len(&nav),
				    .spread_orbit_m = spread_o,
				    .spread_clock_m = spread_c,
				    .messages_sent = p->sent_msgs,
				    .bytes_sent = p->sent_bytes,
				    .iod_ssr = iod->iod,
				    .sats = sats.data,
				    .atmo = atmo_json};
	if (sent) {
		set_state(x, "publishing", nullptr, &st);
		alert(x, false, "ssr:publish", nullptr, nullptr);
	} else {
		mh_buf d, m;
		mh_buf_init(&d, 0);
		mh_buf_init(&m, 0);
		mh_buf_putf(&d, "publication impossible : %s", err);
		mh_buf_putf(&m, "flux SSR combiné non publié : %s", err);
		if (!mh_buf_failed(&d) && !mh_buf_failed(&m)) {
			set_state(x, "error", d.data, &st);
			alert(x, true, "ssr:publish", sc->output_mountpoint, m.data);
		}
		mh_buf_free(&d);
		mh_buf_free(&m);
	}
fin:
	mh_buf_free(&sats);
	free(atmo_json);
	free(bytes);
	ge_ssr_messages_free(&msgs);
	ge_combine_result_free(&res);
	ge_code_biases_free(&code);
	ge_phase_entries_free(&phase);
	ge_nav_store_free(&nav);
out:
	if (groups)
		for (size_t i = 0; i < no; i++)
			free(groups[i]);
	free(groups);
	free(ord);
	free(ids);
}

/* ------------------------------------------------------------------ Ginan */

static char *env_trim(const char *k)
{
	const char *v = mh_ssr_env(k);
	if (!v)
		return nullptr;
	size_t a, l;
	mh_trim_unicode(v, strlen(v), &a, &l);
	return l ? strndup(v + a, l) : nullptr;
}

void *mh_ssr_ginan_main(void *arg)
{
	const mh_ssr_ctx *x = arg;
	char *dir = env_trim("HUB_GINAN_DIR");
	char *caster = env_trim("HUB_GINAN_CASTER");
	if (!caster) {
		mh_buf c;
		mh_buf_init(&c, 0);
		mh_buf_putf(&c, "%s:%u", x->cfg->caster_host, (unsigned)x->cfg->caster_port);
		caster = mh_buf_failed(&c) ? nullptr : mh_buf_steal(&c, nullptr);
		mh_buf_free(&c);
	}
	uint64_t every = 60;
	char *iv = env_trim("HUB_GINAN_INTERVAL_S");
	if (iv) {
		/* str::parse::<u64> : chiffres ASCII seulement, « + » de tête permis */
		const char *p = iv + (iv[0] == '+');
		uint64_t v = 0;
		bool ok = *p != 0;
		for (; ok && *p; p++) {
			if (*p < '0' || *p > '9' || v > (UINT64_MAX - (uint64_t)(*p - '0')) / 10)
				ok = false;
			else
				v = v * 10 + (uint64_t)(*p - '0');
		}
		if (ok)
			every = v;
		free(iv);
	}
	if (every < 5)
		every = 5;
	/* ANTEX chargé au premier passage où Ginan est activé. */
	bool loaded = false, has_atx = false;
	ge_antex atx = {0};
	char *last = strdup("");
	mh_ssr_task pseudo = {.ctx = x};
	while (caster && last && !stopped(&pseudo)) {
		bool on = false;
		mh_db *db = db_get(x);
		if (db) {
			PGresult *r = mh_q(db, "SELECT ginan_enabled FROM ssr_config WHERE id = 1", 0, nullptr, nullptr);
			on = mh_db_ok(r) && PQntuples(r) > 0 && !PQgetisnull(r, 0, 0) && PQgetvalue(r, 0, 0)[0] == 't';
			PQclear(r);
		}
		if (on && !loaded) {
			loaded = true;
			if (mh_antex_load(getenv("PPP_ANTEX"), &atx, &has_atx) != 0)
				has_atx = false;
		}
		double now_s = (double)mh_ssr_now_ms() / 1000.0;
		if (db) {
			mh_ginan_report r = {0};
			mh_buf err;
			mh_buf_init(&err, 0);
			if (mh_ginan_sync(db, dir, caster, has_atx ? &atx : nullptr, now_s, x->cfg->ginan_managed, &r, &err) ==
			    0) {
				mh_buf line;
				mh_buf_init(&line, 0);
				mh_buf_putf(&line, "%s : %zu station(s), %zu écartée(s)", r.status, r.n_stations, r.n_skipped);
				if (r.detail)
					mh_buf_putf(&line, " — %s", r.detail);
				if (!mh_buf_failed(&line)) {
					if (r.written || strcmp(line.data, last) != 0)
						mh_info("Ginan : %s", line.data);
					free(last);
					last = mh_buf_steal(&line, nullptr);
				}
				mh_buf_free(&line);
				mh_ginan_report_free(&r);
			} else {
				mh_warn("Ginan : %s", err.data ? err.data : "");
			}
			mh_buf_free(&err);
			mh_db_release(x->pool, db);
		}
		if (!pause_ms(&pseudo, (int64_t)(every > 86400000 ? 86400000 : every) * 1000))
			break;
	}
	free(last);
	if (has_atx)
		ge_antex_free(&atx);
	free(dir);
	free(caster);
	return nullptr;
}
static void stop_tasks(mh_ssr_task **tasks)
{
	while (*tasks) {
		mh_ssr_task *t = *tasks;
		*tasks = t->next;
		mh_ssr_task_stop(t);
	}
}

static void exec(mh_db_pool *pool, int which)
{
	mh_db *db = mh_db_acquire(pool, 30000);
	if (!db)
		return;
	PGresult *r = which == 0 ? mh_q(db, "DELETE FROM ssr_source_state", 0, nullptr, nullptr)
				 : mh_q(db,
					"DELETE FROM ssr_source_state WHERE source_id NOT IN (SELECT id FROM ssr_sources WHERE "
					"enabled)",
					0, nullptr, nullptr);
	PQclear(r);
	mh_db_release(pool, db);
}

/* Une alerte appartient au groupe, même si aucune source n'est élue ce tour-ci.
 * Comparer au dernier chargement réussi, avec les mêmes noms que la combinaison. */
static void fermer_groupes_absents(mh_db_pool *pool, const mh_ssr_source *sources, size_t n)
{
	mh_db *db = mh_db_acquire(pool, 1000);
	if (!db)
		return;
	const char prefixe[] = "ssr:failover:";
	PGresult *r = mh_q(db, "SELECT key FROM alerts WHERE resolved_at IS NULL AND key LIKE 'ssr:failover:%'",
			   0, nullptr, nullptr);
	for (int i = 0; mh_db_ok(r) && i < PQntuples(r); ++i) {
		const char *cle = PQgetvalue(r, i, 0);
		bool garder = false;
		for (size_t j = 0; !garder && j < n; ++j) {
			char *g = mh_ssr_group(&sources[j]);
			garder = !g || !strcmp(g, cle + sizeof prefixe - 1);
			free(g);
		}
		if (!garder)
			(void)mh_alert_resolve(db, cle);
	}
	PQclear(r);
	mh_db_release(pool, db);
}

/* Sources : celles qui ont changé ou fini sont arrêtées, les manquantes lancées. */
static void sync_sources(const mh_ssr_ctx *ctx, mh_ssr_task **tasks, const mh_ssr_source *wanted, size_t nw)
{
	fermer_groupes_absents(ctx->pool, wanted, nw);
	mh_ssr_task **pp = tasks;
	while (*pp) {
		mh_ssr_task *t = *pp;
		/* HashMap par identifiant : une ligne en double garde la dernière */
		const mh_ssr_source *w = nullptr;
		for (size_t i = 0; i < nw; i++)
			if (wanted[i].id == t->src.id)
				w = &wanted[i];
		if (w && mh_ssr_source_eq(w, &t->src) && !t->done) {
			pp = &t->next;
		} else {
			*pp = t->next;
			char key[512];
			snprintf(key, sizeof key, "ssr:source:%s", t->src.name);
			mh_ssr_task_stop(t);
			alert(ctx, false, key, nullptr, nullptr);
		}
	}
	exec(ctx->pool, 1);
	for (size_t i = 0; i < nw; i++) {
		bool have = false;
		for (mh_ssr_task *t = *tasks; t && !have; t = t->next)
			have = t->src.id == wanted[i].id;
		for (size_t k = i + 1; k < nw && !have; k++)
			have = wanted[k].id == wanted[i].id; /* la dernière ligne l'emporte */
		if (have)
			continue;
		mh_info("source SSR %s (%s) : %s", wanted[i].name, wanted[i].kind, wanted[i].mountpoint);
		mh_ssr_task *t = mh_ssr_task_start(ctx, &wanted[i]);
		if (!t)
			continue;
		/* liste triée par identifiant (ordre stable des parcours) */
		mh_ssr_task **ins = tasks;
		while (*ins && (*ins)->src.id < t->src.id)
			ins = &(*ins)->next;
		t->next = *ins;
		*ins = t;
	}
}


void mh_ssr_loop_init(mh_ssr_loop *lp)
{
	*lp = (mh_ssr_loop){.iod = {.iod = 1}};
}

void mh_ssr_loop_free(mh_ssr_loop *lp)
{
	stop_tasks(&lp->tasks);
	if (lp->has_pub)
		mh_ssr_publisher_free(&lp->pub);
	if (lp->has_sc)
		mh_ssr_config_free(&lp->sc);
	mh_ssr_iod_free(&lp->iod);
	mh_ssr_active_free(&lp->last_active);
	*lp = (mh_ssr_loop){0};
}

/* Rechargement de la configuration et des sources (bloc « toutes les 10 s » de main) ; faux pour
 * le `continue` du Rust (configuration ou sources illisibles, combinaison désactivée). */
static void resoudre_sources_absentes(mh_db *db, bool active)
{
	const char *v[] = {active ? "t" : "f"};
	PGresult *r = mh_q(db, "SELECT key FROM alerts WHERE resolved_at IS NULL AND (key LIKE 'ssr:failover:%' OR (key LIKE 'ssr:source:%'"
			   " AND NOT EXISTS (SELECT 1 FROM ssr_sources s WHERE $1::bool AND s.enabled"
			   " AND 'ssr:source:' || s.name = alerts.key)))", 1, v, nullptr);
	if (mh_db_ok(r)) {
		for (int i = 0; i < PQntuples(r); i++)
			(void)mh_alert_resolve(db, PQgetvalue(r, i, 0));
	} else {
		mh_warn("lecture des alertes de sources SSR impossible");
	}
	PQclear(r);
}

static bool reload(const mh_ssr_ctx *ctx, mh_ssr_loop *lp)
{
	mh_db *db = mh_db_acquire(ctx->pool, 30000);
	if (!db) {
		mh_warn("configuration SSR : pool timed out while waiting for an open connection");
		return false;
	}
	mh_ssr_config c;
	mh_buf e;
	mh_buf_init(&e, 0);
	if (mh_ssr_config_load(db, &c, &e) != 0) {
		mh_warn("configuration SSR : %s", e.data ? e.data : "");
		mh_buf_free(&e);
		mh_db_release(ctx->pool, db);
		return false;
	}
	if (!lp->has_sc || !c.enabled) {
		/* À l'arrêt, les tâches connues sont traitées ci-dessous. */
		resoudre_sources_absentes(db, c.enabled || lp->tasks != nullptr);
	}
	if (!c.enabled) {
		mh_db_release(ctx->pool, db);
		for (mh_ssr_task *t = lp->tasks; t; t = t->next) {
			char key[512];
			snprintf(key, sizeof key, "ssr:source:%s", t->src.name);
			alert(ctx, false, key, nullptr, nullptr);
		}
		stop_tasks(&lp->tasks);
		if (lp->has_pub)
			mh_ssr_publisher_free(&lp->pub);
		lp->has_pub = false;
		if (!lp->has_sc || lp->sc.enabled) {
			mh_db *d2 = mh_db_acquire(ctx->pool, 30000);
			if (d2) {
				mh_ssr_set_state(d2, "disabled", nullptr, nullptr);
				mh_db_release(ctx->pool, d2);
			}
			exec(ctx->pool, 0);
		}
		if (lp->has_sc)
			mh_ssr_config_free(&lp->sc);
		lp->sc = c;
		lp->has_sc = true;
		mh_buf_free(&e);
		return false;
	}
	if (!lp->has_pub || strcmp(lp->pub.mountpoint, c.output_mountpoint) != 0 ||
	    strcmp(lp->pub.password, c.output_password) != 0) {
		uint64_t sm = lp->has_pub ? lp->pub.sent_msgs : 0, sb = lp->has_pub ? lp->pub.sent_bytes : 0;
		if (lp->has_pub)
			mh_ssr_publisher_free(&lp->pub);
		lp->pub = (mh_ssr_publisher){.mountpoint = strdup(c.output_mountpoint),
					     .password = strdup(c.output_password),
					     .sent_msgs = sm,
					     .sent_bytes = sb};
		lp->has_pub = lp->pub.mountpoint && lp->pub.password;
		if (!lp->has_pub)
			mh_ssr_publisher_free(&lp->pub);
	}
	if (lp->has_sc)
		mh_ssr_config_free(&lp->sc);
	lp->sc = c;
	lp->has_sc = true;
	mh_ssr_source *wanted = nullptr;
	size_t nw = 0;
	int rc = mh_ssr_sources_load(db, true, &wanted, &nw, &e);
	mh_db_release(ctx->pool, db);
	if (rc != 0) {
		mh_warn("sources SSR : %s", e.data ? e.data : "");
		mh_buf_free(&e);
		return false;
	}
	mh_buf_free(&e);
	sync_sources(ctx, &lp->tasks, wanted, nw);
	mh_ssr_sources_free(wanted, nw);
	return true;
}

void mh_ssr_loop_step(const mh_ssr_ctx *ctx, mh_ssr_loop *lp, int64_t now_ms)
{
	/* Configuration et sources : toutes les 10 s (soustraction i64 du Rust, sans débordement ici :
	 * heures de l'horloge du système). */
	if (recharger(lp, now_ms)) {
		lp->last_reload_ms = now_ms;
		if (!reload(ctx, lp))
			return;
	}
	if (!lp->has_sc || !lp->sc.enabled)
		return;
	/* Statistiques des sources toutes les 10 s. */
	if (now_ms - lp->last_stats_ms >= 10000) {
		lp->last_stats_ms = now_ms;
		mh_ssr_stats_tick(ctx, lp->tasks, now_ms);
	}
	/* Combinaison à la cadence configurée. */
	if (now_ms >= lp->next_combine_ms) {
		/* update_interval_s.max(1.0) (NaN : 1), puis `as i64` saturant */
		double iv = isnan(lp->sc.update_interval_s) || lp->sc.update_interval_s < 1.0 ? 1.0 : lp->sc.update_interval_s;
		double step = iv * 1000.0;
		int64_t st = step >= 9223372036854775807.0 ? INT64_MAX : (int64_t)step;
		lp->next_combine_ms = now_ms > INT64_MAX - st ? INT64_MAX : now_ms + st;
		if (lp->has_pub)
			mh_ssr_combine_once(ctx, &lp->sc, lp->tasks, &lp->pub, &lp->iod, &lp->last_active);
	}
}
