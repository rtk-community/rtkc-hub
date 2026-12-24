/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Passerelle WebSocket des rovers : session d'un rover dans le fil réseau (voir rover_ws.h).
 *
 * Correspondance avec `session` du Rust (api/rover_ws.rs) :
 *   - avant la boucle principale, le Rust ne lit pas le WebSocket (sauf l'attente de la première
 *     GGA) : la lecture du rover est suspendue pendant la connexion au caster et la lecture de
 *     sa réponse ;
 *   - la boucle `select!` recrée à chaque tour l'attente de 30 s des données du caster : le tic
 *     de 5 s (premier tic immédiat, `tokio::time::interval`) la relance donc toujours, et
 *     « caster_silent » ne peut pas arriver. Le C fait de même (relance à chaque événement de la
 *     boucle) ; voir le défaut relevé dans docs/hub-c/suivi.md ;
 *   - fermeture : trame de fermeture (code, raison JSON), puis connexion lâchée ; une fermeture
 *     par le rover, une erreur de protocole ou un message de plus de 4 096 octets lâchent la
 *     connexion sans trame (« fermé par le rover »).
 */
#include "rover_ws.h"

#include <event2/buffer.h>
#include <inttypes.h>
#include <netdb.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <openssl/evp.h>

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_nmea.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "rover.h"
#include "rover_gw.h"
#include "rover_ws_base.h"
#include "text.h"
#include "ws.h"

#include "mh_common.h"

#define FIRST_GGA_WAIT_S 10
#define CONNECT_S 10
#define HEAD_S 15
#define IDLE_S 30
#define CHECK_S 5
/* Ligne d'en-tête du caster : le Rust (BufReader::read_line) n'a pas de limite ; le C coupe à
 * 64 Kio (« caster_unavailable »), voir les écarts de suivi.md. */
#define MAX_LINE ((size_t)64 * 1024)
/* Limite de tout ce qui attend l'envoi au rover, réponses aux PING et événements compris (seule la
 * trame de fermeture s'y ajoute). Un rover qui la fait dépasser ne lit plus : il est coupé. */
#define OUT_MAX ((size_t)256 * 1024)
/* Contre-pression (audit de décembre 2026, P-03) : au-delà, la lecture du caster est suspendue
 * jusqu'à ce que tout soit parti, comme le Rust qui attend chaque `ws.send(…)` avant de relire le
 * caster. Sous OUT_MAX, pour que le flux du caster ne fasse jamais couper un rover : une lecture
 * (8 Kio de trames, avec leurs en-têtes WebSocket) et des PONG tiennent dans la différence. */
#define OUT_PAUSE (OUT_MAX - (size_t)32 * 1024)
/* Des données attendent et rien ne part vers le rover pendant ce temps : il ne lit plus, sa place
 * est rendue (le Rust l'attendait sans limite). « Partir » : être pris par le noyau, qui a ses propres
 * tampons. Deux conséquences :
 *   - il ne redit « place libre » qu'une fois une bonne part de son tampon vidée : un rover qui lit
 *     sans arrêt, mais très lentement (quelques ko/s) un flux plus rapide que lui, peut être coupé ;
 *   - tant que ses tampons ne sont pas pleins, tout part : un rover qui ne lit pas un flux à très
 *     faible débit garde sa place longtemps. La mémoire reste bornée (OUT_MAX). */
#define WRITE_STALL_S 30

/* S_DEAD : fin décidée, la session est libérée par un événement différé (t_end) : une fonction
 * qui l'a provoquée peut encore lire l'état. */
typedef enum { S_START, S_GGA, S_CONNECT, S_HEAD, S_HEADERS, S_RUN, S_CLOSING, S_DEAD } rws_state;

/* Résolution du nom du caster hors du fil réseau (audit de décembre 2026, P-07) : getaddrinfo
 * dans un fil détaché, comme le Rust (TcpStream::connect résout dans un fil à part) ; le résultat
 * revient dans la boucle par `ev`. Une session finie avant la réponse se détache (`s` nul) : le
 * dernier des deux (fil ou session) libère la demande. */
struct rws_dns {
	struct mh_rws *s;
	struct event *ev;
	char *host;
	char port[8];
	struct addrinfo *ai;
	int err;
	bool done;
};

static pthread_mutex_t dns_mu = PTHREAD_MUTEX_INITIALIZER;

