/*
 * Serveur : libevent 2.1 (comme le caster), OpenSSL 3, fils de travail pthreads.
 *
 * Fil réseau : accepte, lit la tête (http.c), applique la garde et la limite du corps (router.c),
 * lit le corps, puis confie la requête à un fil de travail. Le fil de travail exécute la route,
 * sérialise la réponse et la rend au fil réseau par une file protégée et event_active.
 * Une connexion ne traite qu'une requête à la fois (les requêtes enchaînées attendent).
 *
 * Corps d'une requête (audit de décembre 2026, H-01 à H-03) : jamais plus que la limite de la
 * route n'est gardé en mémoire ; un corps en morceaux est décodé au fil de l'eau (jamais relu
 * depuis le début) ; sur une route de dépôt volumineux, le gestionnaire vérifie d'abord le compte
 * (premier passage, sans corps) et le corps n'est lu qu'ensuite.
 *
 * Propriété : une connexion (struct conn) appartient au fil réseau ; un travail (struct job) au
 * fil de travail tant qu'il est dans la file, puis de nouveau au fil réseau. Une connexion fermée
 * pendant qu'un travail est en cours est marquée « morte » et libérée au retour du travail.
 */
#include "api_gzip.h"
#include "csp.h"
#include "server.h"
#include "tls.h"

#include <arpa/inet.h>
#include <errno.h>
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/bufferevent_ssl.h>
#include <event2/event.h>
#include <event2/listener.h>
#include <event2/thread.h>
#include <netdb.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>

#include "comptes.h"
#include "fond.h"
#include "garde.h"
#include "log.h"
#include "places.h"
#include "quotas.h"
#include "routes.h"
#include "routes_bases.h"
#include "routes_register.h"
#include "db.h"
#include "json.h"
#include "ws.h"
#include "rover_gw.h"
#include "rover_ws.h"
#include "rover_ws_base.h"

#include "mh_common.h"

#define IDLE_TIMEOUT_S 300  /* connexion inactive fermée (hyper n'en a pas ; borne mémoire) */
#define PREMIERE_S 15       /* port public des Stations : négociation et tête de la première requête */
#define LISTEN_DELAY_S 5    /* réouverture de l'écoute des événements : connexion, puis chaque requête */

struct server;

/* Causes de refus d'une place (admettre). */
typedef enum { REFUS_HUB, REFUS_STATIONS, REFUS_ADRESSE, SANS_REFUS } refus_place;

/* ST_RWS : passerelle WebSocket des rovers (rover_ws.c), qui a pris la connexion. */
/* ST_WAIT : lecture longue en attente de son rappel (aucun fil de travail occupé). */
typedef enum { ST_HEAD, ST_BODY, ST_WORK, ST_WRITE, ST_WS, ST_LINGER, ST_RWS, ST_WAIT } conn_state;

struct conn {
	struct server *srv;
	struct bufferevent *bev;
	mh_transport transport;
	char peer_ip[64];
	unsigned char peer_bin[16];
	size_t peer_len;
	conn_state state;
	/* Part de l'adresse (places.h) : prise à l'acceptation ; derrière un mandataire de confiance, prise
	 * pour le visiteur pendant chaque requête. nullptr : connexion non comptée. */
	mh_place *place;
	bool mandataire;
	bool machine;  /* la machine elle-même : a les places gardées, sauf pour un visiteur qu'elle annonce */
	bool publique; /* HTTPS des Stations, ni boucle locale ni tunnel : un quart des places reste aux autres */
	bool station;  /* dernier chemin lu, y compris au repos entre deux appels */
	bool premiere; /* port public, première requête pas encore lue : PREMIERE_S au plus */
	/* Délai de la phase en cours (tête, corps, réponse, fin de lecture) : delai_debut. */
	struct event *delai;
	bool delai_en_cours;
	double depuis;
	uint64_t a_envoyer;
	char *raw; /* copie de la tête (les tranches de `head` pointent dedans) */
	mh_http_head head;
	mh_match match;
	mh_buf body;
	bool keep_alive;
	bool close_after;
	void (*piece_envoyee)(mh_app *, int64_t);
	int64_t date_piece;
	FILE *piece;
	size_t reste;
	bool linger; /* corps non lu : fermeture différée (voir write_cb) */
	bool dead;
	bool busy; /* un travail est en cours */
	bool te_cl; /* Transfer-Encoding et Content-Length ensemble */
	mh_chunked chunk; /* décodeur du corps en morceaux (ST_BODY) */
	bool preflight_done; /* dépôt volumineux : compte déjà vérifié, le corps peut être lu */
	/* WebSocket (ST_WS) : lecteur de trames, bases d'un propriétaire (filtre des événements) */
	mh_ws_reader wsr;
	bool ws_owner;
	char **owned;
	size_t nowned;
	mh_rws *rws; /* ST_RWS : session (propriétaire de bev) */
	struct conn *prev, *next;
	size_t head_vu;	   /* octets de tête déjà examinés, sans requête complète ni erreur */
	size_t head_blanc; /* dont les lignes vides de début, passées une fois pour toutes */
};

struct job {
	uint64_t entree_us;
	struct conn *c;
	mh_buf out;
	/* Corps prêté (mh_resp_static) envoyé par référence après `out`, sans copie (P-02). */
	const char *ref;
	size_t ref_len;
	void (*piece_envoyee)(mh_app *, int64_t);
	int64_t date_piece;
	FILE *piece;
	size_t reste;
	bool close;
	bool ws; /* réponse 101 : la connexion passe en WebSocket */
	/* Dépôt volumineux : `preflight` = passage avant la lecture du corps ; `go_on` = le
	 * gestionnaire demande le corps (aucune réponse) ; `resumed` = second passage, avec le corps. */
	bool preflight, go_on, resumed;
	bool ws_owner;
	char **owned;
	size_t nowned;
	mh_rws_params *rws; /* passerelle des rovers : paramètres et place réservée */
	/* Lecture longue (mh_ctx_wait) : état du gestionnaire entre deux passages, délai du rappel
	 * (> 0 : pas de réponse cette fois), minuterie du rappel. */
	void *wait_state;
	void (*wait_free)(void *);
	double wait_s;
	struct event *wait_ev;
	struct server *srv;
	struct job *next;
};

struct server {
	mh_app *app;
	struct event_base *base;
	struct evconnlistener *plain, *tls;
	SSL_CTX *ssl;
	struct event *done_ev, *sig_term, *sig_int;
	pthread_t *threads;
	unsigned nthreads;
	pthread_mutex_t mu;
	pthread_cond_t cv;
	struct job *queue_head, *queue_tail;
	struct job *done_head, *done_tail;
	/* Une seule date de dernier téléchargement, même pour des envois simultanés : la plus récente. */
	void (*dernier_envoi)(mh_app *, int64_t);
	int64_t date_envoi;
	bool stopping_workers;
	void (*arret_demande)(void); /* au premier signal d'arrêt */
	bool shutting_down;
	struct conn *conns;
	mh_occupation occupation;
	size_t locales; /* réserve de la machine, dans le budget des descripteurs */
	size_t npubliques;
	mh_places places;
	double refus_dit[SANS_REFUS]; /* dernier refus écrit au journal, par cause */
	size_t inflight;
	/* Événements (alerts::CHANNEL) : connexion PostgreSQL en LISTEN, rouverte toutes les 5 s */
	mh_db *listen_db;
	struct event *listen_ev, *listen_retry;
	struct listen_job *listen_job; /* réouverture en cours */
	/* Échec d'accept (descripteurs épuisés…) : écoutes suspendues 1 s, une ligne de journal
	 * (P-12 ; libevent rappelait l'écoute sans fin, une ligne par essai). */
	struct event *accept_pause;
	double accept_log_at;
	/* Renouvellement du certificat serveur (toutes les 6 h) */
	struct event *tls_renew;
};

/* ------------------------------------------------------------------ fils de travail */

