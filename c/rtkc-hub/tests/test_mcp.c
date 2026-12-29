/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du serveur MCP (mh-mcp) : les deux essais de crates/hub/src/bin/mcp.rs repris
 * (protocole sans hub ; appel vers un faux hub sur 127.0.0.1), puis la configuration
 * (Hub::from_env), la troncature, les adresses (url), le JSON (serde_json : relecture, erreurs,
 * écriture compacte et « pretty ») et la lecture des réponses HTTP. Les valeurs attendues sont
 * celles du programme Rust (relevées sur lui) ; la comparaison complète en service est faite par
 * tools/compare_mcp.py.
 *
 * Écart voulu avec le Rust (29/11/2026) : propose et help, faux dans mcp.rs, sont corrigés en C
 * (CORRIGES de tools/mcp_tools.py) ; leurs essais vérifient ici le comportement corrigé. L'outil
 * reports du Rust n'est plus annoncé (RETIRES) : son appel répond « outil inconnu ». Autre écart
 * voulu (27/12/2026) : le jeton ne part ni en clair hors de ce poste, ni vers un autre hôte.
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "buf.h"
#include "mcp.h"
#include "mcp_http.h"
#include "mcp_json.h"
#include "mcp_url.h"

#include <sys/stat.h>

#include "c_port/rtkc_noms.h"

static int checks, failures;

#define CHECK(c)                                                                       \
	do {                                                                           \
		checks++;                                                              \
		if (!(c)) {                                                            \
			failures++;                                                    \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                      \
	} while (0)

#define CHECK_STR(a, b)                                                                                \
	do {                                                                                           \
		checks++;                                                                              \
		const char *a_ = (a), *b_ = (b);                                                       \
		if (!a_ || strcmp(a_, b_) != 0) {                                                      \
			failures++;                                                                    \
			fprintf(stderr, "ÉCHEC %s:%d : « %s » au lieu de « %s »\n", __FILE__, __LINE__, \
				a_ ? a_ : "(nul)", b_);                                                \
		}                                                                                      \
	} while (0)

static mj *parse(const char *s)
{
	mh_buf e;
	mh_buf_init(&e, 0);
	mj *v = mj_parse(s, strlen(s), &e);
	mh_buf_free(&e);
	return v;
}

/* handle() sur un texte JSON, réponse écrite en compact (ou "" pour aucune réponse). */
static char *handle_txt(const mcp_hub *hub, const char *err, const char *msg)
{
	mj *m = parse(msg);
	if (!m)
		return nullptr;
	mj *r = mcp_handle(hub, err, m);
	mj_free(m);
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_buf_putc(&b, 0);
	b.len = 0;
	if (r)
		mj_write(r, &b);
	mj_free(r);
	mh_buf_putc(&b, 0);
	return mh_buf_steal(&b, nullptr);
}

/* ------------------------------------------------------------------ protocole_sans_hub */

static void test_protocole_sans_hub(void)
{
	char *init = handle_txt(nullptr, "pas de jeton", "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}");
	CHECK(init && strstr(init, "\"protocolVersion\":\"2025-06-18\""));
	CHECK(init && strstr(init, "\"serverInfo\":{\"name\":\"rtkc\",\"version\":\"" MH_VERSION "\"}"));
	free(init);
	char *notif = handle_txt(nullptr, "pas de jeton", "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}");
	CHECK_STR(notif, "");
	free(notif);
	char *list = handle_txt(nullptr, "pas de jeton", "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}");
	CHECK(list && strstr(list, "\"name\":\"brief\"") && strstr(list, "\"name\":\"propose\"") &&
	      strstr(list, "\"name\":\"sky\""));
	/* Écart voulu avec mcp.rs : propose demande les champs du hub, help n'a plus de paramètre. */
	CHECK(list && strstr(list, "\"required\":[\"kind\",\"title\",\"rationale\"]") && !strstr(list, "\"reason\"") &&
	      !strstr(list, "\"payload\""));
	CHECK(list && strstr(list, "{\"description\":\"Manuel du hub (manuel des opérateurs /manuel, en français) : la page "
				   "entière en HTML, table des matières puis texte, tronquée à la limite des réponses.\","
				   "\"inputSchema\":{\"properties\":{},\"type\":\"object\"},\"name\":\"help\"}"));
	/* Écart voulu avec mcp.rs : reports n'est plus annoncé, sa route est refusée à un compte IA. */
	CHECK(list && !strstr(list, "\"name\":\"reports\"") && !strstr(list, "/api/v1/reports"));
	free(list);
	char *retire = handle_txt(nullptr, "pas de jeton",
				  "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/call\",\"params\":{\"name\":\"reports\",\"arguments\":{}}}");
	CHECK_STR(retire, "{\"error\":{\"code\":-32602,\"message\":\"outil inconnu : reports\"},\"id\":5,\"jsonrpc\":\"2.0\"}");
	free(retire);
	char *call = handle_txt(nullptr, "pas de jeton",
				"{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"brief\",\"arguments\":{}}}");
	CHECK_STR(call, "{\"id\":3,\"jsonrpc\":\"2.0\",\"result\":{\"content\":[{\"text\":\"configuration : pas de "
			"jeton\",\"type\":\"text\"}],\"isError\":true}}");
	free(call);
	char *unk = handle_txt(nullptr, "pas de jeton",
			       "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"rover_trace\"}}");
	CHECK_STR(unk, "{\"error\":{\"code\":-32602,\"message\":\"outil inconnu : rover_trace\"},\"id\":4,\"jsonrpc\":\"2.0\"}");
	free(unk);
	char *m = handle_txt(nullptr, "x", "{\"id\":\"a\",\"method\":\"zz\"}");
	CHECK_STR(m, "{\"error\":{\"code\":-32601,\"message\":\"méthode inconnue : zz\"},\"id\":\"a\",\"jsonrpc\":\"2.0\"}");
	free(m);
	char *p = handle_txt(nullptr, "x", "{\"id\":null,\"method\":\"ping\"}");
	CHECK_STR(p, "{\"id\":null,\"jsonrpc\":\"2.0\",\"result\":{}}");
	free(p);
	char *arr = handle_txt(nullptr, "x", "[{\"id\":1,\"method\":\"ping\"}]");
	CHECK_STR(arr, "");
	free(arr);

	/* lignes : JSON invalide (messages de serde_json relevés sur le Rust), lignes vides */
	static const struct {
		const char *in, *out;
	} L[] = {
		{"{", "{\"error\":{\"code\":-32700,\"message\":\"JSON invalide : EOF while parsing an object at line 1 column 1\"},\"id\":null,\"jsonrpc\":\"2.0\"}\n"},
		{"{\"a\":1}x", "{\"error\":{\"code\":-32700,\"message\":\"JSON invalide : trailing characters at line 1 column 8\"},\"id\":null,\"jsonrpc\":\"2.0\"}\n"},
		{"\"\\ud800\"", "{\"error\":{\"code\":-32700,\"message\":\"JSON invalide : unexpected end of hex escape at line 1 column 8\"},\"id\":null,\"jsonrpc\":\"2.0\"}\n"},
		{"1e999", "{\"error\":{\"code\":-32700,\"message\":\"JSON invalide : number out of range at line 1 column 5\"},\"id\":null,\"jsonrpc\":\"2.0\"}\n"},
		{"[1,]", "{\"error\":{\"code\":-32700,\"message\":\"JSON invalide : trailing comma at line 1 column 4\"},\"id\":null,\"jsonrpc\":\"2.0\"}\n"},
		{"   \t", ""},
		{"", ""},
		{" {\"id\":1,\"method\":\"ping\"} ", "{\"id\":1,\"jsonrpc\":\"2.0\",\"result\":{}}\n"},
	};
	for (size_t i = 0; i < sizeof L / sizeof L[0]; i++) {
		mh_buf o;
		mh_buf_init(&o, 0);
		mcp_line(nullptr, "x", L[i].in, strlen(L[i].in), &o);
		mh_buf_putc(&o, 0);
		CHECK_STR(o.data, L[i].out);
		mh_buf_free(&o);
	}
	char deep[300];
	memset(deep, '[', 128);
	memset(deep + 128, ']', 128);
	mh_buf o;
	mh_buf_init(&o, 0);
	mcp_line(nullptr, "x", deep, 256, &o);
	mh_buf_putc(&o, 0);
	CHECK(o.data && strstr(o.data, "recursion limit exceeded at line 1 column 128"));
	mh_buf_free(&o);
	mh_buf_init(&o, 0);
	mcp_list_tools(&o);
	mh_buf_putc(&o, 0);
	CHECK(o.data && !strncmp(o.data, "brief          Résumé", strlen("brief          Résumé")));
	mh_buf_free(&o);
}

/* ------------------------------------------------------------------ appel_vers_un_faux_hub */

typedef struct {
	int ls;
	char req[4096];
	const char *rep;
} faux;

static void *faux_hub(void *arg)
{
	faux *f = arg;
	int c = accept(f->ls, nullptr, nullptr);
	if (c < 0)
		return nullptr;
	size_t n = 0;
	/* en-têtes, puis le corps annoncé par content-length */
	for (;;) {
		const char *fin = strstr(f->req, "\r\n\r\n");
		if (fin) {
			const char *cl = strstr(f->req, "\r\ncontent-length: ");
			size_t want = (size_t)(fin + 4 - f->req) + (cl && cl < fin ? strtoul(cl + 18, nullptr, 10) : 0);
			if (n >= want)
				break;
		}
		if (n >= sizeof f->req - 1)
			break;
		ssize_t k = read(c, f->req + n, sizeof f->req - 1 - n);
		if (k <= 0)
			break;
		n += (size_t)k;
		f->req[n] = 0;
	}
	size_t rl = strlen(f->rep);
	if (write(c, f->rep, rl) != (ssize_t)rl)
		f->req[0] = 0;
	close(c);
	return nullptr;
}

static int ecoute(int *port)
{
	int s = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t al = sizeof a;
	if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) != 0 || listen(s, 4) != 0 ||
	    getsockname(s, (struct sockaddr *)&a, &al) != 0) {
		if (s >= 0)
			close(s);
		return -1;
	}
	*port = ntohs(a.sin_port);
	return s;
}

