/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du coffre des accès DNS et de la vérification chez le fournisseur (dns.c), repris des
 * essais Rust de dns_vault.rs et dns_probe.rs : le chemin réseau (que le banc ne peut pas
 * comparer : adresses fixes du fournisseur) est essayé contre un faux serveur HTTP local
 * (libevent, 127.0.0.1), jamais contre l'extérieur.
 */
#include <arpa/inet.h>
#include <event2/buffer.h>
#include <event2/event.h>
#include <event2/http.h>
#include <event2/keyvalq_struct.h>
#include <event2/thread.h>
#include <netinet/in.h>
#include <openssl/sha.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "dns.h"
#include "json.h"

#include "mh_common.h"

static int failures;
#define CHECK(c)                                                                \
	do {                                                                    \
		if (!(c)) {                                                     \
			fprintf(stderr, "%s:%d : échec : %s\n", __FILE__, __LINE__, #c); \
			failures++;                                             \
		}                                                               \
	} while (0)

/* ------------------------------------------------------------------ faux fournisseur */

typedef struct {
	int status;
	char *body;
	size_t len;
} reply;

static struct {
	pthread_mutex_t mu;
	reply replies[4];
	size_t nreplies, next;
	char seen[4][2048]; /* « URI | en-têtes » de chaque requête reçue */
	size_t nseen;
} srv = {.mu = PTHREAD_MUTEX_INITIALIZER};

static void handler(struct evhttp_request *req, void *arg)
{
	(void)arg;
	pthread_mutex_lock(&srv.mu);
	if (srv.nseen < 4) {
		char *s = srv.seen[srv.nseen++];
		int o = snprintf(s, 2048, "%s |", evhttp_request_get_uri(req));
		static const char *const names[] = {"Authorization", "X-Ovh-Application", "X-Ovh-Consumer",
						    "X-Ovh-Timestamp", "X-Ovh-Signature"};
		for (size_t k = 0; k < 5; k++) {
			const char *v = evhttp_find_header(evhttp_request_get_input_headers(req), names[k]);
			if (v && o > 0 && (size_t)o < 2048)
				o += snprintf(s + o, 2048 - (size_t)o, " %s: %s;", names[k], v);
		}
	}
	reply r = srv.next < srv.nreplies ? srv.replies[srv.next++] : (reply){500, nullptr, 0};
	pthread_mutex_unlock(&srv.mu);
	struct evbuffer *b = evbuffer_new();
	if (r.len)
		evbuffer_add(b, r.body, r.len);
	evhttp_send_reply(req, r.status, "x", b);
	evbuffer_free(b);
}

static struct event_base *sbase;
static void *serve(void *arg)
{
	(void)arg;
	event_base_dispatch(sbase);
	return nullptr;
}

static void set_replies(const reply *r, size_t n)
{
	pthread_mutex_lock(&srv.mu);
	for (size_t i = 0; i < n; i++)
		srv.replies[i] = r[i];
	srv.nreplies = n;
	srv.next = 0;
	srv.nseen = 0;
	pthread_mutex_unlock(&srv.mu);
}

/* ------------------------------------------------------------------ essais */

static void vault(void)
{
	mh_buf s, s2, o;
	mh_buf_init(&s, 0);
	mh_buf_init(&s2, 0);
	mh_buf_init(&o, 0);
	CHECK(mh_dns_seal("fixture-root", "cf:zone", (const unsigned char *)"fixture-token", 13, &s) == 0);
	CHECK(s.len > 3 && !memcmp(s.data, "v1:", 3));
	CHECK(mh_dns_open("fixture-root", "cf:zone", s.data, s.len, &o) == 0);
	CHECK(o.len == 13 && !memcmp(o.data, "fixture-token", 13));
	mh_buf_reset(&o);
	CHECK(mh_dns_open("wrong", "cf:zone", s.data, s.len, &o) != 0);
	CHECK(mh_dns_open("fixture-root", "cf:other", s.data, s.len, &o) != 0);
	CHECK(mh_dns_seal("fixture-root", "cf:zone", (const unsigned char *)"fixture-token", 13, &s2) == 0);
	CHECK(s.len == s2.len && memcmp(s.data, s2.data, s.len) != 0); /* nonce tiré au hasard */
	const char *bad[] = {"v2:bad", "v1:!", "v1:AA=="};
	for (size_t k = 0; k < 3; k++)
		CHECK(mh_dns_open("fixture-root", "id", bad[k], strlen(bad[k]), &o) != 0);
	CHECK(mh_dns_open("fixture-root", "cf:zone", s.data, s.len - 4, &o) != 0);
	/* secret vide : 28 octets (nonce et étiquette) */
	mh_buf_reset(&s);
	CHECK(mh_dns_seal("r", "i", (const unsigned char *)"", 0, &s) == 0);
	mh_buf_reset(&o);
	CHECK(mh_dns_open("r", "i", s.data, s.len, &o) == 0 && o.len == 0);
	mh_buf_free(&s);
	mh_buf_free(&s2);
	mh_buf_free(&o);
}

static void pure(void)
{
	const char *bad[] = {"example.org/path", "EXAMPLE.org", "example.org.", "a..org", "-a.org", "org"};
	for (size_t k = 0; k < 6; k++)
		CHECK(!mh_dns_valid_zone(bad[k], strlen(bad[k])));
	CHECK(mh_dns_valid_zone("example.org", 11));
	const char *good = "{\"success\":true,\"result\":[{\"id\":\"0123456789abcdef0123456789abcdef\","
			   "\"name\":\"example.org\",\"status\":\"active\"}],\"result_info\":{\"total_count\":1}}";
	json_t *v = mh_json_parse_serde(good, strlen(good));
	CHECK(v && !mh_dns_cloudflare_result(v, "example.org"));
	CHECK(v && mh_dns_cloudflare_result(v, "other.org"));
	json_decref(v);
	const char *cases[][2] = {{"{}", "invalid_response"},
				  {"{\"success\":true,\"result\":[]}", "zone_not_verified"},
				  {"{\"success\":true,\"result\":[{\"id\":\"short\",\"name\":\"example.org\",\"status\":\"active\"}],"
				   "\"result_info\":{\"total_count\":1}}",
				   "invalid_response"},
				  {"{\"success\":true,\"result\":[{\"id\":\"0123456789abcdef0123456789abcdef\",\"name\":\"example.org\","
				   "\"status\":\"pending\"}],\"result_info\":{\"total_count\":1}}",
				   "zone_not_verified"},
				  {"{\"success\":true,\"result\":[{\"id\":\"0123456789abcdef0123456789abcdef\",\"name\":\"example.org\","
				   "\"status\":\"active\"}],\"result_info\":{\"total_count\":1.0}}",
				   "zone_not_verified"}};
	for (size_t k = 0; k < 5; k++) {
		v = mh_json_parse_serde(cases[k][0], strlen(cases[k][0]));
		const char *e = v ? mh_dns_cloudflare_result(v, "example.org") : "?";
		CHECK(e && !strcmp(e, cases[k][1]));
		json_decref(v);
	}
}

static void probe(const char *base)
{
	json_t *cf = json_pack("{s:s}", "api_token", "fixture-token");
	const char *good = "{\"success\":true,\"result\":[{\"id\":\"0123456789abcdef0123456789abcdef\","
			   "\"name\":\"example.org\",\"status\":\"active\"}],\"result_info\":{\"total_count\":1}}";
	reply r1[1] = {{200, (char *)good, strlen(good)}};
	set_replies(r1, 1);
	CHECK(mh_dns_check_at("cloudflare", "example.org", cf, base) == nullptr);
	static const char zq[] = "/zones?name=example.org&page=1&per_page=5 |";
	CHECK(srv.nseen == 1 && !strncmp(srv.seen[0], zq, sizeof zq - 1));
	CHECK(strstr(srv.seen[0], "Authorization: Bearer fixture-token;") != nullptr);
	static char big[65537];
	memset(big, 'x', sizeof big);
	struct {
		reply r;
		const char *expected;
	} cases[] = {{{302, (char *)"secret provider text", 20}, "provider_refused"},
		     {{401, (char *)"secret provider text", 20}, "provider_refused"},
		     {{200, big, sizeof big}, "response_too_large"},
		     {{200, (char *)"not json", 8}, "invalid_response"}};
	for (size_t k = 0; k < 4; k++) {
		set_replies(&cases[k].r, 1);
		const char *e = mh_dns_check_at("cloudflare", "example.org", cf, base);
		CHECK(e && !strcmp(e, cases[k].expected));
	}
	json_t *nocred = json_object();
	CHECK(!strcmp(mh_dns_check_at("cloudflare", "example.org", nocred, base), "invalid_credentials"));
	CHECK(!strcmp(mh_dns_check_at("cloudflare", "EXAMPLE.org", cf, base), "invalid_zone"));
	CHECK(!strcmp(mh_dns_check_at("gandi", "example.org", cf, base), "invalid_provider"));
	/* OVH : heure, puis requête signée (SHA-1 de « secret+consommateur+GET+adresse++heure ») */
	json_t *ovh = json_pack("{s:s, s:s, s:s}", "application_key", "fixture-app", "application_secret",
				"fixture-secret", "consumer_key", "fixture-consumer");
	reply r2[2] = {{200, (char *)"1794160000", 10}, {200, (char *)"{\"name\":\"example.org\"}", 22}};
	set_replies(r2, 2);
	CHECK(mh_dns_check_at("ovh", "example.org", ovh, base) == nullptr);
	CHECK(srv.nseen == 2 && !strncmp(srv.seen[0], "/auth/time |", 12) && !strstr(srv.seen[0], "fixture-"));
	char payload[512], expected[64];
	snprintf(payload, sizeof payload, "fixture-secret+fixture-consumer+GET+%s/domain/zone/example.org++1794160000", base);
	unsigned char d[SHA_DIGEST_LENGTH];
	SHA1((const unsigned char *)payload, strlen(payload), d);
	memcpy(expected, "$1$", 3);
	for (int k = 0; k < SHA_DIGEST_LENGTH; k++)
		snprintf(expected + 3 + 2 * k, 3, "%02x", d[k]);
	CHECK(!strncmp(srv.seen[1], "/domain/zone/example.org |", 26));
	CHECK(strstr(srv.seen[1], expected) != nullptr && !strstr(srv.seen[1], "fixture-secret"));
	CHECK(strstr(srv.seen[1], "X-Ovh-Timestamp: 1794160000;") && strstr(srv.seen[1], "X-Ovh-Application: fixture-app;"));
	reply r3[2] = {{200, (char *)"0", 1}, {200, (char *)"{}", 2}};
	set_replies(r3, 2);
	CHECK(!strcmp(mh_dns_check_at("ovh", "example.org", ovh, base), "invalid_response"));
	reply r4[2] = {{200, (char *)"5", 1}, {200, (char *)"{\"name\":\"other.org\"}", 20}};
	set_replies(r4, 2);
	CHECK(!strcmp(mh_dns_check_at("ovh", "example.org", ovh, base), "zone_not_verified"));
	/* serveur fermé : échec de transport */
	const char *tf = mh_dns_check_at("cloudflare", "example.org", cf, "http://127.0.0.1:1");
	if (strcmp(tf, "transport_failed"))
		fprintf(stderr, "port fermé : %s\n", tf);
	CHECK(!strcmp(tf, "transport_failed"));
	json_decref(cf);
	json_decref(ovh);
	json_decref(nocred);
}

int main(void)
{
	/* Comme le hub (server.c) et le programme Rust : une écriture sur une connexion déjà fermée
	 * par l'autre bout rend EPIPE au lieu d'arrêter le programme. */
	signal(SIGPIPE, SIG_IGN);
	if (evthread_use_pthreads() != 0)
		return 1;
	vault();
	pure();
	sbase = event_base_new();
	struct evhttp *http = sbase ? evhttp_new(sbase) : nullptr;
	struct evhttp_bound_socket *bs = http ? evhttp_bind_socket_with_handle(http, "127.0.0.1", 0) : nullptr;
	if (!bs) {
		fprintf(stderr, "faux serveur impossible\n");
		return 1;
	}
	evhttp_set_gencb(http, handler, nullptr);
	struct sockaddr_in a;
	socklen_t al = sizeof a;
	getsockname(evhttp_bound_socket_get_fd(bs), (struct sockaddr *)&a, &al);
	char base[64];
	snprintf(base, sizeof base, "http://127.0.0.1:%u", (unsigned)ntohs(a.sin_port));
	pthread_t th;
	pthread_create(&th, nullptr, serve, nullptr);
	probe(base);
	event_base_loopbreak(sbase);
	pthread_join(th, nullptr);
	evhttp_free(http);
	event_base_free(sbase);
	libevent_global_shutdown();
	if (failures) {
		fprintf(stderr, "test_dns : %d échec(s)\n", failures);
		return 1;
	}
	printf("test_dns : coffre, zone, réponse Cloudflare, faux fournisseur (Cloudflare, OVH signé) : OK\n");
	return 0;
}
