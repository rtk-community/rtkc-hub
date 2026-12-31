/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-qc : contrôle qualité temps réel du hub C, équivalent de crates/hub/src/bin/gnss_qc.rs.
 *
 * Même déroulement que le Rust :
 *   - baux de stockage, configuration, réglages des rovers de contrôle (SERVICE_PROBE_*), base
 *     (5 connexions), journal en base (émetteur « gnss-qc »), attente de la table stream_qc ;
 *   - fil du flux d'éphémérides du réseau (ephstream) : file de 1 024 trames remplie par les
 *     suivis (une trame perdue si elle est pleine, comme try_send), publiée sous ssr_config ;
 *   - comparaison des bancs toutes les 30 s ; purge et compression horaires de l'archive RTCM ;
 *   - toutes les 30 s : bases suivies (qc_enabled ou locales), sondes VBS (si le VBS est actif),
 *     rovers de contrôle ; une tâche arrêtée, modifiée ou finie est arrêtée, une manquante lancée
 *     (un fil par tâche, comme une tâche tokio ; arrêt dans les 200 ms, JoinHandle::abort) ;
 *   - suivi d'une base : client NTRIP, Analyzer par fenêtres de 10 s
 *     (stream_qc, bases, position, alertes qc:*), SkyAnalyzer par minute (stream_sky, doublons),
 *     éphémérides vers le flux du réseau, archive des bases locales ; alerte qc:unreachable ;
 *   - sonde VBS : abonnement au point de montage VBS avec sa GGA (toutes les 10 s) ;
 *   - rover de contrôle : un cycle par intervalle (service_probe), hystérésis, alerte, résultat.
 *
 * Les minuteries suivent tokio::time::interval : premier tick immédiat, puis toutes les périodes,
 * rattrapées en rafale si elles ont été manquées. Réseau par libevent (src/ntrip.c), base par
 * libpq (src/db.c), calculs par src/qc.c, sky.c, ephstream.c, archive_w.c, service_probe.c.
 *
 * Points de montage SSR-X (ni RTCM ni MSM) : rien ne les distingue encore en base (pas de type de
 * point de montage) ; mh-qc les traite comme le Rust. Voir docs/hub-c/suivi.md, lot E.
 */
#include <errno.h>
#include <inttypes.h>
#include <locale.h>
#include <math.h>
#include <openssl/rand.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <jansson.h>

#include "archive.h"
#include "archive_reglage.h"
#include "banc.h"
#include "collecte.h"
#include "chrono.h"
#include "comptes.h"
#include "config.h"
#include "db.h"
#include "disque_separe.h"
#include "ephstream.h"
#include "iono_flux.h"
#include "journal.h"
#include "json.h"
#include "log.h"
#include "alertes_directes.h"
#include "notify.h"
#include "ntrip.h"
#include "poller.h"
#include "qc.h"
#include "suivi_sources.h"
#include "rovers_comptes.h"
#include "service_probe.h"
#include "sondes_etat.h"
#include "sky.h"
#include "sql_rust.h"
#include "storage_lease.h"

#include "gnss_codec/gc_eph.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_geo.h"
#include "vbs.h"

#include "mh_common.h"

#define SKY_WINDOW_S MH_BANC_CIEL_FENETRE_S
#define WINDOW_S 10

static mh_config cfg;
static mh_probe_settings psettings;
static mh_db_pool *pool;
static _Atomic bool stop_all;
static char agent[96];

/* ------------------------------------------------------------------ outils */

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int64_t now_unix_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static bool stopped(const _Atomic bool *cancel)
{
	return stop_all || (cancel && *cancel);
}