static void test_appel_vers_un_faux_hub(void)
{
	faux f = {.rep = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 33\r\nConnection: "
			 "close\r\n\r\n{\"bases\":[{\"mountpoint\":\"CT01\"}]}"};
	int port = 0;
	f.ls = ecoute(&port);
	CHECK(f.ls >= 0);
	if (f.ls < 0)
		return;
	char url[64];
	snprintf(url, sizeof url, "http://127.0.0.1:%d", port);
	CHECK(setenv("HUB_URL", url, 1) == 0);
	CHECK(setenv("RTKC_TOKEN", "ai1.abcdefghijkl.abcdefghijklmnopqrstuvwxyz012345", 1) == 0);
	CHECK(unsetenv("HUB_CA_FILE") == 0 && unsetenv("RTKC_MCP_MAX_CHARS") == 0 &&
	      unsetenv("RTKC_MCP_MAX_CHARS") == 0);
	mcp_hub hub;
	mh_buf err;
	mh_buf_init(&err, 0);
	CHECK(mcp_hub_from_env(&hub, &err) == 0);
	mh_buf_free(&err);
	pthread_t th;
	CHECK(pthread_create(&th, nullptr, faux_hub, &f) == 0);
	char *out = handle_txt(&hub, nullptr,
			       "{\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"qc\",\"arguments\":{\"mountpoint\":"
			       "\"CT01\",\"hours\":2}}}");
	CHECK(pthread_join(th, nullptr) == 0);
	CHECK(out && strstr(out, "CT01") && !strstr(out, "isError"));
	CHECK_STR(out, "{\"id\":1,\"jsonrpc\":\"2.0\",\"result\":{\"content\":[{\"text\":\"{\\n  \\\"bases\\\": [\\n    "
		       "{\\n      \\\"mountpoint\\\": \\\"CT01\\\"\\n    }\\n  ]\\n}\",\"type\":\"text\"}]}}");
	free(out);
	CHECK(!strncmp(f.req, "GET /api/v1/bases/CT01/qc?hours=2 HTTP/1.1\r\n", 44));
	CHECK(strstr(f.req, "authorization: Bearer ai1.") != nullptr);
	CHECK(strstr(f.req, "\r\naccept: */*\r\nuser-agent: RtkcMcp/" MH_VERSION "\r\nhost: 127.0.0.1:") != nullptr);
	/* Mountpoint invalide : refusé avant tout appel. */
	char *bad = handle_txt(&hub, nullptr,
			       "{\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"qc\",\"arguments\":{\"mountpoint\":\"../x\"}}}");
	CHECK_STR(bad, "{\"id\":2,\"jsonrpc\":\"2.0\",\"result\":{\"content\":[{\"text\":\"mountpoint absent ou "
		       "invalide\",\"type\":\"text\"}],\"isError\":true}}");
	free(bad);
	/* Erreur HTTP : code, raison, corps tronqué à 500 caractères. */
	static char rep404[1200];
	char corps[701];
	memset(corps, 'z', 700);
	corps[700] = 0;
	snprintf(rep404, sizeof rep404, "HTTP/1.1 404 Pas trouvé\r\ncontent-length: 700\r\n\r\n%s", corps);
	f.rep = rep404;
	f.req[0] = 0;
	CHECK(pthread_create(&th, nullptr, faux_hub, &f) == 0);
	char *e404 = handle_txt(&hub, nullptr, "{\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"bases\"}}");
	CHECK(pthread_join(th, nullptr) == 0);
	CHECK(e404 && strstr(e404, "\"text\":\"hub : HTTP 404 Not Found zzz") && strstr(e404, "z\\n… [tronqué à 500 caractères]\""));
	free(e404);
	/* Proposition : POST, corps compact aux clés triées. Écart voulu avec mcp.rs : le corps porte
	 * les champs de NewProposal du hub (kind, mountpoint, params, title, rationale, evidence)
	 * présents dans les arguments, et rien d'autre (ni reason ni payload, que le hub ignorerait). */
	f.rep = "HTTP/1.1 200 OK\r\ncontent-length: 8\r\n\r\n{\"id\":7}";
	f.req[0] = 0;
	CHECK(pthread_create(&th, nullptr, faux_hub, &f) == 0);
	char *pr = handle_txt(&hub, nullptr,
			      "{\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"propose\",\"arguments\":{\"title\":\"T é\","
			      "\"rationale\":\"R\",\"params\":{\"state\":\"degraded\"},\"kind\":\"set_state\",\"mountpoint\":\"CT01\","
			      "\"evidence\":[1,{\"b\":null}],\"reason\":\"r\",\"payload\":{\"x\":1}}}}");
	CHECK(pthread_join(th, nullptr) == 0);
	CHECK(pr && strstr(pr, "\\\"id\\\": 7") && !strstr(pr, "isError"));
	free(pr);
	CHECK(!strncmp(f.req, "POST /api/v1/agent/proposals HTTP/1.1\r\ncontent-type: application/json\r\nauthorization: Bearer ",
		       strlen("POST /api/v1/agent/proposals HTTP/1.1\r\ncontent-type: application/json\r\nauthorization: Bearer ")));
	static const char corps_pr[] = "{\"evidence\":[1,{\"b\":null}],\"kind\":\"set_state\",\"mountpoint\":\"CT01\","
				       "\"params\":{\"state\":\"degraded\"},\"rationale\":\"R\",\"title\":\"T é\"}";
	char cl_pr[48];
	snprintf(cl_pr, sizeof cl_pr, "\r\ncontent-length: %zu\r\n", strlen(corps_pr));
	CHECK(strstr(f.req, cl_pr) != nullptr);
	const char *fin_pr = strstr(f.req, "\r\n\r\n");
	CHECK(fin_pr && !strcmp(fin_pr + 4, corps_pr));
	/* Proposition sans argument : corps vide « {} », le hub dit ce qui manque. */
	f.rep = "HTTP/1.1 400 Bad Request\r\ncontent-length: 7\r\n\r\nmanque.";
	f.req[0] = 0;
	CHECK(pthread_create(&th, nullptr, faux_hub, &f) == 0);
	char *pv = handle_txt(&hub, nullptr, "{\"id\":6,\"method\":\"tools/call\",\"params\":{\"name\":\"propose\"}}");
	CHECK(pthread_join(th, nullptr) == 0);
	CHECK(pv && strstr(pv, "\"text\":\"hub : HTTP 400 Bad Request manque.\"") && strstr(pv, "\"isError\":true"));
	free(pv);
	CHECK(strstr(f.req, "\r\ncontent-length: 2\r\n") != nullptr);
	fin_pr = strstr(f.req, "\r\n\r\n");
	CHECK(fin_pr && !strcmp(fin_pr + 4, "{}"));
	/* Aide : écart voulu avec mcp.rs (/api/v1/help n'existe pas) : le manuel des opérateurs /manuel
	 * (pas /aide, page publique Vigie éteinte par défaut sur le hub C), sans paramètre (un « q » éventuel n'est pas transmis) ; une page HTML revient en texte brut. */
	f.rep = "HTTP/1.1 200 OK\r\ncontent-type: text/html\r\ncontent-length: 24\r\n\r\n<!doctype html><p>A</p>\n";
	f.req[0] = 0;
	CHECK(pthread_create(&th, nullptr, faux_hub, &f) == 0);
	char *ai = handle_txt(&hub, nullptr,
			      "{\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"help\",\"arguments\":{\"q\":\"rtk\"}}}");
	CHECK(pthread_join(th, nullptr) == 0);
	CHECK_STR(ai, "{\"id\":7,\"jsonrpc\":\"2.0\",\"result\":{\"content\":[{\"text\":\"<!doctype html><p>A</p>\\n\","
		      "\"type\":\"text\"}]}}");
	free(ai);
	CHECK(!strncmp(f.req, "GET /manuel HTTP/1.1\r\n", strlen("GET /manuel HTTP/1.1\r\n")));
	close(f.ls);
	/* Hub fermé : connexion refusée. */
	char *ref = handle_txt(&hub, nullptr, "{\"id\":5,\"method\":\"tools/call\",\"params\":{\"name\":\"brief\"}}");
	char attendu[256];
	snprintf(attendu, sizeof attendu,
		 "hub injoignable : error sending request for url (http://127.0.0.1:%d/api/v1/agent/brief)", port);
	CHECK(ref && strstr(ref, attendu));
	free(ref);
	mcp_hub_free(&hub);
}

