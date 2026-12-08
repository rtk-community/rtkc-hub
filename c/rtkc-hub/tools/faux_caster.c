/*
 * Faux caster du banc : répond comme l'API d'administration du caster aux requêtes
 * du hub (mapi.rs), en boucle locale seulement, avec libevent (evhttp) :
 *
 *   GET  /adm/api/v1/<quoi>?user=…&password=…   → contenu de <dossier>/<quoi> (200), ou 404
 *        (ou identifiants en en-tête « Authorization: Basic », forme des pages récentes : /virtual)
 *   POST /adm/api/v1/<quoi>  (user, password…)  → contenu de <dossier>/<quoi>.post, ou
 *                                                 {"result": 0} ; la requête est journalisée
 *
 * Identifiants faux → 401. Journal (une ligne par requête, sans les identifiants) :
 *   « GET <quoi> » ou « POST <quoi> <autres champs du formulaire> »
 *
 *   faux-caster PORT DOSSIER JOURNAL [PORT_NTRIP]   (MAPI_USER, MAPI_PASSWORD dans l'environnement)
 *
 * Avec PORT_NTRIP : faux caster NTRIP pour la passerelle WebSocket des rovers (voir plus bas).
 *
 * Outil d'essai seulement, jamais livré. Il s'arrête sur SIGTERM.
 */
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/event.h>
#include <event2/listener.h>
#include <event2/http.h>
#include <event2/keyvalq_struct.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mh_common.h"

static const char *dir, *user, *password;
static FILE *journal;

static bool valid_name(const char *s)
{
	if (!*s || strlen(s) > 64)
		return false;
	for (; *s; s++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '_'))
			return false;
	return true;
}

static bool send_file(struct evhttp_request *req, const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	struct evbuffer *b = evbuffer_new();
	char tmp[8192];
	size_t n;
	while (b && (n = fread(tmp, 1, sizeof tmp, f)) > 0)
		if (evbuffer_add(b, tmp, n) != 0)
			break;
	fclose(f);
	if (!b)
		return false;
	if (evhttp_add_header(evhttp_request_get_output_headers(req), "Content-Type",
			      "application/json") != 0) {
		evbuffer_free(b);
		return false;
	}
	evhttp_send_reply(req, 200, "OK", b);
	evbuffer_free(b);
	return true;
}

/* Valeur d'un caractère base64, ou -1. */
static int b64v(char ch)
{
	return ch >= 'A' && ch <= 'Z' ? ch - 'A' : ch >= 'a' && ch <= 'z' ? ch - 'a' + 26 : ch >= '0' && ch <= '9' ? ch - '0' + 52
	       : ch == '+' ? 62 : ch == '/' ? 63 : -1;
}

/* « Authorization: Basic <base64 de user:password> » : vrai si ce sont les identifiants attendus. */
static bool basic_ok(struct evhttp_request *req)
{
	const char *h = evhttp_find_header(evhttp_request_get_input_headers(req), "Authorization");
	if (!h || strncmp(h, "Basic ", 6) != 0)
		return false;
	h += 6;
	char out[512];
	size_t k = 0;
	unsigned acc = 0;
	int bits = 0;
	for (; *h && *h != '='; h++) {
		int v = b64v(*h);
		if (v < 0 || k + 1 >= sizeof out)
			return false;
		acc = (acc << 6) | (unsigned)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			out[k++] = (char)((acc >> bits) & 0xffu);
		}
	}
	out[k] = 0;
	char *sep = strchr(out, ':');
	if (!sep)
		return false;
	*sep = 0;
	return !strcmp(out, user) && !strcmp(sep + 1, password);
}