static void run_job(struct server *s, struct job *j)
{
	struct conn *c = j->c;
	mh_ctx ctx;
	memset(&ctx, 0, sizeof ctx);
	ctx.app = s->app;
	ctx.req = &c->head;
	ctx.body = c->body.data ? c->body.data : "";
	ctx.body_len = c->body.len;
	ctx.transport = c->transport;
	memcpy(ctx.peer_ip, c->peer_ip, sizeof ctx.peer_ip);
	memcpy(ctx.peer_bin, c->peer_bin, sizeof ctx.peer_bin);
	ctx.peer_len = c->peer_len;
	mh_resp_init(&ctx.resp);
	ctx.wait_state = j->wait_state;
	ctx.wait_free = j->wait_free;
	ctx.body_deferred = j->preflight;
	ctx.body_resumed = j->resumed;
	j->wait_s = 0;
	mh_dispatch(&ctx, &c->match);
	if (j->preflight && ctx.body_wanted) {
		/* Compte vérifié : pas de réponse, le fil réseau lit le corps puis rappelle la route. */
		j->go_on = true;
		mh_ctx_free(&ctx);
		return;
	}
	if (ctx.wait_again_s > 0 && !ctx.ws_upgrade && !ctx.rws) {
		/* Pas encore de réponse : l'état est gardé, le fil de travail est rendu. */
		j->wait_state = ctx.wait_state;
		j->wait_free = ctx.wait_free;
		j->wait_s = ctx.wait_again_s;
		mh_ctx_free(&ctx);
		return;
	}
	if (j->wait_state && j->wait_free)
		j->wait_free(j->wait_state); /* la réponse est faite : l'état d'une lecture longue ne sert plus */
	j->wait_state = nullptr;
	j->wait_free = nullptr;
	if (ctx.ws_upgrade && ctx.resp.status == 101) {
		j->ws = true;
		j->ws_owner = ctx.ws_owner;
		j->owned = ctx.ws_owned;
		j->nowned = ctx.ws_nowned;
		ctx.ws_owned = nullptr;
		ctx.ws_nowned = 0;
		j->rws = ctx.rws;
		ctx.rws = nullptr;
	} else if (ctx.rws) {
		/* Session refusée après la réservation : place rendue. */
		mh_gw_release_session();
	}
	mh_debug("%.*s %.*s -> %d", (int)c->head.method_str.n, c->head.method_str.p,
		 (int)c->head.path.n, c->head.path.p, ctx.resp.status);
	mh_api_gzip(&ctx); /* JSON de l'API compressé si le client l'accepte (api_gzip.h) */
	mh_csp_finir(&ctx.resp, atomic_load(&s->app->csp_bloquant));
	bool ka = j->ws || (c->keep_alive && !ctx.resp.close);
	mh_buf_init(&j->out, MH_RESP_BODY_MAX + 1024 * 1024); /* corps, ligne d'état et en-têtes (256 Kio au plus) */
	/* « connection: close » annoncé si le client l'a demandé en HTTP/1.1 ou après TE + CL. */
	bool announce = !ka && c->head.minor == 1 && !j->ws;
	if (mh_resp_serialize_ref(&ctx.resp, c->head.minor, c->head.method == MH_M_HEAD, ka,
				  ka && c->head.minor == 0 && !j->ws, announce, &j->out, &j->ref, &j->ref_len) != 0) {
		j->ref = nullptr;
		j->ref_len = 0;
		mh_buf_reset(&j->out);
		mh_buf_puts(&j->out, "HTTP/1.1 500 Internal Server Error\r\ncontent-length: 0\r\n"
				     "connection: close\r\n\r\n");
		ka = false;
	} else if (ctx.resp.piece && c->head.method != MH_M_HEAD) {
		j->piece_envoyee = ctx.resp.piece_envoyee;
		j->date_piece = ctx.resp.date_piece;
		j->piece = ctx.resp.piece;
		j->reste = ctx.resp.taille_piece;
		ctx.resp.piece = nullptr;
	}
	j->close = !ka;
	mh_ctx_free(&ctx);
}

static bool appel_station(mh_slice chemin)
{
	static const char prefixe[] = "/api/v1/station/";
	return chemin.n >= sizeof prefixe - 1 && !memcmp(chemin.p, prefixe, sizeof prefixe - 1);
}

static void *worker_main(void *arg)
{
	struct server *s = arg;
	for (;;) {
		pthread_mutex_lock(&s->mu);
		while (!s->queue_head && !s->dernier_envoi && !s->stopping_workers)
			pthread_cond_wait(&s->cv, &s->mu);
		if (s->dernier_envoi) {
			void (*fin)(mh_app *, int64_t) = s->dernier_envoi;
			int64_t date = s->date_envoi;
			s->dernier_envoi = nullptr;
			pthread_mutex_unlock(&s->mu);
			fin(s->app, date);
			continue;
		}
		if (!s->queue_head && s->stopping_workers) {
			pthread_mutex_unlock(&s->mu);
			return nullptr;
		}
		struct job *j = s->queue_head;
		s->queue_head = j->next;
		if (!s->queue_head)
			s->queue_tail = nullptr;
		pthread_mutex_unlock(&s->mu);
		j->next = nullptr;
		mh_attentes_http *a = &s->app->attentes;
		uint64_t debut = mh_attentes_us();
		mh_sortie(&a->file, j->entree_us, debut);
		mh_entree(&a->traitement);
		bool station = appel_station(j->c->head.path);
		if (station)
			mh_entree(&a->station);
		run_job(s, j);
		uint64_t fin = mh_attentes_us();
		if (station)
			mh_sortie(&a->station, debut, fin);
		mh_sortie(&a->traitement, debut, fin);
		pthread_mutex_lock(&s->mu);
		if (s->done_tail)
			s->done_tail->next = j;
		else
			s->done_head = j;
		s->done_tail = j;
		pthread_mutex_unlock(&s->mu);
		event_active(s->done_ev, EV_READ, 0);
	}
}

/* ------------------------------------------------------------------ connexions */

/* Octets passés depuis le début de la phase : ils prolongent son délai (mh_delai_transfert). */
static uint64_t delai_avance(const struct conn *c)
{
	if (c->state == ST_BODY)
		return c->chunk.wire + evbuffer_get_length(bufferevent_get_input(c->bev));
	if (c->state == ST_WRITE) {
		uint64_t reste = evbuffer_get_length(bufferevent_get_output(c->bev)) + (c->piece ? c->reste : 0);
		return c->a_envoyer > reste ? c->a_envoyer - reste : 0;
	}
	return 0;
}

static void delai_armer(struct conn *c, double s)
{
	struct timeval tv = {(time_t)s + 1, 0};
	evtimer_add(c->delai, &tv);
	c->delai_en_cours = true;
}

static unsigned delai_base(const struct conn *c)
{
	unsigned s = c->srv->app->cfg.request_timeout_s;
	return c->premiere && s > PREMIERE_S ? PREMIERE_S : s;
}

/* Début d'une phase où le hub attend le client. */
static void delai_debut(struct conn *c)
{
	c->depuis = mh_now_s();
	c->a_envoyer = 0;
	if (c->state == ST_WRITE)
		c->a_envoyer = evbuffer_get_length(bufferevent_get_output(c->bev)) + (c->piece ? c->reste : 0);
	delai_armer(c, delai_base(c));
}

static void delai_fin(struct conn *c)
{
	evtimer_del(c->delai);
	c->delai_en_cours = false;
}

static bool boucle_locale(const unsigned char *ip, size_t len)
{
	static const unsigned char locale[4] = {127, 0, 0, 1};
	unsigned char a[16];
	memcpy(a, ip, sizeof a);
	mh_ip_canonical(a, &len);
	return len == 4 ? !memcmp(a, locale, 4) : !memcmp(a, &in6addr_loopback, 16);
}

/* Seul endroit qui décide des places : à l'arrivée d'une connexion, puis (`visiteur`) pour le visiteur
 * qu'un mandataire annonce dans sa requête. Prend la part de l'adresse (places.h). Un refus est écrit au
 * journal, une fois par minute au plus pour chaque cause. */