/* ------------------------------------------------------------------ configuration */

static void from_env_err(const char *attendu)
{
	mcp_hub h;
	mh_buf err;
	mh_buf_init(&err, 0);
	int r = mcp_hub_from_env(&h, &err);
	CHECK(r == -1);
	mh_buf_putc(&err, 0);
	CHECK_STR(err.data, attendu);
	mh_buf_free(&err);
	if (r == 0)
		mcp_hub_free(&h);
}

static void test_config(void)
{
	CHECK(unsetenv("HUB_URL") == 0 && unsetenv("RTKC_TOKEN") == 0 && unsetenv("RTKC_TOKEN_FILE") == 0);
	CHECK(unsetenv("RTKC_TOKEN") == 0 && unsetenv("RTKC_TOKEN_FILE") == 0);
	CHECK(unsetenv("RTKC_MCP_MAX_CHARS") == 0);
	from_env_err("HUB_URL manquant (ex. https://192.168.1.7:8443)");
	CHECK(setenv("HUB_URL", "http://127.0.0.1:1///", 1) == 0);
	from_env_err("RTKC_TOKEN ou RTKC_TOKEN_FILE manquant");
	CHECK(setenv("RTKC_TOKEN", " \t ", 1) == 0);
	from_env_err("RTKC_TOKEN ou RTKC_TOKEN_FILE manquant");
	CHECK(setenv("RTKC_TOKEN_FILE", "/nonexistent/mcp-jeton", 1) == 0);
	from_env_err("lecture de /nonexistent/mcp-jeton : No such file or directory (os error 2)");
	CHECK(setenv("RTKC_TOKEN", "eyJhbGciOi.x", 1) == 0);
	from_env_err("le jeton doit être un jeton d'agent (ai1.…)");
	CHECK(setenv("RTKC_TOKEN", "  ai1.x  ", 1) == 0);
	CHECK(setenv("HUB_CA_FILE", "/nonexistent/ac.pem", 1) == 0);
	from_env_err("lecture de /nonexistent/ac.pem : No such file or directory (os error 2)");
	char tmp[] = "/tmp/test-mcp-XXXXXX";
	int fd = mkstemp(tmp);
	CHECK(fd >= 0);
	static const char BAD[] = "-----BEGIN CERTIFICATE-----\nAAAA\n-----END CERTIFICATE-----\n";
	CHECK(fd >= 0 && write(fd, BAD, sizeof BAD - 1) == (ssize_t)(sizeof BAD - 1));
	if (fd >= 0)
		close(fd);
	CHECK(setenv("HUB_CA_FILE", tmp, 1) == 0);
	from_env_err("builder error");
	CHECK(unlink(tmp) == 0);
	CHECK(unsetenv("HUB_CA_FILE") == 0);
	static const struct {
		const char *v;
		size_t n;
	} M[] = {{"abc", 60000}, {"+40", 40}, {"-1", 60000}, {"0", 0}, {"18446744073709551616", 60000},
		 {"18446744073709551615", 18446744073709551615u}, {" 40", 60000}, {"", 60000}};
	for (size_t i = 0; i < sizeof M / sizeof M[0]; i++) {
		CHECK(setenv("RTKC_MCP_MAX_CHARS", M[i].v, 1) == 0);
		mcp_hub h;
		mh_buf err;
		mh_buf_init(&err, 0);
		CHECK(mcp_hub_from_env(&h, &err) == 0);
		mh_buf_free(&err);
		CHECK(h.max_chars == M[i].n);
		CHECK_STR(h.url, "http://127.0.0.1:1");
		CHECK_STR(h.token, "ai1.x");
		mcp_hub_free(&h);
	}
	CHECK(unsetenv("RTKC_MCP_MAX_CHARS") == 0);
}