static void handle(struct evhttp_request *req, void *arg)
{
	(void)arg;
	const char *uri = evhttp_request_get_uri(req);
	struct evhttp_uri *u = evhttp_uri_parse(uri);
	const char *path = u ? evhttp_uri_get_path(u) : nullptr;
	static const char PFX[] = "/adm/api/v1/";
	enum evhttp_cmd_type cmd = evhttp_request_get_command(req);
	struct evkeyvalq q = {0};
	char *form = nullptr;
	int code = 404;
	if (!path || strncmp(path, PFX, sizeof PFX - 1) != 0 || !valid_name(path + sizeof PFX - 1))
		goto out;
	const char *what = path + sizeof PFX - 1;
	if (cmd == EVHTTP_REQ_GET) {
		const char *query = evhttp_uri_get_query(u);
		if (evhttp_parse_query_str(query ? query : "", &q) != 0)
			goto out;
	} else if (cmd == EVHTTP_REQ_POST) {
		struct evbuffer *in = evhttp_request_get_input_buffer(req);
		size_t n = evbuffer_get_length(in);
		form = calloc(n + 1, 1);
		if (!form || (n && evbuffer_copyout(in, form, n) != (ev_ssize_t)n) ||
		    evhttp_parse_query_str(form, &q) != 0)
			goto out;
	} else {
		code = 405;
		goto out;
	}
	const char *qu = evhttp_find_header(&q, "user"), *qp = evhttp_find_header(&q, "password");
	bool basic = cmd == EVHTTP_REQ_GET && !qu && !qp && basic_ok(req);
	if (!basic && (!qu || !qp || strcmp(qu, user) != 0 || strcmp(qp, password) != 0)) {
		code = 401;
		goto out;
	}
	if (cmd == EVHTTP_REQ_GET) {
		fprintf(journal, "GET %s\n", what);
	} else {
		fprintf(journal, "POST %s", what);
		for (struct evkeyval *kv = q.tqh_first; kv; kv = kv->next.tqe_next)
			if (strcmp(kv->key, "user") != 0 && strcmp(kv->key, "password") != 0)
				fprintf(journal, " %s=%s", kv->key, kv->value);
		fputc('\n', journal);
	}
	fflush(journal);
	char file[4096];
	snprintf(file, sizeof file, "%s/%s%s", dir, what, cmd == EVHTTP_REQ_POST ? ".post" : "");
	if (send_file(req, file)) {
		code = 0;
	} else if (cmd == EVHTTP_REQ_POST) {
		struct evbuffer *b = evbuffer_new();
		if (b && evbuffer_add_printf(b, "{\"result\":0}") > 0 &&
		    evhttp_add_header(evhttp_request_get_output_headers(req), "Content-Type",
				      "application/json") == 0) {
			evhttp_send_reply(req, 200, "OK", b);
			code = 0;
		}
		if (b)
			evbuffer_free(b);
	}
out:
	if (code)
		evhttp_send_error(req, code, nullptr);
	evhttp_clear_headers(&q);
	free(form);
	if (u)
		evhttp_uri_free(u);
}


/* ------------------------------------------------------------------ mode NTRIP (passerelle) */

/* Client NTRIP (passerelle WebSocket des rovers du hub) : tête de la requête lue jusqu'à la
 * ligne vide, puis réponse tirée de <dossier>/ntrip_<montage>.tete (octets tels quels),
 * .donnees (octets en hexadécimal, envoyés après la tête) et .fin (« fermer » : connexion fermée
 * après l'envoi ; « garder » : gardée ouverte ; « muet » : rien n'est envoyé, connexion gardée).
 * Montage sans fichier .tete : « SOURCETABLE 200 OK » puis fermeture. Journal :
 *   NTRIP <requête échappée>        à la fin de la tête
 *   NTRIP-RECU <octets échappés>    octets reçus ensuite (GGA relayées)
 *   NTRIP-FIN                       fermeture par le client */
struct ncli {
	struct bufferevent *bev;
	bool head_done;
	bool close_after;
};

static void journal_esc(const char *pfx, const unsigned char *p, size_t n)
{
	fputs(pfx, journal);
	for (size_t i = 0; i < n; i++) {
		unsigned char ch = p[i];
		if (ch == '\r')
			fputs("\\r", journal);
		else if (ch == '\n')
			fputs("\\n", journal);
		else if (ch == '\\')
			fputs("\\\\", journal);
		else if (ch >= 32 && ch < 127)
			fputc(ch, journal);
		else
			fprintf(journal, "\\x%02x", ch);
	}
	fputc('\n', journal);
	fflush(journal);
}

