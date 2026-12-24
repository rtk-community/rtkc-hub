/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-transform : relais transformateur du hub C, équivalent de crates/hub/src/bin/gnss_transform.rs.
 * Lit un point de montage, applique ses règles trame par trame (src/transform.c) et republie le
 * résultat comme source sous le point de montage cible. Le caster n'est jamais modifié.
 *
 * Même déroulement que le Rust :
 *   - configuration, base (3 connexions, 30 tentatives), journal des erreurs en base
 *     (émetteur « gnss-transform ») ; attente de la table transform_rules (toutes les 5 s) ;
 *   - grille du géoïde RTCM_TRANSFO_GEOIDE lue une fois au démarrage ;
 *   - toutes les 15 s (premier tour tout de suite) : règles actives relues ; un relais dont la
 *     règle a changé, a disparu ou s'est arrêté est arrêté, un relais manquant est lancé (un fil
 *     par relais, comme une tâche tokio) ;
 *   - relais : règles relues comme serde (sinon statut « règles invalides : … » et fin), position
 *     de référence de la base source (attente de 15 s si elle manque et qu'il en faut une),
 *     messages de transformation (sinon statut et attente de 60 s), puis client NTRIP de la source
 *     et source NTRIP de la cible ; à toute erreur : statut « erreur : … », alerte
 *     « transform:<cible> », reprise après un recul tiré entre la moitié et le double… (gigue de
 *     streams::jitter, 2 à 60 s, jamais remis à zéro, comme le Rust).
 *
 * Réseau par libevent (src/ntrip.c), base par libpq (src/db.c). Un relais arrêté s'interrompt
 * dans les 200 ms (JoinHandle::abort du Rust).
 *
 * ÉCART VOULU avec le Rust (docs/hub-c/adoption-ppp.md) : le Rust lit la position de référence une
 * fois, au lancement du relais, et ne prend une nouvelle référence (adoption PPP, saisie) qu'à la
 * reconnexion de la source. Ici, un relais qui en a besoin relit la référence toutes les
 * REF_RELECTURE_MS pendant qu'il tourne et applique la nouvelle sans couper ni la source ni la
 * publication (même compteurs) ; si elle ne s'applique pas (transformation RTCM impossible),
 * l'ancienne reste diffusée et l'échec est journalisé.
 *
 * ÉCART VOULU avec le Rust (docs/hub-c/point-reference.md) : le Rust diffuse la référence sans
 * regarder son point. Ici, une référence au repère au sol est ramenée à l'ARP avec la hauteur
 * d'antenne de la base ; sans hauteur sûre, le relais n'en fait pas une 1005 : il attend (ou garde
 * la dernière position valable s'il tourne déjà), le dit dans son statut et lève l'alerte
 * « transform:<cible> ».
 */
#include <errno.h>
#include <inttypes.h>
#include <locale.h>
#include <openssl/rand.h>
#include <pthread.h>
#include <stdarg.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "config.h"
#include "db.h"
#include "engine.h"
#include "journal.h"
#include "json.h"
#include "log.h"
#include "ntrip.h"
#include "point_reference.h"
#include "rovers_comptes.h"
#include "sql_point_reference.h"
#include "sql_rust.h"
#include "transform.h"

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_geo.h"

#include "mh_common.h"

static mh_config cfg;
static mh_db_pool *pool;
static ge_grille_reguliere geoid;
static bool has_geoid;
static _Atomic bool stop_all;
static char agent[96];

typedef struct relay {
	int64_t id;
	char *source, *target, *password, *rules_text;
	json_t *rules_v; /* pour comparer les règles comme des serde_json::Value */
	pthread_t th;
	_Atomic bool cancel, done;
	char refus[300]; /* référence en vigueur non diffusable : raison (fil du relais seulement) */
	struct relay *next;
} relay;

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* now_unix_ms de gnss-codec */
static int64_t now_unix_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static bool stopped(const relay *r)
{
	return stop_all || (r && r->cancel);
}

/* Attente interrompue par l'arrêt du relais ; faux si arrêté. */
static bool pause_ms(const relay *r, int64_t ms)
{
	int64_t end = mono_ms() + ms;
	while (!stopped(r)) {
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

/* status() : erreurs ignorées (let _ = …). */
static void status(int64_t id, const char *s)
{
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db)
		return;
	char ids[32];
	snprintf(ids, sizeof ids, "%" PRId64, id);
	const char *v[2] = {ids, s};
	PQclear(mh_q(db, SQL_TRANSFORM_STATUS, 2, v, nullptr));
	mh_db_release(pool, db);
}

__attribute__((format(printf, 2, 3))) static void statusf(int64_t id, const char *fmt, ...)
{
	char m[2048];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(m, sizeof m, fmt, ap);
	va_end(ap);
	status(id, m);
}

/* streams::endpoint_for : base distante (origin « remote » et hôte connu) ou caster du hub ;
 * toujours en connexion interne. 0, ou -1 et « erreur interne » (ApiError d'une erreur sqlx). */
typedef struct {
	char host[256], user[256], password[256];
	uint16_t port;
	bool auth;
} endpoint;

static int endpoint_for(const char *mp, endpoint *e, char *err, size_t el)
{
	*e = (endpoint){0};
	mh_db *db = mh_db_acquire(pool, 10000);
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
		/* remote_port.unwrap_or(2101) as u16 */
		e->port = PQgetisnull(r, 0, 2) ? 2101 : (uint16_t)strtol(PQgetvalue(r, 0, 2), nullptr, 10);
		if (!PQgetisnull(r, 0, 4)) {
			e->auth = true;
			snprintf(e->user, sizeof e->user, "%s", PQgetisnull(r, 0, 3) ? "" : PQgetvalue(r, 0, 3));
			snprintf(e->password, sizeof e->password, "%s", PQgetvalue(r, 0, 4));
		}
	} else {
		snprintf(e->host, sizeof e->host, "%s", cfg.caster_host);
		e->port = cfg.caster_port;
		/* Caster local : compte de service (rover.auth), qui ouvre aussi les bases réservées. */
		if (cfg.ntrip_service_password) {
			e->auth = true;
			snprintf(e->user, sizeof e->user, "%s", MH_RC_SERVICE);
			snprintf(e->password, sizeof e->password, "%s", cfg.ntrip_service_password);
		}
	}
	PQclear(r);
	mh_db_release(pool, db);
	return rc;
}

/* Position de référence de la base source et point auquel elle se rapporte ; une erreur de lecture
 * vaut « pas de ligne » (.ok().flatten() du Rust). `ant` : position à diffuser, valable si
 * `diffusable` ; sinon `refus` dit pourquoi. */
typedef struct {
	bool has_row, has_ref, frame_null;
	double ref[3];
	char frame[64];
	bool diffusable;
	mh_position_antenne ant;
	char refus[300];
} reference;

static void read_reference(const char *mp, reference *o)
{
	*o = (reference){.frame_null = true};
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db)
		return;
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, SQL_TRANSFORM_REFERENCE_POINT, 1, v, nullptr);
	if (mh_db_ok(r) && PQntuples(r) > 0) {
		o->has_row = true;
		o->has_ref = !PQgetisnull(r, 0, 0) && !PQgetisnull(r, 0, 1) && !PQgetisnull(r, 0, 2);
		for (int k = 0; k < 3 && o->has_ref; k++)
			o->ref[k] = strtod(PQgetvalue(r, 0, k), nullptr);
		if (!PQgetisnull(r, 0, 3)) {
			snprintf(o->frame, sizeof o->frame, "%s", PQgetvalue(r, 0, 3));
			o->frame_null = false;
		}
		if (o->has_ref)
			o->diffusable = mh_position_antenne_lue(r, 0, 4, o->ref, &o->ant, o->refus, sizeof o->refus);
	}
	PQclear(r);
	mh_db_release(pool, db);
}