/* Anciens noms RTKC_* (renommage rtkc, docs/renommage-rtkc.md) : acceptés, nouveau nom
 * prioritaire, un seul avertissement par variable. La sortie d'erreur est relue dans un fichier. */
static int err_debut(char *chemin)
{
	fflush(stderr);
	int sauve = dup(2);
	int fd = mkstemp(chemin);
	CHECK(sauve >= 0 && fd >= 0);
	if (fd >= 0) {
		CHECK(dup2(fd, 2) == 2);
		close(fd);
	}
	return sauve;
}

static char *err_fin(int sauve, char *chemin)
{
	fflush(stderr);
	CHECK(dup2(sauve, 2) == 2);
	close(sauve);
	static char lu[1024];
	memset(lu, 0, sizeof lu);
	FILE *f = fopen(chemin, "r");
	CHECK(f != nullptr);
	if (f) {
		size_t n = fread(lu, 1, sizeof lu - 1, f);
		lu[n] = 0;
		fclose(f);
	}
	CHECK(unlink(chemin) == 0);
	return lu;
}

static size_t compte(const char *s, const char *motif)
{
	size_t n = 0;
	for (const char *p = strstr(s, motif); p; p = strstr(p + 1, motif))
		n++;
	return n;
}

/* Chemins renommés (c_port/include/c_port/rtkc_noms.h, partagé avec la Station C) : nouveau chemin
 * s'il existe, sinon l'ancien s'il existe (un seul avertissement), sinon le nouveau. */
/* Copie publiée (rtkc-hub) : la marque y a remplacé l'ancien nom par le nouveau, il n'y a donc plus
 * d'ancien nom ; les essais ci-dessous vérifient alors qu'aucun repli ni avertissement n'a lieu. */
static bool copie_publiee(void)
{
	return strcmp("rtkc", "rtkc") == 0;
}

static void test_chemins_renommes(void)
{
	const bool pub = copie_publiee();
	char base[] = "/tmp/test-rtkc-XXXXXX";
	CHECK(mkdtemp(base) != nullptr);
	char nouveau[128], ancien[128];
	snprintf(nouveau, sizeof nouveau, "%s/rtkc", base);
	snprintf(ancien, sizeof ancien, "%s/rtkc", base);
	bool averti = false;
	char chemin[] = "/tmp/test-mcp-err-XXXXXX";
	int sauve = err_debut(chemin);
	/* aucun des deux : le nouveau (installation neuve), sans avertissement */
	CHECK_STR(rtkc_chemin_choisir(nouveau, ancien, &averti), nouveau);
	CHECK(!averti);
	/* seul l'ancien existe : repli, avertissement une seule fois */
	CHECK(mkdir(ancien, 0700) == 0);
	CHECK_STR(rtkc_chemin_choisir(nouveau, ancien, &averti), ancien);
	CHECK_STR(rtkc_chemin_choisir(nouveau, ancien, &averti), ancien);
	CHECK(averti == !pub);
	/* contre-épreuve : les deux existent, le nouveau passe */
	CHECK(pub ? access(nouveau, F_OK) == 0 : mkdir(nouveau, 0700) == 0);
	CHECK_STR(rtkc_chemin_choisir(nouveau, ancien, &averti), nouveau);
	const char *e = err_fin(sauve, chemin);
	CHECK(compte(e, "lu sous son ancien nom") == (pub ? 0u : 1u));
	CHECK((strstr(e, "/rtkc lu sous son ancien nom ; le nouveau est ") != nullptr) == !pub);
	CHECK(rmdir(nouveau) == 0 && (pub || rmdir(ancien) == 0) && rmdir(base) == 0);
	/* variables : valeur vide du nouveau nom gardée (posée = choisie) */
	bool av = false;
	CHECK_STR(rtkc_env_choisir("RTKC_X", "", "RTKC_X", "ancien", &av), "");
	CHECK(!av);
	CHECK(rtkc_env_choisir("RTKC_X", nullptr, "RTKC_X", nullptr, &av) == nullptr);
	CHECK(!av);
}