/* Attente interrompue par l'arrêt ; faux si arrêté. */
static bool pause_ms(const _Atomic bool *cancel, int64_t ms)
{
	int64_t end = mono_ms() + ms;
	while (!stopped(cancel)) {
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

/* tokio::time::interval (MissedTickBehavior::Burst) : prochain tick à `next`. */
typedef struct {
	int64_t next, period;
} ticker;

static ticker ticker_new(int64_t period_ms)
{
	return (ticker){mono_ms(), period_ms};
}

/* Le tick est dû : consommé, vrai. */
static bool tick_due(ticker *t)
{
	if (mono_ms() >= t->next) {
		t->next += t->period;
		return true;
	}
	return false;
}

static void f64s(double d, char out[40])
{
	snprintf(out, 40, "%.17g", d);
}

/* sqlx::Error affiché (Database : « error returned from database: … »). */
static void db_err(const PGresult *r, char *err, size_t el)
{
	const char *m = r ? PQresultErrorField(r, PG_DIAG_MESSAGE_PRIMARY) : nullptr;
	if (!r)
		snprintf(err, el, "pool timed out while waiting for an open connection");
	else if (!m)
		snprintf(err, el, "error returned from database: %s", PQresultErrorMessage(r));
	else
		snprintf(err, el, "error returned from database: %s", m);
}

/* Une requête sur une connexion du pool : résultat (à libérer) ou nullptr (base injoignable).
 * Macro : le texte SQL reste un littéral (mh_q, make sql-check). */
static _Thread_local mh_db *q_db;

static PGresult *q_end(PGresult *r)
{
	if (q_db)
		mh_db_release(pool, q_db);
	q_db = nullptr;
	return r;
}

#define Q(SQL, n, v) (q_db = mh_db_acquire(pool, 30000), q_end(q_db ? mh_q(q_db, SQL, (n), (v), nullptr) : nullptr))

/* Requête sans résultat : 0, ou -1 et l'erreur. */
static int exec_end(PGresult *r, char *err, size_t el)
{
	int rc = 0;
	if (!mh_db_ok(r)) {
		db_err(r, err, el);
		rc = -1;
	}
	PQclear(r);
	return rc;
}

#define EXEC(SQL, n, v, err, el) exec_end(Q(SQL, n, v), (err), (el))

static void alert_set(bool active, const char *key, const char *level, const char *source, const char *mp,
		      const char *msg, const char *data)
{
	mh_db *db = mh_db_acquire(pool, 30000);
	if (!db)
		return;
	if (active)
		(void)mh_alert_raise_data(db, key, level, source, mp, msg, data);
	else
		(void)mh_alert_resolve(db, key);
	mh_db_release(pool, db);
}

static void alert_resolve(const char *key)
{
	alert_set(false, key, "", "", nullptr, "", nullptr);
}

static void notify(json_t *ev)
{
	mh_db *db = mh_db_acquire(pool, 30000);
	if (!db) {
		json_decref(ev);
		return;
	}
	mh_notify_event(db, ev);
	mh_db_release(pool, db);
}

static json_t *jparse(const mh_buf *b)
{
	json_t *v = b->data ? mh_json_parse_serde(b->data, b->len) : nullptr;
	return v ? v : json_null();
}

static char *jtext(json_t *v)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	if (!v || mh_json_dump(v, &b) != 0 || !b.data) {
		mh_buf_free(&b);
		json_decref(v);
		return nullptr;
	}
	json_decref(v);
	return mh_buf_steal(&b, nullptr);
}

/* ------------------------------------------------------------------ états partagés */

/* Dernière fenêtre de chaque flux, pour les bancs. */
typedef struct snap {
	char *mp;
	uint32_t score, sats;
	int64_t date_ms;
	bool has_position;
	gc_station_position position;
	char *receiver; /* nullptr : None */
	struct snap *next;
} snap;

/* Seul le nom sert de clé. Toujours vérifier la chaîne en cas de collision. */
static size_t hash_mp(const char *mp)
{
	uint32_t h = 2166136261u;
	for (const unsigned char *p = (const unsigned char *)mp; *p; p++)
		h = (h ^ *p) * 16777619u;
	return h;
}

#define SNAP_BUCKETS 1021u
static snap *snaps[SNAP_BUCKETS];
static pthread_mutex_t snaps_mu = PTHREAD_MUTEX_INITIALIZER;

/* Sous snaps_mu. L'appelant ne conserve jamais de pointeur partagé après déverrouillage. */
static snap **snap_slot(const char *mp)
{
	snap **p = &snaps[hash_mp(mp) % SNAP_BUCKETS];
	while (*p && strcmp((*p)->mp, mp))
		p = &(*p)->next;
	return p;
}

static void snap_free(snap *s)
{
	while (s) {
		snap *next = s->next;
		free(s->mp);
		free(s->receiver);
		free(s);
		s = next;
	}
}

static void snap_put(const char *mp, const mh_qc_window *w, int64_t date_ms)
{
	if (!w->frames)
		return;
	char *receiver = w->has_receiver ? strndup(w->receiver.receiver.s, w->receiver.receiver.len) : nullptr;
	pthread_mutex_lock(&snaps_mu);
	snap **slot = snap_slot(mp);
	snap *s = *slot;
	if (!s) {
		pthread_mutex_unlock(&snaps_mu);
		snap *fresh = calloc(1, sizeof *fresh);
		if (!fresh || !(fresh->mp = strdup(mp))) {
			free(fresh);
			free(receiver);
			return;
		}
		pthread_mutex_lock(&snaps_mu);
		slot = snap_slot(mp);
		if (!*slot)
			*slot = fresh;
		else
			snap_free(fresh);
		s = *slot;
	}
	s->date_ms = date_ms;
	s->score = w->score;
	s->sats = w->total_sats;
	s->has_position = w->has_position;
	s->position = w->position;
	char *old = s->receiver;
	s->receiver = receiver;
	pthread_mutex_unlock(&snaps_mu);
	free(old);
}


static mh_shared_nav shared_nav;
static mh_dup_watch dups;
static pthread_mutex_t dups_mu = PTHREAD_MUTEX_INITIALIZER;

/* File des éphémérides (mpsc::channel(1024)). */
#define EPH_Q 1024
static gc_frame eph_q[EPH_Q];
static size_t eph_head, eph_len;
static pthread_mutex_t eph_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t eph_cv = PTHREAD_COND_INITIALIZER;

static void eph_try_send(const gc_frame *f)
{
	pthread_mutex_lock(&eph_mu);
	if (eph_len < EPH_Q) {
		eph_q[(eph_head + eph_len) % EPH_Q] = *f;
		eph_len++;
		pthread_cond_signal(&eph_cv);
	}
	pthread_mutex_unlock(&eph_mu);
}

/* La liste et la source sont prises dans le même instantané. Garder SQL_QC_TARGETS
 * inchangée pour la comparaison avec le témoin. */
#define SQL_QC_CIBLES \
	"SELECT mountpoint, origin, ref_x, ref_y, ref_z, bench," \
	" remote_host, remote_port, remote_user, remote_password, enregistrement FROM bases" \
	" WHERE state NOT IN ('archived', 'quarantine') AND (qc_enabled OR origin = 'local')"

enum { DIST_HOTE, DIST_PORT, DIST_USAGER, DIST_MDP, DIST_NB };

/* ------------------------------------------------------------------ suivi d'une base */

typedef struct target {
	char *mp, *origin, *bench;
	char *source[DIST_NB]; /* immuable, seulement pour remote */
	mh_temoin reprise; /* transmis seulement après la fin du lecteur précédent */
	uint64_t pause; /* voir archiver() ; gardé d'une connexion à l'autre */
	bool has_ref; /* référence en service : au seul fil de suivi dès qu'il est lancé */
	double ref[3];
	bool has_voulue; /* référence demandée, sous cible_mu, comme `bench` */
	double voulue[3];
	_Atomic bool ref_neuve;
	pthread_t th;
	_Atomic bool cancel, done;
	_Atomic bool enregistrer; /* bases.enregistrement ; faux : rien d'écrit pour elle */
	_Atomic int ecriture;	  /* MH_ECRITURE_… (archive_garde.h), lu par archive_publier */
	/* Au seul lecteur : */
	char *dossier; /* <archive>/<base> */
	mh_garde_disque garde;
	int64_t reessai_ms; /* après un échec d'écriture */
	int64_t heure;	    /* du dernier morceau, en heures Unix */
	bool sans_disque;
	bool en_cours;
	size_t en_attente; /* sous le verrou de la file */
	struct target *next;
} target;

/* Référence et banc changent sans fermer l'écoute : aucune époque n'est perdue. */
static pthread_mutex_t cible_mu = PTHREAD_MUTEX_INITIALIZER;

static void target_free(target *t)
{
	free(t->mp);
	free(t->origin);
	free(t->bench);
	if (t->source[DIST_MDP])
		mh_wipe(t->source[DIST_MDP], strlen(t->source[DIST_MDP]));
	for (int k = 0; k < DIST_NB; k++)
		free(t->source[k]);
	free(t->dossier);
	free(t);
}

/* check_duplicate */
static void check_duplicate(const char *mp, const char *bench, const mh_sat_snap *s, size_t n, int64_t capture)
{
	mh_dup_verdict v;
	pthread_mutex_lock(&dups_mu);
	int rc = mh_dup_observe(&dups, mp, capture, s, n, SKY_WINDOW_S * 1500 > 30000 ? SKY_WINDOW_S * 1500 : 30000,
				bench, &v);
	char *other = (rc == 0 && v.kind == MH_DUP_DUPLICATE) ? strdup(v.other) : nullptr;
	pthread_mutex_unlock(&dups_mu);
	if (rc != 0)
		return;
	mh_buf key;
	mh_buf_init(&key, 0);
	mh_buf_putf(&key, "qc:duplicate:%s", mp);
	if (v.kind == MH_DUP_DUPLICATE && other) {
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_putf(&m,
			    "observations identiques à %s (%zu/%zu C/N0 égaux) : même récepteur derrière deux mountpoints ? "
			    "Vérifier le port série de chacun (de préférence /dev/serial/by-id)",
			    other, v.equal, v.common);
		char *data = jtext(json_pack("{s:s, s:I, s:I}", "other", other, "common", (json_int_t)v.common, "equal",
					     (json_int_t)v.equal));
		if (!mh_buf_failed(&m) && !mh_buf_failed(&key))
			alert_set(true, key.data, "warning", "qc", mp, m.data, data);
		free(data);
		mh_buf_free(&m);
	} else if (v.kind == MH_DUP_CLEARED && !mh_buf_failed(&key)) {
		alert_resolve(key.data);
	}
	free(other);
	mh_buf_free(&key);
}

/* L'heure de fermeture de la fenêtre est celle du lecteur, même si
 * l'insertion finit après plusieurs fenêtres. */
#define SQL_QC_DATE \
	"WITH fenetre AS (INSERT INTO stream_qc (mountpoint, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg, latency_ms_max," \
	" msg_counts, sats, bands, has_1005, has_1033, has_1230, has_eph, pos_x, pos_y, pos_z, pos_dev_m, score," \
	" health_detail, last_by_type, at) VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11,$12,$13,$14,$15,$16,$17," \
	" $18,$19,$20,$21,$22,to_timestamp($23::bigint / 1000.0)) RETURNING mountpoint)" \
	" SELECT vigie_relever(mountpoint,$23::bigint,$24::jsonb) FROM fenetre"
#define SQL_CIEL_DATE \
	"INSERT INTO stream_sky (mountpoint, window_s, sats, suite, at)" \
	" VALUES ($1,$2,$3,$4,to_timestamp($5::bigint / 1000.0))"

/* store() : fenêtre écrite, base mise à jour, position, alertes, événement. 0, ou -1 et l'erreur. */
static int store(const target *t, const mh_qc_window *w, const char *date, bool *inseree, char *err, size_t el)
{
	char ws[16], by[24], fr[16], crc[16], ep[16], la[40], lm[40], px[40], py[40], pz[40], pd[40], sc[16];
	snprintf(ws, sizeof ws, "%u", w->window_s);
	snprintf(by, sizeof by, "%" PRIu64, w->bytes);
	snprintf(fr, sizeof fr, "%u", w->frames);
	snprintf(crc, sizeof crc, "%u", w->crc_errors);
	snprintf(ep, sizeof ep, "%u", w->epochs);
	f64s(w->latency_ms_avg, la);
	f64s(w->latency_ms_max, lm);
	f64s(w->position.x, px);
	f64s(w->position.y, py);
	f64s(w->position.z, pz);
	f64s(w->pos_dev_m, pd);
	snprintf(sc, sizeof sc, "%u", w->score);
	const char *v[24] = {t->mp,
			     ws,
			     by,
			     fr,
			     crc,
			     ep,
			     w->has_latency ? la : nullptr,
			     w->has_latency ? lm : nullptr,
			     w->msg_counts.data,
			     w->sats.data,
			     w->bands.data,
			     w->has_1005 ? "true" : "false",
			     w->has_1033 ? "true" : "false",
			     w->has_1230 ? "true" : "false",
			     w->has_eph ? "true" : "false",
			     w->has_position ? px : nullptr,
			     w->has_position ? py : nullptr,
			     w->has_position ? pz : nullptr,
			     w->has_pos_dev ? pd : nullptr,
			     sc,
			     w->score_detail.data,
			     w->last_by_type.data, date, strcmp(t->origin, "local") ? nullptr : w->temoin};
	if (EXEC(SQL_QC_DATE, 24, v, err, el) != 0)
		return -1;
	*inseree = true;
	/* Messages RTCM par type (collecte.h, propre au hub C) : rien si la collecte est éteinte ; un échec
	 * ne bloque pas le contrôle qualité. */
	if (w->msg_bytes.data) {
		mh_db *cdb = mh_db_acquire(pool, 30000);
		char cerr[256];
		if (!cdb)
			mh_warn("messages RTCM de %s : base injoignable", t->mp);
		else if (mh_collecte_rtcm_relever(cdb, t->mp, w->msg_counts.data, w->msg_bytes.data, w->window_s, cerr,
						  sizeof cerr) != 0)
			mh_warn("messages RTCM de %s : %s", t->mp, cerr);
		if (cdb)
			mh_db_release(pool, cdb);
	}
	mh_buf rj;
	mh_buf_init(&rj, 0);
	if (w->has_receiver)
		mh_qc_receiver_json(&w->receiver, &rj);
	const char *u[6] = {t->mp, sc, w->score_detail.data, fr, w->has_receiver ? rj.data : nullptr, date};
	int rc = EXEC("UPDATE bases SET health_score = $2, health_detail = $3,"
		      " last_qc_at = GREATEST(last_qc_at, to_timestamp($6::bigint / 1000.0)),"
		      " last_seen_at = CASE WHEN $4 > 0 THEN GREATEST(last_seen_at, to_timestamp($6::bigint / 1000.0))"
		      " ELSE last_seen_at END, receiver = CASE WHEN $5::jsonb IS NOT NULL"
		      " THEN COALESCE(receiver, '{}'::jsonb) || $5::jsonb ELSE receiver END WHERE mountpoint = $1",
		      6, u, err, el);
	mh_buf_free(&rj);
	if (rc != 0)
		return -1;
	if (w->has_position) {
		mh_db *db = mh_db_acquire(pool, 30000);
		if (!db) {
			snprintf(err, el, "pool timed out while waiting for an open connection");
			return -1;
		}
		if (w->recu_position_ms) {
			char x[40], y[40], z[40], ms[24];
			f64s(w->position.x, x);
			f64s(w->position.y, y);
			f64s(w->position.z, z);
			snprintf(ms, sizeof ms, "%" PRId64, w->recu_position_ms);
			const char *obs[] = {t->mp, ms, x, y, z};
			PGresult *r = mh_q(db, "UPDATE base_attente a SET recu_1005=to_timestamp($2::bigint/1000.0),"
				" x_1005=$3,y_1005=$4,z_1005=$5 WHERE a.mountpoint=$1"
				" AND to_timestamp($2::bigint/1000.0)>coalesce(a.recu_1005,a.since)"
				" AND EXISTS (SELECT FROM bases b WHERE b.mountpoint=a.mountpoint AND b.state='validation')",
				5, obs, nullptr);
			if (!mh_db_ok(r))
				mh_warn("mise en observation : position indisponible pour %s", t->mp);
			PQclear(r);
		}
		rc = mh_record_position(db, t->mp, "rtcm1005", w->position.x, w->position.y, w->position.z, err, el);
		mh_db_release(pool, db);
		if (rc != 0)
			return -1;
	}
	char key[600], msg[256];
	double lat = w->has_latency ? w->latency_ms_avg : 0.0;
	snprintf(key, sizeof key, "qc:latency:%s", t->mp);
	snprintf(msg, sizeof msg, "latence moyenne %.0f ms (> %.0f ms)", lat, cfg.latency_warn_ms);
	alert_set(w->frames > 0 && lat > cfg.latency_warn_ms, key, "warning", "qc", t->mp, msg, nullptr);
	double dev = w->has_pos_dev ? w->pos_dev_m : 0.0;
	snprintf(key, sizeof key, "qc:position:%s", t->mp);
	snprintf(msg, sizeof msg, "position 1005 à %.3f m de la référence", dev);
	alert_set(dev > cfg.position_warn_m, key, "warning", "qc", t->mp, msg, nullptr);
	double crc_ratio = mh_qc_part_crc(w->frames, w->crc_errors);
	if (isfinite(crc_ratio)) { /* Une fenêtre vide ne prouve pas le retour à la normale. */
		snprintf(key, sizeof key, "qc:crc:%s", t->mp);
		snprintf(msg, sizeof msg, "%.1f %% de trames rejetées (CRC)", crc_ratio * 100.0);
		alert_set(crc_ratio > 0.01, key, "warning", "qc", t->mp, msg, nullptr);
	}
	snprintf(key, sizeof key, "qc:score:%s", t->mp);
	snprintf(msg, sizeof msg, "score santé %u", w->score);
	alert_set(w->frames > 0 && w->score < 50, key, "warning", "qc", t->mp, msg, w->score_detail.data);
	notify(json_pack("{s:s, s:s, s:I, s:o, s:o, s:I}", "type", "qc", "mountpoint", t->mp, "score", (json_int_t)w->score,
			 "latency_ms", w->has_latency ? json_real(w->latency_ms_avg) : json_null(), "sats", jparse(&w->sats),
			 "frames", (json_int_t)w->frames));
	return 0;
}

/* Une entrée reste comptée jusqu'à la fin de son écriture. Les quatre
 * rédacteurs prennent la première base libre de la liste, jamais deux fois
 * la même. La cinquième connexion reste disponible pour les autres travaux. */
#define QC_PAR_BASE 8
#define QC_FILS 4
#define QC_OCTETS (32u * 1024u * 1024u)
enum genre_ecriture { QUALITE, CIEL, ROTI };
typedef struct ecriture {
	target *t;
	int64_t capture, debut;
	size_t octets;
	enum genre_ecriture genre;
	struct ecriture *suite;
	union {
		mh_sky_window sky;
		mh_qc_window qc;
		mh_roti_bloc *roti;
	};
} ecriture;

typedef struct {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	pthread_t th[QC_FILS];
	bool fin;
	size_t n, octets;
	uint64_t ecrites[3], perdues[3], tardives[3];
	ecriture *debut, *fin_liste;
} file_qc;

static file_qc file = {.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER};
static const char *const noms_file[] = {"QC", "ciel", "ROTI"};
static bool iono_ranger(const char *mp, const mh_roti_bloc *b);

static void liberer_ecriture(ecriture *e)
{
	if (e->genre == CIEL)
		mh_sky_window_free(&e->sky);
	else if (e->genre == ROTI)
		free(e->roti);
	else
		mh_qc_window_free(&e->qc);
}

static void perdre(target *t, enum genre_ecriture genre, const char *raison)
{
	pthread_mutex_lock(&file.mu);
	uint64_t n = ++file.perdues[genre];
	pthread_mutex_unlock(&file.mu);
	if ((n & (n - 1)) == 0)
		mh_warn("%s : %s, fenêtre %s perdue (total %" PRIu64 ")", t->mp, raison, noms_file[genre], n);
}

static void enfiler(ecriture e)
{
	const mh_qc_window *w = &e.qc;
	e.octets = sizeof e;
	if (e.genre == ROTI)
		e.octets += sizeof *e.roti;
	else if (e.genre == CIEL)
		e.octets += e.sky.sats_json.cap + e.sky.suite_json.cap + e.sky.n * sizeof *e.sky.s;
	else
		e.octets += w->msg_counts.cap + w->last_by_type.cap + w->sats.cap + w->bands.cap +
			    w->score_detail.cap + w->msg_bytes.cap + w->json.cap;
	ecriture *p = malloc(sizeof *p);
	pthread_mutex_lock(&file.mu);
	if (!p || file.fin || e.t->en_attente >= QC_PAR_BASE || e.octets > QC_OCTETS - file.octets) {
		pthread_mutex_unlock(&file.mu);
		perdre(e.t, e.genre, p ? "file pleine ou arrêtée" : "mémoire insuffisante");
		free(p);
		liberer_ecriture(&e);
		return;
	}
	*p = e;
	if (file.fin_liste)
		file.fin_liste->suite = p;
	else
		file.debut = p;
	file.fin_liste = p;
	e.t->en_attente++;
	file.octets += e.octets;
	file.n++;
	pthread_cond_broadcast(&file.cv);
	pthread_mutex_unlock(&file.mu);
}

static void attendre_ecritures(target *t)
{
	pthread_mutex_lock(&file.mu);
	while (t->en_attente)
		pthread_cond_wait(&file.cv, &file.mu);
	pthread_mutex_unlock(&file.mu);
}

/* Sous file.mu. Une base garde sa place jusqu'à la fin de ses effets SQL. */
static ecriture *suivante(void)
{
	ecriture *avant = nullptr;
	for (ecriture *p = file.debut; p; avant = p, p = p->suite) {
		if (p->t->en_cours)
			continue;
		p->t->en_cours = true;
		if (avant)
			avant->suite = p->suite;
		else
			file.debut = p->suite;
		if (file.fin_liste == p)
			file.fin_liste = avant;
		p->suite = nullptr;
		return p;
	}
	return nullptr;
}

static void terminer(ecriture *e, bool inseree, bool tardive)
{
	pthread_mutex_lock(&file.mu);
	if (inseree) {
		file.ecrites[e->genre]++;
		file.tardives[e->genre] += tardive ? 1u : 0u;
	} else
		file.perdues[e->genre]++;
	file.octets -= e->octets;
	file.n--;
	e->t->en_cours = false;
	e->t->en_attente--;
	pthread_cond_broadcast(&file.cv);
	pthread_mutex_unlock(&file.mu);
	free(e);
}

static void *ecrire(void *arg)
{
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&file.mu);
		ecriture *e;
		while (!(e = suivante()) && !(file.fin && !file.debut))
			pthread_cond_wait(&file.cv, &file.mu);
		pthread_mutex_unlock(&file.mu);
		if (!e)
			return nullptr;
		char err[512] = "", date[32];
		snprintf(date, sizeof date, "%" PRId64, e->capture);
		int rc = 0;
		bool inseree = false;
		if (e->genre == CIEL) {
			mh_sky_window *w = &e->sky;
			if (w->n) {
				pthread_mutex_lock(&cible_mu);
				char *bench = e->t->bench ? strdup(e->t->bench) : nullptr;
				bool lu = bench || !e->t->bench;
				pthread_mutex_unlock(&cible_mu);
				if (lu)
					check_duplicate(e->t->mp, bench, w->s, w->n, e->capture);
				free(bench);
			}
			char ws[8];
			snprintf(ws, sizeof ws, "%d", SKY_WINDOW_S);
			const char *v[5] = {e->t->mp, ws, w->sats_json.data, w->suite_json.data, date};
			rc = EXEC(SQL_CIEL_DATE, 5, v, err, sizeof err);
			inseree = !rc;
		} else if (e->genre == ROTI)
			inseree = iono_ranger(e->t->mp, e->roti);
		else {
			rc = store(e->t, &e->qc, date, &inseree, err, sizeof err);
			if (!rc)
				snap_put(e->t->mp, &e->qc, e->debut);
		}
		if (rc)
			mh_warn("%s : %s (%s)", e->t->mp, inseree ? "suivi incomplet" : "fenêtre perdue", err);
		int periode = e->genre == ROTI ? MH_ROTI_BLOC_S : e->genre == CIEL ? SKY_WINDOW_S : WINDOW_S;
		bool tardive = mono_ms() - e->debut >= periode * 1000;
		liberer_ecriture(e);
		terminer(e, inseree, tardive);
	}
}