/* Transformer des règles pour cette référence : 0 ; -1 (init impossible) ; -2 et le message dans
 * e (transformation RTCM impossible). */
static int build_transformer(relay *rl, const mh_rules *rules, const reference *rf, mh_transformer *t, char *e,
			     size_t el)
{
	if (mh_transformer_init(t, rules, rf->diffusable ? rf->ant.pos : nullptr) != 0)
		return -1;
	if (rules->from_reference && rf->diffusable && rf->ant.ramenee) {
		mh_transformer_hauteur(t, rf->ant.hauteur_m);
		mh_info("relais %s : référence au repère au sol ramenée à l'ARP (hauteur d'antenne %.4f m)", rl->target,
			rf->ant.hauteur_m);
	}
	if (rf->has_ref) {
		gc_llh llh = gc_ecef_to_llh((gc_ecef){rf->ref[0], rf->ref[1], rf->ref[2]});
		/* Repère des coordonnées déclarées de la base (NULL : repère du réseau). */
		const char *fname = mh_ppp_frame_of(rf->has_row && !rf->frame_null ? rf->frame : nullptr);
		ge_ref_frame frm = GE_FRAME_ETRF2000;
		if (ge_ref_frame_parse(fname, strlen(fname), &frm) != GC_OK)
			frm = GE_FRAME_ETRF2000;
		mh_transfo_base b = {.frame = frm, .lat = llh.lat, .lon = llh.lon, .geoid = has_geoid ? &geoid : nullptr};
		if (mh_transformer_with_transformation(t, &b, e, el) != 0) {
			mh_transformer_free(t);
			return -2;
		}
		double ecart;
		if (mh_transformer_ecart(t, &ecart))
			mh_info("relais %s : grille du 1023, écart crête à crête de −N %.3f m (%s)", rl->target, ecart,
				ecart > 0.02 ? "à vérifier" : "ok");
	}
	return 0;
}