static bool admettre(struct server *s, struct conn *c, bool visiteur)
{
	static const char *const causes[] = {
		[REFUS_HUB] = "limite du hub atteinte",
		[REFUS_STATIONS] = "HTTPS des Stations plein, le reste est gardé à l'administration",
		[REFUS_ADRESSE] = "trop de connexions depuis cette adresse (HUB_MAX_CONNECTIONS_PER_IP)",
	};
	const mh_config *cfg = &s->app->cfg;
	refus_place refus = SANS_REFUS;
	unsigned char ip[16];
	size_t len = c->peer_len;
	memcpy(ip, c->peer_bin, sizeof ip);
	bool part;
	if (visiteur) {
		mh_client_ip(c->peer_bin, c->peer_len, &c->head, &cfg->trusted_proxies, ip, &len);
		part = c->mandataire; /* adresse illisible : au nom du mandataire */
		if (c->machine && s->occupation.ouvertes > s->occupation.total)
			refus = REFUS_HUB;
	} else {
		/* Dans un conteneur, la passerelle du réseau Docker porte la machine hôte (tunnel SSH) et tous les
		 * visiteurs d'un mandataire installé sur elle : pas de part pour cette adresse. */
		bool locale = boucle_locale(ip, len) || mh_netlist_contains(&cfg->passerelles, ip, len);
		c->mandataire = mh_netlist_contains(&cfg->trusted_proxies, ip, len);
		c->publique = c->premiere = c->transport == MH_TRANSPORT_TLS && !mh_peer_tunnel(ip, len);
		c->machine = locale && !c->publique;
		part = !locale && !c->mandataire;
		if (s->occupation.ouvertes >= s->occupation.total + (c->machine ? s->locales : 0))
			refus = REFUS_HUB;
		else if (c->publique && s->npubliques >= mh_places_stations(s->occupation.total))
			refus = REFUS_STATIONS;
	}
	if (refus == SANS_REFUS && part && !(c->place = mh_places_prendre(&s->places, ip, len)))
		refus = REFUS_ADRESSE;
	if (refus == SANS_REFUS)
		return true;
	double now = mh_now_s();
	if (s->refus_dit[refus] <= 0 || now - s->refus_dit[refus] >= 60) {
		char txt[64] = "", court[MH_IP_TRONQUEE_MAX];
		if (len == 16)
			mh_ipv6_text(ip, txt);
		else
			inet_ntop(AF_INET, ip, txt, sizeof txt);
		mh_ip_tronquee(txt, strlen(txt), court);
		mh_warn("connexion de %s refusée : %s (%zu ouvertes)", court, causes[refus], s->occupation.ouvertes);
		s->refus_dit[refus] = now;
	}
	return false;
}

/* Le port seul ne suffit pas. Une Station peut passer par un tunnel ou le
 * frontal. Une connexion persistante garde sa place jusqu'au prochain
 * changement de chemin, y compris si plusieurs requêtes se suivent. */
static bool place_station(struct conn *c, bool station)
{
	mh_occupation *p = &c->srv->occupation;
	if (c->station == station)
		return true;
	if (station) {
		if (p->stations >= mh_places_stations(p->total) ||
		    (c->publique && p->https_stations >= mh_places_https_stations(p->total))) {
			double now = mh_now_s();
			double *dit = &c->srv->refus_dit[REFUS_STATIONS];
			if (*dit <= 0 || now - *dit >= 60) {
				mh_warn("places de Station prises (HUB_MAX_CONNECTIONS), réserve pour les pages");
				*dit = now;
			}
			return false;
		}
		p->stations++;
		p->https_stations += c->publique;
	} else {
		p->stations--;
		p->https_stations -= c->publique;
	}
	c->station = station;
	return true;
}

static void conn_reset_request(struct conn *c)
{
	if (c->mandataire) {
		/* Connexion du frontal au repos : elle n'est plus à ce visiteur. */
		mh_places_rendre(&c->srv->places, c->place);
		c->place = nullptr;
	}
	delai_fin(c);
	free(c->raw);
	c->raw = nullptr;
	memset(&c->head, 0, sizeof c->head);
	memset(&c->match, 0, sizeof c->match);
	mh_buf_free(&c->body);
	mh_buf_init(&c->body, 0);
	c->te_cl = false;
	c->preflight_done = false;
	mh_chunked_init(&c->chunk);
	c->state = ST_HEAD;
}

static void conn_free(struct conn *c)
{
	struct server *s = c->srv;
	if (c->rws) {
		/* Session encore ouverte (fin du programme) : abandonnée, elle a libéré bev. */
		mh_rws_abort(c->rws);
		c->rws = nullptr;
		c->bev = nullptr;
	}
	if (c->prev)
		c->prev->next = c->next;
	else
		s->conns = c->next;
	if (c->next)
		c->next->prev = c->prev;
	(void)place_station(c, false);
	s->occupation.ouvertes--;
	s->npubliques -= c->publique;
	mh_places_rendre(&s->places, c->place);
	event_free(c->delai);
	if (c->bev)
		bufferevent_free(c->bev);
	if (c->piece)
		fclose(c->piece);
	free(c->raw);
	mh_buf_free(&c->body);
	if (c->state == ST_WS)
		mh_ws_reader_free(&c->wsr);
	for (size_t i = 0; i < c->nowned; i++)
		free(c->owned[i]);
	free(c->owned);
	free(c);
	if (s->shutting_down && s->occupation.ouvertes == 0 && s->inflight == 0)
		event_base_loopexit(s->base, nullptr);
}

static void conn_close(struct conn *c)
{
	if (c->busy) {
		/* Travail en cours : libéré à son retour. */
		c->dead = true;
		delai_fin(c);
		if (c->bev) {
			bufferevent_free(c->bev);
			c->bev = nullptr;
		}
		return;
	}
	conn_free(c);
}

static void process(struct conn *c);

/* Réponse écrite directement par le fil réseau (erreur de protocole, garde, 413).
 * `announce` : « connection: close » écrit (erreur de protocole) ; sinon on ferme sans le dire,
 * comme hyper quand le corps de la requête n'a pas été lu. */
static void send_direct(struct conn *c, mh_resp *r, bool close, bool announce)
{
	mh_buf out;
	mh_buf_init(&out, 0);
	bool head_only = c->head.method == MH_M_HEAD;
	int minor = c->raw ? c->head.minor : 1;
	/* Erreurs de protocole, garde du navigateur, 413 : mêmes en-têtes de protection (csp.h). */
	mh_csp_finir(r, atomic_load(&c->srv->app->csp_bloquant));
	if (mh_resp_serialize(r, minor, head_only, !close, !close && minor == 0, announce, &out) == 0)
		bufferevent_write(c->bev, out.data, out.len);
	mh_buf_free(&out);
	c->close_after = close;
	c->linger = close && !announce;
	c->state = ST_WRITE;
	bufferevent_disable(c->bev, EV_READ);
	delai_debut(c);
}

static void send_protocol_error(struct conn *c, int status)
{
	mh_resp r;
	mh_resp_init(&r);
	r.status = status;
	/* hyper : 400 sans corps, connexion fermée. */
	c->head.method = MH_M_GET;
	send_direct(c, &r, true, true);
	mh_resp_free(&r);
}

/* `preflight` : passage d'un dépôt volumineux avant la lecture de son corps. */
static void submit(struct conn *c, bool preflight)
{
	struct server *s = c->srv;
	struct job *j = calloc(1, sizeof *j);
	if (!j) {
		send_protocol_error(c, 500);
		return;
	}
	j->c = c;
	j->srv = s;
	j->preflight = preflight;
	j->resumed = !preflight && c->preflight_done;
	c->busy = true;
	c->state = ST_WORK;
	delai_fin(c);
	s->inflight++;
	bufferevent_disable(c->bev, EV_READ);
	pthread_mutex_lock(&s->mu);
	j->entree_us = mh_attentes_us();
	mh_entree(&s->app->attentes.file);
	if (s->queue_tail)
		s->queue_tail->next = j;
	else
		s->queue_head = j;
	s->queue_tail = j;
	pthread_cond_signal(&s->cv);
	pthread_mutex_unlock(&s->mu);
}

/* Début de la lecture du corps : « 100 Continue » si le client l'attend. */
static void body_start(struct conn *c)
{
	if (c->head.expect_continue && (c->head.chunked || c->head.content_length > 0))
		bufferevent_write(c->bev, "HTTP/1.1 100 Continue\r\n\r\n", 25);
	c->state = ST_BODY;
	delai_debut(c);
}

/* 413 au format de RequestBodyLimitLayer, corps de la requête non lu. */
static void send_too_large(struct conn *c)
{
	mh_resp rr;
	mh_resp_init(&rr);
	rr.status = 413;
	mh_resp_header(&rr, "content-type", "text/plain; charset=utf-8");
	mh_buf_puts(&rr.body, "length limit exceeded");
	send_direct(c, &rr, true, false);
	mh_resp_free(&rr);
}