static void finir_ecritures(size_t n)
{
	pthread_mutex_lock(&file.mu);
	file.fin = true;
	pthread_cond_broadcast(&file.cv);
	pthread_mutex_unlock(&file.mu);
	for (size_t i = 0; i < n; i++)
		pthread_join(file.th[i], nullptr);
	for (size_t k = 0; k < 3; k++)
		mh_info("file %s : %" PRIu64 " écrites dont %" PRIu64 " tardives, %" PRIu64 " perdues",
			noms_file[k], file.ecrites[k], file.tardives[k], file.perdues[k]);
}

static bool ouvrir_ecritures(void)
{
	file.fin = false;
	for (size_t i = 0; i < QC_FILS; i++)
		if (pthread_create(&file.th[i], nullptr, ecrire, nullptr)) {
			finir_ecritures(i);
			return false;
		}
	return true;
}

/* ------------------------------------------------------------------ météo GNSS : ROTI */

/* Propre au hub C (décision du propriétaire du 14/12/2026), ÉTEINT PAR DÉFAUT : réglage
 * « meteo:iono » de l'administrateur, relu chaque minute. Chaque bloc de 5 min fermé est ajouté à
 * « meteo:roti:<MP> » (24 h gardées), seulement si le réglage est encore allumé. */
#define IONO_RELIRE_MS 60000
#define ARCH_REESSAI_MS 30000 /* après un échec d'écriture de l'archive */

static bool iono_reglage(double *masque, bool *actif)
{
	*masque = 30.0;
	PGresult *r = Q("SELECT value->>'enabled', value->>'elevation_mask_deg' FROM settings"
			" WHERE key = 'meteo:iono' AND jsonb_typeof(value) = 'object'",
			0, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return false;
	}
	*actif = false;
	if (PQntuples(r) == 1) {
		*actif = !PQgetisnull(r, 0, 0) && !strcmp(PQgetvalue(r, 0, 0), "true");
		double m = PQgetisnull(r, 0, 1) ? NAN : strtod(PQgetvalue(r, 0, 1), nullptr);
		if (isfinite(m) && m >= 0 && m <= 60)
			*masque = m;
	}
	PQclear(r);
	return true;
}

/* Le superviseur ne tient jamais le verrou pendant une lecture SQL. */
static pthread_mutex_t iono_mu = PTHREAD_MUTEX_INITIALIZER;
static bool iono_actif;
static double iono_angle;

static void iono_actualiser(void)
{
	double angle;
	bool actif;
	if (!iono_reglage(&angle, &actif))
		return;
	pthread_mutex_lock(&iono_mu);
	iono_actif = actif;
	iono_angle = angle;
	pthread_mutex_unlock(&iono_mu);
}

static bool iono_ranger(const char *mp, const mh_roti_bloc *b)
{
	bool ok = false;
	mh_buf j;
	mh_buf_init(&j, (size_t)1 << 20);
	char cle[600], err[512];
	snprintf(cle, sizeof cle, "meteo:roti:%s", mp);
	if (mh_roti_bloc_json(b, &j) == 0) {
		mh_buf_putc(&j, 0);
		const char *v[2] = {cle, j.data};
		ok = !mh_buf_failed(&j) &&
		    EXEC("INSERT INTO settings (key, value, updated_at)"
			 " SELECT $1, jsonb_build_array($2::jsonb), now()"
			 " WHERE EXISTS (SELECT 1 FROM settings WHERE key = 'meteo:iono' AND value->>'enabled' = 'true')"
			 " ON CONFLICT (key) DO UPDATE SET updated_at = now(), value = ("
			 "   SELECT COALESCE(jsonb_agg(e ORDER BY o), '[]'::jsonb) FROM ("
			 "     SELECT e, o FROM jsonb_array_elements(CASE WHEN jsonb_typeof(settings.value) = 'array'"
			 "       THEN settings.value ELSE '[]'::jsonb END || EXCLUDED.value) WITH ORDINALITY AS x(e, o)"
			 "     ORDER BY o DESC LIMIT 288) d)",
			 2, v, err, sizeof err) == 0;
	}
	mh_buf_free(&j);
	if (!ok)
		mh_warn("%s : ROTI non rangé", mp);
	return ok;
}

/* Par le fil de suivi : référence demandée depuis le dernier tour. La position lue dans le flux, la
 * cadence et les mesures en cours restent : elles ne dépendent pas de la référence. */
static bool prendre_reference(target *t, mh_qc_analyzer *a, mh_sky *sky)
{
	if (!t->ref_neuve)
		return false;
	pthread_mutex_lock(&cible_mu);
	t->ref_neuve = false;
	t->has_ref = t->has_voulue;
	memcpy(t->ref, t->voulue, sizeof t->ref);
	pthread_mutex_unlock(&cible_mu);
	gc_ecef r = {t->ref[0], t->ref[1], t->ref[2]};
	mh_qc_set_reference(a, t->has_ref ? &r : nullptr);
	if (!a->has_position)
		mh_sky_set_station(sky, t->has_ref ? t->ref : nullptr);
	return true;
}

/* Réglage relu : allume, éteint ou refait l'analyse ; position de la base mise à jour. */
static void iono_suivre(const target *t, const mh_qc_analyzer *a, mh_iono_flux **io, double *masque)
{
	pthread_mutex_lock(&iono_mu);
	double m = iono_angle;
	bool actif = iono_actif;
	pthread_mutex_unlock(&iono_mu);
	if (*io && (!actif || m != *masque)) {
		mh_iono_flux_free(*io);
		free(*io);
		*io = nullptr;
	}
	if (actif && !*io) {
		*io = malloc(sizeof **io);
		if (!*io)
			return;
		mh_iono_flux_init(*io, m);
		mh_iono_flux_partage(*io, &shared_nav);
		*masque = m;
	}
	if (*io) {
		if (a->has_position) {
			double p[3] = {a->last_position.x, a->last_position.y, a->last_position.z};
			mh_iono_flux_station(*io, p);
		} else {
			mh_iono_flux_station(*io, t->has_ref ? t->ref : nullptr);
		}
	}
}

/* ------------------------------------------------------------------ enregistrement des bases */

/* Réglage relu à chaque tour (30 s) ; base de données en échec : le dernier lu reste. -1 tant qu'il
 * n'a jamais été lu : rien n'est écrit ni effacé. Un tour porte le numéro de son départ ; il est
 * publié (arch_lu) une fois l'interrupteur de chaque base relu aussi. */
static _Atomic int64_t arch_jours = -1, arch_garde = -1;
static _Atomic uint64_t arch_parti, arch_lu;
static _Atomic bool arch_separe; /* l'archive a déjà été vue sur un disque à part (disque_separe.h) */

static uint64_t archive_relire(void)
{
	uint64_t tour = ++arch_parti;
	mh_db *db = mh_db_acquire(pool, 30000);
	mh_arch_reglage r;
	int separe = db ? mh_disque_separe(db, MH_DISQUE_ARCHIVE, cfg.archive_dir ? cfg.archive_dir : "") : -1;
	bool ok = separe >= 0 && mh_archive_reglage(db, cfg.archive_days, &r) == 0;
	if (db)
		mh_db_release(pool, db);
	if (!ok) {
		mh_warn("enregistrement des bases : réglage non lu, le dernier connu reste");
		return 0;
	}
	if (r.jours != arch_jours && (r.jours > 0 || arch_jours > 0 || r.reglage))
		mh_info("archive RTCM des bases locales : %s (dossier %s, %" PRId64 " jours gardés)%s",
			r.jours > 0 ? "enregistrement allumé" : "enregistrement arrêté",
			cfg.archive_dir ? cfg.archive_dir : "", r.garde, r.illisible ? ", réglage illisible" : "");
	arch_separe = separe == 1;
	arch_jours = r.jours;
	arch_garde = r.garde;
	return tour;
}

/* Échecs d'écriture : une ligne par minute au plus pour toutes les bases ; archive_publier dit le reste. */
static void avertir_archive(void *ctx, const char *msg)
{
	static _Atomic int64_t prochain;
	int64_t m = mono_ms(), p = prochain;
	if (m >= p && atomic_compare_exchange_strong(&prochain, &p, m + 60000))
		mh_archive_log_warn(ctx, msg);
}

/* Un morceau de flux. `pause` : tour en cours quand le fichier de l'heure a été effacé par le hub ;
 * il n'est recréé qu'après une lecture partie ensuite, qui sait si la base est encore enregistrée. */
static void archiver(target *t, mh_archiver *ar, uint64_t *pause, const uint8_t *b, size_t n)
{
	if (arch_jours <= 0 || !t->enregistrer) {
		mh_archiver_fermer(ar);
		t->ecriture = MH_ECRITURE_OK;
		return;
	}
	if (mh_archiver_effacee(ar)) {
		mh_archiver_fermer(ar);
		*pause = arch_parti;
	}
	if (arch_lu <= *pause && *pause)
		return;
	int64_t ms = mono_ms(), heure = now_unix_ms() / 3600000;
	/* Relu aussi avant d'ouvrir un fichier : le premier, puis celui de chaque heure. */
	if (heure != t->heure || (ar->fd < 0 && t->ecriture == MH_ECRITURE_OK))
		t->garde.prochain_ms = 0;
	t->heure = heure;
	if (ms >= t->garde.prochain_ms)
		t->sans_disque = arch_separe && mh_disque_sur_systeme(cfg.archive_dir ? cfg.archive_dir : "");
	/* Les mesures de cette base s'arrêtent ; son contrôle et sa diffusion continuent. */
	bool place = mh_garde_disque_ouverte(&t->garde, ar->fd, t->dossier, ms);
	if (!place || t->sans_disque) {
		mh_archiver_fermer(ar);
		t->ecriture = t->sans_disque ? MH_ECRITURE_SANS_DISQUE : MH_ECRITURE_SUSPENDUE;
		return;
	}
	if (ms < t->reessai_ms)
		return;
	uint64_t echecs = ar->errors;
	mh_archiver_push(ar, b, n, now_unix_ms() / 1000, avertir_archive, nullptr);
	if (ar->errors == echecs) {
		t->ecriture = MH_ECRITURE_OK;
	} else {
		t->ecriture = MH_ECRITURE_ECHEC;
		t->reessai_ms = ms + ARCH_REESSAI_MS;
	}
}