/* Référence en vigueur que le relais ne peut pas diffuser (repère au sol sans hauteur sûre) : statut,
 * et alerte « transform:<cible> », close dès que la référence redevient diffusable. */
static void signaler_refus(relay *rl, const char *raison, const char *suite)
{
	snprintf(rl->refus, sizeof rl->refus, "%s", raison);
	char key[600], msg[700];
	snprintf(key, sizeof key, "transform:%s", rl->target);
	snprintf(msg, sizeof msg, "position de référence non diffusée : %s ; %s", raison, suite);
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db)
		return;
	if (mh_alert_raise_mp(db, key, "warning", "relais", rl->target, msg))
		mh_warn("relais %s : %s", rl->target, msg);
	mh_db_release(pool, db);
}

static void clore_refus(relay *rl)
{
	if (!*rl->refus)
		return;
	*rl->refus = '\0';
	char key[600];
	snprintf(key, sizeof key, "transform:%s", rl->target);
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db)
		return;
	(void)mh_alert_resolve(db, key);
	mh_db_release(pool, db);
}

/* Alertes « transform:<cible> » d'un relais supprimé ou désactivé : plus rien ne les fermerait. À appeler
 * une fois les relais retirés arrêtés. */
static void clore_orphelines(void)
{
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db)
		return;
	PGresult *r = mh_q(db, SQL_TRANSFORM_ALERTES_ORPHELINES, 0, nullptr, nullptr);
	for (int i = 0; mh_db_ok(r) && i < PQntuples(r); i++)
		(void)mh_alert_resolve(db, PQgetvalue(r, i, 0));
	PQclear(r);
	mh_db_release(pool, db);
}

/* Relecture de la référence pendant que le relais tourne (écart voulu, voir l'en-tête). */
enum { REF_RELECTURE_MS = 5000 };

static void follow_reference(relay *rl, const mh_rules *rules, mh_transformer *t, reference *used)
{
	reference nw;
	read_reference(rl->source, &nw);
	if (!nw.has_ref)
		return; /* référence retirée : la position en service reste (comme avant la relecture) */
	bool same = used->has_ref && !memcmp(nw.ref, used->ref, sizeof nw.ref) && nw.frame_null == used->frame_null &&
		    (nw.frame_null || !strcmp(nw.frame, used->frame)) && nw.diffusable == used->diffusable &&
		    !memcmp(nw.ant.pos, used->ant.pos, sizeof nw.ant.pos) && nw.ant.ramenee == used->ant.ramenee &&
		    !strcmp(nw.refus, used->refus);
	if (same)
		return;
	if (rules->from_reference && !nw.diffusable) {
		signaler_refus(rl, nw.refus, "la dernière position valable reste diffusée");
		statusf(rl->id, "actif — dernière position valable gardée : %s", nw.refus);
		*used = nw; /* dit une fois ; relu au prochain changement */
		return;
	}
	mh_transformer t2;
	char e[1024] = "";
	int rc = build_transformer(rl, rules, &nw, &t2, e, sizeof e);
	if (rc != 0) {
		mh_warn("relais %s : nouvelle position de référence (%.4f, %.4f, %.4f) non appliquée : %s ; "
			"l'ancienne reste diffusée",
			rl->target, nw.ref[0], nw.ref[1], nw.ref[2], rc == -2 ? e : "mémoire");
		*used = nw; /* pas de nouvel essai à chaque tour pour la même valeur */
		return;
	}
	t2.passed = t->passed;
	t2.dropped = t->dropped;
	t2.rewritten = t->rewritten;
	t2.transfo_sent = t->transfo_sent;
	mh_transformer_free(t);
	*t = t2;
	*used = nw;
	clore_refus(rl);
	mh_info("relais %s : nouvelle position de référence appliquée sans coupure (%.4f, %.4f, %.4f)", rl->target,
		nw.ref[0], nw.ref[1], nw.ref[2]);
}