struct mh_rws {
	mh_app *app;
	struct event_base *base;
	struct bufferevent *cl, *cs;
	mh_rws_params *p;
	mh_ws_reader rd;
	rws_state st;
	struct event *t_gga, *t_conn, *t_head, *t_check, *t_idle, *t_linger, *t_end, *t_kick;
	char first_gga[124];
	size_t first_gga_len;
	char user[28];
	bool has_user;
	gc_framer fr;
	bool framer;
	double last_gga;
	bool has_cursor;
	int64_t cursor;
	mh_rwb_demande *lecture; /* lecture en base en cours (rover_ws_base.h), une à la fois */
	/* Lecture du caster suspendue (OUT_PAUSE atteint) : reprise quand le rover a tout reçu. */
	bool paused;
	struct rws_dns *dns; /* résolution en cours */
	/* Adresses du caster (getaddrinfo) et la suivante à essayer : TcpStream::connect du Rust les
	 * essaie dans l'ordre, sous le délai commun de connexion (t_conn). */
	struct addrinfo *ai;
	const struct addrinfo *ai_next;
	bool cs_used; /* s->cs a déjà servi à une tentative */
	void (*on_end)(void *);
	void *arg;
};

static double mono_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* ------------------------------------------------------------------ fin de session */

static void timer_off(struct event **e)
{
	if (*e) {
		event_free(*e);
		*e = nullptr;
	}
}

static void dns_free(struct rws_dns *d)
{
	if (d->ai)
		freeaddrinfo(d->ai);
	if (d->ev)
		event_free(d->ev);
	free(d->host);
	free(d);
}

/* La session n'attend plus la résolution : la demande est libérée ici si le fil a fini (son
 * événement, peut-être déjà actif, est retiré), sinon par le fil (sans l'événement). */
static void dns_detach(mh_rws *s)
{
	struct rws_dns *d = s->dns;
	if (!d)
		return;
	s->dns = nullptr;
	struct event *ev = nullptr;
	pthread_mutex_lock(&dns_mu);
	d->s = nullptr;
	bool done = d->done;
	if (!done) {
		/* Le fil ne touchera plus l'événement (il ne l'active que pour une session) : il est
		 * libéré ici, dans le fil réseau, tant que sa base existe (arrêt du hub). */
		ev = d->ev;
		d->ev = nullptr;
	}
	pthread_mutex_unlock(&dns_mu);
	if (ev)
		event_free(ev);
	if (done)
		dns_free(d);
}

static void lecture_off(mh_rws *s)
{
	if (s->lecture)
		mh_rwb_annuler(s->lecture);
	s->lecture = nullptr;
}

static void finish(mh_rws *s, const char *why)
{
	dns_detach(s);
	lecture_off(s);
	mh_debug("passerelle WebSocket %s : %s", s->p->mount, why);
	timer_off(&s->t_gga);
	timer_off(&s->t_conn);
	timer_off(&s->t_head);
	timer_off(&s->t_check);
	timer_off(&s->t_idle);
	timer_off(&s->t_linger);
	timer_off(&s->t_end);
	timer_off(&s->t_kick);
	if (s->cs)
		bufferevent_free(s->cs);
	if (s->cl)
		bufferevent_free(s->cl);
	if (s->ai)
		freeaddrinfo(s->ai);
	if (s->framer)
		gc_framer_free(&s->fr);
	mh_ws_reader_free(&s->rd);
	if (s->has_user)
		mh_gw_forget(s->user);
	mh_gw_release_session();
	void (*cb)(void *) = s->on_end;
	void *arg = s->arg;
	free(s->p);
	free(s);
	if (cb)
		cb(arg);
}

void mh_rws_abort(mh_rws *s)
{
	s->on_end = nullptr;
	finish(s, "arrêt du hub");
}

static void linger_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	finish(arg, "fermeture envoyée (délai)");
}

static void end_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	finish(arg, "fin");
}

/* Fin de session sans trame de fermeture (rover parti, fermé par le rover, mémoire) : tout est
 * arrêté tout de suite, la mémoire est rendue par t_end. */
static void die(mh_rws *s, const char *why)
{
	if (s->st == S_DEAD)
		return;
	mh_debug("passerelle WebSocket %s : %s", s->p->mount, why);
	s->st = S_DEAD;
	dns_detach(s);
	lecture_off(s);
	timer_off(&s->t_gga);
	timer_off(&s->t_conn);
	timer_off(&s->t_head);
	timer_off(&s->t_check);
	timer_off(&s->t_idle);
	timer_off(&s->t_linger);
	if (s->cs) {
		bufferevent_free(s->cs);
		s->cs = nullptr;
	}
	bufferevent_disable(s->cl, EV_READ | EV_WRITE);
	event_active(s->t_end, EV_TIMEOUT, 0);
}