static char *read_small(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return nullptr;
	char *b = malloc(65536);
	*n = b ? fread(b, 1, 65535, f) : 0;
	fclose(f);
	if (b)
		b[*n] = '\0';
	return b;
}

static int hexv(char ch)
{
	return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
}

static void ncli_free(struct ncli *c)
{
	bufferevent_free(c->bev);
	free(c);
}

static void ncli_write_cb(struct bufferevent *bev, void *arg)
{
	struct ncli *c = arg;
	if (c->close_after && evbuffer_get_length(bufferevent_get_output(bev)) == 0)
		ncli_free(c);
}

static void ncli_answer(struct ncli *c, const char *mount)
{
	char p[4096];
	size_t n = 0;
	snprintf(p, sizeof p, "%s/ntrip_%s.fin", dir, mount);
	char *fin = read_small(p, &n);
	bool muet = fin && !strncmp(fin, "muet", 4), garder = fin && !strncmp(fin, "garder", 6);
	free(fin);
	if (muet)
		return;
	snprintf(p, sizeof p, "%s/ntrip_%s.tete", dir, mount);
	char *tete = read_small(p, &n);
	if (!tete) {
		/* .tetehex : tête donnée en hexadécimal (octets qui ne sont pas de l'UTF-8). */
		snprintf(p, sizeof p, "%s/ntrip_%s.tetehex", dir, mount);
		char *hx = read_small(p, &n);
		if (hx) {
			size_t k = 0;
			for (size_t i = 0; i + 1 < n; i += 2) {
				int h = hexv(hx[i]), l = hexv(hx[i + 1]);
				if (h < 0 || l < 0)
					break;
				hx[k++] = (char)(h * 16 + l);
			}
			tete = hx;
			n = k;
		}
	}
	if (!tete) {
		static const char ST[] = "SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\nENDSOURCETABLE\r\n";
		bufferevent_write(c->bev, ST, sizeof ST - 1);
		c->close_after = true;
		return;
	}
	bufferevent_write(c->bev, tete, n);
	free(tete);
	snprintf(p, sizeof p, "%s/ntrip_%s.donnees", dir, mount);
	char *hx = read_small(p, &n);
	if (hx) {
		unsigned char *raw = malloc(n / 2 + 1);
		size_t k = 0;
		for (size_t i = 0; raw && i + 1 < n; i += 2) {
			int h = hexv(hx[i]), l = hexv(hx[i + 1]);
			if (h < 0 || l < 0)
				break;
			raw[k++] = (unsigned char)(h * 16 + l);
		}
		if (raw)
			bufferevent_write(c->bev, raw, k);
		free(raw);
		free(hx);
	}
	c->close_after = !garder;
}