/* run() : rend toujours une erreur (le Rust ne sort de sa boucle que sur erreur). */
static void run(relay *rl, const mh_rules *rules, reference *used, mh_transformer *t, char *err, size_t el)
{
	endpoint se;
	mh_ntrip *in = nullptr, *out = nullptr;
	gc_framer fr;
	gc_framer_init(&fr);
	mh_buf ob;
	mh_buf_init(&ob, 0);
	uint8_t *buf = malloc(16 * 1024);
	if (!buf) {
		snprintf(err, el, "mémoire");
		goto done;
	}
	if (endpoint_for(rl->source, &se, err, el) != 0)
		goto done;
	mh_ntrip_ep src = {.host = se.host, .port = se.port, .user = se.auth ? se.user : nullptr,
			   .password = se.auth ? se.password : nullptr, .agent = agent, .cancel = &rl->cancel};
	in = mh_ntrip_connect(&src, rl->source, err, el);
	mh_wipe(se.password, sizeof se.password);
	if (!in)
		goto done;
	mh_ntrip_ep dst = {.host = cfg.caster_host, .port = cfg.caster_port, .user = "hub", .password = rl->password,
			   .agent = agent, .cancel = &rl->cancel};
	out = mh_ntrip_source_connect(&dst, rl->target, err, el);
	if (!out)
		goto done;
	status(rl->id, "actif");
	{
		char key[600];
		snprintf(key, sizeof key, "transform:%s", rl->target);
		mh_db *db = mh_db_acquire(pool, 10000);
		if (db) {
			if (mh_alert_resolve(db, key)) {
				/* alerte close */
			}
			mh_db_release(pool, db);
		}
	}
	int64_t last_status = now_unix_ms();
	int64_t silent = cfg.silent_after_s < 10 ? 10 : cfg.silent_after_s;
	bool follow = rules->from_reference || rules->has_ct;
	int64_t next_ref = mono_ms() + REF_RELECTURE_MS;
	for (;;) {
		if (follow && mono_ms() >= next_ref) {
			next_ref = mono_ms() + REF_RELECTURE_MS;
			follow_reference(rl, rules, t, used);
		}
		size_t n = 0;
		int r = mh_ntrip_read(in, buf, 16 * 1024, mono_ms() + silent * 1000, &n, err, el);
		if (stopped(rl)) {
			snprintf(err, el, "annulé");
			goto done;
		}
		if (r == 2) {
			snprintf(err, el, "source muette");
			goto done;
		}
		if (r < 0)
			goto done;
		if (r == 0) {
			snprintf(err, el, "fin du flux source");
			goto done;
		}
		if (gc_framer_push(&fr, buf, n) != GC_OK) {
			snprintf(err, el, "mémoire");
			goto done;
		}
		int64_t now = now_unix_ms();
		mh_buf_reset(&ob);
		gc_frame f;
		while (gc_framer_next_frame(&fr, &f) == GC_OK)
			(void)mh_transformer_apply(t, f.raw, f.len, now, &ob);
		char te[512];
		if (mh_transformer_frames(t, now, &ob, te, sizeof te) != 0)
			/* Paramètres hors des champs RTCM : signalé, le flux continue sans eux. */
			mh_warn("relais %s : transformation RTCM : %s", rl->target, te);
		if (mh_buf_failed(&ob)) {
			snprintf(err, el, "mémoire");
			goto done;
		}
		if (ob.len && mh_ntrip_source_send(out, (const uint8_t *)ob.data, ob.len, err, el) != 0)
			goto done;
		if (now - last_status > 60000) {
			last_status = now;
			statusf(rl->id,
				"actif — %" PRIu64 " trames relayées, %" PRIu64 " filtrées, %" PRIu64 " réécrites, %" PRIu64
				" jeux de transformation%s%s",
				t->passed, t->dropped, t->rewritten, t->transfo_sent,
				*rl->refus ? " ; dernière position valable gardée : " : "", rl->refus);
		}
	}
done:
	mh_ntrip_close(in);
	mh_ntrip_close(out);
	gc_framer_free(&fr);
	mh_buf_free(&ob);
	free(buf);
}

