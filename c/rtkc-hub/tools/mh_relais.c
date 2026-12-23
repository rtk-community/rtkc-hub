/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Une base fixe explicitement choisie. Les deux côtés restent sur 127.0.0.1.
 * Toutes les transitions ont lieu sur la même boucle libevent. */
#include <arpa/inet.h>
#include <event2/bufferevent.h>
#include <event2/event.h>
#include <event2/listener.h>
#include <signal.h>
#include <stdio.h>
#include <strings.h>

#include "castercfg.h"
#include "http.h"
#include "ntrip.h"

#include "mh_common.h"

enum { MAX_CLIENTS = 64, MAX_ENTETE = 8192, MAX_FILE = 128 * 1024 };
static const struct timeval negotiation = {.tv_sec = 5}, silence = {.tv_sec = 15};
static const char refus[] = "HTTP/1.1 400 Bad Request\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
static const char echec[] = "HTTP/1.1 502 Bad Gateway\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
static const char succes[] = "HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n"
			     "Cache-Control: no-store\r\nConnection: close\r\n\r\n";

struct client {
	struct relais *relais;
	struct bufferevent *bev;
	struct event *limite;
	enum { REQUETE, ATTENTE, FLUX, VIDAGE } etat;
	size_t vu, blanc;
	bool ancien;
};

struct relais {
	struct event_base *base;
	struct sockaddr_in amont;
	struct timeval attente;
	const char *point;
	char hote[32];
	struct client clients[MAX_CLIENTS];
	struct bufferevent *source;
	struct event *inactivite, *abandon;
	mh_ntrip_body corps;
	bool ouvert, erreur;
};

static void arreter(struct relais *r)
{
	r->erreur = true;
	event_base_loopbreak(r->base);
}

static void retirer(struct client *c)
{
	struct relais *r = c->relais;
	bool abonne = c->etat == ATTENTE || c->etat == FLUX;
	if (c->limite)
		event_free(c->limite);
	bufferevent_free(c->bev);
	*c = (struct client){0};
	/* Une mauvaise requête ne doit jamais repousser l'échéance. */
	if (!abonne || !r->source)
		return;
	for (size_t i = 0; i < MAX_CLIENTS; i++)
		if (r->clients[i].etat == ATTENTE || r->clients[i].etat == FLUX)
			return;
	if (evtimer_add(r->abandon, &r->attente))
		arreter(r);
}

/* La fin de l'amont ne doit pas tronquer les derniers octets déjà en file. */
static void terminer(struct client *c, const char *reponse)
{
	c->etat = VIDAGE;
	if (bufferevent_disable(c->bev, EV_READ) ||
	    (reponse && bufferevent_write(c->bev, reponse, strlen(reponse))) ||
	    !evbuffer_get_length(bufferevent_get_output(c->bev)))
		retirer(c);
}

static void fermer_source(struct relais *r)
{
	evtimer_del(r->abandon);
	evtimer_del(r->inactivite);
	if (r->source)
		bufferevent_free(r->source);
	r->source = nullptr;
	r->ouvert = false;
	mh_buf_free(&r->corps.line);
	r->corps = (mh_ntrip_body){0};
	for (size_t i = 0; i < MAX_CLIENTS; i++) {
		struct client *c = &r->clients[i];
		if (c->etat == ATTENTE || c->etat == FLUX)
			terminer(c, c->etat == ATTENTE ? echec : nullptr);
	}
}

static void expiration(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	fermer_source(arg);
}

static void confirmer(struct client *c)
{
	const char *entete = c->ancien ? "ICY 200 OK\r\n" : succes;
	c->etat = FLUX;
	if (bufferevent_write(c->bev, entete, strlen(entete)))
		retirer(c);
}

static void diffuser(struct relais *r, const uint8_t *bloc, size_t n)
{
	for (size_t i = 0; i < MAX_CLIENTS; i++) {
		struct client *c = &r->clients[i];
		if (c->etat != FLUX)
			continue;
		size_t total;
		if (ckd_add(&total, evbuffer_get_length(bufferevent_get_output(c->bev)), n) ||
		    total > MAX_FILE || bufferevent_write(c->bev, bloc, n))
			retirer(c);
	}
}

/* Une réponse HTTP doit annoncer des données de correction. La limite de
 * lecture borne la tête entière, même si elle arrive ligne par ligne. */