static void on_head(struct conn *c)
{
	struct server *s = c->srv;
	c->premiere = false;
	mh_route_find(&c->head, &c->match);
	c->keep_alive = c->head.keep_alive && !s->shutting_down && !c->te_cl;
	bool body_pending = c->head.chunked || (c->head.has_length && c->head.content_length);
	mh_ctx ctx;
	memset(&ctx, 0, sizeof ctx);
	ctx.app = s->app;
	ctx.req = &c->head;
	ctx.transport = c->transport;
	memcpy(ctx.peer_ip, c->peer_ip, sizeof ctx.peer_ip);
	memcpy(ctx.peer_bin, c->peer_bin, sizeof ctx.peer_bin);
	ctx.peer_len = c->peer_len;
	mh_resp_init(&ctx.resp);
	bool visiteur = (c->mandataire || c->machine) && mh_http_get(&c->head, "x-forwarded-for");
	bool admise = (!visiteur || admettre(s, c, true)) && place_station(c, appel_station(c->head.path));
	c->keep_alive = c->keep_alive && admise;
	if (!admise)
		mh_station_error(&ctx, 429, "too_many_connections",
				 "trop de connexions ouvertes, réessayez dans quelques secondes (too many open connections, try again shortly)", 5);
	if (!admise || mh_precheck(&ctx, &c->match)) {
		send_direct(c, &ctx.resp, !c->keep_alive || body_pending,
			    !c->keep_alive && c->head.minor == 1);
		mh_resp_free(&ctx.resp);
		return;
	}
	mh_resp_free(&ctx.resp);
	mh_buf_init(&c->body, c->match.max_body);
	mh_chunked_init(&c->chunk);
	bool body = c->head.chunked || (c->head.has_length && c->head.content_length > 0);
	if (body && c->match.max_body > MH_BODY_LIMIT && c->match.route && c->match.route->handler) {
		/* Dépôt volumineux (version de Station, firmware, journal PPK) : le compte d'abord. Le
		 * Rust fait de même (extracteur AuthUser ou Device avant Bytes) ; lire 256 Mio pour un
		 * inconnu était le défaut H-02. « 100 Continue » n'est envoyé qu'après ce contrôle. */
		submit(c, true);
		return;
	}
	body_start(c);
}

static void process(struct conn *c)
{
	struct evbuffer *in = bufferevent_get_input(c->bev);
	for (;;) {
		size_t len = evbuffer_get_length(in);
		if (c->state == ST_HEAD) {
			if (len == 0)
				return;
			if (!c->delai_en_cours)
				delai_debut(c);
			size_t look = len < MH_HTTP_MAX_HEAD ? len : MH_HTTP_MAX_HEAD;
			const char *data = (const char *)evbuffer_pullup(in, (ev_ssize_t)look);
			if (!data)
				return;
			/* Une tête envoyée par petits bouts n'est analysée qu'à chaque ligne finie
			 * (http.c) : avant, chaque bout faisait relire toute la tête. */
			if (look < MH_HTTP_MAX_HEAD && !mh_http_head_a_analyser(data, look, &c->head_vu, &c->head_blanc))
				return;
			long r = mh_http_parse_head(data, look, &c->head);
			if (r == 0) {
				if (look >= MH_HTTP_MAX_HEAD)
					send_protocol_error(c, 431);
				return;
			}
			c->head_vu = c->head_blanc = 0;
			if (r < 0) {
				send_protocol_error(c, (int)-r);
				return;
			}
			c->raw = malloc((size_t)r + 1);
			if (!c->raw) {
				send_protocol_error(c, 500);
				return;
			}
			memcpy(c->raw, data, (size_t)r);
			c->raw[r] = '\0';
			evbuffer_drain(in, (size_t)r);
			/* Relecture sur la copie : les tranches pointent dans c->raw. */
			if (mh_http_parse_head(c->raw, (size_t)r, &c->head) != r) {
				send_protocol_error(c, 400);
				return;
			}
			/* Transfer-Encoding avec Content-Length : lu en morceaux, connexion fermée
			 * ensuite (comme hyper). */
			c->te_cl = c->head.chunked && c->head.has_length;
			if (c->te_cl) {
				c->head.has_length = false;
				c->head.content_length = 0;
			}
			on_head(c);
			if (c->state != ST_BODY)
				return;
			continue;
		}
		if (c->state == ST_BODY) {
			if (c->head.chunked) {
				/* Décodage au fil de l'eau : ce qui est décodé quitte le tampon d'entrée et
				 * n'est jamais relu (H-03). Plafond de ce qui passe sur le fil pour ce corps :
				 * la limite de la route plus 64 Kio (tailles, extensions, remorques). */
				size_t cap = c->match.max_body + 65536;
				int r = 0;
				for (;;) {
					size_t have = evbuffer_get_length(in);
					size_t look = have < 65536 ? have : 65536;
					if (look == 0)
						break;
					const char *data = (const char *)evbuffer_pullup(in, (ev_ssize_t)look);
					if (!data)
						break;
					size_t used = 0;
					r = mh_http_chunked_feed(&c->chunk, data, look, c->match.max_body, &c->body,
								 &used);
					evbuffer_drain(in, used);
					if (r != 0 || used == 0)
						break;
				}
				if (r == 0) {
					if (c->chunk.wire + evbuffer_get_length(in) >= cap)
						send_protocol_error(c, 413);
					return;
				}
				if (r < 0) {
					if (r == -413)
						send_too_large(c);
					else
						send_protocol_error(c, 400);
					return;
				}
			} else if (c->head.has_length && c->head.content_length > 0) {
				/* La limite a déjà été vérifiée sur l'en-tête (mh_precheck) ; second contrôle
				 * ici, sur la valeur lue par http.c : jamais d'attente d'un corps plus gros que
				 * la limite, quelle que soit l'écriture de l'en-tête (H-01). */
				if (c->head.content_length > c->match.max_body) {
					send_too_large(c);
					return;
				}
				size_t need = (size_t)c->head.content_length;
				if (len < need)
					return;
				if (mh_buf_reserve(&c->body, need) != 0) {
					send_protocol_error(c, 413);
					return;
				}
				evbuffer_remove(in, c->body.data, need);
				c->body.len = need;
				c->body.data[need] = '\0';
			}
			submit(c, false);
			return;
		}
		return;
	}
}

/* ------------------------------------------------------------------ WebSocket */

/* Trames du client : un ping reçoit son pong (tungstenite l'envoie avant de lire la trame
 * suivante) ; une trame de fermeture, une erreur de protocole ou un message trop long terminent
 * la boucle de core::ws : connexion fermée, sans trame de fermeture en réponse (le Rust ne vide
 * pas sa réponse avant de lâcher la connexion). */
static void ws_process(struct conn *c)
{
	struct evbuffer *in = bufferevent_get_input(c->bev);
	for (;;) {
		size_t len = evbuffer_get_length(in);
		if (len == 0)
			return;
		size_t look = len < MH_WS_MAX + 14 ? len : MH_WS_MAX + 14;
		const unsigned char *d = evbuffer_pullup(in, (ev_ssize_t)look);
		if (!d) {
			conn_close(c);
			return;
		}
		mh_ws_kind k;
		unsigned char ping[125];
		size_t pl;
		long r = mh_ws_read(&c->wsr, d, look, &k, ping, &pl);
		if (r < 0 || (r == 0 && look >= MH_WS_MAX + 14)) {
			conn_close(c);
			return;
		}
		if (r == 0)
			return;
		evbuffer_drain(in, (size_t)r);
		if (k == MH_WS_CLOSE) {
			conn_close(c);
			return;
		}
		if (k == MH_WS_PING) {
			mh_buf f;
			mh_buf_init(&f, 0);
			mh_ws_frame(10, ping, pl, &f);
			if (mh_buf_failed(&f) || bufferevent_write(c->bev, f.data, f.len) != 0) {
				mh_buf_free(&f);
				conn_close(c);
				return;
			}
			mh_buf_free(&f);
		}
	}
}

/* core::event_visible : l'équipe voit tout ; un propriétaire voit « live » et « vbs_coverage »,
 * jamais « rover_flag », et le reste seulement pour ses bases. */
static bool event_visible(const struct conn *c, const json_t *ev)
{
	if (!c->ws_owner)
		return true;
	if (!ev)
		return false;
	const json_t *t = json_object_get(ev, "type");
	const char *ts = json_is_string(t) ? json_string_value(t) : nullptr;
	if (ts && (!strcmp(ts, "live") || !strcmp(ts, "vbs_coverage")))
		return true;
	if (ts && !strcmp(ts, "rover_flag"))
		return false;
	const json_t *m = json_object_get(ev, "mountpoint");
	if (!json_is_string(m))
		return false;
	for (size_t i = 0; i < c->nowned; i++)
		if (strlen(c->owned[i]) == json_string_length(m) &&
		    !memcmp(c->owned[i], json_string_value(m), json_string_length(m)))
			return true;
	return false;
}

/* Une notification « hub_events » : envoyée à chaque WebSocket qui peut la voir. Un client trop
 * lent (plus de 4 Mio en attente) la perd, comme un récepteur en retard du canal broadcast. */