static void test_anciens_noms(void)
{
	CHECK(unsetenv("RTKC_TOKEN") == 0 && unsetenv("RTKC_TOKEN_FILE") == 0 && unsetenv("RTKC_MCP_MAX_CHARS") == 0);
	CHECK(unsetenv("HUB_CA_FILE") == 0);
	CHECK(setenv("HUB_URL", "http://127.0.0.1:1", 1) == 0);
	CHECK(setenv("RTKC_TOKEN", "ai1.ancien", 1) == 0);
	CHECK(setenv("RTKC_MCP_MAX_CHARS", "41", 1) == 0);
	char chemin[] = "/tmp/test-mcp-err-XXXXXX";
	int sauve = err_debut(chemin);
	for (int i = 0; i < 2; i++) {
		mcp_hub h;
		mh_buf err;
		mh_buf_init(&err, 0);
		CHECK(mcp_hub_from_env(&h, &err) == 0);
		mh_buf_free(&err);
		CHECK_STR(h.token, "ai1.ancien");
		CHECK(h.max_chars == 41);
		mcp_hub_free(&h);
	}
	const char *e = err_fin(sauve, chemin);
	/* deux lectures, un seul avertissement par ancien nom */
	const size_t attendu = copie_publiee() ? 0 : 1;
	CHECK(compte(e, "RTKC_TOKEN lue sous son ancien nom ; renommez-la RTKC_TOKEN") == attendu);
	CHECK(compte(e, "RTKC_MCP_MAX_CHARS lue sous son ancien nom ; renommez-la RTKC_MCP_MAX_CHARS") ==
	      attendu);
	/* contre-épreuve : le nouveau nom passe avant l'ancien, sans avertissement */
	CHECK(setenv("RTKC_TOKEN", "ai1.nouveau", 1) == 0);
	CHECK(setenv("RTKC_MCP_MAX_CHARS", "7", 1) == 0);
	char chemin2[] = "/tmp/test-mcp-err-XXXXXX";
	sauve = err_debut(chemin2);
	mcp_hub h;
	mh_buf err;
	mh_buf_init(&err, 0);
	CHECK(mcp_hub_from_env(&h, &err) == 0);
	mh_buf_free(&err);
	CHECK_STR(h.token, "ai1.nouveau");
	CHECK(h.max_chars == 7);
	mcp_hub_free(&h);
	e = err_fin(sauve, chemin2);
	CHECK(compte(e, "avertissement") == 0);
	/* fichier du jeton sous l'ancien nom */
	CHECK(unsetenv("RTKC_TOKEN") == 0 && unsetenv("RTKC_TOKEN") == 0);
	CHECK(setenv("RTKC_TOKEN_FILE", "/nonexistent/mcp-ancien", 1) == 0);
	from_env_err("lecture de /nonexistent/mcp-ancien : No such file or directory (os error 2)");
	CHECK(setenv("RTKC_TOKEN_FILE", "/nonexistent/mcp-nouveau", 1) == 0);
	from_env_err("lecture de /nonexistent/mcp-nouveau : No such file or directory (os error 2)");
	CHECK(unsetenv("RTKC_TOKEN_FILE") == 0 && unsetenv("RTKC_TOKEN_FILE") == 0);
	CHECK(unsetenv("RTKC_MCP_MAX_CHARS") == 0 && unsetenv("RTKC_MCP_MAX_CHARS") == 0);
}

/* ------------------------------------------------------------------ troncature */

static void test_truncate(void)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mcp_truncate("abc", 3, 3, &b);
	mh_buf_putc(&b, 0);
	CHECK_STR(b.data, "abc");
	mh_buf_reset(&b);
	mcp_truncate("éèàù", strlen("éèàù"), 2, &b);
	mh_buf_putc(&b, 0);
	CHECK_STR(b.data, "éè\n… [tronqué à 2 caractères]");
	mh_buf_reset(&b);
	mcp_truncate("x😀y", strlen("x😀y"), 0, &b);
	mh_buf_putc(&b, 0);
	CHECK_STR(b.data, "\n… [tronqué à 0 caractères]");
	mh_buf_free(&b);
}

/* ------------------------------------------------------------------ adresses */

static void url_ok(const char *in, const char *attendu)
{
	mu_url u;
	int r = mu_parse(in, nullptr, &u);
	CHECK(r == 0);
	if (r != 0) {
		fprintf(stderr, "  adresse refusée : %s\n", in);
		return;
	}
	mh_buf b;
	mh_buf_init(&b, 0);
	mu_write(&u, &b);
	mh_buf_putc(&b, 0);
	CHECK_STR(b.data, attendu);
	mh_buf_free(&b);
	mu_free(&u);
}

static void test_url(void)
{
	url_ok("http://127.1:8/api/v1/bases/../qc", "http://127.0.0.1:8/api/v1/qc");
	url_ok("HTTP://LocalHost:80/x/", "http://localhost/x/");
	url_ok("http://0x7f.0.0.1", "http://127.0.0.1/");
	url_ok("http://0177.0.0.01:9", "http://127.0.0.1:9/");
	url_ok("http://2130706433", "http://127.0.0.1/");
	url_ok("http://[0:0:0:0:0:0:0:1]:1/", "http://[::1]:1/");
	url_ok("http://[::ffff:127.0.0.1]", "http://[::ffff:7f00:1]/");
	url_ok("http://u:p@h/p?x=1#f", "http://u:p@h/p?x=1#f");
	url_ok("https://h:443/a/./b/%2e%2E/c", "https://h/a/c");
	url_ok("localhost:8/api", "localhost:8/api");
	url_ok("http:\\\\h\\p", "http://h/p");
	url_ok("  http://h/a\tb  ", "http://h/ab");
	url_ok("http://h/é x", "http://h/%C3%A9%20x");
	mu_url u;
	CHECK(mu_parse("nope", nullptr, &u) != 0);
	CHECK(mu_parse("http://127.0.0.1:99999", nullptr, &u) != 0);
	CHECK(mu_parse("http://256.0.0.1", nullptr, &u) != 0);
	CHECK(mu_parse("http://", nullptr, &u) != 0);
	/* requête ajoutée (form-urlencoded) */
	if (mu_parse("http://h/p?x=1", nullptr, &u) == 0) {
		const char *k[] = {"q", "r"};
		const char *v[] = {"é a+b&c", "~*'()!"};
		size_t vl[] = {strlen(v[0]), strlen(v[1])};
		CHECK(mu_append_query(&u, k, v, vl, 2) == 0);
		mh_buf b;
		mh_buf_init(&b, 0);
		mu_write(&u, &b);
		mh_buf_putc(&b, 0);
		CHECK_STR(b.data, "http://h/p?x=1&q=%C3%A9+a%2Bb%26c&r=%7E*%27%28%29%21");
		mh_buf_free(&b);
		mu_free(&u);
	}
	/* résolution relative (redirections) */
	mu_url base, r;
	if (mu_parse("http://h:8/racine/api/v1/x?y", nullptr, &base) == 0) {
		CHECK(mu_parse("../z/./w?q#f", &base, &r) == 0);
		mh_buf b;
		mh_buf_init(&b, 0);
		mu_write(&r, &b);
		mh_buf_putc(&b, 0);
		CHECK_STR(b.data, "http://h:8/racine/api/z/w?q#f");
		mh_buf_free(&b);
		mu_free(&r);
		CHECK(mu_parse("//autre/p", &base, &r) == 0);
		CHECK_STR(r.host, "autre");
		mu_free(&r);
		mu_free(&base);
	}
}