/* close() du Rust : trame de fermeture {"code", "error"}, puis connexion lâchée une fois la
 * trame partie. */
static void ws_close(mh_rws *s, unsigned code, const char *reason, const char *message)
{
	if (s->cs) {
		bufferevent_free(s->cs);
		s->cs = nullptr;
	}
	timer_off(&s->t_gga);
	timer_off(&s->t_conn);
	timer_off(&s->t_head);
	timer_off(&s->t_check);
	timer_off(&s->t_idle);
	lecture_off(s);
	if (s->st == S_DEAD || s->st == S_CLOSING)
		return;
	json_t *v = json_pack("{s:s, s:s}", "code", reason, "error", message);
	mh_buf js, f;
	mh_buf_init(&js, 0);
	mh_buf_init(&f, 0);
	bool ok = v && mh_json_dump(v, &js) == 0 && !mh_buf_failed(&js);
	json_decref(v);
	if (ok) {
		mh_buf payload;
		mh_buf_init(&payload, 0);
		mh_buf_putc(&payload, (char)(code >> 8));
		mh_buf_putc(&payload, (char)(code & 0xff));
		mh_buf_put(&payload, js.data, js.len);
		mh_ws_frame(8, payload.data, payload.len, &f);
		ok = !mh_buf_failed(&payload) && !mh_buf_failed(&f) && bufferevent_write(s->cl, f.data, f.len) == 0;
		mh_buf_free(&payload);
	}
	mh_buf_free(&js);
	mh_buf_free(&f);
	if (!ok) {
		die(s, reason);
		return;
	}
	mh_debug("passerelle WebSocket %s : fermeture %u %s", s->p->mount, code, reason);
	s->st = S_CLOSING;
	bufferevent_disable(s->cl, EV_READ);
	struct timeval tv = {10, 0};
	s->t_linger = evtimer_new(s->base, linger_cb, s);
	if (!s->t_linger || evtimer_add(s->t_linger, &tv) != 0)
		die(s, reason);
}

/* ------------------------------------------------------------------ envoi au rover */

/* Ce qui attend l'envoi au rover. */
static size_t en_attente(const mh_rws *s)
{
	return evbuffer_get_length(bufferevent_get_output(s->cl));
}

/* Faux si le rover est parti, ou s'il ne lit plus (la trame ferait dépasser OUT_MAX). */
static bool send_frame(mh_rws *s, int op, const void *p, size_t n)
{
	mh_buf f;
	mh_buf_init(&f, 0);
	mh_ws_frame(op, p, n, &f);
	bool ok = !mh_buf_failed(&f) && f.len + en_attente(s) <= OUT_MAX &&
		  bufferevent_write(s->cl, f.data, f.len) == 0;
	mh_buf_free(&f);
	return ok;
}

/* ------------------------------------------------------------------ caster */

static void caster_read_cb(struct bufferevent *bev, void *arg);
static void caster_event_cb(struct bufferevent *bev, short what, void *arg);
static void client_read_cb(struct bufferevent *bev, void *arg);
static void start_run(mh_rws *s);

static void conn_timeout_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	ws_close(arg, 1011, "caster_unavailable", "caster injoignable");
}

static void head_timeout_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	ws_close(arg, 1011, "caster_unavailable", "pas de réponse du caster");
}

static void *dns_thread(void *arg)
{
	struct rws_dns *d = arg;
	struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM, .ai_protocol = IPPROTO_TCP};
	struct addrinfo *ai = nullptr;
	int err = getaddrinfo(d->host, d->port, &hints, &ai);
	pthread_mutex_lock(&dns_mu);
	d->ai = ai;
	d->err = err;
	d->done = true;
	bool orphan = d->s == nullptr;
	if (!orphan)
		event_active(d->ev, 0, 0);
	pthread_mutex_unlock(&dns_mu);
	if (orphan)
		dns_free(d);
	return nullptr;
}

/* Tentative sur l'adresse suivante de la liste (une bufferevent neuve pour chaque tentative
 * après la première) : vrai si une connexion est en cours, faux si plus aucune adresse ne reste. */