/* Dit au journal, puis à Vigie (réglage MH_ARCHIVE_CLE_ETAT), ce qui n'est pas écrit : une ligne quand cela
 * change, rien tant que tout va bien. */
static void archive_publier(const target *tasks)
{
	static bool su;	     /* l'état rangé en base est le bon */
	static char *range;  /* sa valeur, nullptr : aucune */
	static const char *const cles[MH_ECRITURE_N] = {nullptr, "suspendues", "en_echec", "sans_disque"};
	size_t n[MH_ECRITURE_N] = {0}, total = 0;
	json_t *o = json_object();
	mh_place place = {0};
	for (const target *t = tasks; t; t = t->next) {
		int e = t->ecriture;
		if (e <= MH_ECRITURE_OK || e >= MH_ECRITURE_N)
			continue;
		if (!n[e]++)
			(void)json_object_set_new(o, cles[e], json_array());
		(void)json_array_append_new(json_object_get(o, cles[e]), json_string(t->mp));
		total++;
	}
	mh_buf v;
	mh_buf_init(&v, 0);
	bool rien = !total;
	bool ok = o && mh_json_dump(o, &v) == 0 && !mh_buf_failed(&v);
	json_decref(o);
	if (!ok || (su && (rien ? !range : range && !strcmp(range, v.data)))) {
		mh_buf_free(&v);
		return;
	}
	static size_t dit[MH_ECRITURE_N];
	if (n[1] && !dit[1]) {
		char q[96] = "place inconnue";
		if (mh_place_chemin(cfg.archive_dir ? cfg.archive_dir : "", &place) == 0)
			mh_place_texte(&place, q, sizeof q);
		mh_warn("enregistrement des bases suspendu, disque presque plein (%s) : %zu base(s)", q, n[1]);
	} else if (!n[1] && dit[1]) {
		mh_info("enregistrement des bases : la place est revenue, reprise");
	}
	if (n[2] && !dit[2])
		mh_warn("enregistrement des bases en échec d'écriture : %zu base(s)", n[2]);
	else if (!n[2] && dit[2])
		mh_info("enregistrement des bases : les écritures passent de nouveau");
	if (n[3] && !dit[3])
		mh_warn("enregistrement des bases arrêté : %s (%s)", MH_ABSENT_TEXTE, cfg.archive_dir ? cfg.archive_dir : "");
	else if (!n[3] && dit[3])
		mh_info("enregistrement des bases : le disque des enregistrements est revenu");
	memcpy(dit, n, sizeof dit);
	mh_db *db = mh_db_acquire(pool, 30000);
	const char *p[2] = {MH_ARCHIVE_CLE_ETAT, v.data};
	PGresult *r = !db   ? nullptr
		      : rien ? mh_q(db, "DELETE FROM settings WHERE key = $1", 1, p, nullptr)
			     : mh_q(db,
				    "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())"
				    " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
				    2, p, nullptr);
	bool range_ok = mh_db_ok(r);
	PQclear(r);
	if (db)
		mh_db_release(pool, db);
	su = range_ok;
	free(range);
	range = rien ? nullptr : mh_buf_steal(&v, nullptr);
	mh_buf_free(&v);
}

static void run(target *t, mh_qc_analyzer *a, mh_sky *sky, mh_ntrip *c, mh_archiver *ar, mh_iono_flux **io,
		double *masque, char *err, size_t el)
{
	static _Thread_local uint8_t buf[16 * 1024];
	ticker win = ticker_new(WINDOW_S * 1000), skyt = ticker_new(SKY_WINDOW_S * 1000);
	ticker ionot = ticker_new(IONO_RELIRE_MS);
	iono_suivre(t, a, io, masque);
	(void)tick_due(&ionot);
	(void)tick_due(&win);
	(void)tick_due(&skyt);
	uint32_t silent = 0;
	bool lecture = false;
	gc_framer ef;
	gc_framer_init(&ef);
	for (;;) {
		if (stopped(&t->cancel)) {
			snprintf(err, el, "annulé");
			break;
		}
		if (prendre_reference(t, a, sky))
			iono_suivre(t, a, io, masque);
		int64_t dl = win.next < skyt.next ? win.next : skyt.next;
		size_t n = 0;
		if (mono_ms() < dl)
			lecture = true;
		int r = mh_ntrip_read(c, buf, sizeof buf, dl, &n, err, el);
		if (r < 0)
			break;
		if (r == 0) {
			snprintf(err, el, "fin de flux");
			break;
		}
		if (r == 1) {
			int64_t arrival = mono_ms();
			int64_t now = now_unix_ms();
			(void)mh_qc_push(a, buf, n, now);
			mh_sky_push_at(sky, buf, n, now, arrival);
			if (gc_framer_push(&ef, buf, n) == GC_OK) {
				gc_frame f;
				while (gc_framer_next_frame(&ef, &f) == GC_OK)
					if (gc_is_ephemeris(gc_frame_msg_type(f.raw, f.len)))
						eph_try_send(&f);
			}
			if (ar)
				archiver(t, ar, &t->pause, buf, n);
			if (*io) {
				mh_iono_flux_push(*io, buf, n, now);
				mh_roti_bloc b;
				if (mh_roti_prendre(&(*io)->roti, &b)) {
					mh_roti_bloc *copie = malloc(sizeof *copie);
					if (copie) {
						*copie = b;
						enfiler((ecriture){.t = t, .capture = now, .debut = arrival,
								   .genre = ROTI, .roti = copie});
					} else
						perdre(t, ROTI, "mémoire insuffisante");
				}
			}
		}
		if (tick_due(&ionot))
			iono_suivre(t, a, io, masque);
		if (tick_due(&skyt)) {
			/* station : la 1005 du flux, sinon la référence */
			if (a->has_position) {
				double p[3] = {a->last_position.x, a->last_position.y, a->last_position.z};
				mh_sky_set_station(sky, p);
			}
			mh_sky_window w;
			if (mh_sky_close_window(sky, mono_ms(), &w) == 0) {
				if (w.n || w.bursts)
					enfiler((ecriture){.t = t, .capture = now_unix_ms(), .debut = mono_ms(),
							   .genre = CIEL, .sky = w});
				else
					mh_sky_window_free(&w);
			}
		}
		if (tick_due(&win)) {
			mh_qc_window w;
			int64_t capture_ms = now_unix_ms();
			if (mh_qc_close_window(a, WINDOW_S, capture_ms, &w) != 0) {
				snprintf(err, el, "mémoire");
				break;
			}
			/* Une échéance rattrapée sans occasion de lire ne prouve aucun silence. */
			if (w.frames)
				silent = 0;
			else if (lecture)
				silent++;
			if (lecture || w.frames)
				enfiler((ecriture){.t = t, .capture = capture_ms, .debut = mono_ms(), .qc = w});
			else {
				perdre(t, QUALITE, "échéance sans lecture");
				mh_qc_window_free(&w);
			}
			lecture = false;
			/* un flux muet trop longtemps : on coupe pour se reconnecter */
			if ((int64_t)silent * WINDOW_S > cfg.silent_after_s) {
				snprintf(err, el, "aucune donnée depuis %u s", silent * WINDOW_S);
				break;
			}
		}
	}
	gc_framer_free(&ef);
	if (ar)
		mh_archiver_quitter(ar);
}

/* Une reconnexion reprend la source de la référence courante. Une autre requête
 * pourrait déjà lire la source du tour suivant. */
static mh_ntrip_ep adresse_cible(const target *t)
{
	mh_ntrip_ep ep = {.agent = agent, .cancel = &t->cancel};
	if (!strcmp(t->origin, "remote")) {
		ep.host = t->source[DIST_HOTE];
		ep.port = t->source[DIST_PORT] ? (uint16_t)strtol(t->source[DIST_PORT], nullptr, 10) : 2101;
		ep.user = t->source[DIST_USAGER];
		ep.password = t->source[DIST_MDP];
	} else {
		ep.host = cfg.caster_host;
		ep.port = cfg.caster_port;
		ep.user = cfg.ntrip_service_password ? MH_RC_SERVICE : nullptr;
		ep.password = cfg.ntrip_service_password;
	}
	return ep;
}

static void *follow(void *arg)
{
	target *t = arg;
	static _Thread_local mh_qc_analyzer a;
	gc_ecef reference = {t->ref[0], t->ref[1], t->ref[2]};
	mh_qc_init(&a, t->mp, t->has_ref ? &reference : nullptr);
	a.temoin = t->reprise;
	mh_sky sky;
	if (mh_sky_init(&sky, t->has_ref ? t->ref : nullptr) != 0) {
		mh_qc_free(&a);
		t->done = true;
		return nullptr;
	}
	mh_sky_set_shared(&sky, &shared_nav);
	int64_t backoff = 2000;
	bool down = false, premiere = true;
	int64_t down_since = 0;
	mh_archiver arch;
	bool has_arch = !strcmp(t->origin, "local") &&
			mh_archiver_new(&arch, cfg.archive_dir ? cfg.archive_dir : "", t->mp);
	if (has_arch) {
		mh_buf d;
		mh_buf_init(&d, 0);
		mh_buf_putf(&d, "%s/%s", arch.dir, arch.mp);
		t->dossier = mh_buf_failed(&d) ? nullptr : mh_buf_steal(&d, nullptr);
		mh_buf_free(&d);
		if (!t->dossier) {
			mh_archiver_free(&arch);
			has_arch = false;
		}
	}
	char key[600];
	snprintf(key, sizeof key, "qc:unreachable:%s", t->mp);
	mh_iono_flux *io = nullptr;
	double masque = 30.0;
	while (!stopped(&t->cancel)) {
		char err[2048];
		mh_ntrip_ep ep = adresse_cible(t);
		mh_ntrip *c = mh_ntrip_connect(&ep, t->mp, err, sizeof err);
		if (c) {
			backoff = 2000;
			if (resoudre_flux(&premiere, down)) {
				down = false;
				alert_resolve(key);
			}
			/* Connexion établie : relire avant le premier bloc. La boucle de
			 * lecture et la file d'écriture n'interrogent pas ce réglage. */
			iono_actualiser();
			/* La première trame doit encore appartenir à la même Station. */
			a.temoin.reprise = true;
			run(t, &a, &sky, c, has_arch ? &arch : nullptr, &io, &masque, err, sizeof err);
			mh_ntrip_close(c);
			t->ecriture = MH_ECRITURE_OK; /* sans flux, rien n'est à écrire */
			if (stopped(&t->cancel))
				break;
			mh_warn("%s : flux interrompu (%s)", t->mp, err);
		} else {
			if (stopped(&t->cancel))
				break;
			mh_debug("%s : connexion impossible (%s)", t->mp, err);
			int64_t now = mono_ms();
			if (!down) {
				down = true;
				down_since = now;
			}
			if (now - down_since > cfg.silent_after_s * 1000) {
				char msg[2200];
				snprintf(msg, sizeof msg, "flux injoignable : %s", err);
				char *data = jtext(json_pack("{s:s, s:i}", "host", ep.host, "port", (int)ep.port));
				alert_set(true, key, "critical", "qc", t->mp, msg, data);
				free(data);
			}
		}
		if (!pause_ms(&t->cancel, jitter(backoff)))
			break;
		backoff = backoff * 2 > 60000 ? 60000 : backoff * 2;
	}
	if (io) {
		mh_iono_flux_free(io);
		free(io);
	}
	if (has_arch)
		mh_archiver_free(&arch);
	mh_sky_free(&sky);
	t->reprise = a.temoin;
	t->reprise.c = (mh_t_comptes){0};
	mh_qc_free(&a);
	attendre_ecritures(t);
	t->done = true;
	return nullptr;
}

/* ------------------------------------------------------------------ sondes VBS */

typedef struct probe {
	int64_t id;
	char *name;
	double lat, lon, alt;
	pthread_t th;
	_Atomic bool cancel, done;
	struct probe *next;
} probe;

static void probe_free(probe *p)
{
	free(p->name);
	free(p);
}