NODISCARD static int entete_source(struct relais *r, struct evbuffer *in)
{
	size_t n = evbuffer_get_length(in);
	const char *p = (const char *)evbuffer_pullup(in, -1);
	if (!p)
		return -1;
	bool icy = n >= 3 && !memcmp(p, "ICY", 3);
	struct evbuffer_ptr fin = icy ? evbuffer_search(in, "\r\n", 2, nullptr) :
					evbuffer_search(in, "\r\n\r\n", 4, nullptr);
	if (fin.pos < 0)
		return n == MAX_ENTETE ? -1 : 0;
	if (icy) {
		if (fin.pos != 10 || memcmp(p, "ICY 200 OK", 10))
			return -1;
	} else {
		if (fin.pos < 12 || (memcmp(p, "HTTP/1.1 200", 12) && memcmp(p, "HTTP/1.0 200", 12)) ||
		    (p[12] != ' ' && p[12] != '\r'))
			return -1;
		bool type = false, transfert = false;
		const char *bout = p + fin.pos + 2;
		while (p < bout) {
			const char *lf = memchr(p, '\n', (size_t)(bout - p));
			if (!lf || lf == p || lf[-1] != '\r')
				return -1;
			const char *sep = memchr(p, ':', (size_t)(lf - p));
			if (sep) {
				mh_slice cle = {p, (size_t)(sep - p)};
				const char *v = sep + 1;
				while (v < lf - 1 && (*v == ' ' || *v == '\t'))
					v++;
				mh_slice valeur = {v, (size_t)(lf - 1 - v)};
				if (mh_slice_ieq(cle, "content-type")) {
					if (type || (!mh_slice_ieq(valeur, "gnss/data") &&
						     !mh_slice_ieq(valeur, "application/octet-stream")))
						return -1;
					type = true;
				} else if (mh_slice_ieq(cle, "transfer-encoding")) {
					if (transfert || !mh_slice_ieq(valeur, "chunked"))
						return -1;
					transfert = true;
				} else if (mh_slice_ieq(cle, "content-encoding") || mh_slice_ieq(cle, "content-length"))
					return -1;
			}
			p = lf + 1;
		}
		if (!type)
			return -1;
	}
	mh_ntrip_head h = {0};
	char erreur[128];
	if (mh_ntrip_head_step(in, false, &h, erreur, sizeof erreur) != 1 ||
	    mh_ntrip_head_check(&h, r->point, erreur, sizeof erreur))
		return -1;
	r->corps.chunked = h.chunked;
	r->corps.icy = h.icy_pending ? 2 : 0;
	return 1;
}

static void lire_source(struct bufferevent *bev, void *arg)
{
	struct relais *r = arg;
	struct evbuffer *in = bufferevent_get_input(bev);
	if (!r->ouvert) {
		int rc = entete_source(r, in);
		if (!rc)
			return;
		if (rc < 0 || evtimer_add(r->inactivite, &silence)) {
			fermer_source(r);
			return;
		}
		r->ouvert = true;
		for (size_t i = 0; i < MAX_CLIENTS; i++)
			if (r->clients[i].etat == ATTENTE)
				confirmer(&r->clients[i]);
	}
	for (;;) {
		uint8_t bloc[8192];
		size_t n;
		char erreur[128];
		int rc = mh_ntrip_body_step(&r->corps, in, false, bloc, sizeof bloc, &n, erreur, sizeof erreur);
		if (rc == 2)
			return;
		if (rc != 1 || evtimer_add(r->inactivite, &silence)) {
			fermer_source(r);
			return;
		}
		diffuser(r, bloc, n);
	}
}

static void evenement_source(struct bufferevent *bev, short quoi, void *arg)
{
	(void)bev;
	if (quoi & (BEV_EVENT_ERROR | BEV_EVENT_EOF | BEV_EVENT_TIMEOUT))
		fermer_source(arg);
}