/* relay() du Rust. */
static void *relay_main(void *arg)
{
	relay *rl = arg;
	mh_rules rules;
	mh_buf perr;
	mh_buf_init(&perr, 0);
	if (mh_rules_parse(rl->rules_text, strlen(rl->rules_text), &rules, &perr) != 0) {
		if (!stopped(rl))
			statusf(rl->id, "règles invalides : %.*s", (int)perr.len, perr.data ? perr.data : "");
		mh_buf_free(&perr);
		rl->done = true;
		return nullptr;
	}
	mh_buf_free(&perr);
	char key[600];
	snprintf(key, sizeof key, "transform:%s", rl->target);
	int64_t backoff = 2000;
	while (!stopped(rl)) {
		reference rf;
		read_reference(rl->source, &rf);
		bool needs_reference = rules.from_reference || rules.has_ct;
		if (needs_reference && !rf.has_ref) {
			status(rl->id, "en attente : la base source n'a pas encore de position de référence");
			if (!pause_ms(rl, 15000))
				break;
			continue;
		}
		if (rules.from_reference && !rf.diffusable) {
			statusf(rl->id, "en attente : %s", rf.refus);
			signaler_refus(rl, rf.refus, "le relais attend");
			if (!pause_ms(rl, 15000))
				break;
			continue;
		}
		*rl->refus = '\0'; /* alerte close par run(), une fois le relais en marche */
		mh_transformer t;
		char e[1024];
		int brc = build_transformer(rl, &rules, &rf, &t, e, sizeof e);
		if (brc == -1) {
			if (!pause_ms(rl, 15000))
				break;
			continue;
		}
		if (brc == -2) {
			statusf(rl->id, "transformation RTCM impossible : %s", e);
			if (!pause_ms(rl, 60000))
				break;
			continue;
		}
		char err[2048] = "";
		run(rl, &rules, &rf, &t, err, sizeof err);
		mh_transformer_free(&t);
		if (stopped(rl))
			break;
		mh_warn("relais %s : %s", rl->target, err);
		statusf(rl->id, "erreur : %s", err);
		mh_db *db = mh_db_acquire(pool, 10000);
		if (db) {
			char msg[2200];
			snprintf(msg, sizeof msg, "relais interrompu : %s", err);
			if (mh_alert_raise_mp(db, key, "warning", "relais", rl->target, msg)) {
				/* alerte nouvelle */
			}
			mh_db_release(pool, db);
		}
		if (!pause_ms(rl, jitter(backoff)))
			break;
		backoff = backoff * 2 > 60000 ? 60000 : backoff * 2;
	}
	mh_rules_free(&rules);
	rl->done = true;
	return nullptr;
}

static void relay_free(relay *r)
{
	if (r->password)
		mh_wipe(r->password, strlen(r->password));
	free(r->source);
	free(r->target);
	free(r->password);
	free(r->rules_text);
	json_decref(r->rules_v);
	free(r);
}

static void relay_stop(relay *r)
{
	r->cancel = true;
	pthread_join(r->th, nullptr);
	relay_free(r);
}

static void on_signal(int s)
{
	(void)s;
	stop_all = true;
}

/* geoid_grid() */
static void load_geoid(void)
{
	const char *path = getenv("RTCM_TRANSFO_GEOIDE");
	if (!path)
		return;
	ge_string e = {0};
	if (ge_grille_charger(path, &geoid, &e) == GC_OK) {
		has_geoid = true;
		mh_info("grille du géoïde %s chargée", path);
	} else {
		mh_warn("grille du géoïde %s illisible : %.*s", path, (int)e.len, e.s ? e.s : "");
	}
	ge_string_free(&e);
}

static bool same_rule(const relay *r, const PGresult *res, int i)
{
	if (strcmp(r->source, PQgetvalue(res, i, 1)) || strcmp(r->target, PQgetvalue(res, i, 2)) ||
	    strcmp(r->password, PQgetvalue(res, i, 4)))
		return false;
	const char *t = PQgetvalue(res, i, 3);
	json_t *v = mh_json_parse_serde(t, strlen(t));
	bool eq = v && r->rules_v && json_equal(v, r->rules_v);
	json_decref(v);
	return eq;
}