static void on_event(const char *payload, void *arg)
{
	struct server *s = arg;
	size_t n = strlen(payload);
	json_t *ev = mh_json_parse_serde(payload, n);
	mh_buf f;
	mh_buf_init(&f, 0);
	mh_ws_frame(1, payload, n, &f);
	for (struct conn *c = s->conns; c && !mh_buf_failed(&f); c = c->next)
		if (c->state == ST_WS && c->bev && event_visible(c, ev) &&
		    evbuffer_get_length(bufferevent_get_output(c->bev)) < (size_t)4 * 1024 * 1024)
			if (bufferevent_write(c->bev, f.data, f.len) != 0)
				mh_debug("événement non envoyé");
	mh_buf_free(&f);
	json_decref(ev);
}

static void listen_later(struct server *s)
{
	struct timeval tv = {5, 0};
	event_add(s->listen_retry, &tv);
}

static void listen_read(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	struct server *s = arg;
	if (mh_db_notifications(s->listen_db, on_event, s) == 0)
		return;
	mh_warn("écoute des événements : connexion perdue");
	event_free(s->listen_ev);
	s->listen_ev = nullptr;
	mh_db_close_single(s->listen_db);
	s->listen_db = nullptr;
	listen_later(s);
}

/* Réouverture de l'écoute hors du fil réseau : une base muette (hôte qui ne répond plus, nom qui ne
 * se résout pas) ne gèle pas le hub. Un fil détaché ouvre la connexion ; elle revient au fil réseau
 * par `ev`. Si le hub s'arrête avant, il retire `ev` et le fil libère tout. */
struct listen_job {
	char *url;
	mh_db *db;
	struct event *ev; /* sous listen_mu ; nul : hub arrêté */
	struct server *srv;
	bool done; /* sous listen_mu */
};

static pthread_mutex_t listen_mu = PTHREAD_MUTEX_INITIALIZER;

static void listen_job_free(struct listen_job *j)
{
	if (j->db)
		mh_db_close_single(j->db);
	if (j->ev)
		event_free(j->ev);
	if (j->url) {
		mh_wipe(j->url, strlen(j->url));
		free(j->url);
	}
	free(j);
}

/* Connexion en écoute (LISTEN fait), abandonnée après LISTEN_DELAY_S par étape ; nullptr si échec. */
static mh_db *listen_connect(const char *url)
{
	mh_db *db = mh_db_connect_borne(url, LISTEN_DELAY_S);
	if (db && mh_db_listen(db) != 0) {
		mh_db_close_single(db);
		db = nullptr;
	}
	return db;
}

static void *listen_thread(void *arg)
{
	struct listen_job *j = arg;
	mh_db *db = listen_connect(j->url);
	pthread_mutex_lock(&listen_mu);
	j->db = db;
	j->done = true;
	bool orphan = j->ev == nullptr;
	if (!orphan)
		event_active(j->ev, 0, 0);
	pthread_mutex_unlock(&listen_mu);
	if (orphan)
		listen_job_free(j);
	return nullptr;
}

/* Relais des événements PostgreSQL vers les WebSocket (PgListener du Rust) : la connexion en écoute
 * (nullptr : échec) est surveillée par la boucle ; nouvel essai dans 5 s en cas d'échec. */
static void listen_install(struct server *s, mh_db *db)
{
	int fd = db ? mh_db_socket(db) : -1;
	if (fd >= 0)
		s->listen_ev = event_new(s->base, fd, EV_READ | EV_PERSIST, listen_read, s);
	if (s->listen_ev && event_add(s->listen_ev, nullptr) == 0) {
		s->listen_db = db;
		return;
	}
	mh_warn("écoute des événements : impossible pour l'instant");
	if (s->listen_ev)
		event_free(s->listen_ev);
	s->listen_ev = nullptr;
	if (db)
		mh_db_close_single(db);
	listen_later(s);
}

static void listen_done(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	struct listen_job *j = arg;
	struct server *s = j->srv;
	pthread_mutex_lock(&listen_mu);
	mh_db *db = j->db;
	j->db = nullptr;
	pthread_mutex_unlock(&listen_mu);
	s->listen_job = nullptr;
	listen_job_free(j);
	listen_install(s, db);
}

static void listen_retry(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	struct server *s = arg;
	struct listen_job *j = calloc(1, sizeof *j);
	pthread_attr_t at;
	bool ok = false;
	if (j) {
		j->srv = s;
		j->url = strdup(s->app->cfg.database_url);
		j->ev = event_new(s->base, -1, 0, listen_done, j);
	}
	if (j && j->url && j->ev && pthread_attr_init(&at) == 0) {
		pthread_t th;
		ok = pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED) == 0 &&
		     pthread_create(&th, &at, listen_thread, j) == 0;
		pthread_attr_destroy(&at);
	}
	if (ok) {
		s->listen_job = j;
		return;
	}
	if (j)
		listen_job_free(j);
	listen_later(s);
}

/* Arrêt du hub : une réouverture en cours n'est pas attendue. */
static void listen_abandon(struct server *s)
{
	struct listen_job *j = s->listen_job;
	if (!j)
		return;
	s->listen_job = nullptr;
	pthread_mutex_lock(&listen_mu);
	struct event *ev = j->ev;
	bool done = j->done;
	j->ev = nullptr;
	pthread_mutex_unlock(&listen_mu);
	event_free(ev);
	if (done)
		listen_job_free(j);
}

static void read_cb(struct bufferevent *bev, void *arg)
{
	(void)bev;
	struct conn *c = arg;
	if (c->state == ST_WAIT) {
		/* Lecture longue en attente : la lecture n'est ouverte que pour voir le client partir. Ce
		 * qu'il envoie (requête enchaînée) reste dans le tampon ; au-delà de 64 Kio, on ferme. */
		if (evbuffer_get_length(bufferevent_get_input(c->bev)) > 64 * 1024)
			conn_close(c);
		return;
	}
	if (c->state == ST_HEAD || c->state == ST_BODY)
		process(c);
	else if (c->state == ST_WS)
		ws_process(c);
	else if (c->state == ST_LINGER)
		evbuffer_drain(bufferevent_get_input(c->bev), evbuffer_get_length(bufferevent_get_input(c->bev)));
}

static void write_cb(struct bufferevent *bev, void *arg)
{
	struct conn *c = arg;
	if (c->state != ST_WRITE || evbuffer_get_length(bufferevent_get_output(bev)) > 0)
		return;
	/* Même borne de mémoire en clair et en TLS. Le fichier peut être retiré du
	 * dossier pendant le transfert sans interrompre celui qui l'a déjà ouvert. */
	if (c->piece) {
		unsigned char bloc[65536];
		size_t n = fread(bloc, 1, c->reste < sizeof bloc ? c->reste : sizeof bloc, c->piece);
		if (!n || bufferevent_write(bev, bloc, n) != 0) {
			conn_close(c);
			return;
		}
		c->reste -= n;
		if (!c->reste) {
			fclose(c->piece);
			c->piece = nullptr;
		}
		return;
	}
	/* Le dernier bloc est sorti du tampon. Une déconnexion ou une erreur
	 * de lecture ferme la connexion sans passer ici. */
	if (c->piece_envoyee) {
		pthread_mutex_lock(&c->srv->mu);
		if (!c->srv->dernier_envoi || c->date_piece > c->srv->date_envoi)
			c->srv->date_envoi = c->date_piece;
		c->srv->dernier_envoi = c->piece_envoyee;
		c->piece_envoyee = nullptr;
		pthread_cond_signal(&c->srv->cv);
		pthread_mutex_unlock(&c->srv->mu);
	}
	if (c->close_after && c->linger && !c->srv->shutting_down) {
		/* Corps de la requête non lu (413, garde) : comme hyper, la réponse part puis le reste
		 * de la requête est lu et jeté jusqu'à la fermeture par le client (2 s au plus) ; une
		 * fermeture immédiate ferait perdre la réponse au client (RST, en TLS surtout). */
		c->state = ST_LINGER;
		delai_debut(c);
		struct timeval two = {2, 0};
		bufferevent_set_timeouts(c->bev, &two, nullptr);
		bufferevent_enable(c->bev, EV_READ);
		return;
	}
	if (c->close_after || c->srv->shutting_down) {
		conn_close(c);
		return;
	}
	conn_reset_request(c);
	bufferevent_enable(c->bev, EV_READ);
	process(c); /* requêtes déjà reçues (enchaînées) */
}

/* Délai d'une phase : la connexion est fermée si le client n'a pas fini et n'avance pas assez
 * (mh_delai_transfert) ; une requête commencée et incomplète reçoit 408, sauf la première du port public
 * des Stations, dont la place est rendue aussitôt. */
