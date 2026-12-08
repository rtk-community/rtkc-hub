/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Audit de sécurité du hub C (docs/securite/audit-hub-c-2026-12.md, P-01) : les clients HTTP
 * sortants du hub bornent la tête des réponses, comme reqwest et hyper dans le Rust
 * (8 Kio + 100 × 4 Kio). Un faux serveur local hostile répond « 200 » puis des en-têtes sans fin
 * (ou une ligne d'en-tête sans fin) : le client doit abandonner tôt, sans tout lire ni tout garder.
 * Avant la correction, chaque client lisait les 64 Mio envoyés (et les gardait en mémoire).
 *
 * Clients essayés : API d'administration du caster (mapi.c : mh_httpc, appelé par GET /health
 * sans compte), webhooks, Telegram et « Demander à l’assistant IA » (notify.c : mh_http_post),
 * vérification DNS (dns.c : mh_dns_check_at). Une tête légitime de 300 Kio reste acceptée.
 * P-05 : une adresse illisible fait échouer l'appel sans arrêter le hub.
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <event2/event.h>
#include <event2/thread.h>
#include <jansson.h>

#include "buf.h"
#include "dns.h"
#include "mapi.h"
#include "notify.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                                  \
	} while (0)

/* Ce que le faux serveur envoie à la prochaine connexion. */
enum mode { LIGNES_SANS_FIN, LIGNE_SANS_FIN, TETE_LEGITIME };

#define TOTAL_HOSTILE ((size_t)64 * 1024 * 1024)
/* Au-delà de la borne (408 Kio), seuls les tampons des sockets locales peuvent encore se remplir
 * avant que le client ferme : quelques Mio au plus. */
#define SEUIL ((size_t)16 * 1024 * 1024)

static int ecoute;
static _Atomic int mode;
static _Atomic size_t envoye;
static _Atomic bool fin;

/* Lit la requête : tête, puis le corps annoncé par Content-Length. */
static void lire_requete(int fd)
{
	char b[65536];
	size_t n = 0;
	while (n < sizeof b - 1) {
		ssize_t r = recv(fd, b + n, sizeof b - 1 - n, 0);
		if (r <= 0)
			return;
		n += (size_t)r;
		b[n] = 0;
		char *fin_tete = strstr(b, "\r\n\r\n");
		if (!fin_tete)
			continue;
		size_t corps = 0;
		/* libevent écrit « Content-Length ». */
		char *cl = strstr(b, "\r\nContent-Length:");
		if (cl && cl < fin_tete)
			corps = strtoul(cl + 17, nullptr, 10);
		size_t deja = n - (size_t)(fin_tete + 4 - b);
		while (deja < corps) {
			r = recv(fd, b, sizeof b, 0);
			if (r <= 0)
				return;
			deja += (size_t)r;
		}
		return;
	}
}

static bool ecrire(int fd, const char *p, size_t n)
{
	while (n) {
		ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
		if (w <= 0)
			return false;
		envoye += (size_t)w;
		p += w;
		n -= (size_t)w;
	}
	return true;
}

static void *serveur(void *arg)
{
	(void)arg;
	static char ligne[4096];
	while (!fin) {
		int fd = accept(ecoute, nullptr, nullptr);
		if (fd < 0)
			continue;
		if (fin) {
			close(fd);
			break;
		}
		lire_requete(fd);
		envoye = 0;
		const char *debut = "HTTP/1.1 200 OK\r\n";
		bool ok = ecrire(fd, debut, strlen(debut));
		switch ((enum mode)mode) {
		case LIGNES_SANS_FIN:
			/* X-0: aaaa…\r\n, X-1: aaaa…\r\n… : chaque ligne est petite, la tête est sans fin. */
			for (unsigned k = 0; ok && envoye < TOTAL_HOSTILE; k++) {
				int l = snprintf(ligne, sizeof ligne, "X-%u: ", k);
				memset(ligne + l, 'a', 1000);
				memcpy(ligne + l + 1000, "\r\n", 2);
				ok = ecrire(fd, ligne, (size_t)l + 1002);
			}
			break;
		case LIGNE_SANS_FIN:
			/* Une seule ligne d'en-tête qui ne finit jamais. */
			ok = ok && ecrire(fd, "X: ", 3);
			memset(ligne, 'a', sizeof ligne);
			while (ok && envoye < TOTAL_HOSTILE)
				ok = ecrire(fd, ligne, sizeof ligne);
			break;
		case TETE_LEGITIME: {
			/* 300 en-têtes de 1 Kio (300 Kio, sous la borne de hyper), puis un corps. */
			for (unsigned k = 0; ok && k < 300; k++) {
				int l = snprintf(ligne, sizeof ligne, "X-%u: ", k);
				memset(ligne + l, 'b', 1000);
				memcpy(ligne + l + 1000, "\r\n", 2);
				ok = ecrire(fd, ligne, (size_t)l + 1002);
			}
			const char *queue = "Content-Type: application/json\r\nContent-Length: 2\r\n"
					    "Connection: close\r\n\r\n{}";
			ok = ok && ecrire(fd, queue, strlen(queue));
			break;
		}
		}
		close(fd);
	}
	return nullptr;
}