static bool connect_next(mh_rws *s)
{
	while (s->ai_next) {
		const struct addrinfo *a = s->ai_next;
		s->ai_next = a->ai_next;
		if (s->cs_used) {
			bufferevent_free(s->cs); /* ferme aussi la prise de la tentative précédente */
			s->cs = bufferevent_socket_new(s->base, -1, BEV_OPT_CLOSE_ON_FREE | BEV_OPT_DEFER_CALLBACKS);
			if (!s->cs)
				return false;
			bufferevent_setcb(s->cs, caster_read_cb, nullptr, caster_event_cb, s);
		}
		s->cs_used = true;
		if (bufferevent_socket_connect(s->cs, a->ai_addr, (int)a->ai_addrlen) == 0)
			return true;
	}
	return false;
}

/* Résultat de la résolution, dans le fil réseau : connexion aux adresses dans l'ordre (une seule,
 * comme bufferevent_socket_connect_hostname employé avant, échouait sur « localhost » quand ::1
 * vient avant 127.0.0.1 et que le caster n'écoute qu'en IPv4). */
static void dns_done_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	struct rws_dns *d = arg;
	mh_rws *s = d->s; /* non nul : une session détachée retire l'événement */
	s->dns = nullptr;
	bool ok = false;
	if (d->err == 0 && d->ai && s->st == S_CONNECT) {
		s->ai = d->ai; /* la session garde la liste */
		d->ai = nullptr;
		s->ai_next = s->ai;
		ok = connect_next(s);
	}
	dns_free(d);
	if (!ok && s->st == S_CONNECT)
		ws_close(s, 1011, "caster_unavailable", "caster injoignable");
}

static void connect_caster(mh_rws *s)
{
	s->st = S_CONNECT;
	bufferevent_disable(s->cl, EV_READ);
	const mh_config *cfg = &s->app->cfg;
	/* Rappels différés : la connexion (résolution comprise) peut échouer pendant l'appel. */
	s->cs = bufferevent_socket_new(s->base, -1, BEV_OPT_CLOSE_ON_FREE | BEV_OPT_DEFER_CALLBACKS);
	struct timeval tv = {CONNECT_S, 0};
	s->t_conn = evtimer_new(s->base, conn_timeout_cb, s);
	if (!s->cs || !s->t_conn || evtimer_add(s->t_conn, &tv) != 0) {
		ws_close(s, 1011, "caster_unavailable", "caster injoignable");
		return;
	}
	bufferevent_setcb(s->cs, caster_read_cb, nullptr, caster_event_cb, s);
	/* Résolution du nom hors du fil réseau (getaddrinfo) : voir rws_dns. */
	struct rws_dns *d = calloc(1, sizeof *d);
	if (d) {
		d->s = s;
		d->host = strdup(cfg->caster_host ? cfg->caster_host : "");
		snprintf(d->port, sizeof d->port, "%u", (unsigned)cfg->caster_port);
		d->ev = event_new(s->base, -1, 0, dns_done_cb, d);
	}
	pthread_attr_t at;
	bool lance = false;
	if (d && d->host && d->ev && pthread_attr_init(&at) == 0) {
		pthread_t th;
		lance = pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED) == 0 &&
			pthread_create(&th, &at, dns_thread, d) == 0;
		pthread_attr_destroy(&at);
	}
	if (!lance) {
		if (d)
			dns_free(d);
		ws_close(s, 1011, "caster_unavailable", "caster injoignable");
		return;
	}
	s->dns = d;
}

static void on_connected(mh_rws *s)
{
	timer_off(&s->t_conn);
	mh_buf req;
	mh_buf_init(&req, 0);
	mh_buf_putf(&req, "GET /%s HTTP/1.0\r\nUser-Agent: NTRIP RtkcHub-ws/%s\r\n", s->p->mount,
		    s->app->version ? s->app->version : "");
	if (s->has_user) {
		/* base64 STANDARD, avec bourrage. */
		char up[64], b[100];
		int l = snprintf(up, sizeof up, "%s:-", s->user);
		EVP_EncodeBlock((unsigned char *)b, (const unsigned char *)up, l);
		mh_buf_putf(&req, "Authorization: Basic %s\r\n", b);
	}
	mh_buf_puts(&req, "Accept: */*\r\n\r\n");
	mh_buf_put(&req, s->first_gga, s->first_gga_len);
	bool ok = !mh_buf_failed(&req) && bufferevent_write(s->cs, req.data, req.len) == 0;
	mh_buf_free(&req);
	if (!ok) {
		ws_close(s, 1011, "caster_unavailable", "caster injoignable");
		return;
	}
	s->st = S_HEAD;
	struct timeval tv = {HEAD_S, 0};
	s->t_head = evtimer_new(s->base, head_timeout_cb, s);
	if (!s->t_head || evtimer_add(s->t_head, &tv) != 0) {
		ws_close(s, 1011, "caster_unavailable", "pas de réponse du caster");
		return;
	}
	bufferevent_enable(s->cs, EV_READ | EV_WRITE);
}

