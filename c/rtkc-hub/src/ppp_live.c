/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Service temps réel de gnss-ppp : port de crates/hub/src/bin/gnss_ppp.rs (live, follow, run,
 * ssr_reader, rtk_supervisor, rtk_follow, StreamHub, stream_reader) et de la boucle des levés de
 * crates/hub/src/survey.rs (run, record, process). Voir ppp_live.h, écarts voulus compris.
 */
#include "ppp_live.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <openssl/rand.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "buf.h"
#include "chrono.h"
#include "comptes.h"
#include "disque_separe.h"
#include "hybrid.h"
#include "json.h"
#include "log.h"
#include "ntrip.h"
#include "ppp.h"
#include "ppp_db.h"
#include "ppp_cli.h"
#include "ppp_post.h"
#include "rtk.h"
#include "rtk_db.h"
#include "rovers_comptes.h"
#include "sql_rust.h"
#include "gnss_codec/gc_classify.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_ssr.h"
#include "gnss_engine/ge_atmo.h"
#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_frames.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_motion.h"
#include "gnss_engine/ge_ppp.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_stream.h"

#include "mh_common.h"

/* ================================================================== horloge, attentes */

static _Atomic int64_t fixed_now_ms;

void mh_live_clock_fix(int64_t ms)
{
	fixed_now_ms = ms;
}

int64_t mh_live_now_ms(void)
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

static ge_epoch epoch_now(int64_t ms)
{
	return ge_epoch_from_unix_utc((double)ms / 1000.0, nullptr);
}