/* store_probe() : 0, ou -1 et l'erreur. */
static int store_probe(const probe *p, const char *mp, const mh_qc_window *w, char *err, size_t el)
{
	char ws[16], by[24], fr[16], crc[16], ep[16], la[40], lm[40], px[40], py[40], pz[40], pd[40], sc[16];
	snprintf(ws, sizeof ws, "%u", w->window_s);
	snprintf(by, sizeof by, "%" PRIu64, w->bytes);
	snprintf(fr, sizeof fr, "%u", w->frames);
	snprintf(crc, sizeof crc, "%u", w->crc_errors);
	snprintf(ep, sizeof ep, "%u", w->epochs);
	f64s(w->latency_ms_avg, la);
	f64s(w->latency_ms_max, lm);
	f64s(w->position.x, px);
	f64s(w->position.y, py);
	f64s(w->position.z, pz);
	f64s(w->pos_dev_m, pd);
	snprintf(sc, sizeof sc, "%u", w->score);
	const char *v[20] = {mp,
			     ws,
			     by,
			     fr,
			     crc,
			     ep,
			     w->has_latency ? la : nullptr,
			     w->has_latency ? lm : nullptr,
			     w->msg_counts.data,
			     w->sats.data,
			     w->bands.data,
			     w->has_1005 ? "true" : "false",
			     w->has_1033 ? "true" : "false",
			     w->has_1230 ? "true" : "false",
			     w->has_eph ? "true" : "false",
			     w->has_position ? px : nullptr,
			     w->has_position ? py : nullptr,
			     w->has_position ? pz : nullptr,
			     w->has_pos_dev ? pd : nullptr,
			     sc};
	if (EXEC(SQL_QC_PROBE_STREAM_QC, 20, v, err, el) != 0)
		return -1;
	mh_vbs_known_base *bases = nullptr;
	size_t nb = 0;
	PGresult *br = nullptr;
	if (w->frames > 0 && w->has_position) {
		br = Q(SQL_QC_PROBE_BASES, 0, nullptr);
		if (!mh_db_ok(br)) {
			db_err(br, err, el);
			PQclear(br);
			return -1;
		}
		nb = (size_t)PQntuples(br);
		bases = calloc(nb ? nb : 1, sizeof *bases);
		for (size_t i = 0; bases && i < nb; i++)
			bases[i] = (mh_vbs_known_base){PQgetvalue(br, (int)i, 0), strtod(PQgetvalue(br, (int)i, 1), nullptr),
						      strtod(PQgetvalue(br, (int)i, 2), nullptr),
						      strtod(PQgetvalue(br, (int)i, 3), nullptr)};
		if (!bases)
			nb = 0;
	}
	mh_vbs_probe_assessment as;
	mh_vbs_probe_assess(w, p->lat, p->lon, bases, nb, &as);
	char ids[24], sid[16], plat[40], plon[40], pdist[40];
	snprintf(ids, sizeof ids, "%" PRId64, p->id);
	snprintf(sid, sizeof sid, "%d", as.station_id);
	f64s(as.pos_lat, plat);
	f64s(as.pos_lon, plon);
	f64s(as.pos_dist_km, pdist);
	mh_buf det;
	mh_buf_init(&det, 0);
	int rc = mh_vbs_probe_detail_json(w, &det);
	char *served = as.served_by ? strdup(as.served_by) : nullptr;
	const char *u[9] = {ids,
			    as.kind,
			    served,
			    as.has_station_id ? sid : nullptr,
			    as.has_pos ? plat : nullptr,
			    as.has_pos ? plon : nullptr,
			    as.has_pos ? pdist : nullptr,
			    sc,
			    rc == 0 ? det.data : "null"};
	rc = EXEC(SQL_QC_PROBE_UPDATE, 9, u, err, el);
	mh_buf_free(&det);
	if (rc == 0) {
		char key[600], msg[1200];
		snprintf(key, sizeof key, "vbs:probe:silent:%s", p->name);
		snprintf(msg, sizeof msg, "sonde VBS %s : aucune donnée reçue sur %s", p->name,
			 cfg.vbs_mountpoint ? cfg.vbs_mountpoint : "");
		alert_set(w->frames == 0, key, "warning", "vbs", nullptr, msg, nullptr);
		mh_buf ev;
		mh_buf_init(&ev, 0);
		as.served_by = served;
		if (mh_vbs_probe_event_json(p->name, w, &as, &ev) == 0)
			notify(mh_json_parse_serde(ev.data, ev.len));
		mh_buf_free(&ev);
	}
	free(served);
	free(bases);
	PQclear(br);
	return rc;
}

static int probe_gga(const probe *p, char *g, size_t cap)
{
	return mh_probe_gga(p->lat, p->lon, p->alt, now_unix_ms() / 1000, g, cap);
}

/* run_probe() : rend toujours une erreur. */
static void run_probe(probe *p, const char *mp, mh_qc_analyzer *a, mh_ntrip *c, char *err, size_t el)
{
	static _Thread_local uint8_t buf[16 * 1024];
	ticker win = ticker_new(WINDOW_S * 1000), gt = ticker_new(10000);
	(void)tick_due(&win);
	(void)tick_due(&gt);
	uint32_t silent = 0;
	for (;;) {
		if (stopped(&p->cancel)) {
			snprintf(err, el, "annulé");
			return;
		}
		int64_t dl = win.next < gt.next ? win.next : gt.next;
		size_t n = 0;
		int r = mh_ntrip_read(c, buf, sizeof buf, dl, &n, err, el);
		if (r < 0)
			return;
		if (r == 0) {
			snprintf(err, el, "fin de flux");
			return;
		}
		if (r == 1)
			(void)mh_qc_push(a, buf, n, now_unix_ms());
		if (tick_due(&gt)) {
			char g[160];
			if (probe_gga(p, g, sizeof g) != 0) {
				snprintf(err, el, "position de sonde incompatible avec une GGA");
				return;
			}
			if (mh_ntrip_send_gga(c, g, err, el) != 0)
				return;
		}
		if (tick_due(&win)) {
			mh_qc_window w;
			if (mh_qc_close_window(a, WINDOW_S, now_unix_ms(), &w) != 0) {
				snprintf(err, el, "mémoire");
				return;
			}
			silent = w.frames == 0 ? silent + 1 : 0;
			int rc = store_probe(p, mp, &w, err, el);
			mh_qc_window_free(&w);
			if (rc != 0)
				return;
			if ((int64_t)silent * WINDOW_S > cfg.silent_after_s) {
				snprintf(err, el, "aucune donnée depuis %u s", silent * WINDOW_S);
				return;
			}
		}
	}
}

static void *follow_probe(void *arg)
{
	probe *p = arg;
	char mp[600];
	snprintf(mp, sizeof mp, "VBS:%s", p->name);
	static _Thread_local mh_qc_analyzer a;
	mh_qc_init(&a, mp, nullptr);
	int64_t backoff = 2000;
	while (!stopped(&p->cancel)) {
		char g[160], err[2048] = "position de sonde incompatible avec une GGA";
		mh_ntrip_ep ep = {.host = cfg.caster_host,
				  .port = cfg.caster_port,
				  .user = cfg.ntrip_service_password ? MH_RC_SERVICE : nullptr,
				  .password = cfg.ntrip_service_password,
				  .agent = agent,
				  .cancel = &p->cancel};
		mh_ntrip *c = probe_gga(p, g, sizeof g) == 0
				      ? mh_ntrip_connect_gga(&ep, cfg.vbs_mountpoint ? cfg.vbs_mountpoint : "", g, nullptr, err,
							     sizeof err)
				      : nullptr;
		if (c) {
			backoff = 2000;
			run_probe(p, mp, &a, c, err, sizeof err);
			mh_ntrip_close(c);
			if (stopped(&p->cancel))
				break;
			mh_warn("sonde %s : flux interrompu (%s)", p->name, err);
		} else {
			if (stopped(&p->cancel))
				break;
			mh_debug("sonde %s : connexion impossible (%s)", p->name, err);
			char ids[24];
			snprintf(ids, sizeof ids, "%" PRId64, p->id);
			char *det = jtext(json_pack("{s:s}", "error", err));
			const char *v[2] = {ids, det};
			char e2[512];
			(void)EXEC(SQL_QC_PROBE_DOWN, 2, v, e2, sizeof e2);
			free(det);
		}
		if (!pause_ms(&p->cancel, jitter(backoff)))
			break;
		backoff = backoff * 2 > 60000 ? 60000 : backoff * 2;
	}
	mh_qc_free(&a);
	p->done = true;
	return nullptr;
}

/* ------------------------------------------------------------------ rovers de contrôle */

typedef struct sprobe {
	int64_t id;
	char *name, *mountpoint;
	bool has_lat, has_lon, has_alt;
	double lat, lon, alt;
	bool via_public;
	int32_t interval_s;
	pthread_t th;
	_Atomic bool cancel, done;
	struct sprobe *next;
} sprobe;

static void sprobe_free(sprobe *p)
{
	free(p->name);
	free(p->mountpoint);
	free(p);
}

static bool same_sprobe(const sprobe *a, const sprobe *b)
{
	return a->id == b->id && !strcmp(a->name, b->name) && !strcmp(a->mountpoint, b->mountpoint) &&
	       a->has_lat == b->has_lat && (!a->has_lat || a->lat == b->lat) && a->has_lon == b->has_lon &&
	       (!a->has_lon || a->lon == b->lon) && a->has_alt == b->has_alt && (!a->has_alt || a->alt == b->alt) &&
	       a->via_public == b->via_public && a->interval_s == b->interval_s;
}

static json_t *reasons_json(const mh_probe_verdict *v)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < v->nreasons; i++)
		json_array_append_new(a, json_string(v->reasons[i]));
	return a;
}

static json_t *opt_u32(bool has, uint32_t v)
{
	return has ? json_integer(v) : json_null();
}

/* service_probe_api::record : 0, ou -1 et l'erreur. */
static int record(const sprobe *p, const mh_probe_route *r, const mh_probe_measurement *m, const mh_probe_verdict *v,
		  const mh_probe_hysteresis *h, char *err, size_t el)
{
	/* base servie : celle dont la position connue est à moins de 50 m de la 1005 reçue */
	char *served = nullptr;
	if (m->has_position) {
		PGresult *br = Q(SQL_SP_RECORD_BASES, 0, nullptr);
		if (!mh_db_ok(br)) {
			db_err(br, err, el);
			PQclear(br);
			return -1;
		}
		size_t nb = (size_t)PQntuples(br);
		mh_vbs_known_base *b = calloc(nb ? nb : 1, sizeof *b);
		for (size_t i = 0; b && i < nb; i++)
			b[i] = (mh_vbs_known_base){PQgetvalue(br, (int)i, 0), strtod(PQgetvalue(br, (int)i, 1), nullptr),
						  strtod(PQgetvalue(br, (int)i, 2), nullptr), strtod(PQgetvalue(br, (int)i, 3), nullptr)};
		double km = 0;
		ptrdiff_t k = b ? mh_vbs_nearest_known_base(m->position, b, nb, &km) : -1;
		if (k >= 0 && km < 0.05)
			served = strdup(b[k].mountpoint);
		free(b);
		PQclear(br);
	}
	char ids[24], cm[16], ff[16], fr[16], by[24], crc[16], ep[16], la[40], lm[40], sid[16], fa[16], su[16];
	snprintf(ids, sizeof ids, "%" PRId64, p->id);
	snprintf(cm, sizeof cm, "%u", m->connect_ms > INT32_MAX ? INT32_MAX : m->connect_ms);
	snprintf(ff, sizeof ff, "%u", m->first_frame_ms > INT32_MAX ? INT32_MAX : m->first_frame_ms);
	snprintf(fr, sizeof fr, "%u", m->frames > INT32_MAX ? INT32_MAX : m->frames);
	snprintf(by, sizeof by, "%" PRIu64, m->bytes > INT64_MAX ? (uint64_t)INT64_MAX : m->bytes);
	snprintf(crc, sizeof crc, "%u", m->crc_errors > INT32_MAX ? INT32_MAX : m->crc_errors);
	snprintf(ep, sizeof ep, "%u", m->epochs > INT32_MAX ? INT32_MAX : m->epochs);
	f64s(m->latency_ms_avg, la);
	f64s(m->latency_ms_max, lm);
	snprintf(sid, sizeof sid, "%d", m->station_id);
	snprintf(fa, sizeof fa, "%u", h->failures > INT32_MAX ? INT32_MAX : h->failures);
	snprintf(su, sizeof su, "%u", h->successes > INT32_MAX ? INT32_MAX : h->successes);
	mh_buf label, sats;
	mh_buf_init(&label, 0);
	mh_buf_init(&sats, 0);
	mh_probe_route_label(r, &label);
	mh_buf_putc(&sats, '{');
	for (size_t i = 0; i < m->nsats; i++)
		mh_buf_putf(&sats, "%s\"%s\":%u", i ? "," : "", m->sats[i].code, m->sats[i].n);
	mh_buf_putc(&sats, '}');
	char *rj = jtext(reasons_json(v));
	const char *iv[19] = {ids,
			      v->state == MH_PROBE_OK ? "true" : "false",
			      mh_probe_state_str(v->state),
			      r->public_ ? "true" : "false",
			      label.data,
			      m->has_connect ? cm : nullptr,
			      m->has_first_frame ? ff : nullptr,
			      fr,
			      by,
			      crc,
			      ep,
			      m->has_latency ? la : nullptr,
			      m->has_latency ? lm : nullptr,
			      sats.data,
			      m->has_1005 ? "true" : "false",
			      m->has_station_id ? sid : nullptr,
			      served,
			      m->error,
			      rj};
	int rc = EXEC(SQL_SP_RECORD_INSERT, 19, iv, err, el);
	if (rc == 0) {
		const char *uv[9] = {ids,
				     mh_probe_state_str(v->state),
				     r->public_ ? "true" : "false",
				     label.data,
				     v->nreasons ? v->reasons[0] : nullptr,
				     rj,
				     fa,
				     su,
				     h->open ? "true" : "false"};
		rc = EXEC(SQL_SP_RECORD_UPDATE, 9, uv, err, el);
	}
	if (rc == 0)
		notify(json_pack("{s:s, s:s, s:s, s:s, s:b, s:o, s:o, s:o, s:I, s:o}", "type", "service_probe", "probe",
				 p->name, "mountpoint", p->mountpoint, "state", mh_probe_state_str(v->state), "public_path",
				 r->public_, "connect_ms", opt_u32(m->has_connect, m->connect_ms), "first_frame_ms",
				 opt_u32(m->has_first_frame, m->first_frame_ms), "latency_ms",
				 m->has_latency ? json_real(m->latency_ms_avg) : json_null(), "sats",
				 (json_int_t)mh_probe_total_sats(m), "reasons", reasons_json(v)));
	free(rj);
	free(served);
	mh_buf_free(&label);
	mh_buf_free(&sats);
	return rc;
}