static void delai_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	struct conn *c = arg;
	c->delai_en_cours = false;
	double permis = (double)mh_delai_transfert(delai_base(c), delai_avance(c));
	double reste = c->depuis + permis - mh_now_s();
	if (reste > 0) {
		delai_armer(c, reste);
		return;
	}
	bool commencee = c->state == ST_BODY || (c->state == ST_HEAD && !c->premiere &&
						 evbuffer_get_length(bufferevent_get_input(c->bev)) > 0);
	if (!commencee) {
		conn_close(c);
		return;
	}
	send_protocol_error(c, 408);
	c->linger = true;
}

static void event_cb(struct bufferevent *bev, short what, void *arg)
{
	(void)bev;
	struct conn *c = arg;
	if (what & (BEV_EVENT_EOF | BEV_EVENT_ERROR | BEV_EVENT_TIMEOUT)) {
		if (what & BEV_EVENT_ERROR) {
			unsigned long e;
			while ((e = bufferevent_get_openssl_error(c->bev)))
				mh_debug("TLS : %s", ERR_reason_error_string(e));
		}
		conn_close(c);
	}
}

/* Fin d'une session de la passerelle : elle a libéré la connexion du rover. */
static void rws_ended(void *arg)
{
	struct conn *c = arg;
	c->rws = nullptr;
	c->bev = nullptr;
	conn_free(c);
}

/* Travail abandonné sans réponse (lecture longue dont le client est parti). */
static void job_drop(struct server *s, struct job *j)
{
	struct conn *c = j->c;
	if (j->wait_state && j->wait_free)
		j->wait_free(j->wait_state);
	if (j->wait_ev)
		event_free(j->wait_ev);
	free(j);
	s->inflight--;
	c->busy = false;
	conn_free(c);
	if (s->shutting_down && s->occupation.ouvertes == 0 && s->inflight == 0)
		event_base_loopexit(s->base, nullptr);
}

/* Rappel d'une lecture longue : le travail retourne dans la file des fils de travail, sauf si le
 * client est parti entre-temps (le Rust abandonne alors la tâche : rien n'est plus calculé). */
static void wait_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	struct job *j = arg;
	struct server *s = j->srv;
	struct conn *c = j->c;
	mh_sortie(&s->app->attentes.rappel, j->entree_us, mh_attentes_us());
	if (c->dead) {
		job_drop(s, j);
		return;
	}
	c->state = ST_WORK;
	bufferevent_disable(c->bev, EV_READ);
	j->next = nullptr;
	pthread_mutex_lock(&s->mu);
	j->entree_us = mh_attentes_us();
	mh_entree(&s->app->attentes.file);
	if (s->queue_tail)
		s->queue_tail->next = j;
	else
		s->queue_head = j;
	s->queue_tail = j;
	pthread_cond_signal(&s->cv);
	pthread_mutex_unlock(&s->mu);
}

static void done_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	struct server *s = arg;
	pthread_mutex_lock(&s->mu);
	struct job *j = s->done_head;
	s->done_head = s->done_tail = nullptr;
	pthread_mutex_unlock(&s->mu);
	while (j) {
		struct job *next = j->next;
		struct conn *c = j->c;
		if (j->wait_s > 0) {
			/* Lecture longue sans réponse pour l'instant : le travail reste « en cours » (la
			 * connexion n'est pas libérée sous lui), sans fil de travail ; rappel dans wait_s. */
			if (c->dead) {
				job_drop(s, j);
			} else {
				if (!j->wait_ev)
					j->wait_ev = evtimer_new(s->base, wait_cb, j);
				if (!j->wait_ev) {
					c->dead = true;
					bufferevent_free(c->bev);
					c->bev = nullptr;
					job_drop(s, j);
				} else {
					struct timeval tv = {(time_t)j->wait_s, (suseconds_t)((j->wait_s - (double)(time_t)j->wait_s) * 1e6)};
					c->state = ST_WAIT;
					j->entree_us = mh_attentes_us();
					mh_entree(&s->app->attentes.rappel);
					bufferevent_enable(c->bev, EV_READ);
					evtimer_add(j->wait_ev, &tv);
				}
			}
			j = next;
			continue;
		}
		s->inflight--;
		c->busy = false;
		if (c->dead) {
			if (j->rws) {
				mh_gw_release_session();
				free(j->rws);
				j->rws = nullptr;
			}
			conn_free(c);
		} else if (j->go_on) {
			/* Dépôt volumineux, compte vérifié : le corps est lu maintenant (octets déjà reçus
			 * compris), puis la route sera rappelée avec lui. */
			c->preflight_done = true;
			body_start(c);
			bufferevent_enable(c->bev, EV_READ);
			process(c);
		} else if (j->ws && j->rws) {
			/* 101 envoyée : la session de la passerelle prend la connexion. */
			bufferevent_write(c->bev, j->out.data, j->out.len);
			c->state = ST_RWS;
			struct bufferevent *b = c->bev;
			mh_rws_params *p = j->rws;
			j->rws = nullptr;
			c->rws = mh_rws_start(s->app, s->base, b, p, rws_ended, c);
			if (!c->rws) {
				c->bev = nullptr;
				conn_free(c);
			}
		} else if (j->ws) {
			/* 101 envoyée : la connexion devient un WebSocket (sans délai d'inactivité, comme
			 * le Rust) ; les octets déjà reçus sont des trames. */
			bufferevent_write(c->bev, j->out.data, j->out.len);
			c->state = ST_WS;
			mh_ws_reader_init(&c->wsr);
			c->ws_owner = j->ws_owner;
			c->owned = j->owned;
			c->nowned = j->nowned;
			j->owned = nullptr;
			j->nowned = 0;
			bufferevent_set_timeouts(c->bev, nullptr, nullptr);
			bufferevent_enable(c->bev, EV_READ | EV_WRITE);
			ws_process(c);
		} else {
			bufferevent_write(c->bev, j->out.data, j->out.len);
			/* Corps prêté : ajouté par référence (la mémoire vit jusqu'à l'arrêt du hub). Un
			 * client qui ne lit pas ne fait garder que la tête, comme le Rust (P-02). */
			if (j->ref_len &&
			    evbuffer_add_reference(bufferevent_get_output(c->bev), j->ref, j->ref_len, nullptr, nullptr) != 0)
				bufferevent_write(c->bev, j->ref, j->ref_len);
			c->piece_envoyee = j->piece_envoyee;
			c->date_piece = j->date_piece;
			c->piece = j->piece;
			c->reste = j->reste;
			j->piece = nullptr;
			c->close_after = j->close;
			if (j->preflight) {
				/* Dépôt refusé avant la lecture du corps (401…) : comme hyper, un petit corps
				 * déjà reçu en entier est jeté et la connexion reste ouverte ; sinon elle est
				 * fermée après la réponse, sans lire le reste (rien n'est gardé en mémoire). */
				struct evbuffer *in = bufferevent_get_input(c->bev);
				if (!j->close && !c->head.chunked && c->head.has_length &&
				    evbuffer_get_length(in) >= c->head.content_length) {
					evbuffer_drain(in, (size_t)c->head.content_length);
				} else {
					c->close_after = true;
					c->linger = true;
				}
			}
			c->state = ST_WRITE;
			delai_debut(c);
			bufferevent_enable(c->bev, EV_WRITE);
		}
		for (size_t i = 0; i < j->nowned; i++)
			free(j->owned[i]);
		free(j->owned);
		if (j->piece)
			fclose(j->piece);
		mh_buf_free(&j->out);
		if (j->wait_ev)
			event_free(j->wait_ev);
		free(j);
		j = next;
	}
	if (s->shutting_down && s->occupation.ouvertes == 0 && s->inflight == 0)
		event_base_loopexit(s->base, nullptr);
}

static void set_peer(struct conn *c, const struct sockaddr *sa)
{
	if (sa->sa_family == AF_INET) {
		const struct sockaddr_in *a = (const struct sockaddr_in *)sa;
		memcpy(c->peer_bin, &a->sin_addr, 4);
		c->peer_len = 4;
	} else if (sa->sa_family == AF_INET6) {
		const struct sockaddr_in6 *a = (const struct sockaddr_in6 *)sa;
		/* Gardée telle quelle, comme le ConnectInfo d'axum : sur un écouteur « [::] », un client
		 * IPv4 est « ::ffff:a.b.c.d ». Chaque usage la ramène ou non à l'IPv4, comme le Rust
		 * (quotas et réseau local déclaré : oui ; boucle locale de la garde du tunnel et de
		 * l'HTTP des stations : non ; texte gardé avec une demande d'appairage : tel quel). */
		memcpy(c->peer_bin, &a->sin6_addr, 16);
		c->peer_len = 16;
	}
	if (c->peer_len == 16)
		mh_ipv6_text(c->peer_bin, c->peer_ip);
	else
		inet_ntop(AF_INET, c->peer_bin, c->peer_ip, sizeof c->peer_ip);
}