/* `x as i64` du Rust (saturé, NaN : 0). */
static int64_t f2i(double x)
{
	if (isnan(x))
		return 0;
	if (x >= 9223372036854775807.0)
		return INT64_MAX;
	if (x <= -9223372036854775808.0)
		return INT64_MIN;
	return (int64_t)x;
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

/* En-tête commun des tâches (fils détachés) : compteur de références (la liste de la boucle et
 * le fil), arrêt demandé (abort), fin (is_finished). */
typedef struct {
	_Atomic int refs;
	_Atomic bool cancel, done;
} task_hdr;

struct mh_live;
static bool stopped(const struct mh_live *l, const task_hdr *h);

/* Attente interrompue par l'arrêt ; faux si arrêté. */
static bool pause_ms(const struct mh_live *l, const task_hdr *h, int64_t ms)
{
	int64_t end = mono_ms() + ms;
	while (!stopped(l, h)) {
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

/* ================================================================== état du service */

typedef struct ssr_shared ssr_shared;
typedef struct ppp_task ppp_task;
typedef struct stream stream;
typedef struct rtk_task rtk_task;
typedef struct rec_task rec_task;

struct mh_live {
	mh_live_ctx x;
	bool has_antex;
	ge_antex antex;
	pthread_mutex_t mu_antex;
	/* fils en cours (attendus par mh_live_free) */
	pthread_mutex_t mu_run;
	pthread_cond_t cv_run;
	int running;
	_Atomic bool closing;
	/* PPP (live) */
	ppp_task *ppp;
	ssr_shared *ssr;
	bool has_current;
	mh_ppp_settings current;
	/* couplage RTK + PPP (HYBRID) et sauts (rtk::motion_detected) */
	pthread_mutex_t mu_hybrid;
	mh_hybrid_hub hybrid;
	pthread_mutex_t mu_jumps;
	mh_rtk_jumps jumps;
	/* RTK (rtk_supervisor) : flux partagés (StreamHub), liaisons */
	pthread_mutex_t mu_hub;
	stream *streams;
	rtk_task *rtk;
	uint64_t n_tick;
	bool rtk_started; /* moyennes RTK d'avant ce démarrage oubliées */
	int64_t silent_s; /* PPP sans solution neuve : délai avant l'alerte */
	/* levés (survey::run) */
	rec_task *rec;
};

static bool stopped(const struct mh_live *l, const task_hdr *h)
{
	return l->closing || (l->x.stop && *l->x.stop) || (h && h->cancel);
}

static mh_db *db_get(mh_live *l)
{
	return mh_db_acquire(l->x.pool, 30000);
}

static void db_put(mh_live *l, mh_db *db)
{
	mh_db_release(l->x.pool, db);
}

static bool spawn(mh_live *l, void *(*fn)(void *), void *arg)
{
	pthread_mutex_lock(&l->mu_run);
	l->running++;
	pthread_mutex_unlock(&l->mu_run);
	pthread_t th;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	int rc = pthread_create(&th, &a, fn, arg);
	pthread_attr_destroy(&a);
	if (rc != 0) {
		pthread_mutex_lock(&l->mu_run);
		l->running--;
		pthread_cond_broadcast(&l->cv_run);
		pthread_mutex_unlock(&l->mu_run);
		return false;
	}
	return true;
}

static void thread_end(mh_live *l)
{
	pthread_mutex_lock(&l->mu_run);
	l->running--;
	pthread_cond_broadcast(&l->cv_run);
	pthread_mutex_unlock(&l->mu_run);
}

static char *dupz(const char *s)
{
	return s ? strdup(s) : nullptr;
}

static bool dup_ok(const char *src, const char *dst)
{
	return !src || dst;
}

static bool opt_s_eq(const char *a, const char *b)
{
	return (!a && !b) || (a && b && !strcmp(a, b));
}

static bool opt_f_eq(bool ha, double a, bool hb, double b)
{
	return ha == hb && (!ha || a == b);
}

/* Texte rogné (str::trim, blancs ASCII et Unicode courants : espace, tabulation, fins de ligne). */
static void trim(const char *s, const char **b, size_t *n)
{
	size_t len = strlen(s), i = 0;
	while (i < len && (s[i] == ' ' || (s[i] >= '\t' && s[i] <= '\r')))
		i++;
	while (len > i && (s[len - 1] == ' ' || (s[len - 1] >= '\t' && s[len - 1] <= '\r')))
		len--;
	*b = s + i;
	*n = len - i;
}

/* ppp_systems() : PPP_SYSTEMS si lisible, sinon GPS et Galileo. */
static void ppp_systems(gc_constellation *out, size_t *n)
{
	const char *v = getenv("PPP_SYSTEMS");
	char err[256];
	if (v && mh_ppp_parse_systems(v, out, GE_PPP_MAX_SYS, n, err, sizeof err) == 0)
		return;
	out[0] = GC_GPS;
	out[1] = GC_GALILEO;
	*n = 2;
}

/* Copie d'un modèle d'antenne de l'ANTEX, avec son propre journal des replis (le fil s'en sert
 * seul ; les copies Rust partagent un journal protégé, jamais lu par le service). */
static const ge_antenna_model *own_model(mh_live *l, const ge_antenna_model *src, ge_antenna_model *dst)
{
	pthread_mutex_lock(&l->mu_antex);
	int rc = ge_antenna_model_clone(dst, src);
	if (rc == GC_OK && dst->log) {
		dst->log->refs--;
		dst->log = calloc(1, sizeof *dst->log);
		if (dst->log)
			dst->log->refs = 1;
	}
	pthread_mutex_unlock(&l->mu_antex);
	if (rc != GC_OK)
		return nullptr;
	return dst;
}

/* Modèle ANTEX retenu pour une antenne (nullptr : aucun, ou absente de l'ANTEX). */
static const ge_antenna_model *rcv_model(const mh_live *l, const char *name, const char *serial)
{
	if (!l->has_antex || !name)
		return nullptr;
	const char *nb, *sb = "";
	size_t nn, sn = 0;
	ge_antenna_match how;
	trim(name, &nb, &nn);
	if (!nn)
		return nullptr;
	if (serial)
		trim(serial, &sb, &sn);
	return ge_antex_receiver_or_no_radome(&l->antex, nb, nn, sb, sn, &how);
}

/* Station vue par le calcul : repère, point de référence, hauteur (si elle sert), antenne. Deux
 * écritures du même modèle d'antenne, ou une hauteur sans effet, ne sont pas un changement. */
typedef struct {
	ge_ref_frame frame;
	mh_ref_point point;
	const char *antenna, *serial;
	bool has_height;
	double height_m;
} station_geom;

static bool geom_eq(const mh_live *l, const station_geom *a, const station_geom *b)
{
	return a->frame == b->frame && a->point == b->point &&
	       (a->point != MH_RP_MARKER || (a->has_height == b->has_height &&
					     (!a->has_height || a->height_m == b->height_m ||
					      (isnan(a->height_m) && isnan(b->height_m))))) &&
	       ((opt_s_eq(a->antenna, b->antenna) && opt_s_eq(a->serial, b->serial)) ||
		rcv_model(l, a->antenna, a->serial) == rcv_model(l, b->antenna, b->serial));
}

/* ------------------------------------------------------------------ streams::endpoint_for */

typedef struct {
	char host[256], user[256], password[256];
	uint16_t port;
	bool auth, local;
} endpoint;

static int endpoint_for(mh_live *l, const char *mp, endpoint *e, char *err, size_t el)
{
	*e = (endpoint){0};
	mh_db *db = db_get(l);
	if (!db) {
		snprintf(err, el, "erreur interne");
		return -1;
	}
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, SQL_STREAMS_ENDPOINT, 1, v, nullptr);
	int rc = 0;
	if (!mh_db_ok(r)) {
		snprintf(err, el, "erreur interne");
		rc = -1;
	} else if (PQntuples(r) == 1 && !strcmp(PQgetvalue(r, 0, 0), "remote") && !PQgetisnull(r, 0, 1)) {
		snprintf(e->host, sizeof e->host, "%s", PQgetvalue(r, 0, 1));
		e->port = PQgetisnull(r, 0, 2) ? 2101 : (uint16_t)strtol(PQgetvalue(r, 0, 2), nullptr, 10);
		if (!PQgetisnull(r, 0, 4)) {
			e->auth = true;
			snprintf(e->user, sizeof e->user, "%s", PQgetisnull(r, 0, 3) ? "" : PQgetvalue(r, 0, 3));
			snprintf(e->password, sizeof e->password, "%s", PQgetvalue(r, 0, 4));
		}
	} else {
		snprintf(e->host, sizeof e->host, "%s", l->x.cfg->caster_host);
		e->port = l->x.cfg->caster_port;
		e->local = true;
	}
	PQclear(r);
	db_put(l, db);
	return rc;
}

static mh_ntrip_ep ep_of(mh_live *l, const endpoint *e, const task_hdr *h)
{
	/* Une adresse distante, même identique en apparence au caster du hub, garde ses propres réglages. */
	const char *service = e->local ? l->x.cfg->ntrip_service_password : nullptr;
	return (mh_ntrip_ep){.host = e->host,
			     .port = e->port,
			     .user = e->auth ? e->user : (service ? MH_RC_SERVICE : nullptr),
			     .password = e->auth ? e->password : service,
			     .agent = l->x.agent,
			     .cancel = &h->cancel};
}

/* ================================================================== SSR partagé */

bool mh_live_ssr_time_gap(const ge_ssr_store *s, ge_epoch t, double *gap, double *max)
{
	bool has = false;
	ge_epoch newest = {0};
	for (size_t i = 0; i < s->n_sats; i++) {
		if (!s->sats[i].clock.has)
			continue;
		ge_epoch e = s->sats[i].clock.s.epoch;
		if (!has || ge_epoch_diff(e, newest) > 0.0)
			newest = e;
		has = true;
	}
	if (!has)
		return false;
	double g = ge_epoch_diff(t, newest), m = s->opts.max_age_clock_s;
	if (!(fabs(g) > m - 0.1))
		return false;
	*gap = g;
	*max = m;
	return true;
}

bool mh_live_epoch_ahead(double epoch_s, double now_s)
{
	return epoch_s - now_s > MH_LIVE_MAX_AHEAD_S;
}

int64_t mh_live_silent_after(const char *v)
{
	if (!v || !*v)
		return MH_LIVE_SILENT_AFTER_S;
	int64_t s = 0;
	for (const char *c = v; *c; c++) {
		if (*c < '0' || *c > '9' || s > MH_LIVE_SILENT_MAX_S)
			return -1;
		s = s * 10 + (*c - '0');
	}
	return s >= 1 && s <= MH_LIVE_SILENT_MAX_S ? s : -1;
}

/* SharedSsr : un seul abonnement au point de montage SSR, partagé par les bases. */
struct ssr_shared {
	task_hdr h; /* refs : la boucle, le lecteur, chaque base suivie */
	mh_live *l;
	pthread_rwlock_t lock;
	ge_ssr_store store;
	_Atomic int64_t last_rx_ms;
	_Atomic uint64_t messages;
	char *mountpoint;
};

static void ssr_unref(ssr_shared *s)
{
	if (--s->h.refs > 0)
		return;
	ge_ssr_store_free(&s->store);
	pthread_rwlock_destroy(&s->lock);
	free(s->mountpoint);
	free(s);
}

/* Morceau du flux SSR : trames complètes, messages SSR décodés versés au magasin (verrou en
 * écriture pris s'il y a des trames, comme le Rust). */
bool mh_live_ssr_feed(gc_framer *framer, ge_ssr_store *store, pthread_rwlock_t *lock, const uint8_t *buf, size_t n,
		      ge_epoch now, _Atomic uint64_t *messages, _Atomic int64_t *last_rx_ms)
{
	if (gc_framer_push(framer, buf, n) != GC_OK)
		return false;
	gc_frame fr;
	if (gc_framer_next_frame(framer, &fr) != GC_OK)
		return false;
	if (lock)
		pthread_rwlock_wrlock(lock);
	do {
		size_t off, pl;
		gc_frame_payload(fr.raw, fr.len, &off, &pl);
		gc_family fam = gc_family_of(gc_msg_type(fr.raw + off, pl));
		if (fam == GC_FAMILY_SSR || fam == GC_FAMILY_IGS_SSR) {
			gc_ssr_message m;
			if (gc_decode_ssr(fr.raw + off, pl, &m) == GC_OK) {
				size_t nu;
				(void)ge_ssr_ingest(store, &m, now, &nu);
				gc_ssr_message_free(&m);
				(*messages)++;
				if (last_rx_ms)
					*last_rx_ms = mh_live_now_ms();
			}
		}
	} while (gc_framer_next_frame(framer, &fr) == GC_OK);
	if (lock)
		pthread_rwlock_unlock(lock);
	return true;
}

/* ssr_reader : lecture continue (reprise après 2 s, 4 s… jusqu'à 60 s). */
static void *ssr_reader(void *arg)
{
	ssr_shared *sh = arg;
	mh_live *l = sh->l;
	int64_t backoff = 2000;
	gc_framer framer;
	gc_framer_init(&framer);
	uint8_t *buf = malloc(16 * 1024);
	while (buf && !stopped(l, &sh->h)) {
		mh_ntrip_ep ep = {.host = l->x.cfg->caster_host,
				  .port = l->x.cfg->caster_port,
				  .user = l->x.cfg->ntrip_service_password ? MH_RC_SERVICE : nullptr,
				  .password = l->x.cfg->ntrip_service_password,
				  .agent = l->x.agent,
				  .cancel = &sh->h.cancel};
		char err[1024] = "";
		mh_ntrip *c = mh_ntrip_connect(&ep, sh->mountpoint, err, sizeof err);
		if (c) {
			backoff = 2000;
			for (;;) {
				size_t n = 0;
				int rc = mh_ntrip_read(c, buf, 16 * 1024, mono_ms() + 120000, &n, err, sizeof err);
				if (stopped(l, &sh->h))
					break;
				if (rc == 1 && n > 0) {
					ge_epoch now = epoch_now(mh_live_now_ms());
					(void)mh_live_ssr_feed(&framer, &sh->store, &sh->lock, buf, n, now, &sh->messages,
							       &sh->last_rx_ms);
					continue;
				}
				if (rc == 1 || rc == 0)
					mh_warn("SSR %s : fin de flux", sh->mountpoint);
				else if (rc == 2)
					mh_warn("SSR %s : muet depuis 120 s", sh->mountpoint);
				else
					mh_warn("SSR %s : %s", sh->mountpoint, err);
				break;
			}
			mh_ntrip_close(c);
		} else if (!stopped(l, &sh->h)) {
			mh_debug("SSR %s : connexion impossible (%s)", sh->mountpoint, err);
		}
		if (!pause_ms(l, &sh->h, jitter(backoff)))
			break;
		backoff = backoff * 2 < 60000 ? backoff * 2 : 60000;
	}
	free(buf);
	gc_framer_free(&framer);
	sh->h.done = true;
	ssr_unref(sh);
	thread_end(l);
	return nullptr;
}

/* ================================================================== PPP d'une base (follow, run) */

struct ppp_task {
	task_hdr h;
	mh_live *l;
	mh_ppp_settings settings;
	mh_ppp_target t;
	pthread_mutex_t mu_ref; /* SharedRef, t.ref_date et t.mean_settings */
	bool has_ref;
	double ref[3];
	/* Écritures du fil et arrêt demandé : après ppp_stop, plus aucune solution n'est écrite. La
	 * connexion à la base est prise avant ce verrou. */
	pthread_mutex_t mu_pub;
	_Atomic int64_t last_sol_ms; /* dernière solution (mono_ms), 0 : aucune */
	bool silent_raised;	     /* boucle seule : alerte ppp:silent posée sur l'âge */
	ssr_shared *ssr;
	ppp_task *next;
};

static station_geom ppp_geom(const mh_ppp_target *t)
{
	return (station_geom){.frame = mh_ppp_target_frame(t),
			      .point = mh_ppp_target_ref_point(t),
			      .antenna = t->antenna,
			      .serial = t->antenna_serial,
			      .has_height = t->has_arp_height,
			      .height_m = t->arp_height_m};
}

static void target_free_one(mh_ppp_target *t)
{
	free(t->mountpoint);
	free(t->origin);
	free(t->antenna);
	free(t->antenna_serial);
	free(t->ref_frame);
	free(t->announced_antenna);
	free(t->ref_point);
	free(t->mean_settings);
	memset(t, 0, sizeof *t);
}

static int target_dup(mh_ppp_target *d, const mh_ppp_target *s)
{
	*d = *s;
	d->mountpoint = dupz(s->mountpoint);
	d->origin = dupz(s->origin);
	d->antenna = dupz(s->antenna);
	d->antenna_serial = dupz(s->antenna_serial);
	d->ref_frame = dupz(s->ref_frame);
	d->announced_antenna = dupz(s->announced_antenna);
	d->ref_point = dupz(s->ref_point);
	d->mean_settings = dupz(s->mean_settings);
	if (!dup_ok(s->mountpoint, d->mountpoint) || !dup_ok(s->origin, d->origin) ||
	    !dup_ok(s->mean_settings, d->mean_settings) || !dup_ok(s->antenna, d->antenna) || !dup_ok(s->antenna_serial, d->antenna_serial) ||
	    !dup_ok(s->ref_frame, d->ref_frame) || !dup_ok(s->announced_antenna, d->announced_antenna) ||
	    !dup_ok(s->ref_point, d->ref_point)) {
		target_free_one(d);
		return -1;
	}
	return 0;
}

static int settings_dup(mh_ppp_settings *d, const mh_ppp_settings *s)
{
	*d = *s;
	d->ssr_mountpoint = dupz(s->ssr_mountpoint);
	return dup_ok(s->ssr_mountpoint, d->ssr_mountpoint) ? 0 : -1;
}

static void ppp_task_unref(ppp_task *t)
{
	if (--t->h.refs > 0)
		return;
	mh_ppp_settings_free(&t->settings);
	target_free_one(&t->t);
	pthread_mutex_destroy(&t->mu_ref);
	pthread_mutex_destroy(&t->mu_pub);
	if (t->ssr)
		ssr_unref(t->ssr);
	free(t);
}

static void ppp_status(mh_live *l, const char *mp, const char *status, const char *detail)
{
	mh_db *db = db_get(l);
	if (!db)
		return;
	mh_ppp_set_status(db, mp, status, detail);
	db_put(l, db);
}

static void alert(mh_live *l, bool raise, const char *key, const char *source, const char *mp, const char *msg)
{
	mh_db *db = db_get(l);
	if (!db)
		return;
	if (raise)
		(void)mh_alert_raise_data(db, key, "warning", source, mp, msg, nullptr);
	else
		(void)mh_alert_resolve(db, key);
	db_put(l, db);
}

/* État d'une base suivie (variables de `follow` gardées d'une connexion à l'autre). */
typedef struct {
	ge_ppp ppp;
	mh_ppp_mean mean;
	mh_ppp_feed feed;
	char last_error[256];
	bool has_shift;
	double shift[3];
} follow_state;

/* run : 0 (arrêt demandé) ou -1 et le message de l'erreur (Err du Rust). */
static int ppp_run(ppp_task *pt, mh_ntrip *client, follow_state *fs, mh_buf *errm)
{
	mh_live *l = pt->l;
	const mh_ppp_target *t = &pt->t;
	const mh_ppp_settings *settings = &pt->settings;
	const char *mp = t->mountpoint;
	ge_ref_frame frame = mh_ppp_target_frame(t);
	ge_feeder feeder;
	ge_feeder_new(&feeder);
	uint8_t *buf = malloc(16 * 1024);
	int64_t last_log_ms = 0, last_state_ms = 0, last_atmo_ms = 0;
	int64_t interval = f2i(settings->interval_s > 1.0 ? settings->interval_s : 1.0);
	int64_t silent = l->x.cfg->silent_after_s > 10 ? l->x.cfg->silent_after_s : 10;
	mh_live_edge live = {0};
	int64_t last_late_warn_ms = 0;
	int ret = 0;
	if (!buf) {
		mh_buf_puts(errm, "mémoire épuisée");
		ret = -1;
		goto out;
	}
	for (;;) {
		size_t n = 0;
		char err[1024] = "";
		int rc = mh_ntrip_read(client, buf, 16 * 1024, mono_ms() + silent * 1000, &n, err, sizeof err);
		if (stopped(l, &pt->h))
			goto out;
		if (rc == 2) {
			mh_buf_putf(errm, "aucune donnée depuis %" PRId64 " s", silent);
			ret = -1;
			goto out;
		}
		if (rc < 0) {
			mh_buf_puts(errm, err);
			ret = -1;
			goto out;
		}
		if (rc == 0 || n == 0) {
			mh_buf_puts(errm, "fin de flux");
			ret = -1;
			goto out;
		}
		ge_epoch now = epoch_now(mh_live_now_ms());
		ge_epoch_obs *eps = nullptr;
		size_t neps = 0;
		(void)ge_feeder_push(&feeder, buf, n, now, &eps, &neps);
		fs->feed.frames = feeder.stats.frames;
		fs->feed.ephemerides = feeder.stats.ephemerides;
		fs->feed.msm = feeder.stats.msm;
		fs->feed.epochs = feeder.stats.epochs;
		for (size_t i = 0; i < neps; i++) {
			ge_epoch_obs *e = &eps[i];
			if (ret || stopped(l, &pt->h))
				continue;
			if (interval > 1) {
				int64_t k;
				if (!mh_rtk_pair_key(e->t, &k) || k % interval != 0)
					continue;
			}
			if (mh_live_edge_late(&live, ge_epoch_to_unix_utc(e->t, nullptr),
					      (double)mh_live_now_ms() / 1000.0)) {
				fs->feed.late++;
				int64_t now_ms = mh_live_now_ms();
				if (now_ms - last_late_warn_ms >= 60000) {
					last_late_warn_ms = now_ms;
					mh_warn("PPP %s : époques en retard de plus de %g s sautées (%" PRIu64
						" depuis la connexion) : le service ne tient pas la cadence du flux",
						mp, MH_PPP_MAX_LAG_S, live.skipped);
				}
				continue;
			}
			fs->feed.lag_s = live.lag_s;
			ge_ppp_solution s_itrf;
			ge_ppp_error perr;
			memset(&s_itrf, 0, sizeof s_itrf);
			memset(&perr, 0, sizeof perr);
			pthread_rwlock_rdlock(&pt->ssr->lock);
			ge_sat_provider prov;
			memset(&prov, 0, sizeof prov);
			prov.kind = GE_PROVIDER_SSR;
			prov.nav = &feeder.nav;
			prov.ssr = &pt->ssr->store;
			prov.fallback_broadcast = false;
			prov.sat_antex = l->has_antex ? mh_ppp_ssr_sat_antex(&l->antex) : nullptr;
			ge_ssr_vtec vtec = {.store = &pt->ssr->store, .max_age_s = 600.0};
			ge_iono_model im = ge_ssr_vtec_model(&vtec);
			int prc = ge_ppp_process_with(&fs->ppp, e, &prov, settings->iono_constraint ? &im : nullptr,
						      &s_itrf, &perr);
			size_t ssr_sats = pt->ssr->store.n_sats;
			uint64_t ssr_msgs = pt->ssr->messages;
			double gap = 0, gmax = 0;
			bool has_gap = mh_live_ssr_time_gap(&pt->ssr->store, e->t, &gap, &gmax);
			pthread_rwlock_unlock(&pt->ssr->lock);
			fs->feed.ssr_sats = ssr_sats;
			fs->feed.ssr_messages = ssr_msgs;
			int64_t now_ms = mh_live_now_ms();
			int64_t rx = pt->ssr->last_rx_ms;
			double ssr_age = (double)(now_ms - rx) / 1000.0;
			pthread_mutex_lock(&pt->mu_ref);
			bool has_ref = pt->has_ref;
			double ref[3];
			memcpy(ref, pt->ref, sizeof ref);
			mh_ref_date ref_date = pt->t.ref_date;
			pthread_mutex_unlock(&pt->mu_ref);
			if (prc == GC_OK) {
				ge_ppp_solution s = s_itrf; /* partage les tableaux : seul s_itrf est libéré */
				mh_ppp_to_frame(&s, frame);
				if (fs->has_shift) {
					double p[3];
					mh_ppp_shift_enu(s.pos, fs->shift, p);
					memcpy(s.pos, p, sizeof p);
				}
				/* Propre au hub C : la solution est d'aujourd'hui, la position de référence de sa date.
				 * L'écart noté et jugé (alerte, surveillance) les compare au même instant. */
				double ref_t[3];
				mh_ppp_reference_a(ref, &ref_date, s.t, ref_t);
				const char *frame_hint =
				    has_ref ? mh_ppp_frame_mismatch(ref_t, s.pos, frame, s_itrf.pos, s.t) : nullptr;
				fs->feed.processed++;
				pt->last_sol_ms = mono_ms();
				if (settings->ar) {
					ge_hy_branch b = mh_hybrid_branch(GE_HY_PPP, &s, frame);
					mh_hybrid_step step;
					pthread_mutex_lock(&l->mu_hybrid);
					int hr = stopped(l, &pt->h) ? 0 : mh_hybrid_on_ppp(&l->hybrid, mp, &b, now_ms, &step);
					pthread_mutex_unlock(&l->mu_hybrid);
					if (hr == 1) {
						mh_db *db = db_get(l);
						mh_buf he;
						mh_buf_init(&he, 0);
						pthread_mutex_lock(&pt->mu_pub);
						if (db && !stopped(l, &pt->h) &&
						    mh_hybrid_store(db, &step, has_ref ? ref : nullptr, mh_live_now_ms(), &he) != 0)
							mh_warn("couplage de %s : %s", mp, he.data ? he.data : "");
						pthread_mutex_unlock(&pt->mu_pub);
						if (db)
							db_put(l, db);
						mh_buf_free(&he);
						mh_hybrid_step_free(&step);
					}
				}
				bool solid = mh_ppp_solid_fix(&s);
				if (solid) {
					double m[3];
					if (mh_ppp_mean_value(&fs->mean, m)) {
						double d[3];
						ge_sub(s.pos, m, d);
						if (ge_norm(d) > 0.05)
							fs->mean = (mh_ppp_mean){0};
					}
					mh_ppp_mean_push(&fs->mean, s.pos);
				}
				if (settings->atmo && solid && now_ms - last_atmo_ms >= 30000) {
					last_atmo_ms = now_ms;
					ge_station_atmo a;
					if (ge_atmo_extract(mp, strlen(mp), &fs->ppp, &s_itrf, &a) == GC_OK) {
						mh_db *db = db_get(l);
						mh_buf ae;
						mh_buf_init(&ae, 0);
						if (db && mh_ppp_store_atmo(db, &a, &ae) != 0)
							mh_warn("atmosphère de %s : %s", mp, ae.data ? ae.data : "");
						if (db)
							db_put(l, db);
						mh_buf_free(&ae);
						ge_station_atmo_free(&a);
					}
				}
				bool log = now_ms - last_log_ms >= f2i(settings->log_interval_s * 1000.0);
				bool write_state = log || now_ms - last_state_ms >= 5000;
				if (write_state) {
					last_state_ms = now_ms;
					if (log)
						last_log_ms = now_ms;
					mh_db *db = db_get(l);
					if (!db) {
						mh_buf_puts(errm, "pool timed out while waiting for an open connection");
						ret = -1;
					} else {
						bool has_age = rx > 0;
						pthread_mutex_lock(&pt->mu_ref);
						char *reglages = dupz(pt->t.mean_settings);
						pthread_mutex_unlock(&pt->mu_ref);
						pthread_mutex_lock(&pt->mu_pub);
						if (stopped(l, &pt->h)) {
							/* relancé ou retiré : solution de l'ancien réglage, non écrite */
						} else if (mh_ppp_store_solution(db, mp, &s, has_ref ? ref_t : nullptr, &fs->mean,
									  reglages, settings->ssr_mountpoint, has_age ? &ssr_age : nullptr,
									  &fs->feed, log, errm) != 0) {
							ret = -1;
						} else {
							mh_ppp_check_offset(db, mp, &s, has_ref ? ref_t : nullptr,
									    settings->offset_warn_m, frame_hint);
							mh_buf key;
							mh_buf_init(&key, 0);
							mh_buf_putf(&key, "ppp:silent:%s", mp);
							if (!mh_buf_failed(&key))
								(void)mh_alert_resolve(db, key.data);
							mh_buf_free(&key);
						}
						pthread_mutex_unlock(&pt->mu_pub);
						free(reglages);
						db_put(l, db);
					}
				}
				ge_ppp_solution_free(&s_itrf);
			} else if (prc == GC_ERR_DOMAIN) {
				fs->feed.errors++;
				snprintf(fs->last_error, sizeof fs->last_error, "%s", perr.msg);
				fs->feed.last_error = fs->last_error;
				if (now_ms - last_state_ms >= 5000) {
					last_state_ms = now_ms;
					mh_buf detail;
					mh_buf_init(&detail, 0);
					if (ssr_sats == 0) {
						mh_buf_putf(&detail, "%s — aucune correction SSR reçue sur %s", perr.msg,
							    settings->ssr_mountpoint);
					} else if (has_gap) {
						const char *which = gap > 0.0
									? "corrections SSR en retard sur les observations"
									: "observations en retard sur les corrections SSR";
						mh_buf_putf(&detail, "%s — %s de ", perr.msg, which);
						mh_fmt_fixed(&detail, fabs(gap), 0, false);
						mh_buf_puts(&detail, " s (au plus ");
						mh_fmt_fixed(&detail, gmax, 0, false);
						mh_buf_puts(&detail, " s d'écart)");
					} else {
						mh_buf_puts(&detail, perr.msg);
					}
					if (!mh_buf_failed(&detail)) {
						ppp_status(l, mp, "waiting", detail.data);
						if (fs->feed.processed == 0 && fs->feed.errors > 60) {
							mh_buf key, msg;
							mh_buf_init(&key, 0);
							mh_buf_init(&msg, 0);
							mh_buf_putf(&key, "ppp:silent:%s", mp);
							mh_buf_putf(&msg, "PPP sans solution : %s", detail.data);
							if (!mh_buf_failed(&key) && !mh_buf_failed(&msg))
								alert(l, true, key.data, "ppp", mp, msg.data);
							mh_buf_free(&key);
							mh_buf_free(&msg);
						}
					}
					mh_buf_free(&detail);
				}
			}
		}
		for (size_t i = 0; i < neps; i++)
			ge_epoch_obs_free(&eps[i]);
		free(eps);
		if (ret)
			goto out;
	}
out:
	free(buf);
	ge_feeder_free(&feeder);
	return ret;
}

static void *ppp_follow(void *arg)
{
	ppp_task *pt = arg;
	mh_live *l = pt->l;
	const mh_ppp_target *t = &pt->t;
	const char *mp = t->mountpoint;
	int64_t backoff = 2000;
	follow_state fs;
	memset(&fs, 0, sizeof fs);
	bool has_model = false;
	ge_antenna_model model;
	memset(&model, 0, sizeof model);
	ge_antenna_match how = GE_ANTENNA_MATCH_EXACT;
	mh_buf radome_note, point_note;
	mh_buf_init(&radome_note, 0);
	mh_buf_init(&point_note, 0);
	char *antenna_model = nullptr;
	bool has_ppp = false;
	/* Antenne récepteur : modèle ANTEX d'après la 1033 de la base. */
	if (l->has_antex && t->antenna) {
		const char *nb;
		size_t nn;
		trim(t->antenna, &nb, &nn);
		if (nn) {
			const char *sb = "";
			size_t sn = 0;
			if (t->antenna_serial)
				trim(t->antenna_serial, &sb, &sn);
			const ge_antenna_model *m = ge_antex_receiver_or_no_radome(&l->antex, nb, nn, sb, sn, &how);
			if (!m) {
				mh_warn("PPP %s : antenne « %.*s » absente de l'ANTEX, PCO/PCV récepteur ignorés", mp, (int)nn,
					nb);
			} else {
				if (how == GE_ANTENNA_MATCH_NO_RADOME) {
					mh_buf note;
					mh_buf_init(&note, 0);
					mh_ppp_no_radome_note("antenne", nb, nn, m->name.s ? m->name.s : "", m->name.len, &note);
					mh_warn("PPP %s : %s", mp, note.data ? note.data : "");
					mh_buf_free(&note);
				}
				has_model = own_model(l, m, &model) != nullptr;
			}
		}
	}
	if (has_model && how == GE_ANTENNA_MATCH_NO_RADOME) {
		mh_buf_puts(&radome_note, " ; radôme absent de l'ANTEX : calibration sans radôme (");
		/* split_whitespace().join(" ") */
		const char *s = model.name.s ? model.name.s : "";
		bool first = true;
		for (size_t i = 0; s[i];) {
			while (s[i] == ' ' || (s[i] >= '\t' && s[i] <= '\r'))
				i++;
			if (!s[i])
				break;
			size_t j = i;
			while (s[j] && !(s[j] == ' ' || (s[j] >= '\t' && s[j] <= '\r')))
				j++;
			if (!first)
				mh_buf_putc(&radome_note, ' ');
			mh_buf_put(&radome_note, s + i, j - i);
			first = false;
			i = j;
		}
		mh_buf_putc(&radome_note, ')');
	}
	if (has_model)
		antenna_model = dupz(model.name.s ? model.name.s : "");
	mh_ref_point ref_point = mh_ppp_target_ref_point(t);
	if (has_model)
		fs.has_shift = mh_ppp_arp_to_point_enu(ref_point, &model, t->has_arp_height, t->arp_height_m, fs.shift);
	if (has_model && fs.has_shift)
		mh_buf_putf(&point_note, MH_PPP_POINT_EXPRIME, mh_ref_point_label(ref_point));
	else if (has_model)
		mh_buf_putf(&point_note,
			    "référence au %s : décalage inconnu (PCO L1 ou hauteur d'antenne manquant), solutions à "
			    "l'ARP",
			    mh_ref_point_label(ref_point));
	else if (ref_point == MH_RP_APC_L1)
		mh_buf_puts(&point_note,
			    "antenne sans modèle ANTEX : solutions au centre de phase, comme la référence");
	else
		mh_buf_putf(&point_note,
			    "antenne sans modèle ANTEX : solutions au centre de phase, référence au %s (écart vertical "
			    "de quelques cm possible)",
			    mh_ref_point_label(ref_point));
	mh_buf_put(&point_note, radome_note.data ? radome_note.data : "", radome_note.len);
	ge_ppp_config cfg;
	ge_ppp_config_default(&cfg);
	memset(&cfg.mode, 0, sizeof cfg.mode);
	cfg.mode.kind = GE_POS_STATIC;
	ppp_systems(cfg.systems, &cfg.n_systems);
	cfg.use_code_bias = true;
	cfg.use_phase_bias = pt->settings.ar;
	cfg.has_ar = pt->settings.ar;
	if (cfg.has_ar) {
		ge_ar_config_default(&cfg.ar);
		double iv = pt->settings.interval_s > 1.0 ? pt->settings.interval_s : 1.0;
		double a = ceil(120.0 / iv);
		uint32_t k = isnan(a) || a < 0 ? 0 : a > 4294967295.0 ? UINT32_MAX : (uint32_t)a;
		cfg.ar.min_arc_epochs = k > 5 ? k : 5;
	}
	cfg.rcv_antenna = has_model ? &model : nullptr;
	if (mh_buf_failed(&point_note) || mh_buf_failed(&radome_note) || (has_model && !antenna_model) ||
	    ge_ppp_new(&fs.ppp, &cfg) != GC_OK)
		goto out;
	has_ppp = true;
	fs.feed.provider = "SSR";
	fs.feed.antenna_model = antenna_model;
	fs.feed.point = point_note.data;
	while (!stopped(l, &pt->h)) {
		ppp_status(l, mp, "connecting", nullptr);
		if (stopped(l, &pt->h))
			break;
		endpoint e;
		char err[1024] = "";
		if (endpoint_for(l, mp, &e, err, sizeof err) != 0) {
			ppp_status(l, mp, "error", err);
			if (!pause_ms(l, &pt->h, 30000))
				break;
			continue;
		}
		mh_ntrip_ep ep = ep_of(l, &e, &pt->h);
		mh_ntrip *c = mh_ntrip_connect(&ep, mp, err, sizeof err);
		if (stopped(l, &pt->h)) {
			if (c)
				mh_ntrip_close(c);
			break;
		}
		if (c) {
			backoff = 2000;
			ppp_status(l, mp, "waiting", "en attente d'observations et de corrections");
			mh_buf m;
			mh_buf_init(&m, 0);
			if (!stopped(l, &pt->h) && ppp_run(pt, c, &fs, &m) != 0 && !stopped(l, &pt->h)) {
				mh_warn("PPP %s : flux interrompu (%s)", mp, m.data ? m.data : "");
				ppp_status(l, mp, "down", m.data ? m.data : "");
			}
			mh_buf_free(&m);
			mh_ntrip_close(c);
		} else {
			mh_debug("PPP %s : connexion impossible (%s)", mp, err);
			ppp_status(l, mp, "down", err);
		}
		if (!pause_ms(l, &pt->h, jitter(backoff)))
			break;
		backoff = backoff * 2 < 60000 ? backoff * 2 : 60000;
	}
out:
	if (has_ppp)
		ge_ppp_free(&fs.ppp);
	if (has_model)
		ge_antenna_model_free(&model);
	free(antenna_model);
	mh_buf_free(&radome_note);
	mh_buf_free(&point_note);
	pt->h.done = true;
	ppp_task_unref(pt);
	thread_end(l);
	return nullptr;
}

/* ================================================================== boucle de `live` */

static bool ref_eq(bool ha, const double *a, bool hb, const double *b)
{
	if (ha != hb)
		return false;
	return !ha || (a[0] == b[0] && a[1] == b[1] && a[2] == b[2]);
}

static int cmp_target(const void *a, const void *b)
{
	return strcmp(((const mh_ppp_target *)a)->mountpoint, ((const mh_ppp_target *)b)->mountpoint);
}

static const mh_ppp_target *wanted_find(const mh_ppp_target *v, size_t n, const char *mp)
{
	mh_ppp_target k = {.mountpoint = (char *)mp};
	return n ? bsearch(&k, v, n, sizeof *v, cmp_target) : nullptr;
}

/* Arrêt demandé, l'écriture en cours du fil finie ; la tâche va dans la liste `old`. */
static void ppp_stop(ppp_task *t, ppp_task **old)
{
	pthread_mutex_lock(&t->mu_pub);
	t->h.cancel = true;
	pthread_mutex_unlock(&t->mu_pub);
	t->next = *old;
	*old = t;
}

static void ppp_unref_all(ppp_task *t)
{
	while (t) {
		ppp_task *next = t->next;
		ppp_task_unref(t);
		t = next;
	}
}

/* Repère, antenne, hauteur ou point changé : position, moyenne (celle de l'adoption) et couplage de
 * l'ancien réglage effacés. */
static void ppp_forget(mh_live *l, mh_db *db, const char *mp)
{
	mh_info("PPP de %s : repère, antenne ou point de référence changé, suivi relancé", mp);
	pthread_mutex_lock(&l->mu_hybrid);
	mh_hybrid_reset(&l->hybrid, mp);
	pthread_mutex_unlock(&l->mu_hybrid);
	const char *v[1] = {mp};
	PQclear(mh_q(db, "DELETE FROM base_ppp_state WHERE mountpoint = $1", 1, v, nullptr));
	PQclear(mh_q(db, "DELETE FROM base_ppp_mean_settings WHERE mountpoint = $1", 1, v, nullptr));
	PQclear(mh_q(db, "DELETE FROM base_hybrid_state WHERE mountpoint = $1", 1, v, nullptr));
	/* écart mesuré avec l'ancien réglage : s'il est encore vrai, le suivi relancé le signalera */
	mh_buf key;
	mh_buf_init(&key, 0);
	mh_buf_putf(&key, "ppp:offset:%s", mp);
	if (!mh_buf_failed(&key))
		(void)mh_alert_resolve(db, key.data);
	mh_buf_free(&key);
}

/* Suivi qui commence sans tâche d'avant dans ce programme (démarrage du service) : rien ne dit avec
 * quel réglage la moyenne gardée en base a été calculée, elle est oubliée. Vrai si la base a déjà eu
 * une solution : le délai de l'alerte ppp:silent compte alors depuis maintenant. */
static bool ppp_resume(mh_db *db, const char *mp)
{
	const char *v[1] = {mp};
	PGresult *r = mh_q(db,
			   "UPDATE base_ppp_state SET mean_x = NULL, mean_y = NULL, mean_z = NULL, mean_n = 0 "
			   "WHERE mountpoint = $1 RETURNING at",
			   1, v, nullptr);
	bool had = mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0);
	PQclear(r);
	return had;
}

/* Alertes ppp:silent des bases hors du suivi, lues en base : posées par le fil, ou avant un
 * redémarrage, elles ne sont connues d'aucune tâche. */
static void ppp_silent_sweep(mh_db *db, const mh_ppp_target *wanted, size_t nw)
{
	static const char prefix[] = "ppp:silent:";
	PGresult *r = mh_q(db, "SELECT key FROM alerts WHERE resolved_at IS NULL AND starts_with(key, 'ppp:silent:')", 0,
			   nullptr, nullptr);
	for (int i = 0; mh_db_ok(r) && i < PQntuples(r); i++) {
		const char *key = PQgetvalue(r, i, 0);
		if (!wanted_find(wanted, nw, key + sizeof prefix - 1))
			(void)mh_alert_resolve(db, key);
	}
	PQclear(r);
}

static void ppp_silent_resolve(mh_db *db, ppp_task *t)
{
	mh_buf key;
	mh_buf_init(&key, 0);
	mh_buf_putf(&key, "ppp:silent:%s", t->t.mountpoint);
	if (!mh_buf_failed(&key))
		(void)mh_alert_resolve(db, key.data);
	mh_buf_free(&key);
	t->silent_raised = false;
}

/* Alerte ppp:silent quand la dernière solution est trop vieille, quelle qu'en soit la cause (flux
 * muet, corrections absentes) ; le fil la résout à la première solution neuve. */
static void ppp_silent_check(mh_live *l, mh_db *db, ppp_task *t)
{
	int64_t last = t->last_sol_ms;
	if (!last)
		return;
	if (mono_ms() - last < l->silent_s * 1000) {
		if (t->silent_raised)
			ppp_silent_resolve(db, t);
		return;
	}
	const char *mp = t->t.mountpoint, *v[1] = {mp};
	mh_buf key, msg;
	mh_buf_init(&key, 0);
	mh_buf_init(&msg, 0);
	mh_buf_putf(&key, "ppp:silent:%s", mp);
	bool min = l->silent_s % 60 == 0;
	mh_buf_putf(&msg, "PPP sans solution nouvelle depuis plus de %" PRId64 " %s", min ? l->silent_s / 60 : l->silent_s,
		    min ? "min" : "s");
	PGresult *r = mh_q(db, "SELECT status, detail FROM base_ppp_state WHERE mountpoint = $1", 1, v, nullptr);
	if (mh_db_ok(r) && PQntuples(r) == 1) {
		if (!strcmp(PQgetvalue(r, 0, 0), "waiting") && !PQgetisnull(r, 0, 1))
			mh_buf_putf(&msg, " : %s", PQgetvalue(r, 0, 1));
		else if (!strcmp(PQgetvalue(r, 0, 0), "down") || !strcmp(PQgetvalue(r, 0, 0), "connecting"))
			mh_buf_puts(&msg, " : flux de la base interrompu");
	}
	PQclear(r);
	if (!mh_buf_failed(&key) && !mh_buf_failed(&msg)) {
		(void)mh_alert_raise_data(db, key.data, "warning", "ppp", mp, msg.data, nullptr);
		t->silent_raised = true;
	}
	mh_buf_free(&key);
	mh_buf_free(&msg);
}

static const ppp_task *ppp_find(const ppp_task *t, const char *mp)
{
	while (t && strcmp(t->t.mountpoint, mp) != 0)
		t = t->next;
	return t;
}

static void ssr_abort(mh_live *l)
{
	if (!l->ssr)
		return;
	l->ssr->h.cancel = true;
	ssr_unref(l->ssr);
	l->ssr = nullptr;
}

void mh_live_ppp_step(mh_live *l)
{
	mh_db *db = db_get(l);
	if (!db) {
		mh_warn("réglages PPP : pool timed out while waiting for an open connection");
		return;
	}
	mh_ppp_settings settings;
	mh_buf err;
	mh_buf_init(&err, 0);
	if (mh_ppp_settings_load(db, &settings, &err) != 0) {
		mh_warn("réglages PPP : %s", err.data ? err.data : "");
		mh_buf_free(&err);
		db_put(l, db);
		return;
	}
	ppp_task *old = nullptr; /* tâches arrêtées pendant ce tour */
	const mh_ppp_settings *c = &l->current;
	bool changed = !l->has_current || strcmp(c->ssr_mountpoint, settings.ssr_mountpoint) != 0 ||
		       c->interval_s != settings.interval_s || c->ar != settings.ar ||
		       c->log_interval_s != settings.log_interval_s || c->offset_warn_m != settings.offset_warn_m ||
		       c->atmo != settings.atmo || c->iono_constraint != settings.iono_constraint;
	if (changed) {
		mh_buf ivs;
		mh_buf_init(&ivs, 0);
		mh_survey_f64_display(settings.interval_s, &ivs);
		mh_info("PPP : corrections SSR sur %s, cadence %s s, AR %s", settings.ssr_mountpoint,
			ivs.data ? ivs.data : "", settings.ar ? "true" : "false");
		mh_buf_free(&ivs);
		while (l->ppp) {
			ppp_task *t = l->ppp;
			l->ppp = t->next;
			ppp_stop(t, &old);
		}
		ssr_abort(l);
		mh_ppp_settings copy;
		if (settings_dup(&copy, &settings) == 0) {
			if (l->has_current)
				mh_ppp_settings_free(&l->current);
			l->current = copy;
			l->has_current = true;
		}
	}
	mh_ppp_target *wanted = nullptr;
	size_t nw = 0;
	mh_buf_reset(&err);
	if (mh_ppp_targets(db, &wanted, &nw, &err) != 0) {
		mh_warn("liste des bases PPP : %s", err.data ? err.data : "");
		mh_buf_free(&err);
		ppp_unref_all(old);
		mh_ppp_settings_free(&settings);
		db_put(l, db);
		return;
	}
	mh_buf_free(&err);
	if (nw)
		qsort(wanted, nw, sizeof *wanted, cmp_target);
	/* Lecteur SSR : seulement s'il y a des bases à suivre. */
	if (!nw) {
		ssr_abort(l);
	} else if (!l->ssr) {
		ssr_shared *sh = calloc(1, sizeof *sh);
		if (sh) {
			sh->l = l;
			sh->mountpoint = strdup(settings.ssr_mountpoint);
			ge_ssr_options o;
			ge_ssr_options_default(&o);
			ge_ssr_store_init(&sh->store, &o);
			pthread_rwlock_init(&sh->lock, nullptr);
			sh->h.refs = 2;
			if (!sh->mountpoint || !spawn(l, ssr_reader, sh)) {
				sh->h.refs = 1;
				ssr_unref(sh);
			} else {
				l->ssr = sh;
			}
		}
	}
	/* Même base (mountpoint, origine) et même réglage (repère, antenne, hauteur, point) : le filtre
	 * continue ; seule la position de référence est mise à jour. */
	ppp_task **pp = &l->ppp;
	while (*pp) {
		ppp_task *t = *pp;
		const mh_ppp_target *w = wanted_find(wanted, nw, t->t.mountpoint);
		station_geom g = ppp_geom(&t->t), gw = w ? ppp_geom(w) : g;
		bool keep = w && !strcmp(w->origin, t->t.origin) && !t->h.done && geom_eq(l, &g, &gw);
		if (!keep) {
			*pp = t->next;
			ppp_stop(t, &old);
			continue;
		}
		double r[3];
		bool hr = mh_ppp_target_reference(w, r);
		pthread_mutex_lock(&t->mu_ref);
		if (!ref_eq(t->has_ref, t->ref, hr, r)) {
			t->has_ref = hr;
			if (hr)
				memcpy(t->ref, r, sizeof r);
		}
		t->t.ref_date = w->ref_date;
		/* mêmes réglages écrits autrement : la moyenne reste bonne, et adoptable */
		if (!opt_s_eq(t->t.mean_settings, w->mean_settings)) {
			free(t->t.mean_settings);
			t->t.mean_settings = dupz(w->mean_settings);
		}
		pthread_mutex_unlock(&t->mu_ref);
		ppp_silent_check(l, db, t);
		pp = &t->next;
	}
	for (ppp_task *t = old; t; t = t->next) {
		const mh_ppp_target *w = wanted_find(wanted, nw, t->t.mountpoint);
		station_geom g = ppp_geom(&t->t), gw = w ? ppp_geom(w) : g;
		if (w && !geom_eq(l, &g, &gw))
			ppp_forget(l, db, w->mountpoint);
	}
	ppp_silent_sweep(db, wanted, nw);
	/* Bases retirées : état effacé. */
	PQclear(mh_q(db,
		     "DELETE FROM base_ppp_state WHERE mountpoint NOT IN (SELECT mountpoint FROM bases WHERE "
		     "ppp_enabled)",
		     0, nullptr, nullptr));
	PQclear(mh_q(db,
		     "DELETE FROM base_ppp_mean_settings WHERE mountpoint NOT IN (SELECT mountpoint FROM base_ppp_state)", 0,
		     nullptr, nullptr));
	PQclear(mh_q(db,
		     "DELETE FROM base_hybrid_state WHERE mountpoint NOT IN (SELECT mountpoint FROM bases WHERE "
		     "ppp_enabled AND rtk_enabled)",
		     0, nullptr, nullptr));
	if (l->ssr) {
		for (size_t i = 0; i < nw; i++) {
			bool have = false;
			for (ppp_task *t = l->ppp; t && !have; t = t->next)
				have = !strcmp(t->t.mountpoint, wanted[i].mountpoint);
			if (have)
				continue;
			mh_info("PPP de %s (%s)", wanted[i].mountpoint, wanted[i].origin);
			ppp_task *t = calloc(1, sizeof *t);
			if (!t)
				continue;
			t->l = l;
			pthread_mutex_init(&t->mu_ref, nullptr);
			pthread_mutex_init(&t->mu_pub, nullptr);
			/* relance : l'âge de la dernière solution continue de compter */
			const ppp_task *o = ppp_find(old, wanted[i].mountpoint);
			if (o) {
				t->last_sol_ms = o->last_sol_ms;
				t->silent_raised = o->silent_raised;
			} else if (ppp_resume(db, wanted[i].mountpoint)) {
				t->last_sol_ms = mono_ms();
			}
			t->has_ref = mh_ppp_target_reference(&wanted[i], t->ref);
			t->h.refs = 1;
			if (settings_dup(&t->settings, &settings) != 0 || target_dup(&t->t, &wanted[i]) != 0) {
				ppp_task_unref(t);
				continue;
			}
			t->ssr = l->ssr;
			l->ssr->h.refs++;
			t->h.refs = 2;
			if (!spawn(l, ppp_follow, t)) {
				t->h.refs = 1;
				ppp_task_unref(t);
				continue;
			}
			t->next = l->ppp;
			l->ppp = t;
		}
	}
	db_put(l, db);
	ppp_unref_all(old);
	mh_ppp_targets_free(wanted, nw);
	mh_ppp_settings_free(&settings);
}

/* ================================================================== flux partagés (StreamHub) */

/* StreamMsg (Arc) : époque d'observations ou éphéméride. */
typedef struct {
	_Atomic int refs;
	bool is_epoch;
	ge_epoch_obs e;
	ge_ephemeris eph;
} smsg;

static void smsg_unref(smsg *m)
{
	if (--m->refs > 0)
		return;
	if (m->is_epoch)
		ge_epoch_obs_free(&m->e);
	free(m);
}

/* File d'une liaison : messages des deux flux (A : référence, B : base), dans l'ordre d'arrivée ;
 * au plus 256 de chaque flux en attente (canal broadcast de capacité 256 : les plus anciens
 * perdus, Lagged). */
#define BCAST_CAP 256
typedef struct {
	smsg *m;
	bool from_a;
} qitem;

typedef struct {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	qitem *v;
	size_t head, len, cap;
	size_t n_side[2];
} linkq;

typedef struct receiver {
	linkq *q;
	bool from_a;
	struct receiver *next;
} receiver;

struct stream {
	task_hdr h; /* refs : le hub, le lecteur */
	mh_live *l;
	char *mp;
	receiver *rx; /* sous mu_hub */
	size_t n_rx;
	pthread_mutex_t mu; /* nav et diag */
	ge_nav_store nav;
	char *diag;
	bool has_idle;
	int64_t idle_since;
	stream *next;
};

static void stream_unref(stream *s)
{
	if (--s->h.refs > 0)
		return;
	ge_nav_store_free(&s->nav);
	pthread_mutex_destroy(&s->mu);
	free(s->diag);
	free(s->mp);
	free(s);
}

static void q_push(linkq *q, smsg *m, bool from_a)
{
	pthread_mutex_lock(&q->mu);
	int side = from_a ? 1 : 0;
	if (q->n_side[side] >= BCAST_CAP) {
		/* le plus ancien message de ce flux est perdu */
		for (size_t k = 0; k < q->len; k++) {
			size_t i = (q->head + k) % q->cap;
			if (q->v[i].from_a == from_a) {
				smsg_unref(q->v[i].m);
				for (size_t j = k; j + 1 < q->len; j++)
					q->v[(q->head + j) % q->cap] = q->v[(q->head + j + 1) % q->cap];
				q->len--;
				q->n_side[side]--;
				break;
			}
		}
	}
	if (q->len == q->cap) {
		size_t nc = q->cap ? q->cap * 2 : 64;
		qitem *nv = malloc(nc * sizeof *nv);
		if (!nv) {
			pthread_mutex_unlock(&q->mu);
			return;
		}
		for (size_t k = 0; k < q->len; k++)
			nv[k] = q->v[(q->head + k) % q->cap];
		free(q->v);
		q->v = nv;
		q->head = 0;
		q->cap = nc;
	}
	m->refs++;
	q->v[(q->head + q->len) % q->cap] = (qitem){m, from_a};
	q->len++;
	q->n_side[side]++;
	pthread_cond_signal(&q->cv);
	pthread_mutex_unlock(&q->mu);
}

static void stream_send(stream *s, smsg *m)
{
	pthread_mutex_lock(&s->l->mu_hub);
	for (receiver *r = s->rx; r; r = r->next)
		q_push(r->q, m, r->from_a);
	pthread_mutex_unlock(&s->l->mu_hub);
}

static void set_diag(stream *s, char *d)
{
	if (!d)
		return;
	pthread_mutex_lock(&s->mu);
	free(s->diag);
	s->diag = d;
	pthread_mutex_unlock(&s->mu);
}

static char *fmt(const char *f, ...) __attribute__((format(printf, 1, 2)));
static char *fmt(const char *f, ...)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	va_list ap;
	va_start(ap, f);
	mh_buf_vputf(&b, f, ap);
	va_end(ap);
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return nullptr;
	}
	if (!b.data)
		return strdup("");
	return b.data;
}