static void *follow_service_probe(void *arg)
{
	sprobe *p = arg;
	mh_buf key;
	mh_buf_init(&key, 0);
	mh_probe_alert_key(p->name, &key);
	const char *kv[1] = {key.data};
	PGresult *r = Q(SQL_QC_ALERT_OPEN, 1, kv);
	bool open = mh_db_ok(r) && PQntuples(r) == 1 && !strcmp(PQgetvalue(r, 0, 0), "t");
	PQclear(r);
	mh_probe_hysteresis h;
	mh_probe_hysteresis_resumed(&h, open);
	bool has_last = false;
	mh_probe_state last = MH_PROBE_OK;
	int64_t interval = (int64_t)(p->interval_s < 30 ? 30 : p->interval_s > 3600 ? 3600 : p->interval_s) * 1000;
	/* départs étalés */
	if (!pause_ms(&p->cancel, jitter(10000)))
		goto out;
	while (!stopped(&p->cancel)) {
		int64_t started = mono_ms();
		mh_probe_route route;
		if (mh_probe_route_make(&cfg, p->via_public, &psettings, &route) != 0)
			break;
		char g[160];
		bool has_g = p->has_lat && p->has_lon &&
			     mh_probe_gga(p->lat, p->lon, p->has_alt ? p->alt : 100.0, now_unix_ms() / 1000, g, sizeof g) == 0;
		mh_probe_measurement m;
		mh_probe_measure_cancel(&route, p->mountpoint, has_g ? g : nullptr, &psettings, nullptr, &p->cancel, &m);
		if (stopped(&p->cancel)) {
			mh_probe_measurement_free(&m);
			mh_probe_route_free(&route);
			break;
		}
		mh_probe_verdict v;
		if (mh_probe_classify(&m, &psettings, &v) != 0) {
			mh_probe_measurement_free(&m);
			mh_probe_route_free(&route);
			break;
		}
		mh_probe_action ac = mh_probe_hysteresis_observe(&h, v.state, &psettings);
		mh_buf msg;
		mh_buf_init(&msg, 0);
		mh_probe_alert_message(v.state, p->mountpoint, &v, &route, p->via_public, &msg);
		if (ac.kind == MH_PROBE_RAISE) {
			mh_buf lab;
			mh_buf_init(&lab, 0);
			mh_probe_route_label(&route, &lab);
			char *data = jtext(json_pack("{s:s, s:s, s:b, s:s, s:o}", "probe", p->name, "mountpoint", p->mountpoint,
						     "public_path", route.public_, "endpoint", lab.data ? lab.data : "",
						     "reasons", reasons_json(&v)));
			/* pas de base nommée : NEAR ou VBS n'en sont pas */
			alert_set(true, key.data, ac.level == MH_PROBE_DOWN ? "critical" : "warning", "service", nullptr,
				  msg.data, data);
			free(data);
			mh_buf_free(&lab);
		} else if (ac.kind == MH_PROBE_ESCALATE) {
			mh_db *db = mh_db_acquire(pool, 30000);
			if (db) {
				(void)mh_alert_escalate(db, key.data, "critical", msg.data);
				mh_db_release(pool, db);
			}
		} else if (ac.kind == MH_PROBE_RESOLVE) {
			alert_resolve(key.data);
		}
		char err[2048];
		if (record(p, &route, &m, &v, &h, err, sizeof err) != 0)
			mh_warn("rover de contrôle %s : résultat non enregistré (%s)", p->name, err);
		if (!has_last || last != v.state) {
			mh_buf lab, rs;
			mh_buf_init(&lab, 0);
			mh_buf_init(&rs, 0);
			mh_probe_route_label(&route, &lab);
			for (size_t i = 0; i < v.nreasons; i++)
				mh_buf_putf(&rs, "%s%s", i ? " ; " : " (", v.reasons[i]);
			if (v.nreasons)
				mh_buf_putc(&rs, ')');
			mh_info("rover de contrôle %s sur %s par %s : %s%s", p->name, p->mountpoint, lab.data ? lab.data : "",
				mh_probe_state_str(v.state), rs.data ? rs.data : "");
			mh_buf_free(&lab);
			mh_buf_free(&rs);
		}
		has_last = true;
		last = v.state;
		mh_buf_free(&msg);
		mh_probe_verdict_free(&v);
		mh_probe_measurement_free(&m);
		mh_probe_route_free(&route);
		if (!pause_ms(&p->cancel, started + interval - mono_ms()))
			break;
	}
out:
	mh_buf_free(&key);
	p->done = true;
	return nullptr;
}

/* ------------------------------------------------------------------ flux d'éphémérides */

typedef struct {
	bool has;
	bool enabled;
	char *mountpoint, *password;
} eph_conf;

static bool eph_conf_eq(const eph_conf *a, const eph_conf *b)
{
	if (a->has != b->has)
		return false;
	if (!a->has)
		return true;
	return a->enabled == b->enabled && !strcmp(a->mountpoint, b->mountpoint) &&
	       ((!a->password && !b->password) || (a->password && b->password && !strcmp(a->password, b->password)));
}

static void eph_conf_free(eph_conf *c)
{
	free(c->mountpoint);
	if (c->password)
		mh_wipe(c->password, strlen(c->password));
	free(c->password);
	*c = (eph_conf){0};
}

static void *eph_publisher(void *arg)
{
	(void)arg;
	mh_eph_store store;
	mh_eph_init(&store);
	eph_conf conf = {0};
	mh_ntrip *source = nullptr;
	int64_t next_connect = 0, backoff = 2000;
	ticker tick = ticker_new(5000), conf_tick = ticker_new(60000), log_tick = ticker_new(600000);
	while (!stop_all) {
		mh_eph_frames pending = {0};
		if (tick_due(&conf_tick)) {
			PGresult *r = Q(SQL_QC_EPH_CONFIG, 0, nullptr);
			eph_conf c = {0};
			if (mh_db_ok(r) && PQntuples(r) == 1) {
				c.has = true;
				c.enabled = !strcmp(PQgetvalue(r, 0, 0), "t");
				c.mountpoint = strdup(PQgetvalue(r, 0, 1));
				c.password = PQgetisnull(r, 0, 2) ? nullptr : strdup(PQgetvalue(r, 0, 2));
			}
			bool complete = c.has && c.mountpoint && (PQgetisnull(r, 0, 2) || c.password);
			bool valide = recharger_eph(mh_db_ok(r) && PQntuples(r) <= 1, c.has, complete);
			PQclear(r);
			if (valide && !eph_conf_eq(&c, &conf)) {
				/* point de montage ou mot de passe changé : nouvelle connexion */
				mh_ntrip_close(source);
				source = nullptr;
				next_connect = 0;
				eph_conf_free(&conf);
				conf = c;
			} else
				eph_conf_free(&c);
		} else {
			gc_frame f;
			bool got = false;
			pthread_mutex_lock(&eph_mu);
			if (eph_len == 0) {
				int64_t dl = tick.next < log_tick.next ? tick.next : log_tick.next;
				dl = dl < conf_tick.next ? dl : conf_tick.next;
				int64_t wait = dl - mono_ms();
				if (wait > 200)
					wait = 200;
				if (wait > 0) {
					struct timespec ts;
					clock_gettime(CLOCK_REALTIME, &ts);
					ts.tv_nsec += (long)(wait % 1000) * 1000000;
					ts.tv_sec += (time_t)(wait / 1000) + ts.tv_nsec / 1000000000;
					ts.tv_nsec %= 1000000000;
					pthread_cond_timedwait(&eph_cv, &eph_mu, &ts);
				}
			}
			if (eph_len) {
				f = eph_q[eph_head];
				eph_head = (eph_head + 1) % EPH_Q;
				eph_len--;
				got = true;
			}
			pthread_mutex_unlock(&eph_mu);
			if (got) {
				int64_t now = now_unix_ms();
				if (mh_eph_push(&store, f.raw, f.len, now, nullptr) == 1 && mh_eph_due(&store, now, &pending) != 0)
					pending = (mh_eph_frames){0};
			} else if (tick_due(&tick)) {
				if (mh_eph_due(&store, now_unix_ms(), &pending) != 0)
					pending = (mh_eph_frames){0};
			} else if (tick_due(&log_tick)) {
				if (store.n) {
					char sys[16];
					size_t cnt[16];
					size_t ns = mh_eph_summary(&store, sys, cnt, 16);
					mh_buf sm;
					mh_buf_init(&sm, 0);
					mh_buf_putc(&sm, '{');
					for (size_t i = 0; i < ns; i++)
						mh_buf_putf(&sm, "%s'%c': %zu", i ? ", " : "", sys[i], cnt[i]);
					mh_buf_putc(&sm, '}');
					mh_info("flux d'éphémérides : %zu satellites %s, %" PRIu64 " reçues, %" PRIu64 " doublons, %" PRIu64
						" publiées",
						store.n, sm.data ? sm.data : "{}", store.received, store.duplicates, store.published);
					mh_buf_free(&sm);
				}
			}
		}
		if (pending.n == 0) {
			mh_eph_frames_free(&pending);
			continue;
		}
		if (!conf.has || !conf.enabled || !conf.password) {
			mh_eph_frames_free(&pending);
			continue;
		}
		int64_t now = now_unix_ms();
		if (!source) {
			if (now < next_connect) {
				mh_eph_frames_free(&pending);
				continue;
			}
			char err[1024];
			mh_ntrip_ep ep = {.host = cfg.caster_host,
					  .port = cfg.caster_port,
					  .user = "hub",
					  .password = conf.password,
					  .agent = agent,
					  .cancel = &stop_all};
			source = mh_ntrip_source_connect(&ep, conf.mountpoint, err, sizeof err);
			if (source) {
				mh_info("flux d'éphémérides %s relié au caster", conf.mountpoint);
				backoff = 2000;
			} else {
				mh_warn("flux d'éphémérides %s : %s", conf.mountpoint, err);
				next_connect = now + jitter(backoff);
				backoff = backoff * 2 > 120000 ? 120000 : backoff * 2;
				mh_eph_frames_free(&pending);
				continue;
			}
		}
		mh_buf bytes;
		mh_buf_init(&bytes, 0);
		for (size_t i = 0; i < pending.n; i++)
			mh_buf_put(&bytes, pending.raw[i], pending.len[i]);
		char err[1024];
		if (!mh_buf_failed(&bytes) &&
		    mh_ntrip_source_send(source, (const uint8_t *)bytes.data, bytes.len, err, sizeof err) != 0) {
			mh_warn("flux d'éphémérides : envoi interrompu (%s)", err);
			mh_ntrip_close(source);
			source = nullptr;
			next_connect = now + 2000;
		}
		mh_buf_free(&bytes);
		mh_eph_frames_free(&pending);
	}
	mh_ntrip_close(source);
	eph_conf_free(&conf);
	mh_eph_free(&store);
	return nullptr;
}

/* ------------------------------------------------------------------ bancs */