/* ------------------------------------------------------------------ JSON */

static void test_json(void)
{
	mj *v = parse("{\"b\":[1.0,-0.0,1e2,18446744073709551615,-9223372036854775808,0.1,1e300,5e-324,{}],"
		      "\"a\":{\"y\":[],\"x\":\"\\u00e9\\u0001\\\"/\"}}");
	CHECK(v != nullptr);
	mh_buf b;
	mh_buf_init(&b, 0);
	mj_write_pretty(v, &b);
	mh_buf_putc(&b, 0);
	/* sortie de serde_json::to_string_pretty, relevée sur le programme Rust */
	CHECK_STR(b.data, "{\n  \"a\": {\n    \"x\": \"é\\u0001\\\"/\",\n    \"y\": []\n  },\n  \"b\": [\n    1.0,\n    "
			  "-0.0,\n    100.0,\n    18446744073709551615,\n    -9223372036854775808,\n    0.1,\n    1e+300,\n"
			  "    5e-324,\n    {}\n  ]\n}");
	mh_buf_reset(&b);
	mj_write(v, &b);
	mh_buf_putc(&b, 0);
	CHECK_STR(b.data, "{\"a\":{\"x\":\"é\\u0001\\\"/\",\"y\":[]},\"b\":[1.0,-0.0,100.0,18446744073709551615,"
			  "-9223372036854775808,0.1,1e+300,5e-324,{}]}");
	mj_free(v);
	v = parse("{\"a\":1,\"b\":2,\"a\":{\"x\":3}}");
	mh_buf_reset(&b);
	mj_write(v, &b);
	mh_buf_putc(&b, 0);
	CHECK_STR(b.data, "{\"a\":{\"x\":3},\"b\":2}");
	mj_free(v);
	static const char *const BAD[] = {"{", "[1,2", "tru", "01", "1.", "\"\\x\"", "\"a\tb\"", "[1 2]", "\"\\udc00\""};
	for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
		v = parse(BAD[i]);
		CHECK(v == nullptr);
		mj_free(v);
	}
	mh_buf_free(&b);
}

/* ------------------------------------------------------------------ réponses HTTP */

static int rep(const char *s, bool eof, mcp_resp *r, size_t *hl)
{
	memset(r, 0, sizeof *r);
	mh_buf_init(&r->body, 0);
	return mcp_http_parse((const unsigned char *)s, strlen(s), eof, r, hl);
}

static void test_http(void)
{
	mcp_resp r;
	size_t hl = 0;
	CHECK(rep("HTTP/1.1 200 OK\r\ncontent-length: 2\r\n\r\n{}", false, &r, &hl) == 1);
	CHECK(r.status == 200 && r.body_ok && r.body.len == 2);
	mcp_resp_free(&r);
	CHECK(rep("HTTP/1.1 200 OK\r\ncontent-length: 5\r\n\r\n{}", false, &r, &hl) == 0);
	mcp_resp_free(&r);
	CHECK(rep("HTTP/1.1 200 OK\r\ntransfer-encoding: chunked\r\n\r\n3\r\n{\"a\r\nB;e=1\r\n\":[1,2,3,4]\r\n1\r\n}\r\n0\r\n\r\n",
		  false, &r, &hl) == 1);
	CHECK(r.body_ok && r.body.len == 15 && !memcmp(r.body.data, "{\"a\":[1,2,3,4]}", 15));
	mcp_resp_free(&r);
	CHECK(rep("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\n", false, &r, &hl) == 2);
	CHECK(hl == strlen("HTTP/1.1 100 Continue\r\n\r\n"));
	mcp_resp_free(&r);
	CHECK(rep("HTTP/1.1 302 R\r\nlocation: /x\r\ncontent-length: 0\r\n\r\n", false, &r, &hl) == 1);
	CHECK(r.status == 302 && r.loc && !strcmp(r.loc, "/x"));
	mcp_resp_free(&r);
	CHECK(rep("HTTP/1.1 200 OK\r\n\r\nfin", true, &r, &hl) == 1);
	CHECK(r.body_ok && r.body.len == 3);
	mcp_resp_free(&r);
	CHECK(rep("HTTP/1.1 200 OK\r\ncontent-length: 100\r\n\r\n{}", true, &r, &hl) == 1);
	CHECK(!r.body_ok);
	mcp_resp_free(&r);
	CHECK(rep("HTTP/1.1 2x0 OK\r\n\r\n", false, &r, &hl) == -1);
	mcp_resp_free(&r);
	CHECK(rep("SSH-2.0-OpenSSH\r\n", true, &r, &hl) == -1);
	mcp_resp_free(&r);
	CHECK_STR(mcp_status_reason(404), "Not Found");
	CHECK_STR(mcp_status_reason(418), "I'm a teapot");
	CHECK(mcp_status_reason(299) == nullptr);
}

/* ------------------------------------------------------------------ le jeton : ni en clair, ni ailleurs */

/* Écarts voulus avec le Rust (27/12/2026, mcp_http.h). Le même parcours, avec le vrai programme et
 * HTTPS, est fait par tools/essai_ia_jeton.py. */
static const char CLAIR[] =
	"HUB_URL en http:// refusée : le jeton passerait en clair sur le réseau. Mettre l'adresse https:// du hub "
	"(HUB_CA_FILE : son autorité, si elle est privée) ; http:// n'est admis que vers ce poste (127.0.0.1, ::1 "
	"ou localhost)";