static char *summary_of(const ge_feeder *f)
{
	ge_string s = {0};
	if (ge_feeder_summary(f, &s) != GC_OK)
		return strdup("");
	if (!s.s)
		return strdup("");
	return s.s;
}

static void *stream_reader(void *arg)
{
	stream *s = arg;
	mh_live *l = s->l;
	int64_t backoff = 2000;
	int64_t silent = l->x.cfg->silent_after_s > 10 ? l->x.cfg->silent_after_s : 10;
	uint8_t *buf = malloc(16 * 1024);
	while (buf && !stopped(l, &s->h)) {
		endpoint e;
		char err[1024] = "";
		if (endpoint_for(l, s->mp, &e, err, sizeof err) != 0) {
			mh_debug("flux partagé %s : %s", s->mp, err);
			set_diag(s, fmt("point d'accès introuvable : %s", err));
			if (!pause_ms(l, &s->h, 30000))
				break;
			continue;
		}
		mh_ntrip_ep ep = ep_of(l, &e, &s->h);
		mh_ntrip *c = mh_ntrip_connect(&ep, s->mp, err, sizeof err);
		if (stopped(l, &s->h)) {
			if (c)
				mh_ntrip_close(c);
			break;
		}
		if (c) {
			backoff = 2000;
			ge_feeder feeder;
			ge_feeder_new(&feeder);
			feeder.keep_fresh = true;
			int64_t connected = mono_ms(), last_diag = mono_ms();
			set_diag(s, strdup("connecté, aucune trame encore"));
			for (;;) {
				size_t n = 0;
				int rc = mh_ntrip_read(c, buf, 16 * 1024, mono_ms() + silent * 1000, &n, err, sizeof err);
				if (stopped(l, &s->h) || rc != 1 || n == 0)
					break;
				ge_epoch now = epoch_now(mh_live_now_ms());
				ge_epoch_obs *eps = nullptr;
				size_t neps = 0;
				(void)ge_feeder_push(&feeder, buf, n, now, &eps, &neps);
				ge_ephemeris *fresh = nullptr;
				size_t nf = 0;
				ge_feeder_take_new_ephemerides(&feeder, &fresh, &nf);
				for (size_t i = 0; i < nf; i++) {
					bool added;
					pthread_mutex_lock(&s->mu);
					(void)ge_nav_store_insert(&s->nav, &fresh[i], &added);
					pthread_mutex_unlock(&s->mu);
					smsg *m = calloc(1, sizeof *m);
					if (!m)
						continue;
					m->refs = 1;
					m->eph = fresh[i];
					stream_send(s, m);
					smsg_unref(m);
				}
				free(fresh);
				for (size_t i = 0; i < neps; i++) {
					smsg *m = calloc(1, sizeof *m);
					if (!m) {
						ge_epoch_obs_free(&eps[i]);
						continue;
					}
					m->refs = 1;
					m->is_epoch = true;
					m->e = eps[i];
					stream_send(s, m);
					smsg_unref(m);
				}
				free(eps);
				if (mono_ms() - last_diag >= 5000) {
					last_diag = mono_ms();
					char *sum = summary_of(&feeder);
					set_diag(s, fmt("connecté depuis %" PRId64 " s : %s", (mono_ms() - connected) / 1000,
							sum ? sum : ""));
					free(sum);
				}
			}
			mh_debug("flux partagé %s interrompu", s->mp);
			char *sum = summary_of(&feeder);
			set_diag(s, fmt("flux interrompu après %" PRId64 " s : %s", (mono_ms() - connected) / 1000,
					sum ? sum : ""));
			free(sum);
			ge_feeder_free(&feeder);
			mh_ntrip_close(c);
		} else {
			mh_debug("flux partagé %s : connexion impossible (%s)", s->mp, err);
			set_diag(s, fmt("connexion impossible : %s", err));
		}
		if (!pause_ms(l, &s->h, jitter(backoff)))
			break;
		backoff = backoff * 2 < 60000 ? backoff * 2 : 60000;
	}
	free(buf);
	s->h.done = true;
	stream_unref(s);
	thread_end(l);
	return nullptr;
}