static int benches(char *err, size_t el)
{
	PGresult *r = Q(SQL_QC_BENCH_ROWS, 0, nullptr);
	if (!mh_db_ok(r)) {
		db_err(r, err, el);
		PQclear(r);
		return -1;
	}
	int n = PQntuples(r);
	int rc = 0;
	for (int i = 0; i < n && rc == 0;) {
		const char *bench = PQgetvalue(r, i, 0);
		int j = i;
		while (j < n && !strcmp(PQgetvalue(r, j, 0), bench))
			j++;
		size_t nm = (size_t)(j - i);
		mh_bench_input *m = calloc(nm, sizeof *m);
		gc_station_position *pos = calloc(nm, sizeof *pos);
		char (*recv)[GC_RTCM_STR_CAP] = calloc(nm, sizeof *recv);
		double *e = calloc(nm, sizeof *e), *no = calloc(nm, sizeof *no), *u = calloc(nm, sizeof *u);
		bool *has = calloc(nm, sizeof *has);
		if (!m || !pos || !recv || !e || !no || !u || !has) {
			snprintf(err, el, "mémoire");
			rc = -1;
		} else {
			for (size_t k = 0; k < nm; k++)
				m[k].mountpoint = PQgetvalue(r, i + (int)k, 1);
			pthread_mutex_lock(&snaps_mu);
			for (size_t k = 0; k < nm; k++) {
				const snap *s = *snap_slot(m[k].mountpoint);
				if (s && !mesure_recente(mono_ms(), s->date_ms, WINDOW_S))
					s = nullptr;
				m[k].score = s ? (int64_t)s->score : -1;
				m[k].sats = s ? s->sats : 0;
				if (s && s->has_position) {
					pos[k] = s->position;
					m[k].position = &pos[k];
				}
				if (s && s->receiver) {
					m[k].receiver_len = strlen(s->receiver);
					memcpy(recv[k], s->receiver, m[k].receiver_len + 1);
					m[k].receiver = recv[k];
				}
			}
			pthread_mutex_unlock(&snaps_mu);
			mh_buf cmp;
			mh_buf_init(&cmp, 0);
			mh_qc_compare_bench(m, nm, &cmp, e, no, u, has);
			size_t ns = 0;
			double max_dev = 0.0;
			for (size_t k = 0; k < nm; k++)
				if (has[k]) {
					double d = sqrt(e[k] * e[k] + no[k] * no[k] + u[k] * u[k]);
					max_dev = fmax(max_dev, d);
					ns++;
				}
			bool has_max = ns >= 2;
			char at[64];
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			if (!mh_chrono_ser((int64_t)ts.tv_sec, (int32_t)ts.tv_nsec, at))
				at[0] = 0;
			mh_buf val;
			mh_buf_init(&val, 0);
			mh_buf_puts(&val, "{\"at\":\"");
			mh_buf_puts(&val, at);
			mh_buf_puts(&val, "\",\"max_arp_spread_m\":");
			if (has_max)
				mh_json_put_f64(max_dev, &val);
			else
				mh_buf_puts(&val, "null");
			mh_buf_puts(&val, ",\"members\":");
			mh_buf_put(&val, cmp.data ? cmp.data : "[]", cmp.data ? cmp.len : 2);
			mh_buf_putc(&val, '}');
			char key[600];
			snprintf(key, sizeof key, "bench:%s", bench);
			const char *v[2] = {key, val.data};
			rc = EXEC(SQL_QC_BENCH_SETTING, 2, v, err, el);
			if (rc == 0) {
				char k2[600], msg[700];
				snprintf(k2, sizeof k2, "bench:spread:%s", bench);
				snprintf(msg, sizeof msg, "banc %s : positions 1005 écartées de %.3f m pour une même antenne", bench,
					 has_max ? max_dev : 0.0);
				alert_set(has_max && max_dev > MH_BANC_ECART_MAX_M, k2, "warning", "banc", nullptr, msg, nullptr);
			}
			mh_buf_free(&val);
			mh_buf_free(&cmp);
		}
		free(m);
		free(pos);
		free(recv);
		free(e);
		free(no);
		free(u);
		free(has);
		i = j;
	}
	PQclear(r);
	return rc;
}

static void *benches_main(void *arg)
{
	(void)arg;
	ticker t = ticker_new(MH_BANC_CADENCE_MS);
	while (!stop_all) {
		if (tick_due(&t)) {
			char err[2048];
			if (benches(err, sizeof err) != 0)
				mh_warn("comparaison des bancs : %s", err);
		}
		if (!pause_ms(nullptr, t.next - mono_ms()))
			break;
	}
	return nullptr;
}

/* ------------------------------------------------------------------ archive */

/* Jours avant l'arrêt de l'enregistrement : avertissement à 14 jours, un second à 3 ; l'arrêt lui-même a son
 * alerte critique (host:reserve, mh_check_disques). */
static void archive_prevoir(const char *dir)
{
	PGresult *r = Q("SELECT count(*) FROM bases WHERE origin = 'local' AND enregistrement AND state NOT IN ('archived', 'quarantine')",
			0, nullptr);
	bool ok = mh_db_ok(r) && PQntuples(r) == 1;
	size_t bases = ok ? strtoull(PQgetvalue(r, 0, 0), nullptr, 10) : 0;
	PQclear(r);
	mh_place d;
	mh_arch_place *p = nullptr;
	size_t n = 0;
	int64_t jours = arch_jours;
	if (!ok || mh_place_chemin(dir, &d) != 0 || mh_archive_places(dir, nullptr, now_unix_ms() / 1000, &p, &n) != 0)
		return;
	mh_arch_prevision v;
	mh_archive_prevoir(p, n, bases, jours, d.libre, mh_reserve_octets(d.total), &v);
	mh_archive_places_free(p, n);
	static const struct {
		int64_t jours;
		const char *cle;
	} seuils[] = {{14, "host:archive_days:14"}, {3, "host:archive_days:3"}};
	for (size_t i = 0; i < 2; i++) {
		char m[300], q[96];
		mh_place_texte(&d, q, sizeof q);
		snprintf(m, sizeof m,
			 "l'enregistrement des bases s'arrêtera dans %" PRId64 " jour(s), faute de place (%s) : baisser le nombre de jours "
			 "gardés, ou agrandir le disque",
			 v.jours, q);
		alert_set(jours > 0 && v.jours >= 0 && v.jours <= seuils[i].jours, seuils[i].cle, "warning", "serveur", nullptr, m,
			  nullptr);
	}
}

static void *archive_main(void *arg)
{
	(void)arg;
	ticker t = ticker_new(3600000);
	int64_t faite = -1; /* durée appliquée au dernier ménage : raccourcie, il repasse aussitôt */
	while (!stop_all) {
		int64_t garde = arch_garde;
		if (garde > 0 && (tick_due(&t) || garde != faite)) {
			faite = garde;
			/* heures closes compressées (HH.rtcm3.gz), sauf HUB_ARCHIVE_GZIP=0 */
			const char *gz = getenv("HUB_ARCHIVE_GZIP");
			bool gzip = !gz || strcmp(gz, "0");
			int64_t now = now_unix_ms() / 1000;
			size_t removed = 0, packed = 0;
			uint64_t saved = 0;
			const char *dir = cfg.archive_dir ? cfg.archive_dir : "";
			/* spawn_blocking(…).unwrap_or((0, (0, 0))) : une panique du Rust ne compte rien */
			if (mh_archive_purge(dir, garde, now, &removed) == MH_ARCH_PANIC)
				removed = 0;
			else if (gzip && !(arch_separe && mh_disque_sur_systeme(dir))) {
				int rc = mh_archive_compress_closed(dir, now, &packed, &saved, mh_archive_log_warn, nullptr);
				if (rc != 0) {
					removed = 0;
					packed = 0;
					saved = 0;
				}
			}
			if (removed > 0)
				mh_info("archive : %zu jours purgés", removed);
			if (packed > 0)
				mh_info("archive : %zu heures compressées, %" PRIu64 " Mo gagnés", packed, saved / 1000000);
			archive_prevoir(dir);
		}
		if (!pause_ms(nullptr, 1000))
			break;
	}
	return nullptr;
}

/* ------------------------------------------------------------------ programme */

static void on_signal(int s)
{
	(void)s;
	stop_all = true;
}

static const char *pq_str(const PGresult *r, int i, int c)
{
	return PQgetisnull(r, i, c) ? nullptr : PQgetvalue(r, i, c);
}

static char *sdup(const char *s)
{
	return s ? strdup(s) : nullptr;
}

static const char *env_lookup(void *ctx, const char *k)
{
	(void)ctx;
	return getenv(k);
}

static double num(const PGresult *r, int i, int c)
{
	return strtod(PQgetvalue(r, i, c), nullptr);
}

/* Une entrée par ligne, et une table de numéros de ligne (plus un, zéro = libre).
 * La table ne survit pas à la synchronisation. Les lancements gardent l'ordre SQL. */
typedef struct {
	target *t;
	bool active, launched;
} qc_row;

typedef struct {
	qc_row *rows;
	int *slots;
	size_t capacity;
} qc_index;

static int *target_slot(const qc_index *idx, const char *mp)
{
	size_t k = hash_mp(mp) % idx->capacity;
	while (idx->slots[k] && strcmp(idx->rows[idx->slots[k] - 1].t->mp, mp))
		k = (k + 1) % idx->capacity;
	return &idx->slots[k];
}

/* Une autre origine ou un seul réglage distant différent impose une nouvelle
 * écoute. La référence et le banc peuvent changer sur le même flux. */
static bool same_target(const target *a, const target *b)
{
	if (strcmp(a->origin, b->origin))
		return false;
	if (strcmp(a->origin, "remote"))
		return true;
	for (int k = 0; k < DIST_NB; k++) {
		const char *x = a->source[k], *y = b->source[k];
		if (x != y && (!x || !y || strcmp(x, y)))
			return false;
	}
	return true;
}

/* `v` : la même base relue. Son fil, s'il existe, continue ; il prendra la référence au tour suivant. */
static void changer_cible(target *t, target *v)
{
	bool change = false; /* une coordonnée absente est NAN */
	for (int k = 0; k < 3; k++)
		change |= t->voulue[k] != v->voulue[k] && !(isnan(t->voulue[k]) && isnan(v->voulue[k]));
	pthread_mutex_lock(&cible_mu);
	if (change) {
		t->has_voulue = v->has_voulue;
		memcpy(t->voulue, v->voulue, sizeof t->voulue);
		t->ref_neuve = true;
	}
	char *ancien = t->bench;
	t->bench = v->bench;
	v->bench = ancien;
	pthread_mutex_unlock(&cible_mu);
}

static void snap_retain(const qc_index *idx)
{
	snap *removed = nullptr;
	pthread_mutex_lock(&snaps_mu);
	for (size_t k = 0; k < SNAP_BUCKETS; k++) {
		snap **sp = &snaps[k];
		while (*sp) {
			snap *s = *sp;
			int n = *target_slot(idx, s->mp);
			if (n && idx->rows[n - 1].active) {
				sp = &s->next;
			} else {
				*sp = s->next;
				s->next = removed;
				removed = s;
			}
		}
	}
	pthread_mutex_unlock(&snaps_mu);
	snap_free(removed);
}

/* Bases suivies : retire ce qui a changé ou fini, lance ce qui manque. */
/* SQL_QC_TARGETS du Rust, et l'interrupteur d'enregistrement de chaque base. */
/* Faux si la mémoire manque : le tour ne compte pas. */
static bool sync_targets(target **tasks, const PGresult *res)
{
	bool fait = false;
	int nw = PQntuples(res);
	qc_index idx = {.capacity = (size_t)nw * 2 + 1};
	idx.rows = calloc((size_t)(nw ? nw : 1), sizeof *idx.rows);
	idx.slots = calloc(idx.capacity, sizeof *idx.slots);
	if (!idx.rows || !idx.slots)
		goto memoire;
	for (int i = 0; i < nw; i++) {
		target *t = calloc(1, sizeof *t);
		if (!t)
			goto memoire;
		t->mp = strdup(PQgetvalue(res, i, 0));
		t->origin = strdup(PQgetvalue(res, i, 1));
		t->has_ref = !PQgetisnull(res, i, 2) && !PQgetisnull(res, i, 3) && !PQgetisnull(res, i, 4);
		for (int k = 0; k < 3; k++)
			t->ref[k] = PQgetisnull(res, i, 2 + k) ? NAN : num(res, i, 2 + k);
		t->has_voulue = t->has_ref;
		memcpy(t->voulue, t->ref, sizeof t->voulue);
		const char *bench = pq_str(res, i, 5);
		const char *enr = pq_str(res, i, 6 + DIST_NB);
		t->enregistrer = enr && enr[0] == 't';
		t->bench = sdup(bench);
		if (!t->mp || !t->origin || (bench && !t->bench)) {
			target_free(t);
			goto memoire;
		}
		if (!strcmp(t->origin, "remote")) {
			for (int k = 0; k < DIST_NB; k++) {
				const char *val = pq_str(res, i, 6 + k);
				if (val && !(t->source[k] = strdup(val))) {
					target_free(t);
					goto memoire;
				}
			}
			if (!t->source[DIST_HOTE] || !*t->source[DIST_HOTE]) {
				mh_warn("%s : adresse de la base distante absente", t->mp);
				target_free(t);
				continue;
			}
		}
		int *slot = target_slot(&idx, t->mp);
		if (*slot) {
			qc_row *old = &idx.rows[*slot - 1];
			target_free(old->t);
			old->t = nullptr;
		}
		idx.rows[i].t = t;
		*slot = i + 1;
	}

	target *retires = nullptr;
	target **pp = tasks;
	while (*pp) {
		target *t = *pp;
		int n = *target_slot(&idx, t->mp);
		if (n && same_target(idx.rows[n - 1].t, t) && !t->done) {
			bool enr = idx.rows[n - 1].t->enregistrer;
			if (enr != t->enregistrer)
				mh_info("%s : enregistrement des mesures %s", t->mp, enr ? "rallumé" : "arrêté");
			t->enregistrer = enr;
			idx.rows[n - 1].active = true;
			changer_cible(t, idx.rows[n - 1].t);
			pp = &t->next;
		} else {
			*pp = t->next;
			t->cancel = true;
			t->next = retires;
			retires = t;
		}
	}
	/* Tous les arrêts sont demandés avant d'attendre les écritures. */
	while (retires) {
		target *t = retires;
		retires = t->next;
		pthread_join(t->th, nullptr);
		/* Un suivi arrêté faute de mémoire peut être relancé en plein gel. */
		int n = *target_slot(&idx, t->mp);
		if (n && !strcmp(t->origin, "local") && !strcmp(idx.rows[n - 1].t->origin, t->origin))
			idx.rows[n - 1].t->reprise = t->reprise;
		target_free(t);
	}
	for (int i = 0; i < nw; i++) {
		qc_row *row = &idx.rows[i];
		target *t = row->t;
		if (!t || row->active)
			continue;
		mh_info("suivi QC de %s (%s)%s", t->mp, t->origin,
			strcmp(t->origin, "local") || t->enregistrer ? "" : ", mesures non enregistrées");
		if (pthread_create(&t->th, nullptr, follow, t) != 0)
			continue;
		t->next = *tasks;
		*tasks = t;
		row->active = row->launched = true;
	}
	snap_retain(&idx);
	fait = true;
	goto cleanup;
memoire:
	mh_warn("suivi QC : mémoire insuffisante, tour reporté");
cleanup:
	if (idx.rows)
		for (int i = 0; i < nw; i++)
			if (idx.rows[i].t && !idx.rows[i].launched)
				target_free(idx.rows[i].t);
	free(idx.rows);
	free(idx.slots);
	return fait;
}