/* Ligne d'état lue (read_line, UTF-8 valide, n > 0) : décision du Rust. */
static void on_status(mh_rws *s, const char *line, size_t n)
{
	timer_off(&s->t_head);
	switch (mh_rws_status(line, n)) {
	case MH_RWS_UNKNOWN_MOUNT:
		ws_close(s, 4404, "mountpoint_unknown", "point de montage inconnu ou inactif");
		break;
	case MH_RWS_UNAUTHORIZED:
		ws_close(s, 4401, "unauthorized", "accès refusé par le caster");
		break;
	case MH_RWS_REFUSED:
		ws_close(s, 1011, "caster_refused", "réponse inattendue du caster");
		break;
	case MH_RWS_HTTP:
		s->st = S_HEADERS;
		break;
	case MH_RWS_ICY:
		start_run(s);
		break;
	}
}

/* Lignes de la réponse du caster (ligne d'état, puis en-têtes HTTP). `eof` : le caster a fermé
 * (ou erreur) ; les octets restants forment la dernière ligne, comme read_line. */
static void caster_lines(mh_rws *s, bool eof)
{
	struct evbuffer *in = bufferevent_get_input(s->cs);
	while (s->st == S_HEAD || s->st == S_HEADERS) {
		size_t len = evbuffer_get_length(in);
		struct evbuffer_ptr e = evbuffer_search(in, "\n", 1, nullptr);
		size_t take;
		if (e.pos >= 0)
			take = (size_t)e.pos + 1;
		else if (len >= MAX_LINE)
			take = 0;
		else if (eof)
			take = len;
		else
			return;
		bool head = s->st == S_HEAD;
		if (take == 0 || take > MAX_LINE) {
			ws_close(s, 1011, "caster_unavailable", head ? "pas de réponse du caster" : "en-têtes incomplets");
			return;
		}
		const char *line = (const char *)evbuffer_pullup(in, (ev_ssize_t)take);
		if (!line || !mh_utf8_valid(line, take)) {
			ws_close(s, 1011, "caster_unavailable", head ? "pas de réponse du caster" : "en-têtes incomplets");
			return;
		}
		char *copy = malloc(take + 1);
		if (!copy) {
			ws_close(s, 1011, "caster_unavailable", "pas de réponse du caster");
			return;
		}
		memcpy(copy, line, take);
		evbuffer_drain(in, take);
		if (head) {
			on_status(s, copy, take);
		} else {
			size_t a, l;
			mh_trim_unicode(copy, take, &a, &l);
			if (l == 0)
				start_run(s);
		}
		free(copy);
	}
}

/* Données du caster dans la boucle : tramage, une trame RTCM par message binaire. */
static void relay(mh_rws *s)
{
	if (s->st != S_RUN)
		return;
	struct evbuffer *in = bufferevent_get_input(s->cs);
	unsigned char buf[8192];
	for (;;) {
		if (en_attente(s) > OUT_PAUSE) {
			/* Le Rust, bloqué dans l'envoi, ne lit plus le caster et ne compte plus les 30 s
			 * de silence : idem ici jusqu'à ce que le rover ait tout reçu (client_write_cb). */
			s->paused = true;
			bufferevent_disable(s->cs, EV_READ);
			evtimer_del(s->t_idle);
			return;
		}
		int n = evbuffer_remove(in, buf, sizeof buf);
		if (n <= 0)
			return;
		if (gc_framer_push(&s->fr, buf, (size_t)n) != GC_OK) {
			die(s, "mémoire");
			return;
		}
		gc_frame f;
		while (gc_framer_next_frame(&s->fr, &f) == GC_OK)
			if (!send_frame(s, 2, f.raw, f.len)) {
				die(s, "rover parti ou qui ne lit plus");
				return;
			}
	}
}