/* subscribe : abonnement (flux créé au besoin) ; éphémérides déjà reçues ajoutées à `nav`. Rend
 * le flux (référence prise) ou nullptr. */
static stream *subscribe(mh_live *l, const char *mp, receiver *r, ge_nav_store *nav)
{
	pthread_mutex_lock(&l->mu_hub);
	stream *s = l->streams;
	while (s && strcmp(s->mp, mp))
		s = s->next;
	if (!s) {
		s = calloc(1, sizeof *s);
		if (!s) {
			pthread_mutex_unlock(&l->mu_hub);
			return nullptr;
		}
		s->l = l;
		s->mp = strdup(mp);
		s->diag = strdup("lecture pas encore commencée");
		pthread_mutex_init(&s->mu, nullptr);
		ge_nav_store_new(&s->nav);
		s->h.refs = 2;
		if (!s->mp || !s->diag || !spawn(l, stream_reader, s)) {
			s->h.refs = 1;
			stream_unref(s);
			pthread_mutex_unlock(&l->mu_hub);
			return nullptr;
		}
		s->next = l->streams;
		l->streams = s;
	}
	s->has_idle = false;
	pthread_mutex_lock(&s->mu);
	size_t total = 0;
	(void)ge_nav_store_sats(&s->nav, nullptr, 0, &total);
	gc_sat *sats = total ? malloc(total * sizeof *sats) : nullptr;
	size_t ns = sats ? ge_nav_store_sats(&s->nav, sats, total, &total) : 0;
	for (size_t i = 0; i < ns; i++) {
		const ge_ephemeris *e;
		for (size_t k = 0; (e = ge_nav_store_all(&s->nav, sats[i], k)); k++) {
			bool added;
			(void)ge_nav_store_insert(nav, e, &added);
		}
	}
	free(sats);
	pthread_mutex_unlock(&s->mu);
	r->next = s->rx;
	s->rx = r;
	s->n_rx++;
	s->h.refs++;
	pthread_mutex_unlock(&l->mu_hub);
	return s;
}

static void unsubscribe(mh_live *l, stream *s, receiver *r)
{
	pthread_mutex_lock(&l->mu_hub);
	for (receiver **p = &s->rx; *p; p = &(*p)->next)
		if (*p == r) {
			*p = r->next;
			s->n_rx--;
			break;
		}
	pthread_mutex_unlock(&l->mu_hub);
	stream_unref(s);
}

/* gc : flux sans abonné depuis une minute arrêtés. */
static void hub_gc(mh_live *l)
{
	pthread_mutex_lock(&l->mu_hub);
	for (stream **p = &l->streams; *p;) {
		stream *s = *p;
		if (s->n_rx > 0) {
			s->has_idle = false;
			p = &s->next;
			continue;
		}
		if (!s->has_idle) {
			s->has_idle = true;
			s->idle_since = mono_ms();
		}
		if (mono_ms() - s->idle_since > 60000) {
			mh_debug("flux partagé %s fermé (plus d'abonné)", s->mp);
			s->h.cancel = true;
			*p = s->next;
			stream_unref(s);
		} else {
			p = &s->next;
		}
	}
	pthread_mutex_unlock(&l->mu_hub);
}

static char *stream_diag(stream *s)
{
	pthread_mutex_lock(&s->mu);
	char *d = strdup(s->diag ? s->diag : "");
	pthread_mutex_unlock(&s->mu);
	return d;
}

/* ================================================================== liaisons RTK (rtk_follow) */

struct rtk_task {
	task_hdr h;
	mh_live *l;
	char *key_mp, *key_ref;
	pthread_mutex_t mu_t; /* SharedTarget */
	mh_rtk_target t;
	pthread_mutex_t mu_pub;	  /* comme pour le PPP : après rtk_stop, le fil n'écrit plus rien */
	_Atomic bool motion_open; /* saut signalé, pas encore levé */
	rtk_task *next;
};

static void rtarget_free_one(mh_rtk_target *t)
{
	char **f[] = {&t->mountpoint,
		      &t->origin,
		      &t->reference,
		      &t->antenna,
		      &t->antenna_serial,
		      &t->reference_antenna,
		      &t->reference_antenna_serial,
		      &t->receiver_model,
		      &t->reference_receiver_model,
		      &t->ref_frame,
		      &t->reference_ref_frame,
		      &t->announced_antenna,
		      &t->reference_announced_antenna,
		      &t->ref_point,
		      &t->reference_ref_point};
	for (size_t i = 0; i < sizeof f / sizeof f[0]; i++)
		free(*f[i]);
	memset(t, 0, sizeof *t);
}

static int rtarget_dup(mh_rtk_target *d, const mh_rtk_target *s)
{
	*d = *s;
	char **f[] = {&d->mountpoint,
		      &d->origin,
		      &d->reference,
		      &d->antenna,
		      &d->antenna_serial,
		      &d->reference_antenna,
		      &d->reference_antenna_serial,
		      &d->receiver_model,
		      &d->reference_receiver_model,
		      &d->ref_frame,
		      &d->reference_ref_frame,
		      &d->announced_antenna,
		      &d->reference_announced_antenna,
		      &d->ref_point,
		      &d->reference_ref_point};
	bool ok = true;
	for (size_t i = 0; i < sizeof f / sizeof f[0]; i++) {
		char *src = *f[i];
		*f[i] = dupz(src);
		ok = ok && dup_ok(src, *f[i]);
	}
	if (!ok) {
		rtarget_free_one(d);
		return -1;
	}
	return 0;
}

/* PartialEq dérivé de RtkTarget (NaN différent de lui-même). */
static bool rtarget_eq(const mh_rtk_target *a, const mh_rtk_target *b)
{
	for (int i = 0; i < 3; i++)
		if (!opt_f_eq(a->has_ref[i], a->ref[i], b->has_ref[i], b->ref[i]) ||
		    !opt_f_eq(a->has_reference_xyz[i], a->reference_xyz[i], b->has_reference_xyz[i],
			      b->reference_xyz[i]))
			return false;
	return opt_s_eq(a->mountpoint, b->mountpoint) && opt_s_eq(a->origin, b->origin) &&
	       opt_s_eq(a->reference, b->reference) &&
	       opt_f_eq(a->has_baseline_km, a->baseline_km, b->has_baseline_km, b->baseline_km) &&
	       a->has_rank == b->has_rank && (!a->has_rank || a->rank == b->rank) &&
	       opt_s_eq(a->antenna, b->antenna) && opt_s_eq(a->antenna_serial, b->antenna_serial) &&
	       opt_s_eq(a->reference_antenna, b->reference_antenna) &&
	       opt_s_eq(a->reference_antenna_serial, b->reference_antenna_serial) &&
	       opt_s_eq(a->receiver_model, b->receiver_model) &&
	       opt_s_eq(a->reference_receiver_model, b->reference_receiver_model) &&
	       opt_s_eq(a->ref_frame, b->ref_frame) && opt_s_eq(a->reference_ref_frame, b->reference_ref_frame) &&
	       opt_s_eq(a->announced_antenna, b->announced_antenna) &&
	       opt_s_eq(a->reference_announced_antenna, b->reference_announced_antenna) &&
	       opt_s_eq(a->ref_point, b->ref_point) && opt_s_eq(a->reference_ref_point, b->reference_ref_point) &&
	       opt_f_eq(a->has_arp_height, a->arp_height_m, b->has_arp_height, b->arp_height_m) &&
	       opt_f_eq(a->has_reference_arp_height, a->reference_arp_height_m, b->has_reference_arp_height,
			b->reference_arp_height_m);
}

/* Repère, point, hauteur et antenne des deux stations : lus une seule fois par le fil. */
static bool rtk_geom_eq(const mh_live *l, const mh_rtk_target *a, const mh_rtk_target *b)
{
	station_geom g[2][2];
	for (int i = 0; i < 2; i++) {
		const mh_rtk_target *t = i ? b : a;
		g[i][0] = (station_geom){.frame = mh_rtk_target_frame(t),
					 .point = mh_rtk_target_point(t),
					 .antenna = t->antenna,
					 .serial = t->antenna_serial,
					 .has_height = t->has_arp_height,
					 .height_m = t->arp_height_m};
		g[i][1] = (station_geom){.frame = mh_rtk_target_reference_frame(t),
					 .point = mh_rtk_target_reference_point(t),
					 .antenna = t->reference_antenna,
					 .serial = t->reference_antenna_serial,
					 .has_height = t->has_reference_arp_height,
					 .height_m = t->reference_arp_height_m};
	}
	return geom_eq(l, &g[0][0], &g[1][0]) && geom_eq(l, &g[0][1], &g[1][1]);
}