static const char *const CLAIR_REFUSEES[] = {
	"http://192.168.1.7:8080", "HTTP://192.168.1.7", "hTtP://Hub.Exemple.Invalid/", "http://127.0.0.2:1", "http://127.2:1",
	"http://2130706434:1", "http://0x7f.0.0.0x2:1", "http://0177.0.0.02:1", "http://0.0.0.0:1", "http://0:1",
	"http://[::ffff:127.0.0.1]:1", "http://[::ffff:192.168.1.7]:1", "http://[::127.0.0.1]:1", "http://[::]:1",
	"http://[fd00::1]:1", "http://[::2]:1", "http://127.0.0.1@192.168.1.7", "http://127.0.0.1:80@192.168.1.7:1",
	"http://localhost:x@hub.exemple.invalid", "http://%5B::1%5D@192.168.1.7", "http://a@127.0.0.1@192.168.1.7",
	"http://192.168.1.7#@127.0.0.1", "http://192.168.1.7?@127.0.0.1", "http://192.168.1.7\\@127.0.0.1",
	"http:192.168.1.7", "http:/192.168.1.7", "http:\\\\192.168.1.7", "http:////192.168.1.7", "ht\ttp://192.168.1.7",
	"  http://192.168.1.7  ", "http://localhost.", "http://localhost.exemple.invalid", "http://pas-localhost",
	"http://127.0.0.1.exemple.invalid", "http://ip6-localhost", "http:", "http://",
};
static const char *const CLAIR_ADMISES[] = {
	"http://127.0.0.1", "http://127.0.0.1:8080/", "HTTP://127.0.0.1:1", "http://127.1:1", "http://2130706433:1",
	"http://0x7f000001:1", "http://[::1]:1", "http://[0:0:0:0:0:0:0:1]:1", "http://localhost:1", "http://LocalHost:1",
	"http://%6cocalhost:1", "http://192.168.1.7@127.0.0.1:1", "http://127.0.0.1:1/192.168.1.7",
	"https://192.168.1.7:8443", "HTTPS://hub.exemple.invalid", "https://127.0.0.1@hub.exemple.invalid", "https://[fd00::1]",
	/* pas du http:// : refusée plus tard, sans connexion (« builder error ») */
	"ftp://192.168.1.7", "adresse illisible",
};

static void test_clair_refuse(void)
{
	/* sans jeton : l'adresse est refusée d'abord, le jeton n'est même pas lu */
	CHECK(unsetenv("RTKC_TOKEN") == 0 && unsetenv("RTKC_TOKEN_FILE") == 0);
	CHECK(unsetenv("RTKC_TOKEN") == 0 && unsetenv("RTKC_TOKEN_FILE") == 0 && unsetenv("HUB_CA_FILE") == 0);
	for (size_t i = 0; i < sizeof CLAIR_REFUSEES / sizeof *CLAIR_REFUSEES; i++) {
		CHECK(setenv("HUB_URL", CLAIR_REFUSEES[i], 1) == 0);
		int avant = failures;
		from_env_err(CLAIR);
		if (failures != avant)
			fprintf(stderr, "  HUB_URL admise à tort : %s\n", CLAIR_REFUSEES[i]);
	}
	CHECK(setenv("RTKC_TOKEN", "ai1.x", 1) == 0);
	for (size_t i = 0; i < sizeof CLAIR_ADMISES / sizeof *CLAIR_ADMISES; i++) {
		CHECK(setenv("HUB_URL", CLAIR_ADMISES[i], 1) == 0);
		mcp_hub h;
		mh_buf err;
		mh_buf_init(&err, 0);
		int r = mcp_hub_from_env(&h, &err);
		CHECK(r == 0);
		if (r == 0)
			mcp_hub_free(&h);
		else
			fprintf(stderr, "  HUB_URL refusée à tort : %s\n", CLAIR_ADMISES[i]);
		mh_buf_free(&err);
	}
	/* http:// : la connexion n'est ouverte que vers la boucle locale, quoi que dise le DNS */
	static const struct {
		const char *ip;
		bool oui;
	} IP[] = {{"127.0.0.1", true}, {"127.255.255.254", true}, {"::1", true}, {"126.255.255.255", false}, {"128.0.0.1", false},
		  {"1.0.0.127", false}, {"192.168.1.7", false}, {"0.0.0.0", false}, {"::", false}, {"::2", false},
		  {"::ffff:127.0.0.1", false}, {"fd00::1", false}, {"100::", false}};
	for (size_t i = 0; i < sizeof IP / sizeof *IP; i++) {
		struct sockaddr_storage s;
		memset(&s, 0, sizeof s);
		struct sockaddr_in v4 = {.sin_family = AF_INET};
		struct sockaddr_in6 v6 = {.sin6_family = AF_INET6};
		if (inet_pton(AF_INET, IP[i].ip, &v4.sin_addr) == 1) {
			memcpy(&s, &v4, sizeof v4);
		} else {
			CHECK(inet_pton(AF_INET6, IP[i].ip, &v6.sin6_addr) == 1);
			memcpy(&s, &v6, sizeof v6);
		}
		CHECK(mcp_http_boucle_locale((const struct sockaddr *)&s) == IP[i].oui);
	}
	struct sockaddr_storage autre;
	memset(&autre, 0, sizeof autre);
	autre.ss_family = AF_UNIX;
	CHECK(!mcp_http_boucle_locale((const struct sockaddr *)&autre));
}

#define JETON_ESSAI "ai1.essai0000001.abcdefghijklmnopqrstuvwxyz0123456789"

/* Faux serveur : répond `rep[0]`, `rep[1]`… à autant de connexions, et garde chaque demande. Sans
 * connexion pendant 3 s, il s'arrête. */
typedef struct {
	int ls, port, n, vues;
	char rep[4][256];
	char req[4][2048];
	pthread_t fil;
} suite;

static void *suite_fil(void *arg)
{
	suite *s = arg;
	for (int i = 0; i < s->n; i++) {
		struct pollfd p = {s->ls, POLLIN, 0};
		if (poll(&p, 1, 3000) != 1)
			break;
		int c = accept(s->ls, nullptr, nullptr);
		if (c < 0)
			break;
		size_t n = 0;
		while (n < sizeof s->req[i] - 1 && !strstr(s->req[i], "\r\n\r\n")) {
			ssize_t k = read(c, s->req[i] + n, sizeof s->req[i] - 1 - n);
			if (k <= 0)
				break;
			n += (size_t)k;
			s->req[i][n] = 0;
		}
		s->vues++;
		size_t l = strlen(s->rep[i]);
		if (write(c, s->rep[i], l) != (ssize_t)l)
			s->req[i][0] = 0;
		close(c);
	}
	return nullptr;
}

static bool suite_ouvrir(suite *s)
{
	memset(s, 0, sizeof *s);
	s->ls = ecoute(&s->port);
	return s->ls >= 0;
}