static void idle_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	ws_close(arg, 1011, "caster_silent", "aucune donnée du caster depuis 30 s");
}

/* Nouveau tour de la boucle select! : l'attente de 30 s repart. */
static void loop_turn(mh_rws *s)
{
	if (s->st != S_RUN || !s->t_idle || s->paused)
		return;
	struct timeval tv = {IDLE_S, 0};
	evtimer_add(s->t_idle, &tv);
}

static void caster_read_cb(struct bufferevent *bev, void *arg)
{
	(void)bev;
	mh_rws *s = arg;
	if (s->st == S_HEAD || s->st == S_HEADERS)
		caster_lines(s, false);
	if (s->st == S_RUN) {
		loop_turn(s);
		relay(s);
	}
}

static void caster_event_cb(struct bufferevent *bev, short what, void *arg)
{
	(void)bev;
	mh_rws *s = arg;
	if (what & BEV_EVENT_CONNECTED) {
		if (s->st == S_CONNECT)
			on_connected(s);
		return;
	}
	if (!(what & (BEV_EVENT_EOF | BEV_EVENT_ERROR)))
		return;
	switch (s->st) {
	case S_CONNECT:
		/* adresse refusée : la suivante, sous le même délai t_conn */
		if (!(what & BEV_EVENT_ERROR) || !connect_next(s))
			ws_close(s, 1011, "caster_unavailable", "caster injoignable");
		break;
	case S_HEAD:
	case S_HEADERS:
		if (what & BEV_EVENT_ERROR) {
			ws_close(s, 1011, "caster_unavailable",
				 s->st == S_HEAD ? "pas de réponse du caster" : "en-têtes incomplets");
			break;
		}
		caster_lines(s, true);
		if (s->st == S_HEAD || s->st == S_HEADERS)
			ws_close(s, 1011, "caster_unavailable",
				 s->st == S_HEAD ? "pas de réponse du caster" : "en-têtes incomplets");
		else if (s->st == S_RUN)
			ws_close(s, 1011, "caster_closed", "le caster a fermé le flux");
		break;
	case S_RUN:
		relay(s);
		/* En pause, il reste des trames à relayer : la fin du flux sera revue à la reprise de
		 * la lecture (libevent la signale de nouveau), après elles, comme le Rust. */
		if (s->st == S_RUN && !s->paused)
			ws_close(s, 1011, "caster_closed", "le caster a fermé le flux");
		break;
	default:
		break;
	}
}

/* ------------------------------------------------------------------ boucle principale */

/* Événements lus, dans le fil réseau : une trame de texte chacun. Ce qui ne tient pas dans la file
 * du rover reste après le curseur, relu au tic suivant. */
static void envoyer_evenements(mh_rws *s, const json_t *events)
{
	size_t i;
	json_t *ev;
	json_array_foreach(events, i, ev) {
		json_t *w = json_pack("{s:O}", "event", ev);
		mh_buf t;
		mh_buf_init(&t, 0);
		bool ok = w && mh_json_dump(w, &t) == 0 && !mh_buf_failed(&t);
		json_decref(w);
		bool plein = ok && en_attente(s) > 0 && en_attente(s) + t.len > OUT_PAUSE;
		ok = ok && (plein || send_frame(s, 1, t.data, t.len));
		mh_buf_free(&t);
		if (!ok) {
			die(s, "rover parti ou qui ne lit plus");
			return;
		}
		if (plein)
			return;
		json_t *seq = json_object_get(ev, "seq");
		if (json_is_integer(seq))
			s->cursor = json_integer_value(seq);
	}
}

static void lecture_cb(void *arg, const mh_rwb_reponse *r)
{
	mh_rws *s = arg;
	s->lecture = nullptr;
	if (!r->ok || s->st != S_RUN)
		return;
	if (r->sorte == MH_RWB_CURSEUR) {
		s->cursor = r->curseur;
		s->has_cursor = true;
	} else {
		envoyer_evenements(s, r->evenements);
	}
}

static void lire_en_base(mh_rws *s)
{
	s->lecture = mh_rwb_demander(s->app->cfg.database_url, s->base, s->p->device,
				     s->has_cursor ? MH_RWB_EVENEMENTS : MH_RWB_CURSEUR, s->cursor, lecture_cb, s);
}