static uint16_t port;

static void mapi_hostile(enum mode m)
{
	mode = m;
	int status = 0;
	mh_buf corps;
	mh_buf_init(&corps, 0);
	int rc = mh_httpc("127.0.0.1", port, false, "/adm/api/v1/net", nullptr, 0, &status, &corps);
	fprintf(stderr, "  mapi (mode %d) : rc %d, %zu octets envoyés\n", (int)m, rc, (size_t)envoye);
	CHECK(rc != 0);
	CHECK(envoye < SEUIL);
	mh_buf_free(&corps);
}

static void notify_hostile(enum mode m)
{
	mode = m;
	char url[64];
	snprintf(url, sizeof url, "http://127.0.0.1:%u/webhook", (unsigned)port);
	int status = 0;
	mh_buf corps;
	mh_buf_init(&corps, 0);
	int rc = mh_http_post(url, nullptr, 0, "{}", 2, 10, 65536, &status, &corps);
	fprintf(stderr, "  notify (mode %d) : rc %d, %zu octets envoyés\n", (int)m, rc, (size_t)envoye);
	CHECK(rc != 0);
	CHECK(envoye < SEUIL);
	mh_buf_free(&corps);
}

static void dns_hostile(enum mode m)
{
	mode = m;
	char base[64];
	snprintf(base, sizeof base, "http://127.0.0.1:%u", (unsigned)port);
	json_t *cf = json_pack("{s:s}", "api_token", "jeton-d-essai");
	const char *e = mh_dns_check_at("cloudflare", "example.org", cf, base);
	fprintf(stderr, "  dns (mode %d) : %s, %zu octets envoyés\n", (int)m, e, (size_t)envoye);
	CHECK(strcmp(e, "ok") != 0);
	CHECK(envoye < SEUIL);
	json_decref(cf);
}

static void tete_legitime(void)
{
	mode = TETE_LEGITIME;
	int status = 0;
	mh_buf corps;
	mh_buf_init(&corps, 0);
	CHECK(mh_httpc("127.0.0.1", port, false, "/adm/api/v1/net", nullptr, 0, &status, &corps) == 0);
	CHECK(status == 200 && corps.len == 2 && !memcmp(corps.data, "{}", 2));
	mh_buf_free(&corps);
	char url[64];
	snprintf(url, sizeof url, "http://127.0.0.1:%u/webhook", (unsigned)port);
	mh_buf_init(&corps, 0);
	status = 0;
	CHECK(mh_http_post(url, nullptr, 0, "{}", 2, 10, 65536, &status, &corps) == 0);
	CHECK(status == 200 && corps.len == 2);
	mh_buf_free(&corps);
}

/* P-05 : une adresse que libevent ne sait pas lire (espace, accolade) fait échouer l'appel sans
 * arrêter le hub (evhttp_uri_free(NULL) l'arrêtait : webhook, Telegram, « Demander à l’assistant IA »,
 * vérification DNS). */
static void adresses_illisibles(void)
{
	static const char *const urls[] = {"http://127.0.0.1:1/ {x}", "http://exemple.invalid/a b", "{", ""};
	for (size_t i = 0; i < sizeof urls / sizeof urls[0]; i++) {
		int status = -1;
		mh_buf corps;
		mh_buf_init(&corps, 0);
		CHECK(mh_http_post(urls[i], nullptr, 0, "{}", 2, 2, 65536, &status, &corps) != 0);
		CHECK(mh_http_post_json(urls[i], "{}", 2, &status) != 0);
		mh_buf_free(&corps);
		json_t *cf = json_pack("{s:s}", "api_token", "jeton-d-essai");
		CHECK(strcmp(mh_dns_check_at("cloudflare", "example.org", cf, urls[i]), "ok") != 0);
		json_decref(cf);
	}
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	if (evthread_use_pthreads() != 0)
		return 1;
	ecoute = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t al = sizeof a;
	if (ecoute < 0 || bind(ecoute, (struct sockaddr *)&a, sizeof a) != 0 || listen(ecoute, 8) != 0 ||
	    getsockname(ecoute, (struct sockaddr *)&a, &al) != 0) {
		fprintf(stderr, "faux serveur impossible\n");
		return 1;
	}
	port = ntohs(a.sin_port);
	pthread_t th;
	if (pthread_create(&th, nullptr, serveur, nullptr) != 0)
		return 1;
	adresses_illisibles();
	tete_legitime();
	for (int m = LIGNES_SANS_FIN; m <= LIGNE_SANS_FIN; m++) {
		mapi_hostile((enum mode)m);
		notify_hostile((enum mode)m);
		dns_hostile((enum mode)m);
	}
	/* Arrêt du serveur : une dernière connexion le réveille. */
	fin = true;
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd >= 0) {
		(void)!connect(fd, (struct sockaddr *)&a, sizeof a);
		close(fd);
	}
	pthread_join(th, nullptr);
	close(ecoute);
	printf("test_clients_http : %d vérifications, %d échecs\n", checks, failures);
	/* verrous globaux de libevent (evthread_use_pthreads) : rendus pour valgrind */
	libevent_global_shutdown();
	return failures ? 1 : 0;
}