static void rtk_task_unref(rtk_task *t)
{
	if (--t->h.refs > 0)
		return;
	rtarget_free_one(&t->t);
	pthread_mutex_destroy(&t->mu_t);
	pthread_mutex_destroy(&t->mu_pub);
	free(t->key_mp);
	free(t->key_ref);
	free(t);
}

static void shared_target(rtk_task *rt, mh_rtk_target *out, bool *ok)
{
	pthread_mutex_lock(&rt->mu_t);
	*ok = rtarget_dup(out, &rt->t) == 0;
	pthread_mutex_unlock(&rt->mu_t);
}

/* rtk_antenna_note(who, name, found, applied). */
void mh_live_rtk_antenna_note(mh_buf *o, const char *who, const char *name, bool found, ge_antenna_match how,
			      bool applied)
{
	const char *repli =
	    found && how == GE_ANTENNA_MATCH_NO_RADOME ? " (calibration sans radôme : le sien manque à l'ANTEX)" : "";
	if (name && found && applied)
		mh_buf_putf(o, "%s %s corrigée%s", who, name, repli);
	else if (name && found)
		mh_buf_putf(o, "%s %s connue%s (non appliquée : l'autre antenne ne l'est pas)", who, name, repli);
	else if (name)
		mh_buf_putf(o, "%s %s absente de l'ANTEX", who, name);
	else
		mh_buf_putf(o, "%s inconnue (pas de 1033)", who);
}

static void rtk_status(mh_live *l, const mh_rtk_target *t, const char *status, const char *detail)
{
	mh_db *db = db_get(l);
	if (!db)
		return;
	mh_rtk_set_status(db, t, status, detail);
	db_put(l, db);
}

/* Connexion et droit d'écrire pour cette liaison ; nullptr : pas de connexion, ou liaison arrêtée. */
static mh_db *rtk_pub(rtk_task *rt)
{
	mh_db *db = db_get(rt->l);
	if (!db)
		return nullptr;
	pthread_mutex_lock(&rt->mu_pub);
	if (!stopped(rt->l, &rt->h))
		return db;
	pthread_mutex_unlock(&rt->mu_pub);
	db_put(rt->l, db);
	return nullptr;
}

static void rtk_pub_end(rtk_task *rt, mh_db *db)
{
	pthread_mutex_unlock(&rt->mu_pub);
	db_put(rt->l, db);
}

static void rtk_link_status(rtk_task *rt, const mh_rtk_target *t, const char *status, const char *detail)
{
	mh_db *db = rtk_pub(rt);
	if (!db)
		return;
	mh_rtk_set_status(db, t, status, detail);
	rtk_pub_end(rt, db);
}

/* Antenne d'une station : nom rogné (nullptr si absent ou vide) et modèle de l'ANTEX. */
typedef struct {
	char *name;
	bool found;
	ge_antenna_match how;
	ge_antenna_model m;
} ant_lookup;

static void lookup(mh_live *l, const char *name, const char *serial, ant_lookup *o)
{
	memset(o, 0, sizeof *o);
	if (!name)
		return;
	const char *nb;
	size_t nn;
	trim(name, &nb, &nn);
	if (!nn)
		return;
	o->name = strndup(nb, nn);
	if (!l->has_antex)
		return;
	const ge_antenna_model *m = ge_antex_receiver_or_no_radome(&l->antex, nb, nn, serial ? serial : "",
								   serial ? strlen(serial) : 0, &o->how);
	if (m && own_model(l, m, &o->m))
		o->found = true;
}

static void ref_itrf_of(const mh_rtk_target *t, ge_epoch at, bool has_a_shift, const double a_shift[3], bool *ok,
			double out[3])
{
	double rp[3];
	*ok = mh_rtk_target_reference_pos(t, rp);
	if (!*ok)
		return;
	double itrf[3];
	ge_ref_frame_to_itrf2020(mh_rtk_target_reference_frame(t), rp, at, itrf);
	if (has_a_shift) {
		double d[3] = {-a_shift[0], -a_shift[1], -a_shift[2]};
		mh_ppp_shift_enu(itrf, d, out);
	} else {
		memcpy(out, itrf, sizeof itrf);
	}
}

/* Époques en attente d'appariement (BTreeMap<i64, Arc<EpochObs>>) : tableau trié par clé. */
typedef struct {
	int64_t k;
	smsg *m;
} pend_item;
typedef struct {
	pend_item *v;
	size_t n, cap;
} pend_map;

static ssize_t pend_find(const pend_map *p, int64_t k, bool *found)
{
	size_t lo = 0, hi = p->n;
	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		if (p->v[mid].k < k)
			lo = mid + 1;
		else
			hi = mid;
	}
	*found = lo < p->n && p->v[lo].k == k;
	return (ssize_t)lo;
}

static void pend_insert(pend_map *p, int64_t k, smsg *m)
{
	bool f;
	size_t i = (size_t)pend_find(p, k, &f);
	if (f) {
		smsg_unref(p->v[i].m);
		p->v[i].m = m;
		return;
	}
	if (p->n == p->cap) {
		size_t c = p->cap ? p->cap * 2 : 32;
		pend_item *v = realloc(p->v, c * sizeof *v);
		if (!v) {
			smsg_unref(m);
			return;
		}
		p->v = v;
		p->cap = c;
	}
	memmove(p->v + i + 1, p->v + i, (p->n - i) * sizeof *p->v);
	p->v[i] = (pend_item){k, m};
	p->n++;
}

static smsg *pend_remove(pend_map *p, int64_t k)
{
	bool f;
	size_t i = (size_t)pend_find(p, k, &f);
	if (!f)
		return nullptr;
	smsg *m = p->v[i].m;
	memmove(p->v + i, p->v + i + 1, (p->n - i - 1) * sizeof *p->v);
	p->n--;
	return m;
}

static void pend_retain_ge(pend_map *p, int64_t cut)
{
	size_t w = 0;
	for (size_t i = 0; i < p->n; i++) {
		if (p->v[i].k >= cut)
			p->v[w++] = p->v[i];
		else
			smsg_unref(p->v[i].m);
	}
	p->n = w;
}

static void pend_free(pend_map *p)
{
	for (size_t i = 0; i < p->n; i++)
		smsg_unref(p->v[i].m);
	free(p->v);
	*p = (pend_map){0};
}

static void off_grid(mh_buf *o, bool has, double f)
{
	if (has) {
		mh_buf_puts(o, " ; dernière époque à ");
		mh_fmt_fixed(o, f, 3, false);
		mh_buf_puts(o, " s après la seconde, hors appariement");
	}
}

static void ahead_note(mh_buf *o, bool ahead)
{
	if (ahead)
		mh_buf_putf(o, " ; époques refusées : en avance de plus de %g s sur l'heure du serveur",
			    MH_LIVE_MAX_AHEAD_S);
}

static void *rtk_follow(void *arg)
{
	rtk_task *rt = arg;
	mh_live *l = rt->l;
	mh_rtk_target t0;
	bool ok;
	shared_target(rt, &t0, &ok);
	if (!ok) {
		rt->h.done = true;
		rtk_task_unref(rt);
		thread_end(l);
		return nullptr;
	}
	const char *mp = t0.mountpoint;
	const char *reference = t0.reference ? t0.reference : "";
	ant_lookup lb = {0}, la = {0};
	mh_buf note;
	mh_buf_init(&note, 0);
	bool has_bl = false;
	ge_baseline bl;
	ge_track motion;
	ge_track_init(&motion, GE_WINDOW_MS);
	ge_nav_store nav;
	ge_nav_store_new(&nav);
	linkq q;
	memset(&q, 0, sizeof q);
	pthread_mutex_init(&q.mu, nullptr);
	pthread_condattr_t ca;
	pthread_condattr_init(&ca);
	pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
	pthread_cond_init(&q.cv, &ca);
	pthread_condattr_destroy(&ca);
	receiver rx_b = {.q = &q, .from_a = false}, rx_a = {.q = &q, .from_a = true};
	stream *sb = nullptr, *sa = nullptr;
	pend_map pend_a = {0}, pend_b = {0};
	double ref_decl[3];
	if (!mh_rtk_target_reference_pos(&t0, ref_decl))
		goto out;
	ge_baseline_config bcfg;
	ge_baseline_config_default(&bcfg);
	ppp_systems(bcfg.ppp.systems, &bcfg.ppp.n_systems);
	if (bcfg.ppp.has_ar)
		bcfg.ppp.ar.min_arc_epochs = 30;
	memset(&bcfg.ppp.mode, 0, sizeof bcfg.ppp.mode);
	bcfg.ppp.mode.kind = GE_POS_KINEMATIC;
	bcfg.ppp.mode.q = 1e-4;
	lookup(l, t0.antenna, t0.antenna_serial, &lb);
	lookup(l, t0.reference_antenna, t0.reference_antenna_serial, &la);
	bool applied = la.found && lb.found;
	mh_live_rtk_antenna_note(&note, mp, lb.name, lb.found, lb.how, applied);
	mh_buf_puts(&note, " ; ");
	mh_live_rtk_antenna_note(&note, reference, la.name, la.found, la.how, applied);
	for (int k = 0; k < 2; k++) {
		const ant_lookup *a = k ? &la : &lb;
		const char *who = k ? reference : mp;
		if (a->name && a->found && a->how == GE_ANTENNA_MATCH_NO_RADOME) {
			mh_buf qui, n2;
			mh_buf_init(&qui, 0);
			mh_buf_init(&n2, 0);
			mh_buf_putf(&qui, "RTK %s ← %s : antenne de %s", mp, reference, who);
			mh_ppp_no_radome_note(qui.data ? qui.data : "", a->name, strlen(a->name),
					      a->m.name.s ? a->m.name.s : "", a->m.name.len, &n2);
			mh_warn("%s", n2.data ? n2.data : "");
			mh_buf_free(&qui);
			mh_buf_free(&n2);
		}
	}
	bcfg.avoid_gps_l2w_b = t0.receiver_model && ge_l2w_unreliable(t0.receiver_model, strlen(t0.receiver_model));
	bcfg.avoid_gps_l2w_a = t0.reference_receiver_model &&
			       ge_l2w_unreliable(t0.reference_receiver_model, strlen(t0.reference_receiver_model));
	if (bcfg.avoid_gps_l2w_b && !bcfg.avoid_gps_l2w_a)
		mh_buf_putf(&note, " ; GPS L2C préféré à L2W (%s : UM980)", mp);
	else if (!bcfg.avoid_gps_l2w_b && bcfg.avoid_gps_l2w_a)
		mh_buf_putf(&note, " ; GPS L2C préféré à L2W (%s : UM980)", reference);
	else if (bcfg.avoid_gps_l2w_b && bcfg.avoid_gps_l2w_a)
		mh_buf_puts(&note, " ; GPS L2C préféré à L2W (deux UM980)");
	mh_ref_point a_point = mh_rtk_target_reference_point(&t0), b_point = mh_rtk_target_point(&t0);
	bool has_a_shift = true, has_b_shift = true;
	double a_shift[3] = {0, 0, 0}, b_shift[3] = {0, 0, 0};
	if (applied) {
		has_a_shift = mh_ppp_arp_to_point_enu(a_point, &la.m, t0.has_reference_arp_height,
						      t0.reference_arp_height_m, a_shift);
		has_b_shift = mh_ppp_arp_to_point_enu(b_point, &lb.m, t0.has_arp_height, t0.arp_height_m, b_shift);
	}
	ge_ref_frame fb = mh_rtk_target_frame(&t0), fa = mh_rtk_target_reference_frame(&t0);
	if (fb != fa)
		mh_buf_putf(&note, " ; repères : %s %s, %s %s (convertis)", mp, ge_ref_frame_name(fb), reference,
			    ge_ref_frame_name(fa));
	if (applied && has_a_shift && has_b_shift && (a_point != MH_RP_ARP || b_point != MH_RP_ARP))
		mh_buf_putf(&note, " ; points : %s au %s, %s au %s", mp, mh_ref_point_label(b_point), reference,
			    mh_ref_point_label(a_point));
	else if (applied && !(has_a_shift && has_b_shift))
		mh_buf_puts(&note, " ; point d'une référence inconnu (PCO L1 ou hauteur manquant) : écart vertical de "
				   "quelques cm possible");
	ge_epoch now_t = epoch_now(mh_live_now_ms());
	double ref_pos[3];
	ref_itrf_of(&t0, now_t, has_a_shift, a_shift, &ok, ref_pos);
	if (!ok || mh_buf_failed(&note))
		goto out;
	{
		mh_db *db = rtk_pub(rt);
		if (db) {
			mh_rtk_set_antennas(db, &t0, note.data);
			rtk_pub_end(rt, db);
		}
	}
	if (applied) {
		bcfg.ppp.rcv_antenna = &lb.m;
		bcfg.ref_antenna = &la.m;
	}
	if (ge_baseline_new(&bl, &bcfg, ref_pos) != GC_OK)
		goto out;
	has_bl = true;
	bool has_last_decl = true;
	double last_decl[3];
	memcpy(last_decl, ref_decl, sizeof last_decl);
	mh_ppp_mean mean = {0};
	double last_own_decl[3];
	bool has_last_own = mh_rtk_target_declared(&t0, last_own_decl);
	mh_rtk_counters counters = {0};
	char *signals = nullptr;
	sb = subscribe(l, mp, &rx_b, &nav);
	sa = subscribe(l, reference, &rx_a, &nav);
	if (!sb || !sa)
		goto out;
	rtk_link_status(rt, &t0, "waiting", "en attente d'observations synchrones");
	int64_t last_log_ms = 0, last_state_ms = 0;
	int64_t silent = l->x.cfg->silent_after_s > 10 ? l->x.cfg->silent_after_s : 10;
	int64_t last_a = mono_ms(), last_b = mono_ms();
	bool has_frac_a = false, has_frac_b = false;
	double frac_a = 0, frac_b = 0;
	int64_t next_check = mono_ms();
	mh_live_edge live = {0};
	int64_t last_late_warn_ms = 0, last_ahead_warn_ms = 0;
	bool ahead_a = false, ahead_b = false; /* dernière époque du flux refusée : en avance */
	while (!stopped(l, &rt->h)) {
		/* select! : message d'un des deux flux, ou contrôle toutes les 5 s */
		pthread_mutex_lock(&q.mu);
		while (!q.len && mono_ms() < next_check && !stopped(l, &rt->h)) {
			int64_t w = next_check - mono_ms();
			if (w > 200)
				w = 200;
			struct timespec ts;
			clock_gettime(CLOCK_MONOTONIC, &ts);
			ts.tv_sec += (time_t)(w / 1000);
			ts.tv_nsec += (long)(w % 1000) * 1000000;
			if (ts.tv_nsec >= 1000000000) {
				ts.tv_sec++;
				ts.tv_nsec -= 1000000000;
			}
			pthread_cond_timedwait(&q.cv, &q.mu, &ts);
		}
		if (stopped(l, &rt->h)) {
			pthread_mutex_unlock(&q.mu);
			break;
		}
		if (!q.len) {
			pthread_mutex_unlock(&q.mu);
			while (next_check <= mono_ms())
				next_check += 5000;
			mh_rtk_target t;
			shared_target(rt, &t, &ok);
			if (!ok)
				continue;
			mh_buf d;
			mh_buf_init(&d, 0);
			if (mono_ms() - last_b > silent * 1000) {
				char *dg = stream_diag(sb);
				mh_buf_putf(&d, "aucune époque de %s depuis %" PRId64 " s (%s", mp, (mono_ms() - last_b) / 1000,
					    dg ? dg : "");
				off_grid(&d, has_frac_b && !ahead_b, frac_b);
				ahead_note(&d, ahead_b);
				mh_buf_putc(&d, ')');
				free(dg);
				if (!mh_buf_failed(&d))
					rtk_link_status(rt, &t, "down", d.data);
			} else if (mono_ms() - last_a > silent * 1000) {
				char *dg = stream_diag(sa);
				mh_buf_putf(&d, "référence %s sans époque depuis %" PRId64 " s (%s", reference,
					    (mono_ms() - last_a) / 1000, dg ? dg : "");
				off_grid(&d, has_frac_a && !ahead_a, frac_a);
				ahead_note(&d, ahead_a);
				mh_buf_putc(&d, ')');
				free(dg);
				if (!mh_buf_failed(&d))
					rtk_link_status(rt, &t, "down", d.data);
			}
			mh_buf_free(&d);
			rtarget_free_one(&t);
			continue;
		}
		qitem it = q.v[q.head];
		q.head = (q.head + 1) % q.cap;
		q.len--;
		q.n_side[it.from_a ? 1 : 0]--;
		pthread_mutex_unlock(&q.mu);
		bool from_a = it.from_a;
		smsg *m = it.m;
		if (!m->is_epoch) {
			bool added;
			(void)ge_nav_store_insert(&nav, &m->eph, &added);
			smsg_unref(m);
			continue;
		}
		if (from_a) {
			has_frac_a = true;
			frac_a = m->e.t.frac;
		} else {
			has_frac_b = true;
			frac_b = m->e.t.frac;
		}
		int64_t key;
		if (!mh_rtk_pair_key(m->e.t, &key)) {
			smsg_unref(m);
			continue;
		}
		/* Une époque trop en avance ferait jeter toutes les suivantes par la coupe ci-dessous. */
		int64_t rx_ms = mh_live_now_ms();
		bool ahead = mh_live_epoch_ahead(ge_epoch_to_unix_utc(m->e.t, nullptr), (double)rx_ms / 1000.0);
		if (from_a)
			ahead_a = ahead;
		else
			ahead_b = ahead;
		if (ahead) {
			if (rx_ms - last_ahead_warn_ms >= 60000) {
				last_ahead_warn_ms = rx_ms;
				mh_warn("RTK %s ← %s : époque de %s refusée, en avance de plus de %g s sur l'heure du serveur",
					mp, reference, from_a ? reference : mp, MH_LIVE_MAX_AHEAD_S);
			}
			smsg_unref(m);
			continue;
		}
		if (from_a) {
			last_a = mono_ms();
			pend_insert(&pend_a, key, m);
		} else {
			last_b = mono_ms();
			pend_insert(&pend_b, key, m);
		}
		/* clés présentes des deux côtés, dans l'ordre */
		size_t nk = 0;
		int64_t *keys = pend_b.n ? malloc(pend_b.n * sizeof *keys) : nullptr;
		for (size_t i = 0; keys && i < pend_b.n; i++) {
			bool f;
			(void)pend_find(&pend_a, pend_b.v[i].k, &f);
			if (f)
				keys[nk++] = pend_b.v[i].k;
		}
		for (size_t ki = 0; ki < nk && !stopped(l, &rt->h); ki++) {
			smsg *ma = pend_remove(&pend_a, keys[ki]), *mb = pend_remove(&pend_b, keys[ki]);
			if (!ma || !mb) {
				if (ma)
					smsg_unref(ma);
				if (mb)
					smsg_unref(mb);
				continue;
			}
			const ge_epoch_obs *ea = &ma->e, *eb = &mb->e;
			mh_rtk_target t;
			shared_target(rt, &t, &ok);
			if (!ok) {
				smsg_unref(ma);
				smsg_unref(mb);
				continue;
			}
			double rpos[3];
			bool has_rpos = mh_rtk_target_reference_pos(&t, rpos);
			if (!ref_eq(has_rpos, rpos, has_last_decl, last_decl)) {
				has_last_decl = has_rpos;
				if (has_rpos)
					memcpy(last_decl, rpos, sizeof rpos);
				mean = (mh_ppp_mean){0};
				pthread_mutex_lock(&l->mu_hybrid);
				mh_hybrid_reset(&l->hybrid, mp);
				pthread_mutex_unlock(&l->mu_hybrid);
				ge_track_free(&motion);
				ge_track_init(&motion, GE_WINDOW_MS);
			}
			double own[3];
			bool has_own = mh_rtk_target_declared(&t, own);
			if (!ref_eq(has_own, own, has_last_own, last_own_decl)) {
				has_last_own = has_own;
				if (has_own)
					memcpy(last_own_decl, own, sizeof own);
				ge_track_free(&motion);
				ge_track_init(&motion, GE_WINDOW_MS);
			}
			double rp[3];
			bool has_rp;
			ref_itrf_of(&t, ea->t, has_a_shift, a_shift, &has_rp, rp);
			if (has_rp) {
				double cur[3], d[3];
				ge_baseline_reference(&bl, cur);
				ge_sub(rp, cur, d);
				if (ge_norm(d) > 5e-4)
					ge_baseline_move_reference(&bl, rp);
			}
			int64_t now_ms = mh_live_now_ms();
			if (mh_live_edge_late(&live, ge_epoch_to_unix_utc(eb->t, nullptr), (double)now_ms / 1000.0)) {
				if (now_ms - last_late_warn_ms >= 60000) {
					last_late_warn_ms = now_ms;
					mh_warn("RTK %s ← %s : époques en retard de plus de %g s sautées (%" PRIu64
						" depuis le départ) : le service ne tient pas la cadence des flux",
						mp, reference, MH_PPP_MAX_LAG_S, live.skipped);
				}
				rtarget_free_one(&t);
				smsg_unref(ma);
				smsg_unref(mb);
				continue;
			}
			ge_ppp_solution s;
			ge_ppp_error perr;
			memset(&s, 0, sizeof s);
			memset(&perr, 0, sizeof perr);
			int prc = ge_baseline_process_pair(&bl, ea, eb, &nav, &s, &perr);
			if (prc == GC_OK) {
				ge_ref_frame frame = mh_rtk_target_frame(&t);
				mh_ppp_to_frame(&s, frame);
				if (has_b_shift) {
					double p[3];
					mh_ppp_shift_enu(s.pos, b_shift, p);
					memcpy(s.pos, p, sizeof p);
				}
				ge_hy_branch hb = mh_hybrid_branch(GE_HY_RTK, &s, frame);
				pthread_mutex_lock(&l->mu_hybrid);
				if (!stopped(l, &rt->h))
					(void)mh_hybrid_on_rtk(&l->hybrid, mp, reference, &hb, mh_live_now_ms());
				pthread_mutex_unlock(&l->mu_hybrid);
				double ref_used[3];
				mh_ppp_change_frame(has_rpos ? rpos : ref_decl, mh_rtk_target_reference_frame(&t), frame,
						    s.t, ref_used);
				counters.n_epochs++;
				if (s.fixed)
					counters.n_fixed++;
				bool solid = mh_ppp_solid_fix(&s);
				double enu[3];
				bool has_enu = has_own && solid;
				if (has_enu)
					mh_ppp_offset_enu(s.pos, own, enu);
				bool jumped = false;
				(void)ge_track_push(&motion, now_ms, has_enu ? enu : nullptr, &jumped);
				if (jumped) {
					double j[3] = {0, 0, 0};
					if (motion.has_jump)
						memcpy(j, motion.jump, sizeof j);
					mh_db *db = rtk_pub(rt);
					if (db) {
						pthread_mutex_lock(&l->mu_jumps);
						mh_rtk_motion_detected(db, &l->jumps, mp, reference, j, now_ms);
						pthread_mutex_unlock(&l->mu_jumps);
						rt->motion_open = true;
						rtk_pub_end(rt, db);
					} else if (!stopped(l, &rt->h)) {
						rt->motion_open = true;
					}
				} else if (rt->motion_open && !ge_track_moved(&motion, now_ms)) {
					mh_db *db = rtk_pub(rt);
					if (db) {
						mh_rtk_motion_cleared(db, mp, reference);
						rt->motion_open = false;
						rtk_pub_end(rt, db);
					} else if (!stopped(l, &rt->h)) {
						rt->motion_open = false;
					}
				}
				if (solid)
					mh_ppp_mean_push(&mean, s.pos);
				bool log = now_ms - last_log_ms >= 30000;
				if (log) {
					ge_string sc = {0};
					if (ge_baseline_signal_codes(&bl, &sc) == GC_OK) {
						free(signals);
						signals = sc.s ? sc.s : strdup("");
						counters.signals = signals;
					}
				}
				if (log || now_ms - last_state_ms >= 5000) {
					last_state_ms = now_ms;
					if (log)
						last_log_ms = now_ms;
					mh_db *db = rtk_pub(rt);
					mh_buf e;
					mh_buf_init(&e, 0);
					if (!db && stopped(l, &rt->h)) {
						/* relancée ou retirée : solution de l'ancien réglage, non écrite */
					} else if (!db)
						mh_warn("RTK %s ← %s : écriture (pool timed out while waiting for an open "
							"connection)",
							mp, reference);
					else if (mh_rtk_store_solution(db, &t, &s, ref_used, &mean, &counters, log, &e) != 0)
						mh_warn("RTK %s ← %s : écriture (%s)", mp, reference, e.data ? e.data : "");
					if (db)
						rtk_pub_end(rt, db);
					mh_buf_free(&e);
				}
				ge_ppp_solution_free(&s);
			} else if (prc == GC_ERR_DOMAIN) {
				if (now_ms - last_state_ms >= 5000) {
					last_state_ms = now_ms;
					rtk_link_status(rt, &t, "waiting", perr.msg);
				}
			}
			rtarget_free_one(&t);
			smsg_unref(ma);
			smsg_unref(mb);
		}
		free(keys);
		int64_t mx = INT64_MIN;
		bool any = false;
		if (pend_a.n) {
			mx = pend_a.v[pend_a.n - 1].k;
			any = true;
		}
		if (pend_b.n && (!any || pend_b.v[pend_b.n - 1].k > mx)) {
			mx = pend_b.v[pend_b.n - 1].k;
			any = true;
		}
		int64_t cut = (any ? mx : 0) - 10;
		pend_retain_ge(&pend_a, cut);
		pend_retain_ge(&pend_b, cut);
	}
	free(signals);
out:
	if (sb)
		unsubscribe(l, sb, &rx_b);
	if (sa)
		unsubscribe(l, sa, &rx_a);
	pthread_mutex_lock(&q.mu);
	for (size_t k = 0; k < q.len; k++)
		smsg_unref(q.v[(q.head + k) % q.cap].m);
	free(q.v);
	pthread_mutex_unlock(&q.mu);
	pthread_mutex_destroy(&q.mu);
	pthread_cond_destroy(&q.cv);
	pend_free(&pend_a);
	pend_free(&pend_b);
	if (has_bl)
		ge_baseline_free(&bl);
	ge_track_free(&motion);
	ge_nav_store_free(&nav);
	if (lb.found)
		ge_antenna_model_free(&lb.m);
	if (la.found)
		ge_antenna_model_free(&la.m);
	free(lb.name);
	free(la.name);
	mh_buf_free(&note);
	rtarget_free_one(&t0);
	rt->h.done = true;
	rtk_task_unref(rt);
	thread_end(l);
	return nullptr;
}