static void check_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	mh_rws *s = arg;
	/* Tic suivant dans 5 s (tokio::time::interval). */
	struct timeval five = {CHECK_S, 0};
	if (evtimer_add(s->t_check, &five) != 0) {
		die(s, "mémoire");
		return;
	}
	loop_turn(s);
	if (s->p->device[0] && mh_gw_device_revoked(s->p->device)) {
		ws_close(s, 4401, "token_revoked", "appareil révoqué");
		return;
	}
	/* Réponse encore attendue (base lente), ou rover qui n'a pas tout reçu : au tic suivant. Un
	 * curseur que la base n'a pas rendu au début est redemandé (le Rust s'en passait jusqu'à la fin
	 * de la session : plus aucun événement). */
	if (s->p->device[0] && !s->lecture && !s->paused)
		lire_en_base(s);
}

static void start_run(mh_rws *s)
{
	s->st = S_RUN;
	gc_framer_init(&s->fr);
	s->framer = true;
	s->last_gga = mono_s();
	s->t_check = evtimer_new(s->base, check_cb, s);
	s->t_idle = evtimer_new(s->base, idle_cb, s);
	/* Premier tic immédiat (tokio::time::interval), puis toutes les 5 s. Pour un appareil, il
	 * demande le curseur des événements. */
	struct timeval zero = {0, 0};
	if (!s->t_check || !s->t_idle || evtimer_add(s->t_check, &zero) != 0) {
		die(s, "mémoire");
		return;
	}
	loop_turn(s);
	bufferevent_enable(s->cl, EV_READ);
	/* Octets du caster déjà reçus après les en-têtes, et messages du rover en attente. */
	if (evbuffer_get_length(bufferevent_get_input(s->cs)) > 0)
		relay(s);
	if (s->st == S_RUN && evbuffer_get_length(bufferevent_get_input(s->cl)) > 0)
		client_read_cb(s->cl, s);
}

/* ------------------------------------------------------------------ rover */

static void gga_timeout_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	ws_close(arg, 1008, "gga_required", "NEAR et VBS demandent une GGA dans les 10 s");
}

/* Un message complet du rover (`kind`, charge dans s->rd.msg). Rend faux si la session est
 * finie ou change d'état. */
static bool on_message(mh_rws *s, mh_ws_kind kind, const unsigned char *ping, size_t pl)
{
	if (kind == MH_WS_PING) {
		if (!send_frame(s, 10, ping, pl)) {
			die(s, "rover parti ou qui ne lit plus");
			return false;
		}
		return true;
	}
	if (kind == MH_WS_NONE)
		return true;
	if (kind == MH_WS_CLOSE) {
		die(s, "fermé par le rover");
		return false;
	}
	if (s->st == S_GGA) {
		if (kind == MH_WS_BINARY) {
			ws_close(s, 1008, "invalid_message", "message binaire refusé");
			return false;
		}
		if (!mh_rws_accept_gga(s->rd.msg.data, s->rd.msg.len, s->first_gga, &s->first_gga_len)) {
			ws_close(s, 1008, "invalid_message", "GGA invalide");
			return false;
		}
		timer_off(&s->t_gga);
		connect_caster(s);
		return false;
	}
	/* S_RUN */
	loop_turn(s);
	if (kind == MH_WS_BINARY) {
		ws_close(s, 1008, "invalid_message", "message binaire refusé");
		return false;
	}
	char g[124];
	size_t gl;
	if (!mh_rws_accept_gga(s->rd.msg.data, s->rd.msg.len, g, &gl)) {
		ws_close(s, 1008, "invalid_message", "seules les phrases GGA sont acceptées");
		return false;
	}
	/* Au plus une GGA par seconde vers le caster (R11) ; les autres sont ignorées. */
	double now = mono_s();
	if (now - s->last_gga >= 1.0) {
		s->last_gga = now;
		if (bufferevent_write(s->cs, g, gl) != 0) {
			ws_close(s, 1011, "caster_closed", "le caster a fermé le flux");
			return false;
		}
	}
	return true;
}