static relay *relay_new(const PGresult *res, int i)
{
	relay *r = calloc(1, sizeof *r);
	if (!r)
		return nullptr;
	r->id = strtoll(PQgetvalue(res, i, 0), nullptr, 10);
	r->source = strdup(PQgetvalue(res, i, 1));
	r->target = strdup(PQgetvalue(res, i, 2));
	r->rules_text = strdup(PQgetvalue(res, i, 3));
	r->password = strdup(PQgetvalue(res, i, 4));
	if (!r->source || !r->target || !r->rules_text || !r->password) {
		relay_free(r);
		return nullptr;
	}
	r->rules_v = mh_json_parse_serde(r->rules_text, strlen(r->rules_text));
	return r;
}

int main(void)
{
	if (!setlocale(LC_CTYPE, "C.UTF-8"))
		setlocale(LC_CTYPE, "");
	/* Le Rust ignore SIGPIPE : une écriture vers un caster qui a fermé rend EPIPE. */
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	mh_log_init();
	char err[512] = "";
	if (mh_config_from_env(&cfg, err, sizeof err) != 0) {
		fprintf(stderr, "Error: %s\n", err);
		return 1;
	}
	snprintf(agent, sizeof agent, "NTRIP RtkcHub-internal/%s", MH_VERSION);
	pool = mh_db_pool_open(cfg.database_url, 3);
	if (!pool) {
		fprintf(stderr, "Error: base de données injoignable après 30 tentatives\n");
		mh_config_free(&cfg);
		return 1;
	}
	mh_journal_set_reporter("gnss-transform");
	if (mh_journal_start(cfg.database_url) != 0)
		mh_warn("journal des avertissements en base non lancé");
	/* Attente de la table (migrations faites par le back-office). */
	for (;;) {
		mh_db *db = mh_db_acquire(pool, 10000);
		bool ok = false;
		if (db) {
			PGresult *r = mh_q(db, SQL_TRANSFORM_READY, 0, nullptr, nullptr);
			ok = mh_db_ok(r);
			PQclear(r);
			mh_db_release(pool, db);
		}
		if (ok || !pause_ms(nullptr, 5000))
			break;
	}
	load_geoid();
	relay *tasks = nullptr;
	int64_t next = mono_ms();
	while (!stop_all) {
		if (!pause_ms(nullptr, next - mono_ms()))
			break;
		next += 15000;
		mh_db *db = mh_db_acquire(pool, 10000);
		PGresult *res = db ? mh_q(db, SQL_TRANSFORM_RULES, 0, nullptr, nullptr) : nullptr;
		if (db)
			mh_db_release(pool, db);
		if (!mh_db_ok(res)) {
			mh_warn("lecture des règles : %s",
				res && PQresultErrorField(res, PG_DIAG_MESSAGE_PRIMARY)
					? PQresultErrorField(res, PG_DIAG_MESSAGE_PRIMARY)
					: "base injoignable");
			PQclear(res);
			continue;
		}
		int nw = PQntuples(res);
		/* tasks.retain : garder un relais dont la règle est la même et qui tourne encore */
		relay **pp = &tasks;
		while (*pp) {
			relay *r = *pp;
			bool keep = false;
			for (int i = 0; i < nw && !keep; i++)
				if (strtoll(PQgetvalue(res, i, 0), nullptr, 10) == r->id)
					keep = same_rule(r, res, i) && !r->done;
			if (keep) {
				pp = &r->next;
			} else {
				*pp = r->next;
				relay_stop(r);
			}
		}
		clore_orphelines();
		for (int i = 0; i < nw; i++) {
			int64_t id = strtoll(PQgetvalue(res, i, 0), nullptr, 10);
			bool have = false;
			for (relay *r = tasks; r && !have; r = r->next)
				have = r->id == id;
			if (have)
				continue;
			relay *r = relay_new(res, i);
			if (!r)
				continue;
			mh_info("relais %s → %s", r->source, r->target);
			if (pthread_create(&r->th, nullptr, relay_main, r) != 0) {
				relay_free(r);
				continue;
			}
			r->next = tasks;
			tasks = r;
		}
		PQclear(res);
	}
	while (tasks) {
		relay *r = tasks;
		tasks = r->next;
		relay_stop(r);
	}
	if (has_geoid)
		ge_grille_free(&geoid);
	mh_journal_stop();
	mh_db_pool_close(pool);
	mh_config_free(&cfg);
	return 0;
}