/* ================================================================== rtk_supervisor */

/* Arrêt demandé, l'écriture en cours du fil finie. */
static void rtk_stop(rtk_task *t)
{
	pthread_mutex_lock(&t->mu_pub);
	t->h.cancel = true;
	pthread_mutex_unlock(&t->mu_pub);
}

static void rtk_abort(rtk_task *t)
{
	rtk_stop(t);
	rtk_task_unref(t);
}

/* Liaison relancée : position, écart et moyenne (lue par la correction automatique) de l'ancien
 * réglage effacés. */
static void rtk_forget(mh_db *db, const char *mp, const char *reference)
{
	const char *v[2] = {mp, reference};
	PQclear(mh_q(db, "DELETE FROM base_rtk_links WHERE mountpoint = $1 AND reference = $2", 2, v, nullptr));
	PQclear(mh_q(db, "DELETE FROM base_rtk_state WHERE mountpoint = $1 AND reference = $2", 2, v, nullptr));
	PQclear(mh_q(db, "DELETE FROM base_hybrid_state WHERE mountpoint = $1", 1, v, nullptr));
}

/* Position d'une base corrigée pendant la liaison : sa référence se révèle sur le même site. */
static bool rtk_too_close(const mh_rtk_target *b, const mh_rtk_target *link)
{
	double d2 = 0.0;
	for (int k = 0; k < 3; k++) {
		if (!b->has_ref[k] || !link->has_reference_xyz[k])
			return false;
		double d = link->reference_xyz[k] - b->ref[k];
		d2 += d * d;
	}
	return d2 < MH_RTK_MIN_M * MH_RTK_MIN_M;
}

void mh_live_rtk_step(mh_live *l)
{
	l->n_tick++;
	mh_db *db = db_get(l);
	if (!db) {
		mh_warn("liaisons RTK : pool timed out while waiting for an open connection");
		return;
	}
	mh_rtk_target *rows = nullptr;
	size_t nr = 0;
	mh_buf err;
	mh_buf_init(&err, 0);
	if (mh_rtk_targets(db, &rows, &nr, &err) != 0) {
		mh_warn("liaisons RTK : %s", err.data ? err.data : "");
		mh_buf_free(&err);
		db_put(l, db);
		return;
	}
	mh_buf_free(&err);
	if (!l->rtk_started) { /* comme ppp_resume : réglage de ces moyennes inconnu */
		PGresult *m = mh_q(db,
				   "UPDATE base_rtk_state SET mean_x = NULL, mean_y = NULL, mean_z = NULL, mean_n = 0 "
				   "WHERE mean_x IS NOT NULL",
				   0, nullptr, nullptr);
		l->rtk_started = mh_db_ok(m);
		PQclear(m);
	}
	db_put(l, db);
	/* wanted : (base, référence) → cible (la dernière ligne l'emporte, comme HashMap::insert) */
	bool *is_wanted = nr ? calloc(nr, sizeof *is_wanted) : nullptr;
	for (size_t i = 0; i < nr; i++) {
		if (!rows[i].reference)
			continue;
		if (!is_wanted) {
			mh_rtk_targets_free(rows, nr);
			return;
		}
		for (size_t j = 0; j < i; j++)
			if (is_wanted[j] && !strcmp(rows[j].mountpoint, rows[i].mountpoint) &&
			    !strcmp(rows[j].reference, rows[i].reference))
				is_wanted[j] = false;
		is_wanted[i] = true;
	}
#define FOR_WANTED(i) for (size_t i = 0; i < nr; i++) if (is_wanted[i])
	/* liaisons gardées ; `old` : relancées, repère, antenne, hauteur ou point changé */
	rtk_task *old = nullptr;
	for (rtk_task **pp = &l->rtk; *pp;) {
		rtk_task *t = *pp;
		ssize_t w = -1;
		bool enabled = false, has_wanted = false, too_close = false;
		for (size_t i = 0; i < nr; i++) {
			if (!strcmp(rows[i].mountpoint, t->key_mp)) {
				enabled = true;
				if (!rows[i].reference)
					too_close = rtk_too_close(&rows[i], &t->t);
				if (is_wanted[i])
					has_wanted = true;
			}
			if (is_wanted[i] && !strcmp(rows[i].mountpoint, t->key_mp) &&
			    !strcmp(rows[i].reference, t->key_ref))
				w = (ssize_t)i;
		}
		bool keep = !t->h.done && (w >= 0 || (enabled && !has_wanted && !too_close));
		if (!keep) {
			*pp = t->next;
			rtk_abort(t);
			continue;
		}
		if (w >= 0 && !rtk_geom_eq(l, &t->t, &rows[w])) {
			mh_info("RTK %s ← %s : repère, antenne ou point de référence changé, liaison relancée", t->key_mp,
				t->key_ref);
			*pp = t->next;
			rtk_stop(t);
			pthread_mutex_lock(&l->mu_hybrid);
			mh_hybrid_reset(&l->hybrid, t->key_mp);
			pthread_mutex_unlock(&l->mu_hybrid);
			t->next = old;
			old = t;
			continue;
		}
		if (w >= 0) {
			pthread_mutex_lock(&t->mu_t);
			if (!rtarget_eq(&t->t, &rows[w])) {
				mh_rtk_target c;
				if (rtarget_dup(&c, &rows[w]) == 0) {
					rtarget_free_one(&t->t);
					t->t = c;
				}
			}
			pthread_mutex_unlock(&t->mu_t);
		}
		pp = &t->next;
	}
	if (old && (db = db_get(l))) {
		for (const rtk_task *o = old; o; o = o->next)
			rtk_forget(db, o->key_mp, o->key_ref);
		db_put(l, db);
	}
	for (size_t i = 0; i < nr; i++) {
		if (rows[i].reference)
			continue;
		bool any = false;
		for (rtk_task *t = l->rtk; t && !any; t = t->next)
			any = !strcmp(t->key_mp, rows[i].mountpoint);
		if (!any)
			rtk_status(l, &rows[i], "no_reference", rows[i].same_site ? MH_RTK_SAME_SITE :
				   "aucune base voisine avec position de référence et données récentes dans le rayon "
				   "rtk_max_km");
	}
	FOR_WANTED(i)
	{
		bool have = false;
		for (rtk_task *t = l->rtk; t && !have; t = t->next)
			have = !strcmp(t->key_mp, rows[i].mountpoint) && !strcmp(t->key_ref, rows[i].reference);
		if (have)
			continue;
		mh_buf km;
		mh_buf_init(&km, 0);
		mh_fmt_fixed(&km, rows[i].has_baseline_km ? rows[i].baseline_km : 0.0, 1, false);
		mh_info("RTK %s depuis %s (%s km, rang %" PRId64 ")", rows[i].mountpoint, rows[i].reference,
			km.data ? km.data : "", rows[i].has_rank ? rows[i].rank : 0);
		mh_buf_free(&km);
		rtk_task *t = calloc(1, sizeof *t);
		if (!t)
			continue;
		t->l = l;
		pthread_mutex_init(&t->mu_t, nullptr);
		pthread_mutex_init(&t->mu_pub, nullptr);
		for (const rtk_task *o = old; o; o = o->next)
			if (!strcmp(o->key_mp, rows[i].mountpoint) && !strcmp(o->key_ref, rows[i].reference))
				t->motion_open = o->motion_open;
		t->h.refs = 1;
		t->key_mp = strdup(rows[i].mountpoint);
		t->key_ref = strdup(rows[i].reference);
		if (!t->key_mp || !t->key_ref || rtarget_dup(&t->t, &rows[i]) != 0) {
			rtk_task_unref(t);
			continue;
		}
		t->h.refs = 2;
		if (!spawn(l, rtk_follow, t)) {
			t->h.refs = 1;
			rtk_task_unref(t);
			continue;
		}
		t->next = l->rtk;
		l->rtk = t;
	}
#undef FOR_WANTED
	while (old) {
		rtk_task *t = old;
		old = t->next;
		rtk_task_unref(t);
	}
	free(is_wanted);
	mh_rtk_targets_free(rows, nr);
	/* liaisons hors de la liste effacées */
	size_t nk = 0;
	for (rtk_task *t = l->rtk; t; t = t->next)
		nk++;
	const char **keep = nk ? malloc(2 * nk * sizeof *keep) : nullptr;
	size_t k = 0;
	for (rtk_task *t = l->rtk; keep && t; t = t->next) {
		keep[2 * k] = t->key_mp;
		keep[2 * k + 1] = t->key_ref;
		k++;
	}
	db = db_get(l);
	if (db && (!nk || keep))
		mh_rtk_prune_links(db, keep, nk);
	free(keep);
	if (db)
		db_put(l, db);
	hub_gc(l);
	if (l->n_tick % 4 == 0) {
		db = db_get(l);
		if (db) {
			double warn = 0.05;
			PGresult *r = mh_q(db,
					   "SELECT enabled, move_warn_m, move_crit_m, sustain_min, auto_degrade, "
					   "auto_quarantine, auto_restore, notify_owner, auto_correct, correct_after_h FROM "
					   "watch_config WHERE id = 1",
					   0, nullptr, nullptr);
			/* watch::config : une colonne nulle fait échouer la lecture (0,05 m alors) */
			bool full = mh_db_ok(r) && PQntuples(r) == 1;
			for (int c = 0; full && c < 10; c++)
				full = !PQgetisnull(r, 0, c);
			if (full)
				warn = strtod(PQgetvalue(r, 0, 1), nullptr);
			PQclear(r);
			mh_rtk_network_summary s;
			mh_buf e;
			mh_buf_init(&e, 0);
			if (mh_rtk_run_network(db, warn, mh_live_now_ms() / 1000, &s, &e) == 0) {
				if (s.links > 0)
					mh_debug("réseau : %zu stations, %zu liaisons", s.stations, s.links);
				mh_rtk_network_summary_free(&s);
			} else {
				mh_warn("ajustement réseau : %s", e.data ? e.data : "");
			}
			mh_buf_free(&e);
			db_put(l, db);
		}
	}
}