/* Sondes du VBS. VBS éteint (interrupteur de Vigie, propre au hub C) : aucune sonde voulue, celles
 * qui tournent s'arrêtent. */
static void sync_probes(probe **tasks, bool actif)
{
	PGresult *res = actif ? Q(SQL_QC_VBS_PROBES, 0, nullptr) : nullptr;
	int nw = mh_db_ok(res) ? PQntuples(res) : 0; /* unwrap_or_default */
	probe **pp = tasks;
	while (*pp) {
		probe *p = *pp;
		bool keep = false;
		for (int i = 0; i < nw && !keep; i++)
			keep = strtoll(PQgetvalue(res, i, 0), nullptr, 10) == p->id && !strcmp(PQgetvalue(res, i, 1), p->name) &&
			       num(res, i, 2) == p->lat && num(res, i, 3) == p->lon && num(res, i, 4) == p->alt && !p->done;
		if (keep) {
			pp = &p->next;
		} else {
			*pp = p->next;
			p->cancel = true;
			pthread_join(p->th, nullptr);
			probe_free(p);
		}
	}
	/* Après la fin du dernier fil, aucune mesure en vol ne peut remettre l'état actif. */
	static bool eteintes;
	if (actif)
		eteintes = false;
	else if (!eteintes) {
		mh_db *db = mh_db_acquire(pool, 30000);
		if (db) {
			eteintes = mh_eteindre_sondes(db);
			mh_db_release(pool, db);
		}
	}
	for (int i = 0; i < nw; i++) {
		int64_t id = strtoll(PQgetvalue(res, i, 0), nullptr, 10);
		bool have = false;
		for (probe *x = *tasks; x && !have; x = x->next)
			have = x->id == id;
		if (have)
			continue;
		probe *p = calloc(1, sizeof *p);
		if (!p || !(p->name = strdup(PQgetvalue(res, i, 1)))) {
			free(p);
			continue;
		}
		p->id = id;
		p->lat = num(res, i, 2);
		p->lon = num(res, i, 3);
		p->alt = num(res, i, 4);
		mh_info("sonde VBS %s (%.4f, %.4f)", p->name, p->lat, p->lon);
		if (pthread_create(&p->th, nullptr, follow_probe, p) != 0) {
			probe_free(p);
			continue;
		}
		p->next = *tasks;
		*tasks = p;
	}
	PQclear(res);
}

/* Rovers de contrôle ; faux si la table manque (migration 0060 pas encore passée). */
static bool sync_service(sprobe **tasks)
{
	PGresult *res = Q(SQL_QC_SERVICE_PROBES, 0, nullptr);
	if (!mh_db_ok(res)) {
		char e[1024];
		db_err(res, e, sizeof e);
		mh_debug("liste des rovers de contrôle : %s", e);
		PQclear(res);
		return false;
	}
	int nw = PQntuples(res);
	sprobe **wanted = calloc((size_t)(nw ? nw : 1), sizeof *wanted);
	for (int i = 0; wanted && i < nw; i++) {
		sprobe *p = calloc(1, sizeof *p);
		if (!p)
			continue;
		p->id = strtoll(PQgetvalue(res, i, 0), nullptr, 10);
		p->name = strdup(PQgetvalue(res, i, 1));
		p->mountpoint = strdup(PQgetvalue(res, i, 2));
		p->has_lat = !PQgetisnull(res, i, 3);
		p->lat = p->has_lat ? num(res, i, 3) : 0;
		p->has_lon = !PQgetisnull(res, i, 4);
		p->lon = p->has_lon ? num(res, i, 4) : 0;
		p->has_alt = !PQgetisnull(res, i, 5);
		p->alt = p->has_alt ? num(res, i, 5) : 0;
		p->via_public = !strcmp(PQgetvalue(res, i, 6), "t");
		p->interval_s = (int32_t)strtol(PQgetvalue(res, i, 7), nullptr, 10);
		if (!p->name || !p->mountpoint) {
			sprobe_free(p);
			continue;
		}
		wanted[i] = p;
	}
	PQclear(res);
	if (!wanted)
		return true;
	/* un rover retiré, arrêté ou renommé ne laisse pas d'alerte ouverte derrière lui */
	sprobe **pp = tasks;
	while (*pp) {
		sprobe *p = *pp;
		sprobe *w = nullptr;
		for (int i = 0; i < nw && !w; i++)
			if (wanted[i] && wanted[i]->id == p->id)
				w = wanted[i];
		bool keep = w && same_sprobe(w, p) && !p->done;
		if (keep) {
			pp = &p->next;
			continue;
		}
		*pp = p->next;
		p->cancel = true;
		pthread_join(p->th, nullptr);
		if (!w || strcmp(w->name, p->name)) {
			mh_buf k;
			mh_buf_init(&k, 0);
			mh_probe_alert_key(p->name, &k);
			if (!mh_buf_failed(&k))
				alert_resolve(k.data);
			mh_buf_free(&k);
		}
		sprobe_free(p);
	}
	for (int i = 0; i < nw; i++) {
		sprobe *p = wanted[i];
		if (!p)
			continue;
		bool have = false;
		for (sprobe *x = *tasks; x && !have; x = x->next)
			have = x->id == p->id;
		if (have) {
			sprobe_free(p);
			continue;
		}
		mh_info("rover de contrôle %s sur %s (toutes les %d s)", p->name, p->mountpoint, p->interval_s);
		if (pthread_create(&p->th, nullptr, follow_service_probe, p) != 0) {
			sprobe_free(p);
			continue;
		}
		p->next = *tasks;
		*tasks = p;
	}
	free(wanted);
	return true;
}

int main(void)
{
	if (!setlocale(LC_CTYPE, "C.UTF-8"))
		setlocale(LC_CTYPE, "");
	/* Le Rust ignore SIGPIPE : une écriture vers un caster qui a fermé rend EPIPE. */
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	char err[1024] = "";
	mh_leases leases;
	if (mh_leases_from_env(&leases, err, sizeof err) < 0) {
		fprintf(stderr, "Error: %s\n", err);
		return 1;
	}
	mh_log_init();
	if (mh_config_from_env(&cfg, err, sizeof err) != 0) {
		fprintf(stderr, "Error: %s\n", err);
		mh_leases_release(&leases);
		return 1;
	}
	if (mh_probe_settings_from_lookup(&psettings, env_lookup, nullptr, err, sizeof err) != 0) {
		fprintf(stderr, "Error: %s\n", err);
		mh_config_free(&cfg);
		mh_leases_release(&leases);
		return 1;
	}
	snprintf(agent, sizeof agent, "NTRIP RtkcHub-internal/%s", MH_VERSION);
	pool = mh_db_pool_open(cfg.database_url, 5);
	if (!pool) {
		fprintf(stderr, "Error: base de données injoignable après 30 tentatives\n");
		mh_probe_settings_free(&psettings);
		mh_config_free(&cfg);
		mh_leases_release(&leases);
		return 1;
	}
	if (!ouvrir_ecritures()) {
		fprintf(stderr, "Error: démarrage des écritures QC impossible\n");
		mh_db_pool_close(pool);
		mh_probe_settings_free(&psettings);
		mh_config_free(&cfg);
		mh_leases_release(&leases);
		return 1;
	}
	mh_journal_set_reporter("gnss-qc");
	mh_alertes_directes_regler(&cfg);
	if (mh_journal_start(cfg.database_url) != 0)
		mh_warn("journal des avertissements en base non lancé");
	/* le back-office applique les migrations ; on attend qu'elles soient là */
	for (;;) {
		PGresult *r = Q(SQL_QC_READY, 0, nullptr);
		bool ok = mh_db_ok(r);
		PQclear(r);
		if (ok)
			break;
		mh_info("en attente du schéma (back-office)…");
		if (!pause_ms(nullptr, 5000))
			break;
	}
	mh_shared_nav_init(&shared_nav);
	mh_dup_init(&dups);
	pthread_t th_eph, th_bench, th_arch;
	bool has_eph = pthread_create(&th_eph, nullptr, eph_publisher, nullptr) == 0;
	bool has_bench = pthread_create(&th_bench, nullptr, benches_main, nullptr) == 0;
	bool has_arch = pthread_create(&th_arch, nullptr, archive_main, nullptr) == 0;
	target *tasks = nullptr;
	probe *ptasks = nullptr;
	sprobe *stasks = nullptr;
	ticker tick = ticker_new(30000);
	int64_t prochain_iono = 0;
	while (!stop_all) {
		if (!tick_due(&tick)) {
			if (!pause_ms(nullptr, tick.next - mono_ms()))
				break;
			continue;
		}
		if (mono_ms() >= prochain_iono) {
			prochain_iono = mono_ms() + IONO_RELIRE_MS;
			iono_actualiser();
		}
		uint64_t tour = archive_relire();
		PGresult *res = Q(SQL_QC_CIBLES, 0, nullptr);
		if (!mh_db_ok(res)) {
			db_err(res, err, sizeof err);
			mh_warn("liste des bases : %s", err);
			PQclear(res);
			continue;
		}
		if (sync_targets(&tasks, res) && tour)
			arch_lu = tour;
		PQclear(res);
		archive_publier(tasks);
		/* Interrupteur du VBS relu à chaque tour (cache de 10 s) : allumé ou éteint sans redémarrage. */
		bool vbs = mh_vbs_actif_pool(pool, &cfg);
		sync_probes(&ptasks, vbs);
		(void)sync_service(&stasks);
	}
	for (target *t = tasks; t; t = t->next)
		t->cancel = true;
	while (tasks) {
		target *t = tasks;
		tasks = t->next;
		pthread_join(t->th, nullptr);
		target_free(t);
	}
	finir_ecritures(QC_FILS);
	while (ptasks) {
		probe *p = ptasks;
		ptasks = p->next;
		p->cancel = true;
		pthread_join(p->th, nullptr);
		probe_free(p);
	}
	while (stasks) {
		sprobe *p = stasks;
		stasks = p->next;
		p->cancel = true;
		pthread_join(p->th, nullptr);
		sprobe_free(p);
	}
	if (has_eph) {
		pthread_mutex_lock(&eph_mu);
		pthread_cond_broadcast(&eph_cv);
		pthread_mutex_unlock(&eph_mu);
		pthread_join(th_eph, nullptr);
	}
	if (has_bench)
		pthread_join(th_bench, nullptr);
	if (has_arch)
		pthread_join(th_arch, nullptr);
	for (size_t k = 0; k < SNAP_BUCKETS; k++)
		snap_free(snaps[k]);
	mh_dup_free(&dups);
	mh_shared_nav_free(&shared_nav);
	mh_journal_stop();
	mh_db_pool_close(pool);
	mh_probe_settings_free(&psettings);
	mh_config_free(&cfg);
	mh_leases_release(&leases);
	return 0;
}