static void ncli_read_cb(struct bufferevent *bev, void *arg)
{
	struct ncli *c = arg;
	struct evbuffer *in = bufferevent_get_input(bev);
	if (!c->head_done) {
		struct evbuffer_ptr e = evbuffer_search(in, "\r\n\r\n", 4, nullptr);
		if (e.pos < 0) {
			if (evbuffer_get_length(in) > 16384)
				ncli_free(c);
			return;
		}
		size_t hl = (size_t)e.pos + 4;
		unsigned char *h = malloc(hl + 1);
		if (!h) {
			ncli_free(c);
			return;
		}
		evbuffer_remove(in, h, hl);
		h[hl] = '\0';
		journal_esc("NTRIP ", h, hl);
		c->head_done = true;
		char mount[80] = "";
		if (!strncmp((char *)h, "GET /", 5)) {
			size_t i = 0;
			while (i + 1 < sizeof mount && h[5 + i] && h[5 + i] != ' ' && h[5 + i] != '\r')
				mount[i] = (char)h[5 + i], i++;
			mount[i] = '\0';
		}
		free(h);
		bool ok = mount[0] != '\0';
		for (const char *q = mount; *q && ok; q++)
			ok = (*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9') || *q == '_' ||
			     *q == '-' || *q == '.';
		ncli_answer(c, ok ? mount : "-");
		if (c->close_after && evbuffer_get_length(bufferevent_get_output(bev)) == 0) {
			ncli_free(c);
			return;
		}
	}
	size_t n = evbuffer_get_length(in);
	if (n) {
		unsigned char *b = malloc(n);
		if (b) {
			evbuffer_remove(in, b, n);
			journal_esc("NTRIP-RECU ", b, n);
			free(b);
		}
	}
}

static void ncli_event_cb(struct bufferevent *bev, short what, void *arg)
{
	(void)bev;
	if (what & (BEV_EVENT_EOF | BEV_EVENT_ERROR)) {
		fputs("NTRIP-FIN\n", journal);
		fflush(journal);
		ncli_free(arg);
	}
}

static void ntrip_accept(struct evconnlistener *l, evutil_socket_t fd, struct sockaddr *sa, int len, void *arg)
{
	(void)l;
	(void)sa;
	(void)len;
	struct event_base *base = arg;
	struct ncli *c = calloc(1, sizeof *c);
	if (!c) {
		evutil_closesocket(fd);
		return;
	}
	c->bev = bufferevent_socket_new(base, fd, BEV_OPT_CLOSE_ON_FREE);
	if (!c->bev) {
		evutil_closesocket(fd);
		free(c);
		return;
	}
	bufferevent_setcb(c->bev, ncli_read_cb, ncli_write_cb, ncli_event_cb, c);
	bufferevent_enable(c->bev, EV_READ | EV_WRITE);
}

static void on_term(evutil_socket_t s, short ev, void *arg)
{
	(void)s;
	(void)ev;
	event_base_loopbreak(arg);
}

int main(int argc, char **argv)
{
	if (argc != 4 && argc != 5) {
		fprintf(stderr, "faux-caster PORT DOSSIER JOURNAL [PORT_NTRIP]\n");
		return 2;
	}
	dir = argv[2];
	user = getenv("MAPI_USER") ? getenv("MAPI_USER") : "admin";
	password = getenv("MAPI_PASSWORD");
	journal = fopen(argv[3], "a");
	long port = strtol(argv[1], nullptr, 10);
	if (!password || !journal || port <= 0 || port > 65535)
		return 2;
	struct event_base *base = event_base_new();
	struct evhttp *http = base ? evhttp_new(base) : nullptr;
	struct event *term = base ? evsignal_new(base, SIGTERM, on_term, base) : nullptr;
	if (!http || !term || event_add(term, nullptr) != 0 ||
	    evhttp_bind_socket(http, "127.0.0.1", (uint16_t)port) != 0) {
		fprintf(stderr, "faux-caster : écoute impossible sur 127.0.0.1:%ld\n", port);
		return 1;
	}
	evhttp_set_gencb(http, handle, nullptr);
	struct evconnlistener *nl = nullptr;
	if (argc == 5) {
		long np = strtol(argv[4], nullptr, 10);
		struct sockaddr_in sin = {.sin_family = AF_INET, .sin_port = htons((uint16_t)np)};
		sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		nl = np > 0 && np <= 65535 ? evconnlistener_new_bind(base, ntrip_accept, base, LEV_OPT_CLOSE_ON_FREE | LEV_OPT_REUSEABLE,
								     16, (struct sockaddr *)&sin, sizeof sin)
					   : nullptr;
		if (!nl) {
			fprintf(stderr, "faux-caster : écoute NTRIP impossible sur 127.0.0.1:%ld\n", np);
			return 1;
		}
	}
	event_base_dispatch(base);
	if (nl)
		evconnlistener_free(nl);
	event_free(term);
	evhttp_free(http);
	event_base_free(base);
	fclose(journal);
	return 0;
}