/* ================================================================== levés (survey::run) */

typedef struct {
	int64_t id;
	char *mountpoint;
	mh_hdate starts_at, ends_at;
	char *status, *file, *antenna, *products;
	bool has_arp_height;
	double arp_height_m;
	int essais; /* calculs déjà en échec, lus dans `detail` (ESSAI) */
} job;

/* Calcul en échec : repris tant que l'enregistrement existe, après 5 min, 30 min puis 2 h ; ensuite, l'échec est définitif.
 * Le compte est gardé dans `detail`, que l'écran montre : pas de colonne de plus, et il survit à un arrêt du service. */
#define ESSAI "essai n° "
static const int REPRISES_S[] = {300, 1800, 7200};
#define N_REPRISES ((int)(sizeof REPRISES_S / sizeof *REPRISES_S))

/* Un calcul refait donnerait la même réponse : inutile de le reprendre. */
static bool echec_definitif(const char *e)
{
	static const char *const SUR[] = {"enregistrement introuvable", "produits incomplets", "calcul sans solution", "aucune époque"};
	for (size_t i = 0; i < sizeof SUR / sizeof *SUR; i++)
		if (strstr(e, SUR[i]))
			return true;
	return false;
}

static void job_free(job *j)
{
	free(j->mountpoint);
	free(j->status);
	free(j->file);
	free(j->antenna);
	free(j->products);
	memset(j, 0, sizeof *j);
}

struct rec_task {
	task_hdr h;
	mh_live *l;
	job j;
	rec_task *next;
};

static void rec_unref(rec_task *t)
{
	if (--t->h.refs > 0)
		return;
	job_free(&t->j);
	free(t);
}

static void survey_set(mh_live *l, int64_t id, const char *status, const char *detail)
{
	mh_db *db = db_get(l);
	if (!db)
		return;
	char ids[24];
	snprintf(ids, sizeof ids, "%" PRId64, id);
	const char *v[3] = {ids, status, detail};
	PQclear(mh_q(db, "UPDATE abs_surveys SET status = $2, detail = $3, updated_at = now() WHERE id = $1 AND status <> 'cancelled'", 3, v,
		     nullptr));
	db_put(l, db);
}

static mh_hdate hnow(void)
{
	int64_t ms = mh_live_now_ms();
	int64_t s = ms / 1000, r = ms % 1000;
	if (r < 0) {
		r += 1000;
		s--;
	}
	return (mh_hdate){s, (int32_t)(r * 1000000)};
}

/* (ends_at - now) en ms, 0 si dépassé (Duration::try_from(…).unwrap_or_default()). */
static int64_t left_ms(mh_hdate end)
{
	mh_hdate n = hnow();
	int64_t ds = end.secs - n.secs;
	int64_t dn = (int64_t)end.nanos - n.nanos;
	if (ds < 0 || (ds == 0 && dn <= 0))
		return 0;
	int64_t ms = ds * 1000 + dn / 1000000;
	if (ms <= 0) /* moins d'une milliseconde, non nulle */
		return 1;
	return ms;
}

static void ioerr_buf(int e, mh_buf *o)
{
	char m[256];
	mh_cli_ioerr(e, m, sizeof m);
	mh_buf_puts(o, m);
}

static void *survey_record(void *arg)
{
	rec_task *rt = arg;
	mh_live *l = rt->l;
	const job *j = &rt->j;
	char ids[24];
	snprintf(ids, sizeof ids, "%" PRId64, j->id);
	char *dir = mh_survey_dir();
	mh_buf name;
	mh_buf_init(&name, 0);
	mh_buf_putf(&name, "leve-%" PRId64 "-%s.rtcm", j->id, j->mountpoint);
	char *path = dir && !mh_buf_failed(&name) ? mh_path_join(dir, name.data) : nullptr;
	mh_buf_free(&name);
	uint8_t *buf = malloc(16 * 1024);
	if (!dir || !path || !buf)
		goto out;
	/* create_dir_all */
	{
		char *p = strdup(dir);
		int err = 0;
		for (char *s = p ? p + 1 : nullptr; s && !err; s++) {
			if (*s == '/' || !*s) {
				char c = *s;
				*s = 0;
				if (mkdir(p, 0777) != 0 && errno != EEXIST)
					err = errno;
				*s = c;
				if (!c)
					break;
			}
		}
		struct stat st;
		if (!err && (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)))
			err = errno ? errno : ENOTDIR;
		free(p);
		if (err) {
			mh_buf d;
			mh_buf_init(&d, 0);
			mh_buf_putf(&d, "dossier %s : ", dir);
			ioerr_buf(err, &d);
			survey_set(l, j->id, "failed", d.data ? d.data : "");
			mh_buf_free(&d);
			goto out;
		}
	}
	{
		mh_db *db = db_get(l);
		if (db) {
			const char *v[2] = {ids, path};
			PQclear(mh_q(db, "UPDATE abs_surveys SET file = $2 WHERE id = $1 AND status = 'recording'", 2, v, nullptr));
			db_put(l, db);
		}
	}
	int64_t backoff = 2000;
	mh_garde_disque garde = {0};
	bool dit = false; /* mesures non écrites : une ligne au journal, à l'aller et au retour */
	bool incomplet = false;
	for (;;) {
		if (stopped(l, &rt->h))
			goto out;
		if (left_ms(j->ends_at) == 0)
			break;
		/* Annulé entre-temps ? */
		bool recording = false, absent = false;
		mh_db *db = db_get(l);
		if (db) {
			const char *v[1] = {ids};
			PGresult *r = mh_q(db, "SELECT status FROM abs_surveys WHERE id = $1", 1, v, nullptr);
			recording = mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) &&
				    !strcmp(PQgetvalue(r, 0, 0), "recording");
			PQclear(r);
			absent = recording && mh_disque_absent(db, MH_DISQUE_LEVES, dir) != 0;
			db_put(l, db);
		}
		if (!recording)
			goto out;
		mh_buf e;
		mh_buf_init(&e, 0);
		bool fin = false; /* Ok(()) : fin de l'enregistrement */
		/* Place ou écriture en défaut : le levé reste ouvert, les mesures prises restent, et
		 * l'enregistrement reprend à la suite du même fichier jusqu'à l'heure de fin prévue. */
		bool arret = false;
		endpoint ep_;
		char err[1024] = "";
		garde.prochain_ms = 0; /* place relue avant chaque ouverture du fichier */
		if (absent) {
			mh_buf_puts(&e, MH_ABSENT_TEXTE);
			arret = true;
		} else if (!mh_garde_disque_ouverte(&garde, -1, path, mono_ms())) {
			arret = true;
		} else if (endpoint_for(l, j->mountpoint, &ep_, err, sizeof err) != 0) {
			mh_buf_puts(&e, err);
		} else {
			mh_ntrip_ep ep = ep_of(l, &ep_, &rt->h);
			mh_ntrip *c = mh_ntrip_connect(&ep, j->mountpoint, err, sizeof err);
			if (!c) {
				mh_buf_puts(&e, err);
			} else {
				backoff = 2000;
				int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0666);
				if (fd < 0) {
					ioerr_buf(errno, &e);
					arret = true;
				} else {
					int64_t since_update = 0, last_update = mono_ms();
					for (;;) {
						int64_t left = left_ms(j->ends_at);
						if (left == 0) {
							fin = true;
							break;
						}
						size_t n = 0;
						int64_t to = left < 60000 ? left : 60000;
						int rc = mh_ntrip_read(c, buf, 16 * 1024, mono_ms() + to, &n, err, sizeof err);
						if (stopped(l, &rt->h))
							break;
						if (rc == 0 || (rc == 1 && n == 0)) {
							mh_buf_puts(&e, "fin de flux");
							break;
						}
						if (rc == 2) {
							mh_buf_puts(&e, "flux muet depuis 60 s");
							break;
						}
						if (rc < 0) {
							mh_buf_puts(&e, err);
							break;
						}
						if (!mh_garde_disque_ouverte(&garde, fd, path, mono_ms())) {
							arret = true;
							break;
						}
						size_t w = 0;
						while (w < n) {
							ssize_t k = write(fd, buf + w, n - w);
							if (k < 0) {
								if (errno == EINTR)
									continue;
								break;
							}
							w += (size_t)k;
						}
						if (w < n) {
							ioerr_buf(errno, &e);
							arret = true;
							break;
						}
						if (dit)
							mh_info("levé %" PRId64 " (%s) : les mesures s'écrivent de nouveau", j->id,
								j->mountpoint);
						dit = false;
						since_update += (int64_t)n;
						if (mono_ms() - last_update >= 30000) {
							bool annule = false;
							db = db_get(l);
							if (db) {
								char nb[24];
								snprintf(nb, sizeof nb, "%" PRId64, since_update);
								const char *v[2] = {ids, nb};
								PGresult *r = mh_q(db,
									     "UPDATE abs_surveys SET bytes = bytes + $2, detail = "
									     "NULL, updated_at = now()\n"
									     "                          WHERE id = $1 AND status = "
									     "'recording'",
									     2, v, nullptr);
								annule = mh_db_ok(r) && !strcmp(PQcmdTuples(r), "0");
								PQclear(r);
								db_put(l, db);
							}
							since_update = 0;
							last_update = mono_ms();
							/* La boucle de reconnexion relit l'état du levé et s'arrête. */
							if (annule) {
								mh_buf_puts(&e, "levé arrêté");
								break;
							}
						}
					}
					close(fd);
				}
				mh_ntrip_close(c);
			}
		}
		if (stopped(l, &rt->h)) {
			mh_buf_free(&e);
			goto out;
		}
		if (!fin) {
			mh_buf d;
			mh_buf_init(&d, 0);
			if (garde.suspendu && !absent)
				mh_buf_puts(&d, "enregistrement suspendu, disque presque plein : les mesures déjà prises sont gardées, "
						"reprise dès que la place revient");
			else
				mh_buf_putf(&d, "enregistrement interrompu (%s), reprise", e.data ? e.data : "");
			if (arret && !dit && !mh_buf_failed(&d)) {
				char q[96];
				mh_place_texte(&garde.place, q, sizeof q);
				mh_warn("levé %" PRId64 " (%s) : %s [%s]", j->id, j->mountpoint, d.data, q);
				dit = incomplet = true;
			}
			db = db_get(l);
			if (db && !mh_buf_failed(&d)) {
				const char *v[2] = {ids, d.data};
				PQclear(mh_q(db,
					     "UPDATE abs_surveys SET detail = $2, updated_at = now() WHERE id = $1 AND status "
					     "= 'recording'",
					     2, v, nullptr));
			}
			if (db)
				db_put(l, db);
			mh_buf_free(&d);
			mh_buf_free(&e);
			if (!pause_ms(l, &rt->h, arret ? 30000 : jitter(backoff)))
				goto out;
			if (!arret)
				backoff = backoff * 2 < 60000 ? backoff * 2 : 60000;
			continue;
		}
		mh_buf_free(&e);
	}
	{
		struct stat st;
		int64_t size = stat(path, &st) == 0 ? (int64_t)st.st_size : 0;
		char sz[24];
		snprintf(sz, sizeof sz, "%" PRId64, size);
		mh_db *db = db_get(l);
		if (db) {
			const char *v[2] = {ids, sz};
			PQclear(mh_q(db,
				     "UPDATE abs_surveys SET status = 'waiting_products', bytes = $2, next_try_at = now(),\n"
				     "                detail = 'enregistrement terminé : en attente des produits IGS', "
				     "updated_at = now()\n"
				     "          WHERE id = $1 AND status = 'recording'",
				     2, v, nullptr));
			if (incomplet)
				PQclear(mh_q(db,
					     "UPDATE abs_surveys SET detail = 'enregistrement terminé, incomplet faute de place sur "
					     "le disque : en attente des produits IGS' WHERE id = $1 AND status = 'waiting_products'",
					     1, v, nullptr));
			db_put(l, db);
		}
	}
out:
	free(buf);
	free(path);
	free(dir);
	rt->h.done = true;
	rec_unref(rt);
	thread_end(l);
	return nullptr;
}

/* Produits et calcul remis d'une heure, sans changer l'état du levé : rien n'est perdu. */
static void survey_attendre_place(mh_live *l, const job *j)
{
	char ids[24];
	snprintf(ids, sizeof ids, "%" PRId64, j->id);
	mh_db *db = db_get(l);
	if (!db)
		return;
	const char *v[2] = {ids, "calcul remis, disque presque plein ou absent : reprise dès que possible"};
	PQclear(mh_q(db,
		     "UPDATE abs_surveys SET detail = $2, next_try_at = now() + interval '1 hour', updated_at = now(),"
		     " status = CASE WHEN status = 'computing' THEN 'waiting_products' ELSE status END"
		     " WHERE id = $1 AND status <> 'cancelled'",
		     2, v, nullptr));
	db_put(l, db);
	mh_warn("levé %" PRId64 " (%s) : %s", j->id, j->mountpoint, v[1]);
}

/* Les produits d'un levé (quelques dizaines à quelques centaines de Mo) s'écrivent-ils ? */
static bool survey_place(mh_live *l)
{
	char *dir = mh_survey_dir();
	char *p = dir ? mh_path_join(dir, "products") : nullptr;
	bool ok = !p || mh_reserve_permet(p, 0);
	mh_db *db = ok && dir ? db_get(l) : nullptr;
	if (db) {
		ok = mh_disque_absent(db, MH_DISQUE_LEVES, dir) != 1;
		db_put(l, db);
	}
	free(p);
	free(dir);
	return ok;
}