/* Places que permet la limite de descripteurs, relevée d'abord si elle est trop basse (1024 par défaut
 * avec un Docker récent) : elle doit suffire à toutes les places, sur tous les ports (accept_error). */
static bool places_possibles(struct server *s)
{
	const size_t demande = s->app->cfg.max_connections;
	const rlim_t besoin = demande + MH_FICHIERS_AUTRES;
	struct rlimit l;
	if (getrlimit(RLIMIT_NOFILE, &l) != 0)
		return false;
	if (l.rlim_cur < besoin) {
		const rlim_t avant = l.rlim_cur;
		l.rlim_cur = l.rlim_max < besoin ? l.rlim_max : besoin;
		if (setrlimit(RLIMIT_NOFILE, &l) != 0)
			l.rlim_cur = avant;
	}
	size_t n = mh_places_capacite(demande, l.rlim_cur);
	if (n < demande)
		mh_warn("%llu descripteurs de fichier au plus, %zu connexions au lieu de %zu",
		        (unsigned long long)l.rlim_cur, n, demande);
	if (n < 8)
		return false;
	s->occupation.total = n;
	s->locales = l.rlim_cur / 4 < MH_PLACES_LOCALES ? (size_t)l.rlim_cur / 4 : MH_PLACES_LOCALES;
	mh_info("back-office, %zu places communes, dont %zu pour les Stations au plus, et %zu réservées à la machine",
	        n, mh_places_stations(n), s->locales);
	return true;
}

static void accept_common(struct server *s, evutil_socket_t fd, struct sockaddr *sa,
			  mh_transport tr)
{
	struct conn *c = s->shutting_down ? nullptr : calloc(1, sizeof *c);
	if (!c) {
		evutil_closesocket(fd);
		return;
	}
	c->srv = s;
	c->transport = tr;
	set_peer(c, sa);
	mh_buf_init(&c->body, 0);
	c->delai = evtimer_new(s->base, delai_cb, c);
	if (!c->delai || !admettre(s, c, false))
		goto refus;
	if (tr == MH_TRANSPORT_TLS) {
		SSL *ssl = SSL_new(s->ssl);
		if (!ssl)
			goto refus;
		c->bev = bufferevent_openssl_socket_new(s->base, fd, ssl, BUFFEREVENT_SSL_ACCEPTING,
							 BEV_OPT_CLOSE_ON_FREE);
		/* échec : libevent ne libère pas `ssl` */
		if (!c->bev)
			SSL_free(ssl);
	} else {
		c->bev = bufferevent_socket_new(s->base, fd, BEV_OPT_CLOSE_ON_FREE);
	}
	if (!c->bev)
		goto refus;
	c->next = s->conns;
	if (s->conns)
		s->conns->prev = c;
	s->conns = c;
	s->occupation.ouvertes++;
	s->npubliques += c->publique;
	struct timeval tv = {IDLE_TIMEOUT_S, 0};
	bufferevent_set_timeouts(c->bev, &tv, &tv);
	bufferevent_setcb(c->bev, read_cb, write_cb, event_cb, c);
	bufferevent_enable(c->bev, EV_READ | EV_WRITE);
	delai_debut(c); /* poignée de main TLS et première tête comprises */
	return;
refus:
	mh_places_rendre(&s->places, c->place);
	if (c->delai)
		event_free(c->delai);
	evutil_closesocket(fd);
	free(c);
}

static void accept_plain(struct evconnlistener *l, evutil_socket_t fd, struct sockaddr *sa,
			 int len, void *arg)
{
	(void)l;
	(void)len;
	accept_common(arg, fd, sa, MH_TRANSPORT_PLAIN);
}

static void accept_tls(struct evconnlistener *l, evutil_socket_t fd, struct sockaddr *sa, int len,
		       void *arg)
{
	(void)l;
	(void)len;
	accept_common(arg, fd, sa, MH_TRANSPORT_TLS);
}

static void on_signal(evutil_socket_t sig, short what, void *arg)
{
	(void)what;
	struct server *s = arg;
	if (s->shutting_down)
		return;
	mh_info("arrêt demandé (signal %d)", (int)sig);
	s->shutting_down = true;
	mh_fond_demander_arret();
	if (s->arret_demande)
		s->arret_demande();
	if (s->plain)
		evconnlistener_disable(s->plain);
	if (s->tls)
		evconnlistener_disable(s->tls);
	/* Connexions inactives fermées ; les autres finissent leur requête. */
	struct conn *c = s->conns;
	while (c) {
		struct conn *next = c->next;
		if (c->state == ST_RWS)
			conn_free(c); /* session abandonnée (mh_rws_abort) */
		else if ((c->state == ST_HEAD && !c->busy &&
			  evbuffer_get_length(bufferevent_get_input(c->bev)) == 0) ||
			 c->state == ST_WS || c->state == ST_LINGER)
			conn_close(c);
		c = next;
	}
	if (s->occupation.ouvertes == 0 && s->inflight == 0)
		event_base_loopexit(s->base, nullptr);
}

/* « hôte:port », « [v6]:port » → adresse. */
static int resolve_bind(const char *bind, struct sockaddr_storage *ss, int *len)
{
	char host[256], port[16];
	const char *colon = strrchr(bind, ':');
	if (!colon || strlen(colon + 1) >= sizeof port)
		return -1;
	size_t hl = (size_t)(colon - bind);
	if (hl >= sizeof host)
		return -1;
	memcpy(host, bind, hl);
	host[hl] = '\0';
	snprintf(port, sizeof port, "%s", colon + 1);
	char *h = host;
	if (h[0] == '[' && hl >= 2 && h[hl - 1] == ']') {
		h[hl - 1] = '\0';
		h++;
	}
	struct addrinfo hints = {0}, *res = nullptr;
	hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV | AI_PASSIVE;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(h, port, &hints, &res) != 0 || !res)
		return -1;
	memcpy(ss, res->ai_addr, res->ai_addrlen);
	*len = (int)res->ai_addrlen;
	freeaddrinfo(res);
	return 0;
}

/* Fin de la pause des écoutes (accept_error). */
static void accept_resume(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	struct server *s = arg;
	if (s->shutting_down)
		return;
	if (s->plain)
		evconnlistener_enable(s->plain);
	if (s->tls)
		evconnlistener_enable(s->tls);
}

/* accept a échoué (EMFILE, ENFILE, ENOBUFS…) : la connexion en attente reste dans la file du
 * noyau et l'écoute serait rappelée aussitôt, sans fin (un cœur plein, des centaines de Mo de
 * journal). Comme hyper : une ligne de journal par seconde au plus, et une pause d'une seconde
 * avant le prochain accept (P-12). */
static void accept_error(struct evconnlistener *l, void *arg)
{
	(void)l;
	struct server *s = arg;
	int e = EVUTIL_SOCKET_ERROR();
	double now = mh_now_s();
	if (now - s->accept_log_at >= 1.0) {
		s->accept_log_at = now;
		mh_error("accept : %s (écoute suspendue 1 s)", evutil_socket_error_to_string(e));
	}
	if (s->plain)
		evconnlistener_disable(s->plain);
	if (s->tls)
		evconnlistener_disable(s->tls);
	struct timeval one = {1, 0};
	if (!s->accept_pause || event_add(s->accept_pause, &one) != 0)
		accept_resume(-1, 0, s);
}

static struct evconnlistener *listen_on(struct server *s, const char *bind,
					evconnlistener_cb cb)
{
	struct sockaddr_storage ss;
	int len;
	if (resolve_bind(bind, &ss, &len) != 0) {
		mh_error("adresse d'écoute illisible : %s", bind);
		return nullptr;
	}
	struct evconnlistener *l =
	    evconnlistener_new_bind(s->base, cb, s,
				    LEV_OPT_CLOSE_ON_FREE | LEV_OPT_REUSEABLE | LEV_OPT_CLOSE_ON_EXEC, 511,
				    (struct sockaddr *)&ss, len);
	/* LEV_OPT_CLOSE_ON_EXEC : écoute et connexions acceptées (accept4 SOCK_CLOEXEC) fermées dans
	 * les programmes lancés par le hub (vbsd, smartctl, mh-poller) : P-11. */
	if (!l)
		mh_error("écoute impossible sur %s : %s", bind, strerror(errno));
	else
		evconnlistener_set_error_cb(l, accept_error);
	return l;
}

/* Renouvellement (backoffice.rs) : toutes les 6 h, tls::ensure ; certificat réémis → rechargé
 * (les connexions ouvertes gardent l'ancien contexte, compté par OpenSSL). */