static void ouvrir_source(struct relais *r)
{
	/* Rien dans cette requête ne vient d'un client. Aucun DNS, aucun proxy. */
	char requete[384];
	int n = snprintf(requete, sizeof requete,
			 "GET /%s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nUser-Agent: NTRIP RtkcHub-relais/" MH_VERSION
			 "\r\nNtrip-Version: Ntrip/2.0\r\nConnection: close\r\n\r\n",
			 r->point, (unsigned)ntohs(r->amont.sin_port));
	r->source = bufferevent_socket_new(r->base, -1, BEV_OPT_CLOSE_ON_FREE);
	if (!r->source || n < 0 || (size_t)n >= sizeof requete) {
		fermer_source(r);
		return;
	}
	mh_buf_init(&r->corps.line, 1024);
	bufferevent_setwatermark(r->source, EV_READ, 0, MAX_ENTETE);
	bufferevent_setcb(r->source, lire_source, nullptr, evenement_source, r);
	if (evtimer_add(r->inactivite, &negotiation) ||
	    bufferevent_socket_connect(r->source, (struct sockaddr *)&r->amont, sizeof r->amont) ||
	    bufferevent_enable(r->source, EV_READ | EV_WRITE) || bufferevent_write(r->source, requete, (size_t)n))
		fermer_source(r);
}

NODISCARD static bool autorise(const struct relais *r, const mh_http_head *h)
{
	if (h->method != MH_M_GET || h->target.n < 2 || h->target.p[0] != '/' ||
	    !mh_slice_eq((mh_slice){h->target.p + 1, h->target.n - 1}, r->point) ||
	    mh_http_count(h, "host") > 1 || (h->minor == 1 && !mh_http_get(h, "host")))
		return false;
	for (size_t i = 0; i < h->nheaders; i++) {
		mh_slice k = h->headers[i].name, v = h->headers[i].value;
		if (mh_slice_ieq(k, "host")) {
			if (!mh_slice_eq(v, r->hote) && !mh_slice_eq(v, "127.0.0.1"))
				return false;
		} else if (!mh_slice_ieq(k, "user-agent") && !mh_slice_ieq(k, "accept") &&
			   !mh_slice_ieq(k, "connection") && !mh_slice_ieq(k, "ntrip-version"))
			return false;
	}
	return true;
}

static void lire_client(struct bufferevent *bev, void *arg)
{
	struct client *c = arg;
	struct relais *r = c->relais;
	if (c->etat != REQUETE) {
		retirer(c);
		return;
	}
	struct evbuffer *in = bufferevent_get_input(bev);
	size_t n = evbuffer_get_length(in);
	const char *p = (const char *)evbuffer_pullup(in, -1);
	mh_http_head h;
	long rc = p && mh_http_head_a_analyser(p, n, &c->vu, &c->blanc) ? mh_http_parse_head(p, n, &h) : 0;
	if (!rc && n < MAX_ENTETE && p)
		return;
	event_free(c->limite);
	c->limite = nullptr;
	if (rc <= 0 || (size_t)rc != n || !autorise(r, &h)) {
		terminer(c, refus);
		return;
	}
	c->ancien = h.minor == 0;
	evbuffer_drain(in, n);
	c->etat = ATTENTE;
	evtimer_del(r->abandon);
	if (!r->source)
		ouvrir_source(r);
	else if (r->ouvert)
		confirmer(c);
}

static void ecrit_client(struct bufferevent *bev, void *arg)
{
	struct client *c = arg;
	if (c->etat == VIDAGE && !evbuffer_get_length(bufferevent_get_output(bev)))
		retirer(c);
}

static void fin_client(struct bufferevent *bev, short quoi, void *arg)
{
	(void)bev;
	(void)quoi;
	retirer(arg);
}

static void expiration_client(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	retirer(arg);
}

static void accepter(struct evconnlistener *listener, evutil_socket_t fd, struct sockaddr *adresse, int len, void *arg)
{
	(void)listener;
	struct relais *r = arg;
	size_t i = 0;
	while (i < MAX_CLIENTS && r->clients[i].bev)
		i++;
	if (i == MAX_CLIENTS || len != (int)sizeof(struct sockaddr_in) || adresse->sa_family != AF_INET ||
	    ((struct sockaddr_in *)adresse)->sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
		evutil_closesocket(fd);
		return;
	}
	struct client *c = &r->clients[i];
	c->bev = bufferevent_socket_new(r->base, fd, BEV_OPT_CLOSE_ON_FREE);
	if (!c->bev) {
		evutil_closesocket(fd);
		return;
	}
	c->relais = r;
	c->limite = evtimer_new(r->base, expiration_client, c);
	bufferevent_setwatermark(c->bev, EV_READ, 0, MAX_ENTETE);
	bufferevent_setcb(c->bev, lire_client, ecrit_client, fin_client, c);
	if (!c->limite || evtimer_add(c->limite, &negotiation) ||
	    bufferevent_set_timeouts(c->bev, nullptr, &negotiation) || bufferevent_enable(c->bev, EV_READ | EV_WRITE))
		retirer(c);
}

