/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Client HTTP GET de la météo GNSS (meteo_http.c), contre un faux serveur sur 127.0.0.1 : réponse
 * normale (corps gardé, requête GET sans corps, aucun identifiant), statut d'erreur rendu tel quel,
 * redirection non suivie, corps trop gros refusé, tête sans fin abandonnée tôt (comme P-01),
 * serveur muet (délai), adresses refusées.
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
#include <time.h>

#include <event2/event.h>
#include <event2/thread.h>

#include "buf.h"
#include "meteo_http.h"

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

enum mode { LENT, NORMAL, ERREUR_404, REDIRECTION, TROP_GROS, TETE_SANS_FIN, MUET, ATTENDRE_120, ATTENDRE_DATE, QUOTA_OM, QUOTA_BIZARRE,
	    ATTENDRE_24H, ATTENDRE_24H_1, ATTENDRE_90000, ATTENDRE_ENORME, ATTENDRE_90000_X };

#define TOTAL_HOSTILE ((size_t)64 * 1024 * 1024)
#define SEUIL ((size_t)16 * 1024 * 1024)

static int ecoute;
static _Atomic int mode;
static _Atomic size_t envoye;
static _Atomic bool fin;
static char requete[8192];

static void lire_requete(int fd)
{
	size_t n = 0;
	requete[0] = 0;
	while (n < sizeof requete - 1) {
		ssize_t r = recv(fd, requete + n, sizeof requete - 1 - n, 0);
		if (r <= 0)
			return;
		n += (size_t)r;
		requete[n] = 0;
		if (strstr(requete, "\r\n\r\n"))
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

static bool ecrire_s(int fd, const char *s)
{
	return ecrire(fd, s, strlen(s));
}

static void *serveur(void *arg)
{
	(void)arg;
	static char bloc[4096];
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
		bool ok = true;
		enum mode m = (enum mode)mode;
		switch (m) {
		case LENT:
			ok = ecrire_s(fd, "HTTP/1.1 200 OK\r\nContent-Length: 20\r\nConnection: close\r\n\r\n");
			for (int k = 0; k < 20 && ok; k++) {
				sleep(1);
				ok = ecrire_s(fd, "x");
			}
			break;
		case NORMAL:
			ok = ecrire_s(fd, "HTTP/1.1 200 OK\r\nContent-Length: 11\r\nConnection: close\r\n\r\nbonjour 123");
			break;
		case ERREUR_404:
			ok = ecrire_s(fd, "HTTP/1.1 404 Not Found\r\nContent-Length: 3\r\nConnection: close\r\n\r\nnon");
			break;
		case REDIRECTION:
			ok = ecrire_s(fd, "HTTP/1.1 302 Found\r\nLocation: http://192.0.2.1/ailleurs\r\n"
					  "Content-Length: 0\r\nConnection: close\r\n\r\n");
			break;
		case TROP_GROS:
			ok = ecrire_s(fd, "HTTP/1.1 200 OK\r\nContent-Length: 1000000\r\nConnection: close\r\n\r\n");
			memset(bloc, 'z', sizeof bloc);
			for (size_t k = 0; ok && k < 1000000; k += sizeof bloc)
				ok = ecrire(fd, bloc, sizeof bloc);
			break;
		case TETE_SANS_FIN:
			ok = ecrire_s(fd, "HTTP/1.1 200 OK\r\n");
			for (unsigned k = 0; ok && envoye < TOTAL_HOSTILE; k++) {
				int l = snprintf(bloc, sizeof bloc, "X-%u: ", k);
				memset(bloc + l, 'a', 1000);
				memcpy(bloc + l + 1000, "\r\n", 2);
				ok = ecrire(fd, bloc, (size_t)l + 1002);
			}
			break;
		case ATTENDRE_120:
			ok = ecrire_s(fd, "HTTP/1.1 429 Too Many Requests\r\nRetry-After: 120\r\nContent-Length: 0\r\n"
					  "Connection: close\r\n\r\n");
			break;
		case ATTENDRE_DATE:
			ok = ecrire_s(fd, "HTTP/1.1 429 Too Many Requests\r\nRetry-After: Wed, 21 Oct 2026 07:28:00 GMT\r\n"
					  "Content-Length: 0\r\nConnection: close\r\n\r\n");
			break;
		case ATTENDRE_24H:
		case ATTENDRE_24H_1:
		case ATTENDRE_90000:
		case ATTENDRE_ENORME:
		case ATTENDRE_90000_X: {
			const char *v = m == ATTENDRE_24H ? "86400" : m == ATTENDRE_24H_1 ? "86401" : m == ATTENDRE_90000 ? "90000"
					: m == ATTENDRE_ENORME ? "99999999999999999999999999999999999999" : "90000x";
			char t[200];
			snprintf(t, sizeof t, "HTTP/1.1 429 Too Many Requests\r\nRetry-After: %s\r\nContent-Length: 0\r\n"
					      "Connection: close\r\n\r\n", v);
			ok = ecrire_s(fd, t);
			break;
		}
		case QUOTA_OM: /* en-têtes observés sur Open-Meteo le 16/12/2026 */
			ok = ecrire_s(fd, "HTTP/1.1 200 OK\r\nX-RateLimit-Cost: 1.0\r\nX-RateLimit-Limit: 600.0\r\n"
					  "X-RateLimit-Remaining: 598.0\r\nX-RateLimit-Reset: 1797429478\r\nX-RateLimit-Window: 60\r\n"
					  "Content-Length: 2\r\nConnection: close\r\n\r\n{}");
			break;
		case QUOTA_BIZARRE: /* illisibles ou hors bornes : tous ignorés */
			ok = ecrire_s(fd, "HTTP/1.1 429 Too Many Requests\r\nX-RateLimit-Cost: abc\r\nX-RateLimit-Limit: -5\r\n"
					  "X-RateLimit-Remaining: 1e3\r\nX-RateLimit-Reset: 12\r\nX-RateLimit-Window: 0\r\n"
					  "Content-Length: 0\r\nConnection: close\r\n\r\n");
			break;
		case MUET:
			/* ne répond pas : le client abandonne après son délai */
			while (!fin && recv(fd, bloc, sizeof bloc, 0) > 0)
				;
			break;
		}
		(void)ok;
		close(fd);
	}
	return nullptr;
}

static uint16_t port;

static int appel(enum mode m, size_t max, int delai, int *status, mh_buf *corps)
{
	char url[96];
	mode = m;
	snprintf(url, sizeof url, "http://127.0.0.1:%u/produit/fichier.TRO?jour=1", port);
	return mh_meteo_get(url, delai, max, status, corps);
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	if (evthread_use_pthreads() != 0)
		return 1;
	/* adresses refusées sans connexion */
	const char *refusees[] = {"", "ftp://127.0.0.1/x", "http://", "http://u:p@127.0.0.1/x", "http://127.0.0.1/x#f",
				  "http://127.0.0.1:0/x", "http://127.0.0.1:70000/x", "http://127.0.0.1/a b", "pas une adresse",
				  "http://127.0.0.1/\x7f"};
	for (size_t i = 0; i < sizeof refusees / sizeof *refusees; i++) {
		int st = 7;
		mh_buf b;
		mh_buf_init(&b, 1024);
		CHECK(!mh_meteo_url_ok(refusees[i]));
		CHECK(mh_meteo_get(refusees[i], 2, 1024, &st, &b) == -1 && st == 0 && b.len == 0);
		mh_buf_free(&b);
	}
	CHECK(!mh_meteo_url_ok(nullptr));
	CHECK(mh_meteo_url_ok("https://example.org/produit/2026/348/fichier.TRO.gz"));
	CHECK(mh_meteo_url_ok("http://[::1]:8080/x?y=1"));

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

	int st;
	mh_buf b;
	mh_buf_init(&b, 65536);
	CHECK(appel(NORMAL, 65536, 5, &st, &b) == 0 && st == 200 && b.len == 11 && !memcmp(b.data, "bonjour 123", 11));
	CHECK(!strncmp(requete, "GET /produit/fichier.TRO?jour=1 HTTP/1.1\r\n", 42));
	CHECK(strstr(requete, "\r\nHost: 127.0.0.1:") != nullptr);
	CHECK(strstr(requete, "Authorization") == nullptr && strstr(requete, "Cookie") == nullptr);
	CHECK(strstr(requete, "Content-Length") == nullptr);
	mh_buf_free(&b);

	mh_buf_init(&b, 65536);
	CHECK(appel(ERREUR_404, 65536, 5, &st, &b) == 0 && st == 404 && b.len == 3);
	mh_buf_free(&b);

	mh_buf_init(&b, 65536);
	CHECK(appel(REDIRECTION, 65536, 5, &st, &b) == 0 && st == 302 && b.len == 0);
	mh_buf_free(&b);

	mh_buf_init(&b, 65536);
	CHECK(appel(TROP_GROS, 65536, 5, &st, &b) == -1 && st == 0);
	CHECK(b.len <= 65536);
	mh_buf_free(&b);

	mh_buf_init(&b, 65536);
	CHECK(appel(TETE_SANS_FIN, 65536, 10, &st, &b) == -1 && st == 0);
	CHECK(envoye < SEUIL);
	mh_buf_free(&b);

	mh_buf_init(&b, 65536);
	CHECK(appel(MUET, 65536, 1, &st, &b) == -1 && st == 0);
	mh_buf_free(&b);

	/* variante avec en-tête et Retry-After */
	char url[96];
	snprintf(url, sizeof url, "http://127.0.0.1:%u/x", port);
	int ra = 7;
	mode = NORMAL;
	mh_buf_init(&b, 65536);
	CHECK(mh_meteo_get_ex(url, "X-Api-Key", "cle-d-essai", 5, 65536, &st, &ra, &b) == 0 && st == 200 && ra == -1);
	CHECK(strstr(requete, "\r\nX-Api-Key: cle-d-essai\r\n") != nullptr);
	mh_buf_free(&b);
	mh_buf_init(&b, 65536);
	CHECK(mh_meteo_get_ex(url, nullptr, nullptr, 5, 65536, &st, nullptr, &b) == 0 && st == 200);
	CHECK(strstr(requete, "X-Api-Key") == nullptr);
	mh_buf_free(&b);
	mode = ATTENDRE_120;
	mh_buf_init(&b, 65536);
	CHECK(mh_meteo_get_ex(url, nullptr, nullptr, 5, 65536, &st, &ra, &b) == 0 && st == 429 && ra == 120);
	mh_buf_free(&b);
	mode = ATTENDRE_DATE;
	mh_buf_init(&b, 65536);
	CHECK(mh_meteo_get_ex(url, nullptr, nullptr, 5, 65536, &st, &ra, &b) == 0 && st == 429 && ra == -1);
	mh_buf_free(&b);
	/* Retry-After de plus de 24 h : compté comme 24 h, jamais lu comme absent (le hub retomberait sur son
	 * attente de 60 s alors que la source demande d'attendre longtemps) ; valeur mal formée : toujours absente */
	static const struct {
		int mode, attendu;
	} longs[] = {{ATTENDRE_24H, 86400}, {ATTENDRE_24H_1, 86400}, {ATTENDRE_90000, 86400}, {ATTENDRE_ENORME, 86400},
		     {ATTENDRE_90000_X, -1}};
	for (size_t k = 0; k < sizeof longs / sizeof *longs; k++) {
		mode = longs[k].mode;
		ra = 7;
		mh_buf_init(&b, 65536);
		CHECK(mh_meteo_get_ex(url, nullptr, nullptr, 5, 65536, &st, &ra, &b) == 0 && st == 429 && ra == longs[k].attendu);
		mh_buf_free(&b);
	}
	/* en-têtes de quota : lus quand ils sont là, absents sinon, jamais inventés */
	mh_meteo_quota q;
	mode = QUOTA_OM;
	mh_buf_init(&b, 65536);
	CHECK(mh_meteo_get_q(url, nullptr, nullptr, 5, 65536, &st, &ra, &q, &b) == 0 && st == 200 && q.a_cout && q.cout == 1.0 &&
	      q.a_limite && q.limite == 600.0 && q.a_restant && q.restant == 598.0 && q.a_reset && q.reset == 1797429478 &&
	      q.a_fenetre && q.fenetre_s == 60);
	mh_buf_free(&b);
	mode = NORMAL;
	mh_buf_init(&b, 65536);
	CHECK(mh_meteo_get_q(url, nullptr, nullptr, 5, 65536, &st, &ra, &q, &b) == 0 && st == 200 && !q.a_cout && !q.a_limite &&
	      !q.a_restant && !q.a_reset && !q.a_fenetre);
	mh_buf_free(&b);
	mode = QUOTA_BIZARRE;
	mh_buf_init(&b, 65536);
	CHECK(mh_meteo_get_q(url, nullptr, nullptr, 5, 65536, &st, &ra, &q, &b) == 0 && st == 429 && !q.a_cout && !q.a_limite &&
	      !q.a_restant && !q.a_reset && !q.a_fenetre);
	mh_buf_free(&b);
	CHECK(mh_meteo_entete_ok("X-Api-Key", "abc123") && mh_meteo_entete_ok("Authorization", "Bearer_abc"));
	CHECK(!mh_meteo_entete_ok("", "v") && !mh_meteo_entete_ok("X Y", "v") && !mh_meteo_entete_ok("X:Y", "v") &&
	      !mh_meteo_entete_ok("X", "") && !mh_meteo_entete_ok("X", " ab") && !mh_meteo_entete_ok("X", "ab ") &&
	      mh_meteo_entete_ok("Authorization", "Bearer abc") && !mh_meteo_entete_ok("X", "a\r\nB: c") &&
	      !mh_meteo_entete_ok(nullptr, "v") && !mh_meteo_entete_ok("X", nullptr));
	mh_buf_init(&b, 65536);
	CHECK(mh_meteo_get_ex(url, "X\r\nY", "v", 5, 65536, &st, &ra, &b) == -1 && st == 0 && ra == -1);
	mh_buf_free(&b);

	struct timespec debut, fin_appel;
	clock_gettime(CLOCK_MONOTONIC, &debut);
	mh_buf_init(&b, 65536);
	CHECK(appel(LENT, 65536, 5, &st, &b) == -1 && st == 0);
	clock_gettime(CLOCK_MONOTONIC, &fin_appel);
	double duree = difftime(fin_appel.tv_sec, debut.tv_sec) +
		       (double)(fin_appel.tv_nsec - debut.tv_nsec) / 1e9;
	CHECK(duree >= 4.5 && duree < 7.0);
	mh_buf_free(&b);
	fin = true;
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd >= 0) {
		(void)!connect(fd, (struct sockaddr *)&a, sizeof a);
		close(fd);
	}
	pthread_join(th, nullptr);
	close(ecoute);
	printf("test_meteo_http : %d vérifications, %d échec(s)\n", checks, failures);
	libevent_global_shutdown();
	return failures ? 1 : 0;
}