/* L'un après l'autre : un GET vers `a`, les deux serveurs prêts, puis arrêtés. */
static int suite_envoi(suite *a, suite *b, mh_buf *err)
{
	char adr[64];
	snprintf(adr, sizeof adr, "http://nom:secret@127.0.0.1:%d/depart", a->port);
	mu_url u;
	CHECK(mu_parse(adr, nullptr, &u) == 0);
	CHECK(pthread_create(&a->fil, nullptr, suite_fil, a) == 0);
	CHECK(b->n == 0 || pthread_create(&b->fil, nullptr, suite_fil, b) == 0);
	mcp_resp r;
	int rc = mcp_http_send(nullptr, "GET", &u, JETON_ESSAI, nullptr, 0, "essai", 5000, &r, err);
	int statut = r.status;
	mcp_resp_free(&r);
	mu_free(&u);
	CHECK(pthread_join(a->fil, nullptr) == 0);
	CHECK(b->n == 0 || pthread_join(b->fil, nullptr) == 0);
	close(a->ls);
	close(b->ls);
	mh_buf_putc(err, 0);
	return rc == 0 ? statut : -1;
}

static void renvoi(char *out, size_t on, const char *vers)
{
	snprintf(out, on, "HTTP/1.1 302 Found\r\nlocation: %s\r\ncontent-length: 0\r\n\r\n", vers);
}

static const char FIN[] = "HTTP/1.1 200 OK\r\ncontent-length: 2\r\n\r\n{}";

static void test_redirections(void)
{
	static suite a, b;
	char l[128];
	mh_buf err;
	/* autre hôte (port), qui redirige chez lui, puis renvoie au premier : le jeton ne part qu'une fois */
	if (!suite_ouvrir(&a) || !suite_ouvrir(&b)) {
		CHECK(!"écoute sur 127.0.0.1");
		return;
	}
	mh_buf_init(&err, 0);
	snprintf(l, sizeof l, "http://127.0.0.1:%d/1", b.port);
	renvoi(a.rep[0], sizeof a.rep[0], l);
	renvoi(b.rep[0], sizeof b.rep[0], "/2");
	renvoi(b.rep[1], sizeof b.rep[1], "/3");
	snprintf(l, sizeof l, "http://127.0.0.1:%d/retour", a.port);
	renvoi(b.rep[2], sizeof b.rep[2], l);
	snprintf(a.rep[1], sizeof a.rep[1], "%s", FIN);
	a.n = 2;
	b.n = 3;
	CHECK(suite_envoi(&a, &b, &err) == 200);
	mh_buf_free(&err);
	CHECK(a.vues == 2 && b.vues == 3);
	CHECK(strstr(a.req[0], "Bearer " JETON_ESSAI) && strstr(a.req[0], "authorization: Basic "));
	for (int i = 0; i < 3; i++) {
		CHECK(!strncmp(b.req[i], "GET /", 5) && !strstr(b.req[i], "authorization:") && !strstr(b.req[i], JETON_ESSAI));
		CHECK(!strstr(b.req[i], "nom") && !strstr(b.req[i], "secret"));
	}
	CHECK(!strncmp(a.req[1], "GET /retour", 11) && !strstr(a.req[1], "authorization:"));
	/* même hôte et même port : suivie, avec le jeton (contre-épreuve) */
	if (!suite_ouvrir(&a) || !suite_ouvrir(&b)) {
		CHECK(!"écoute sur 127.0.0.1");
		return;
	}
	mh_buf_init(&err, 0);
	renvoi(a.rep[0], sizeof a.rep[0], "/ici");
	snprintf(a.rep[1], sizeof a.rep[1], "%s", FIN);
	a.n = 2;
	CHECK(suite_envoi(&a, &b, &err) == 200);
	mh_buf_free(&err);
	CHECK(a.vues == 2 && strstr(a.req[1], "Bearer " JETON_ESSAI));
	/* vers http:// hors de ce poste : refusée, dit pourquoi, sans connexion (adresse de cette machine,
	 * hors de la liste : un serveur y écoute et ne voit rien) */
	static const char *const VERS[] = {"http://127.0.0.2:", "HTTP://127.2:", "http://127.0.0.1@127.0.0.2:",
					   "http:\\\\127.0.0.2:"};
	for (size_t i = 0; i < sizeof VERS / sizeof *VERS; i++) {
		if (!suite_ouvrir(&a)) {
			CHECK(!"écoute sur 127.0.0.1");
			return;
		}
		memset(&b, 0, sizeof b);
		b.ls = socket(AF_INET, SOCK_STREAM, 0);
		struct sockaddr_in s = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK + 1)};
		socklen_t sl = sizeof s;
		CHECK(b.ls >= 0 && bind(b.ls, (struct sockaddr *)&s, sizeof s) == 0 && listen(b.ls, 4) == 0 &&
		      getsockname(b.ls, (struct sockaddr *)&s, &sl) == 0);
		snprintf(l, sizeof l, "%s%d/x", VERS[i], ntohs(s.sin_port));
		renvoi(a.rep[0], sizeof a.rep[0], l);
		snprintf(b.rep[0], sizeof b.rep[0], "%s", FIN);
		a.n = b.n = 1;
		mh_buf_init(&err, 0);
		CHECK(suite_envoi(&a, &b, &err) == -1);
		CHECK_STR(err.data, "redirection vers une adresse en http:// refusée : rien ne part en clair hors de ce "
				    "poste (127.0.0.1, ::1 ou localhost)");
		CHECK(a.vues == 1 && b.vues == 0);
		mh_buf_free(&err);
	}
	/* mcp_http_send refuse aussi la première adresse, sans passer par la configuration */
	mu_url u;
	CHECK(mu_parse("http://127.0.0.2:1/x", nullptr, &u) == 0);
	mcp_resp r;
	mh_buf_init(&err, 0);
	CHECK(mcp_http_send(nullptr, "GET", &u, JETON_ESSAI, nullptr, 0, "essai", 1000, &r, &err) == -1);
	mh_buf_putc(&err, 0);
	CHECK_STR(err.data, "adresse en http:// refusée : rien ne part en clair hors de ce poste (127.0.0.1, ::1 ou localhost)");
	mh_buf_free(&err);
	mcp_resp_free(&r);
	mu_free(&u);
}

int main(void)
{
	if (signal(SIGPIPE, SIG_IGN) == SIG_ERR)
		return 1;
	test_protocole_sans_hub();
	test_appel_vers_un_faux_hub();
	test_config();
	test_anciens_noms();
	test_chemins_renommes();
	test_truncate();
	test_url();
	test_json();
	test_http();
	test_clair_refuse();
	test_redirections();
	printf("test_mcp : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