static void erreur_ecoute(struct evconnlistener *listener, void *arg)
{
	(void)listener;
	arreter(arg);
}

static void interruption(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct relais *r = arg;
	event_base_loopbreak(r->base);
}

NODISCARD static bool lancer(struct relais *r, const struct sockaddr_in *adresse)
{
	r->base = event_base_new();
	if (!r->base)
		return false;
	r->abandon = evtimer_new(r->base, expiration, r);
	r->inactivite = evtimer_new(r->base, expiration, r);
	struct event *fin = evsignal_new(r->base, SIGTERM, interruption, r);
	struct event *stop = evsignal_new(r->base, SIGINT, interruption, r);
	struct evconnlistener *listener = evconnlistener_new_bind(r->base, accepter, r,
	    LEV_OPT_CLOSE_ON_FREE | LEV_OPT_CLOSE_ON_EXEC | LEV_OPT_REUSEABLE, MAX_CLIENTS,
	    (const struct sockaddr *)adresse, sizeof *adresse);
	bool ok = false;
	if (listener && r->abandon && r->inactivite && fin && stop && !event_add(fin, nullptr) && !event_add(stop, nullptr)) {
		evconnlistener_set_error_cb(listener, erreur_ecoute);
		ok = event_base_dispatch(r->base) == 0 && !r->erreur;
		fermer_source(r);
		for (size_t i = 0; i < MAX_CLIENTS; i++)
			if (r->clients[i].bev)
				retirer(&r->clients[i]);
	}
	if (listener)
		evconnlistener_free(listener);
	if (fin)
		event_free(fin);
	if (stop)
		event_free(stop);
	if (r->abandon)
		event_free(r->abandon);
	if (r->inactivite)
		event_free(r->inactivite);
	event_base_free(r->base);
	return ok;
}

NODISCARD static bool nombre(const char *s, unsigned max, unsigned *out)
{
	*out = 0;
	if (!*s || *s == '0')
		return false;
	for (; *s; s++)
		if (*s < '0' || *s > '9' || ckd_mul(out, *out, 10u) || ckd_add(out, *out, (unsigned)(*s - '0')) || *out > max)
			return false;
	return true;
}

NODISCARD static bool point_fixe(const char *s)
{
	return mh_valid_mountpoint(s, strlen(s)) && strcmp(s, ".") && strcmp(s, "..") &&
	       strncasecmp(s, "NEAR", 4) && strncasecmp(s, "VRS", 3) && strncasecmp(s, "VBS", 3);
}

int main(int argc, char **argv)
{
	unsigned port, amont, ms;
	if (argc != 9 || strcmp(argv[1], "--ecoute") || !nombre(argv[2], 65535, &port) ||
	    strcmp(argv[3], "--amont-local") || !nombre(argv[4], 65535, &amont) || port == amont ||
	    strcmp(argv[5], "--point-fixe") || !point_fixe(argv[6]) ||
	    strcmp(argv[7], "--attente-ms") || !nombre(argv[8], 60000, &ms)) {
		if (fputs("mh-relais --ecoute PORT --amont-local PORT --point-fixe NOM --attente-ms DELAI\n", stderr) < 0)
			return 1;
		return 2;
	}
	struct sockaddr_in adresse = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
				      .sin_port = htons((uint16_t)port)};
	struct relais r = {.amont = adresse, .point = argv[6]};
	r.amont.sin_port = htons((uint16_t)amont);
	r.attente.tv_sec = (time_t)(ms / 1000);
	r.attente.tv_usec = (suseconds_t)((ms % 1000) * 1000);
	int n = snprintf(r.hote, sizeof r.hote, "127.0.0.1:%u", port);
	if (n < 0 || (size_t)n >= sizeof r.hote || signal(SIGPIPE, SIG_IGN) == SIG_ERR || !lancer(&r, &adresse)) {
		fputs("mh-relais indisponible\n", stderr);
		return 1;
	}
	return 0;
}