static void tls_renew(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	struct server *s = arg;
	const mh_config *cfg = &s->app->cfg;
	mh_tls_material m;
	mh_buf err;
	mh_buf_init(&err, 0);
	if (mh_tls_ensure(cfg->tls_dir, cfg->tls_sans.v, cfg->tls_sans.n, &m, &err, nullptr) != 0) {
		mh_warn("renouvellement du certificat : %s", err.data ? err.data : "");
	} else {
		if (m.renewed) {
			mh_buf_reset(&err);
			SSL_CTX *ctx = mh_tls_server_ctx(&m, &err);
			if (ctx) {
				SSL_CTX_free(s->ssl);
				s->ssl = ctx;
				mh_info("certificat serveur renouvelé et rechargé");
			} else {
				mh_warn("rechargement du certificat : %s", err.data ? err.data : "");
			}
		}
		mh_tls_material_free(&m);
	}
	mh_buf_free(&err);
}

/* HTTPS de l'API des stations (document 13) : AC du hub, certificat renouvelé automatiquement.
 * Refus de l'AC (état partiel, clé non concordante…) : le HTTPS ne démarre pas, le reste du hub
 * oui ; jamais d'AC régénérée en silence. */
static void tls_start(struct server *s)
{
	const mh_config *cfg = &s->app->cfg;
	mh_tls_material m;
	mh_buf err;
	mh_buf_init(&err, 0);
	if (mh_tls_ensure(cfg->tls_dir, cfg->tls_sans.v, cfg->tls_sans.n, &m, &err, nullptr) != 0) {
		mh_error("%s", err.data ? err.data : "");
		mh_buf_free(&err);
		return;
	}
	s->ssl = mh_tls_server_ctx(&m, &err);
	if (!s->ssl) {
		mh_error("HTTPS des stations : %s", err.data ? err.data : "");
	} else {
		mh_buf j;
		mh_buf_init(&j, 0);
		for (size_t i = 0; i < m.meta.nsans; i++) {
			if (i)
				mh_buf_puts(&j, ", ");
			mh_buf_put(&j, m.meta.sans[i], m.meta.sansl[i]);
		}
		mh_info("HTTPS des stations sur %s (%s), empreinte SHA-256 de l'AC %s", cfg->tls_bind,
			j.data ? j.data : "", m.fp);
		mh_buf_free(&j);
		s->tls_renew = event_new(s->base, -1, EV_PERSIST, tls_renew, s);
		struct timeval tv = {6 * 3600, 0};
		if (s->tls_renew)
			event_add(s->tls_renew, &tv);
		s->tls = listen_on(s, cfg->tls_bind, accept_tls);
	}
	mh_tls_material_free(&m);
	mh_buf_free(&err);
}

static atomic_flag attente_occupee = ATOMIC_FLAG_INIT;

static void verifier_attente(mh_app *app, void *arg)
{
	/* Instantané du fil réseau. Un accès SQL lent ne retarde ni la
	 * lecture des connexions ni leur fermeture. */
	const mh_occupation *p = arg;
	mh_db *db = p ? mh_db_acquire(app->db, 1000) : nullptr;
	if (db) {
		size_t n = 0, limite = 0;
		const char *usage = mh_places_signal(p, &n, &limite);
		if (usage) {
			char message[256];
			snprintf(message, sizeof message, "%s, %zu places occupées sur %zu. Vérifier HUB_MAX_CONNECTIONS "
				"et la limite des fichiers ouverts.", usage, n, limite);
			mh_alert_raise(db, "hub:connexions", "warning", "hub", message);
		} else {
			mh_alert_resolve(db, "hub:connexions");
		}
		mh_db_release(app->db, db);
	}
	mh_attente_suivre(app, nullptr);
	mh_inscriptions_suivre(app);
	atomic_flag_clear(&attente_occupee);
}

/* Aperçus de l'assistant IA (ai_apercus.h) : absents des essais qui n'ont pas ses routes. */
void mh_ai_apercus_balayer(double maintenant) __attribute__((weak));
void mh_ai_apercus_effacer(void) __attribute__((weak));

static void tour_attente(evutil_socket_t fd, short ev, void *arg)
{
	(void)fd;
	(void)ev;
	if (mh_ai_apercus_balayer)
		mh_ai_apercus_balayer(mh_now_s());
	if (atomic_flag_test_and_set(&attente_occupee))
		return;
	struct server *s = arg;
	mh_occupation *copie = malloc(sizeof *copie);
	if (copie)
		*copie = s->occupation;
	if (mh_fond_lancer(s->app, verifier_attente, copie, free))
		atomic_flag_clear(&attente_occupee);
}

int mh_server_run(mh_app *app, void (*arret_demande)(void))
{
	struct server s;
	struct event *attente = nullptr;
	memset(&s, 0, sizeof s);
	s.app = app;
	s.places.max = app->cfg.max_connections_per_ip;
	s.arret_demande = arret_demande;
	if (!places_possibles(&s)) {
		mh_error("impossible de réserver les descripteurs de fichier du back-office");
		return -1;
	}
	int rc = -1;
	evthread_use_pthreads();
	signal(SIGPIPE, SIG_IGN);
	pthread_mutex_init(&s.mu, nullptr);
	pthread_cond_init(&s.cv, nullptr);
	s.base = event_base_new();
	if (!s.base)
		goto out;
	s.done_ev = event_new(s.base, -1, EV_PERSIST | EV_READ, done_cb, &s);
	s.sig_term = evsignal_new(s.base, SIGTERM, on_signal, &s);
	s.sig_int = evsignal_new(s.base, SIGINT, on_signal, &s);
	s.listen_retry = evtimer_new(s.base, listen_retry, &s);
	s.accept_pause = evtimer_new(s.base, accept_resume, &s);
	if (!s.done_ev || !s.sig_term || !s.sig_int || !s.listen_retry || !s.accept_pause)
		goto out;
	/* Au démarrage, la boucle ne tourne pas encore : ouverture directe, délais bornés. */
	listen_install(&s, listen_connect(app->cfg.database_url));
	event_add(s.done_ev, nullptr);
	event_add(s.sig_term, nullptr);
	event_add(s.sig_int, nullptr);
	if (app->cfg.tls_bind)
		tls_start(&s);
	s.plain = listen_on(&s, app->cfg.bind, accept_plain);
	if (!s.plain)
		goto out;
	mh_info("back-office (C) à l'écoute sur %s", app->cfg.bind);
	s.nthreads = app->cfg.workers;
	s.threads = calloc(s.nthreads, sizeof *s.threads);
	if (!s.threads)
		goto out;
	for (unsigned i = 0; i < s.nthreads; i++)
		if (pthread_create(&s.threads[i], nullptr, worker_main, &s) != 0) {
			s.nthreads = i;
			goto out;
		}
	attente = event_new(s.base, -1, EV_PERSIST, tour_attente, &s);
	struct timeval pause = {15, 0};
	if (!attente || event_add(attente, &pause))
		goto out;
	event_base_dispatch(s.base);
	rc = 0;
out:
	pthread_mutex_lock(&s.mu);
	s.stopping_workers = true;
	pthread_cond_broadcast(&s.cv);
	pthread_mutex_unlock(&s.mu);
	for (unsigned i = 0; i < s.nthreads; i++)
		pthread_join(s.threads[i], nullptr);
	free(s.threads);
	if (mh_ai_apercus_effacer)
		mh_ai_apercus_effacer();
	while (s.conns) {
		s.conns->busy = false;
		conn_free(s.conns);
	}
	mh_rwb_arreter(); /* toutes les sessions de la passerelle sont finies */
	listen_abandon(&s);
	/* Travaux rendus après la sortie de boucle (aucun : on attend inflight == 0). */
	if (s.plain)
		evconnlistener_free(s.plain);
	if (s.tls)
		evconnlistener_free(s.tls);
	if (attente)
		event_free(attente);
	if (s.tls_renew)
		event_free(s.tls_renew);
	if (s.ssl)
		SSL_CTX_free(s.ssl);
	if (s.listen_ev)
		event_free(s.listen_ev);
	if (s.listen_retry)
		event_free(s.listen_retry);
	if (s.accept_pause)
		event_free(s.accept_pause);
	if (s.listen_db)
		mh_db_close_single(s.listen_db);
	if (s.done_ev)
		event_free(s.done_ev);
	if (s.sig_term)
		event_free(s.sig_term);
	if (s.sig_int)
		event_free(s.sig_int);
	if (s.base)
		event_base_free(s.base);
	pthread_mutex_destroy(&s.mu);
	pthread_cond_destroy(&s.cv);
	libevent_global_shutdown();
	return rc;
}