static void client_read_cb(struct bufferevent *bev, void *arg)
{
	(void)bev;
	mh_rws *s = arg;
	struct evbuffer *in = bufferevent_get_input(s->cl);
	while (s->st == S_GGA || s->st == S_RUN) {
		size_t len = evbuffer_get_length(in);
		if (len == 0)
			return;
		size_t look = len < MH_WS_MAX + 14 ? len : MH_WS_MAX + 14;
		const unsigned char *d = evbuffer_pullup(in, (ev_ssize_t)look);
		if (!d) {
			die(s, "mémoire");
			return;
		}
		mh_ws_kind k;
		unsigned char ping[125];
		size_t pl;
		long r = mh_ws_read(&s->rd, d, look, &k, ping, &pl);
		if (r < 0 || (r == 0 && look >= MH_WS_MAX + 14)) {
			die(s, "fermé par le rover (erreur de protocole)");
			return;
		}
		if (r == 0)
			return;
		evbuffer_drain(in, (size_t)r);
		if (!on_message(s, k, ping, pl))
			return;
	}
}

static void client_write_cb(struct bufferevent *bev, void *arg)
{
	mh_rws *s = arg;
	if (s->st == S_CLOSING && evbuffer_get_length(bufferevent_get_output(bev)) == 0)
		die(s, "fermeture envoyée");
	/* Tout est parti (rappel à tampon vide) : reprise de la lecture du caster, nouveau tour de
	 * boucle, puis ce qui attendait déjà dans le tampon d'entrée. */
	if (s->paused && s->st == S_RUN && evbuffer_get_length(bufferevent_get_output(bev)) == 0) {
		s->paused = false;
		bufferevent_enable(s->cs, EV_READ);
		loop_turn(s);
		relay(s);
	}
}

static void client_event_cb(struct bufferevent *bev, short what, void *arg)
{
	(void)bev;
	mh_rws *s = arg;
	if (!(what & (BEV_EVENT_EOF | BEV_EVENT_ERROR | BEV_EVENT_TIMEOUT)))
		return;
	/* Le Rust ne voit la fin du rover qu'en lisant le WebSocket (attente de la GGA, boucle) ;
	 * avant, sa connexion au caster va jusqu'au bout. Le C coupe tout de suite : rien ne
	 * peut plus être relayé à ce rover. */
	die(s, what & BEV_EVENT_TIMEOUT ? "le rover ne lit plus (délai)" : "fermé par le rover");
}

/* Premiers pas, différés : la session est rangée par le serveur avant tout rappel. */
static void kick_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	mh_rws *s = arg;
	if (s->p->needs_gga) {
		s->st = S_GGA;
		struct timeval tv = {FIRST_GGA_WAIT_S, 0};
		s->t_gga = evtimer_new(s->base, gga_timeout_cb, s);
		if (!s->t_gga || evtimer_add(s->t_gga, &tv) != 0) {
			die(s, "mémoire");
			return;
		}
		bufferevent_enable(s->cl, EV_READ);
		if (evbuffer_get_length(bufferevent_get_input(s->cl)) > 0)
			client_read_cb(s->cl, s);
	} else {
		connect_caster(s);
	}
}

mh_rws *mh_rws_start(mh_app *app, struct event_base *base, struct bufferevent *client, mh_rws_params *p,
		     void (*on_end)(void *arg), void *arg)
{
	mh_rws *s = calloc(1, sizeof *s);
	if (!s) {
		bufferevent_free(client);
		free(p);
		mh_gw_release_session();
		return nullptr;
	}
	s->app = app;
	s->base = base;
	s->cl = client;
	s->p = p;
	s->st = S_START;
	s->on_end = on_end;
	s->arg = arg;
	mh_ws_reader_init_max(&s->rd, MH_RWS_MAX_MESSAGE);
	s->t_end = evtimer_new(base, end_cb, s);
	s->t_kick = evtimer_new(base, kick_cb, s);
	bool ok = s->t_end && s->t_kick;
	/* Session d'un appareil : nom NTRIP à usage unique, rattaché en mémoire à l'appareil. */
	if (ok && p->device[0]) {
		ok = mh_gw_user_for(p->device, s->user);
		s->has_user = ok;
	}
	struct timeval zero = {0, 0};
	if (!ok || evtimer_add(s->t_kick, &zero) != 0) {
		s->on_end = nullptr;
		finish(s, "mémoire");
		return nullptr;
	}
	bufferevent_setcb(client, client_read_cb, client_write_cb, client_event_cb, s);
	/* Délai d'écriture seulement : il ne court que si des données attendent. */
	struct timeval bloque = {WRITE_STALL_S, 0};
	bufferevent_set_timeouts(client, nullptr, &bloque);
	bufferevent_disable(client, EV_READ);
	bufferevent_enable(client, EV_WRITE);
	return s;
}