/* process : 0, ou -1 et le message. */
static int survey_process(mh_live *l, const job *j, mh_buf *errm)
{
	char ids[24];
	snprintf(ids, sizeof ids, "%" PRId64, j->id);
	struct stat st;
	if (!j->file || stat(j->file, &st) != 0) {
		mh_buf_puts(errm, "enregistrement introuvable");
		return -1;
	}
	if (!survey_place(l)) {
		survey_attendre_place(l, j);
		return 0;
	}
	bool final_only = !strcmp(j->status, "done") && j->products && !strcmp(j->products, "rapid");
	mh_survey_products p;
	char err[2048] = "", manque[128];
	int fr = mh_survey_find_products_periode(l->x.fams, l->x.n_fams, j->starts_at, j->ends_at, final_only, &p, manque, sizeof manque,
						 err, sizeof err);
	if (fr < 0) {
		if (!strcmp(err, MH_RESERVE_TEXTE) || !survey_place(l)) {
			survey_attendre_place(l, j);
			return 0;
		}
		mh_buf_puts(errm, err);
		return -1;
	}
	if (fr == 0) {
		char court[200];
		snprintf(court, sizeof court, "produits incomplets, attente de produits entiers : %s", manque);
		/* Les produits finaux paraissent environ deux semaines après : un mois plus tard, rien ne viendra plus. */
		if (*manque && !final_only && mh_live_now_ms() / 1000 - j->ends_at.secs > 30 * 86400) {
			mh_buf_putf(errm, "produits incomplets : %s", manque);
			return -1;
		}
		const char *detail = final_only ? "produits finaux pas encore publiés (résultat rapide affiché)"
				     : *manque	? court
						: "produits IGS du jour pas encore publiés (rapides : environ un jour après)";
		const char *retry = final_only ? "12" : "1";
		mh_db *db = db_get(l);
		if (db) {
			const char *v[3] = {ids, final_only ? nullptr : detail, retry};
			PQclear(mh_q(db,
				     "UPDATE abs_surveys SET detail = $2, next_try_at = now() + make_interval(hours => $3), "
				     "updated_at = now()\n"
				     "              WHERE id = $1 AND status <> 'cancelled'",
				     3, v, nullptr));
			db_put(l, db);
		}
		if (final_only)
			mh_debug("levé %" PRId64 " : %s", j->id, detail);
		else
			survey_set(l, j->id, "waiting_products", detail);
		return 0;
	}
	if (!final_only) {
		mh_buf d;
		mh_buf_init(&d, 0);
		mh_buf_putf(&d, "calcul PPP statique (%s)", p.family);
		if (j->essais > 0) /* gardé pendant le calcul : un arrêt du service ne remet pas le compte à zéro */
			mh_buf_putf(&d, ", " ESSAI "%d", j->essais + 1);
		if (!mh_buf_failed(&d))
			survey_set(l, j->id, "computing", d.data);
		mh_buf_free(&d);
	}
	char near[24];
	snprintf(near, sizeof near, "%" PRId64, j->starts_at.secs);
	const char *source[4] = {"--rtcm", j->file, "--near", near};
	mh_survey_input inp = {.tag = ids,
			       .source = source,
			       .n_source = 4,
			       .starts_at = j->starts_at,
			       .ends_at = j->ends_at,
			       .antenna = j->antenna,
			       .has_arp_height = j->has_arp_height,
			       .arp_height_m = j->arp_height_m,
			       .controles = true,
			       /* Antenne notée au lancement du levé, avant ses mesures : elle était en place. */
			       .antenne_confirmee = MH_LEVE_OUI,
			       /* Le hub ne sait pas : N12 et N13 viennent de la Station. */
			       .voisine = MH_LEVE_SANS_OBJET,
			       .autonome = MH_LEVE_SANS_OBJET};
	json_t *result = nullptr, *primary = nullptr;
	if (mh_survey_compute(mh_survey_post_programme, (void *)(uintptr_t)l->x.exe, &inp, &p, &result, &primary, err, sizeof err) != 0) {
		mh_survey_products_free(&p);
		mh_buf_puts(errm, err);
		return -1;
	}
	/* Avec ce champ, Vigie sait que « hours » compte le vrai pas (les levés plus anciens ne l'ont pas). */
	json_object_set(result, "step_s", json_object_get(primary, "step_s"));
	json_t *sol = json_object_get(primary, "solutions");
	json_int_t doc_solutions = json_is_integer(sol) ? json_integer_value(sol) : 0;
	json_t *files = json_array();
	const mh_paths *lists[3] = {&p.sp3, &p.clk, &p.bia};
	for (int k = 0; k < 3; k++)
		for (size_t i = 0; i < lists[k]->n; i++) {
			const char *f = lists[k]->v[i];
			const char *s = strrchr(f, '/');
			const char *nm = s ? s + 1 : f;
			if (*nm && strcmp(nm, "..") && strcmp(nm, "."))
				json_array_append_new(files, json_string(nm));
		}
	json_t *pf = json_pack("{s:s, s:o}", "family", p.family, "files", files);
	/* réels au format de serde_json (ryu) : jsonb garde le texte du nombre */
	mh_buf pf_b = {0}, res_b = {0};
	char *pf_s = pf && !mh_json_dump(pf, &pf_b) ? mh_buf_steal(&pf_b, nullptr) : nullptr;
	char *res_s = !mh_json_dump(result, &res_b) ? mh_buf_steal(&res_b, nullptr) : nullptr;
	mh_buf_free(&pf_b);
	mh_buf_free(&res_b);
	char next[64] = "";
	bool has_next = !strcmp(p.kind, "rapid");
	if (has_next && !mh_chrono_pg(j->ends_at.secs + 13 * 86400, j->ends_at.nanos, next))
		has_next = false;
	char sols[24];
	snprintf(sols, sizeof sols, "%" PRId64, (int64_t)doc_solutions);
	int rc = 0;
	mh_db *db = db_get(l);
	if (!db || !pf_s || !res_s) {
		mh_buf_puts(errm, db ? "mémoire épuisée" : "pool timed out while waiting for an open connection");
		rc = -1;
	} else {
		const char *v[6] = {ids, p.kind, pf_s, res_s, has_next ? next : nullptr, sols};
		PGresult *r = mh_q(db,
				   "UPDATE abs_surveys SET status = 'done', detail = NULL, products = $2, product_files = "
				   "$3,\n"
				   "                result = $4, computed_at = now(), next_try_at = $5, epochs = $6, "
				   "updated_at = now()\n"
				   "          WHERE id = $1 AND status <> 'cancelled'",
				   6, v, nullptr);
		if (!mh_db_ok(r)) {
			mh_buf_puts(errm, PQresultErrorMessage(r));
			rc = -1;
		}
		PQclear(r);
	}
	if (db)
		db_put(l, db);
	if (rc == 0)
		mh_info("levé %" PRId64 " (%s) calculé (%s)", j->id, j->mountpoint, p.family);
	free(pf_s);
	free(res_s);
	json_decref(pf);
	json_decref(result);
	json_decref(primary);
	mh_survey_products_free(&p);
	return rc;
}

static bool hdate_of(const PGresult *r, int row, int col, mh_hdate *out)
{
	if (PQgetisnull(r, row, col))
		return false;
	return mh_chrono_from_pg(PQgetvalue(r, row, col), &out->secs, &out->nanos);
}

void mh_live_survey_step(mh_live *l)
{
	mh_db *db = db_get(l);
	if (!db)
		return;
	PGresult *r = mh_q(db,
			   "SELECT id, mountpoint, starts_at, ends_at, status, file, antenna, arp_height_m, products, detail\n"
			   "               FROM abs_surveys\n"
			   "              WHERE status IN ('recording', 'computing')\n"
			   "                 OR (status IN ('waiting_products', 'done') AND next_try_at IS NOT NULL AND "
			   "next_try_at <= now())\n"
			   "              ORDER BY id",
			   0, nullptr, nullptr);
	db_put(l, db);
	if (!mh_db_ok(r)) {
		mh_debug("levés : %s", PQresultErrorMessage(r));
		PQclear(r);
		return;
	}
	int n = PQntuples(r);
	job *jobs = n ? calloc((size_t)n, sizeof *jobs) : nullptr;
	if (n && !jobs) {
		PQclear(r);
		return;
	}
	for (int i = 0; i < n; i++) {
		job *j = &jobs[i];
		j->id = strtoll(PQgetvalue(r, i, 0), nullptr, 10);
		j->mountpoint = strdup(PQgetvalue(r, i, 1));
		bool ok = hdate_of(r, i, 2, &j->starts_at) && hdate_of(r, i, 3, &j->ends_at);
		j->status = strdup(PQgetvalue(r, i, 4));
		j->file = PQgetisnull(r, i, 5) ? nullptr : strdup(PQgetvalue(r, i, 5));
		j->antenna = PQgetisnull(r, i, 6) ? nullptr : strdup(PQgetvalue(r, i, 6));
		j->has_arp_height = !PQgetisnull(r, i, 7);
		j->arp_height_m = j->has_arp_height ? strtod(PQgetvalue(r, i, 7), nullptr) : 0.0;
		j->products = PQgetisnull(r, i, 8) ? nullptr : strdup(PQgetvalue(r, i, 8));
		const char *essai = PQgetisnull(r, i, 9) ? nullptr : strstr(PQgetvalue(r, i, 9), ESSAI);
		long no = essai ? strtol(essai + strlen(ESSAI), nullptr, 10) : 1;
		j->essais = no > 1 && no < 100 ? (int)no - 1 : 0;
		if (!ok || !j->mountpoint || !j->status) {
			/* décodage impossible : la requête entière échoue (sqlx) */
			mh_debug("levés : décodage impossible");
			for (int k = 0; k <= i; k++)
				job_free(&jobs[k]);
			free(jobs);
			PQclear(r);
			return;
		}
	}
	PQclear(r);
	for (rec_task **pp = &l->rec; *pp;) {
		rec_task *t = *pp;
		if (t->h.done) {
			*pp = t->next;
			rec_unref(t);
		} else {
			pp = &t->next;
		}
	}
	for (int i = 0; i < n; i++) {
		job *j = &jobs[i];
		if (!strcmp(j->status, "recording")) {
			bool have = false;
			for (rec_task *t = l->rec; t && !have; t = t->next)
				have = t->j.id == j->id;
			if (!have) {
				rec_task *t = calloc(1, sizeof *t);
				if (t) {
					t->l = l;
					t->j = *j;
					memset(j, 0, sizeof *j);
					t->h.refs = 2;
					if (!spawn(l, survey_record, t)) {
						t->h.refs = 1;
						rec_unref(t);
					} else {
						t->next = l->rec;
						l->rec = t;
					}
				}
			}
			continue;
		}
		mh_buf e;
		mh_buf_init(&e, 0);
		if (survey_process(l, j, &e) != 0) {
			mh_warn("levé %" PRId64 " (%s) : %s", j->id, j->mountpoint, e.data ? e.data : "");
			char ids[24];
			snprintf(ids, sizeof ids, "%" PRId64, j->id);
			const char *quoi = e.data ? e.data : "";
			bool reprendre = strcmp(j->status, "done") != 0 && j->essais < N_REPRISES && !echec_definitif(quoi);
			db = db_get(l);
			if (db && reprendre) {
				mh_buf d;
				mh_buf_init(&d, 0);
				int s = REPRISES_S[j->essais];
				mh_buf_putf(&d, "calcul en échec, " ESSAI "%d dans %d min : %s", j->essais + 2, s / 60, quoi);
				char ss[16];
				snprintf(ss, sizeof ss, "%d", s);
				const char *v[3] = {ids, d.data ? d.data : "", ss};
				PQclear(mh_q(db,
					     "UPDATE abs_surveys SET detail = $2, status = 'waiting_products', next_try_at = now() + "
					     "make_interval(secs => $3::int), updated_at = now() WHERE id = $1 AND status <> 'cancelled'",
					     3, v, nullptr));
				mh_buf_free(&d);
				db_put(l, db);
			} else if (db) {
				const char *v[2] = {ids, quoi};
				PQclear(mh_q(db,
					     "UPDATE abs_surveys SET status = CASE WHEN status = 'done' THEN 'done' "
					     "ELSE 'failed' END, detail = $2, next_try_at = CASE WHEN status = 'done' "
					     "AND $2 <> 'enregistrement introuvable' THEN now() + interval '12 hours' END, updated_at = now() "
					     "WHERE id = $1 AND status <> 'cancelled'",
					     2, v, nullptr));
				db_put(l, db);
			}
		}
		mh_buf_free(&e);
	}
	for (int i = 0; i < n; i++)
		job_free(&jobs[i]);
	free(jobs);
}

/* ================================================================== création, observation, fin */

mh_live *mh_live_new(const mh_live_ctx *x)
{
	mh_live *l = calloc(1, sizeof *l);
	if (!l)
		return nullptr;
	l->x = *x;
	pthread_mutex_init(&l->mu_antex, nullptr);
	pthread_mutex_init(&l->mu_run, nullptr);
	pthread_cond_init(&l->cv_run, nullptr);
	pthread_mutex_init(&l->mu_hybrid, nullptr);
	pthread_mutex_init(&l->mu_jumps, nullptr);
	pthread_mutex_init(&l->mu_hub, nullptr);
	const char *silent = getenv("PPP_SILENT_AFTER_S");
	l->silent_s = mh_live_silent_after(silent);
	if (l->silent_s < 0) {
		l->silent_s = MH_LIVE_SILENT_AFTER_S;
		mh_warn("PPP_SILENT_AFTER_S : « %s » refusé (1 à %d secondes), %d gardé", silent, MH_LIVE_SILENT_MAX_S,
			MH_LIVE_SILENT_AFTER_S);
	}
	if (mh_antex_load(getenv("PPP_ANTEX"), &l->antex, &l->has_antex) != 0) {
		mh_live_free(l);
		return nullptr;
	}
	return l;
}

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static int cmp_i64(const void *a, const void *b)
{
	int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
	return (x > y) - (x < y);
}

int mh_live_view_get(mh_live *l, mh_live_view *v)
{
	memset(v, 0, sizeof *v);
	if (l->ssr) {
		v->ssr = true;
		v->ssr_mountpoint = strdup(l->ssr->mountpoint);
		v->ssr_messages = l->ssr->messages;
		pthread_rwlock_rdlock(&l->ssr->lock);
		v->ssr_sats = l->ssr->store.n_sats;
		pthread_rwlock_unlock(&l->ssr->lock);
		if (!v->ssr_mountpoint)
			goto oom;
	}
	size_t n = 0;
	for (ppp_task *t = l->ppp; t; t = t->next)
		n++;
	v->ppp = calloc(n + 1, sizeof *v->ppp);
	if (!v->ppp)
		goto oom;
	for (ppp_task *t = l->ppp; t; t = t->next)
		if (!(v->ppp[v->n_ppp++] = strdup(t->t.mountpoint)))
			goto oom;
	qsort(v->ppp, v->n_ppp, sizeof *v->ppp, cmp_str);
	n = 0;
	for (rtk_task *t = l->rtk; t; t = t->next)
		n++;
	v->rtk = calloc(n + 1, sizeof *v->rtk);
	if (!v->rtk)
		goto oom;
	for (rtk_task *t = l->rtk; t; t = t->next)
		if (!(v->rtk[v->n_rtk++] = fmt("%s<%s", t->key_mp, t->key_ref)))
			goto oom;
	qsort(v->rtk, v->n_rtk, sizeof *v->rtk, cmp_str);
	pthread_mutex_lock(&l->mu_hub);
	n = 0;
	for (stream *s = l->streams; s; s = s->next)
		n++;
	v->streams = calloc(n + 1, sizeof *v->streams);
	bool ok = v->streams != nullptr;
	for (stream *s = l->streams; ok && s; s = s->next)
		if (s->n_rx > 0)
			ok = (v->streams[v->n_streams++] = strdup(s->mp)) != nullptr;
	pthread_mutex_unlock(&l->mu_hub);
	if (!ok)
		goto oom;
	qsort(v->streams, v->n_streams, sizeof *v->streams, cmp_str);
	n = 0;
	for (rec_task *t = l->rec; t; t = t->next)
		n++;
	v->recorders = calloc(n + 1, sizeof *v->recorders);
	if (!v->recorders)
		goto oom;
	for (rec_task *t = l->rec; t; t = t->next)
		v->recorders[v->n_recorders++] = t->j.id;
	qsort(v->recorders, v->n_recorders, sizeof *v->recorders, cmp_i64);
	return 0;
oom:
	mh_live_view_free(v);
	return -1;
}

void mh_live_view_free(mh_live_view *v)
{
	free(v->ssr_mountpoint);
	for (size_t i = 0; v->ppp && i < v->n_ppp; i++)
		free(v->ppp[i]);
	for (size_t i = 0; v->rtk && i < v->n_rtk; i++)
		free(v->rtk[i]);
	for (size_t i = 0; v->streams && i < v->n_streams; i++)
		free(v->streams[i]);
	free(v->ppp);
	free(v->rtk);
	free(v->streams);
	free(v->recorders);
	memset(v, 0, sizeof *v);
}

void mh_live_free(mh_live *l)
{
	if (!l)
		return;
	l->closing = true;
	ppp_task *old = nullptr;
	while (l->ppp) {
		ppp_task *t = l->ppp;
		l->ppp = t->next;
		ppp_stop(t, &old);
	}
	ppp_unref_all(old);
	ssr_abort(l);
	while (l->rtk) {
		rtk_task *t = l->rtk;
		l->rtk = t->next;
		rtk_abort(t);
	}
	while (l->rec) {
		rec_task *t = l->rec;
		l->rec = t->next;
		t->h.cancel = true;
		rec_unref(t);
	}
	pthread_mutex_lock(&l->mu_hub);
	while (l->streams) {
		stream *s = l->streams;
		l->streams = s->next;
		s->h.cancel = true;
		stream_unref(s);
	}
	pthread_mutex_unlock(&l->mu_hub);
	pthread_mutex_lock(&l->mu_run);
	while (l->running > 0)
		pthread_cond_wait(&l->cv_run, &l->mu_run);
	pthread_mutex_unlock(&l->mu_run);
	if (l->has_current)
		mh_ppp_settings_free(&l->current);
	mh_hybrid_hub_free(&l->hybrid);
	mh_rtk_jumps_free(&l->jumps);
	if (l->has_antex)
		ge_antex_free(&l->antex);
	pthread_mutex_destroy(&l->mu_antex);
	pthread_mutex_destroy(&l->mu_run);
	pthread_cond_destroy(&l->cv_run);
	pthread_mutex_destroy(&l->mu_hybrid);
	pthread_mutex_destroy(&l->mu_jumps);
	pthread_mutex_destroy(&l->mu_hub);
	free(l);
}
