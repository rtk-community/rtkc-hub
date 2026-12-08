/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Connexions sortantes du hub C quand le nom donne plusieurs adresses :
 *  - client NTRIP (src/ntrip.c, open_conn) : comme TcpStream::connect du Rust, adresses essayées
 *    dans l'ordre, sous le délai commun de 10 s, erreur rendue : celle de la dernière ;
 *  - courriel (src/mail.c, mh_mail_send) : comme try_connect de lettre, adresses dans l'ordre. Cas réel (CI « Bout en bout » de
 * la PR #410) : sur les runners GitHub, « localhost » donne ::1 avant 127.0.0.1, et le relais TLS
 * d'essai n'écoute qu'en IPv4 ; le hub C n'essayait que ::1 (« Connection refused »).
 * Le faux résolveur (tests/faux_resolveur.c) rend ::1 puis 127.0.0.1 pour FR_V6_PUIS_V4 ; le
 * serveur d'essai n'écoute que sur 127.0.0.1.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "faux_resolveur.h"
#include "config.h"
#include "mail.h"
#include "ntrip.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                                  \
	} while (0)

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Caster d'essai : une connexion, requête lue jusqu'à la ligne vide, « ICY 200 OK » et 3 octets. */
static void *caster(void *arg)
{
	int ls = *(int *)arg;
	int fd = accept(ls, nullptr, nullptr);
	if (fd < 0)
		return nullptr;
	char req[2048];
	size_t n = 0;
	while (n + 1 < sizeof req) {
		ssize_t r = read(fd, req + n, sizeof req - 1 - n);
		if (r <= 0)
			break;
		n += (size_t)r;
		req[n] = '\0';
		if (strstr(req, "\r\n\r\n"))
			break;
	}
	static const char rep[] = "ICY 200 OK\r\n\r\nabc";
	if (write(fd, rep, sizeof rep - 1) < 0)
		perror("write");
	close(fd);
	return nullptr;
}

/* Le faux résolveur rend bien les deux adresses, dans l'ordre voulu. */
static void essai_ordre(void)
{
	struct addrinfo hints = {.ai_socktype = SOCK_STREAM}, *res = nullptr;
	CHECK(getaddrinfo(FR_V6_PUIS_V4, "2101", &hints, &res) == 0);
	CHECK(res && res->ai_family == AF_INET6);
	CHECK(res && res->ai_next && res->ai_next->ai_family == AF_INET);
	if (res)
		freeaddrinfo(res);
	res = nullptr;
	CHECK(getaddrinfo(FR_REFUS_PUIS_V4, "2101", &hints, &res) == 0);
	CHECK(res && res->ai_family == AF_INET &&
	      ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr == htonl(0x7f000002));
	CHECK(res && res->ai_next && res->ai_next->ai_family == AF_INET &&
	      ((struct sockaddr_in *)res->ai_next->ai_addr)->sin_addr.s_addr == htonl(INADDR_LOOPBACK));
	if (res)
		freeaddrinfo(res);
}

/* La première adresse refuse (::1 : refusée, ou famille absente ; 127.0.0.2 : refusée),
 * 127.0.0.1 écoute : la connexion aboutit et le flux est lu. */
static void essai_deuxieme_adresse(const char *nom)
{
	uint16_t port = 0;
	int ls = fr_ecoute_v4(&port);
	CHECK(ls >= 0);
	if (ls < 0)
		return;
	pthread_t th;
	CHECK(pthread_create(&th, nullptr, caster, &ls) == 0);
	mh_ntrip_ep ep = {.host = nom, .port = port, .agent = "NTRIP essai"};
	char err[512] = "";
	mh_ntrip *c = mh_ntrip_connect(&ep, "ESSAI", err, sizeof err);
	if (!c)
		fprintf(stderr, "  connexion : %s\n", err);
	CHECK(c != nullptr);
	if (c) {
		uint8_t b[16];
		size_t n = 0;
		int r = mh_ntrip_read(c, b, sizeof b, mono_ms() + 5000, &n, err, sizeof err);
		CHECK(r == 1 && n == 3 && memcmp(b, "abc", 3) == 0);
		mh_ntrip_close(c);
	} else {
		/* débloque le caster d'essai */
		int fd = socket(AF_INET, SOCK_STREAM, 0);
		struct sockaddr_storage ss;
		socklen_t sl = sizeof ss;
		if (fd >= 0 && getsockname(ls, (struct sockaddr *)&ss, &sl) == 0)
			(void)connect(fd, (struct sockaddr *)&ss, sl);
		if (fd >= 0)
			close(fd);
	}
	pthread_join(th, nullptr);
	close(ls);
}

/* Les deux adresses refusent : message de la dernière erreur (127.0.0.1, connexion refusée). */
static void essai_tout_refuse(const char *nom)
{
	uint16_t port = 0;
	int fd = fr_port_refuse(&port);
	CHECK(fd >= 0);
	if (fd < 0)
		return;
	mh_ntrip_ep ep = {.host = nom, .port = port, .agent = "NTRIP essai"};
	char err[512] = "", att[512];
	mh_ntrip *c = mh_ntrip_connect(&ep, "ESSAI", err, sizeof err);
	CHECK(c == nullptr);
	mh_ntrip_close(c);
	snprintf(att, sizeof att, "connexion impossible à %s:%u : %s (os error %d)", nom, port,
		 strerror(ECONNREFUSED), ECONNREFUSED);
	if (strcmp(err, att) != 0)
		fprintf(stderr, "  reçu   : %s\n  attendu : %s\n", err, att);
	CHECK(strcmp(err, att) == 0);
	close(fd);
}

/* Nom inconnu : message de la résolution, inchangé. */
static void essai_nom_absent(void)
{
	mh_ntrip_ep ep = {.host = FR_ABSENT, .port = 2101, .agent = "NTRIP essai"};
	char err[512] = "", att[512];
	mh_ntrip *c = mh_ntrip_connect(&ep, "ESSAI", err, sizeof err);
	CHECK(c == nullptr);
	mh_ntrip_close(c);
	snprintf(att, sizeof att, "connexion impossible à %s:2101 : failed to lookup address information: %s",
		 FR_ABSENT, gai_strerror(EAI_NONAME));
	if (strcmp(err, att) != 0)
		fprintf(stderr, "  reçu   : %s\n  attendu : %s\n", err, att);
	CHECK(strcmp(err, att) == 0);
}

/* Abandon demandé avant la connexion : « annulé ». */
static void essai_annule(void)
{
	uint16_t port = 0;
	int fd = fr_port_refuse(&port);
	CHECK(fd >= 0);
	if (fd < 0)
		return;
	static _Atomic bool stop = true;
	mh_ntrip_ep ep = {.host = FR_V6_PUIS_V4, .port = port, .agent = "NTRIP essai", .cancel = &stop};
	char err[512] = "";
	mh_ntrip *c = mh_ntrip_connect(&ep, "ESSAI", err, sizeof err);
	CHECK(c == nullptr);
	mh_ntrip_close(c);
	CHECK(strcmp(err, "annulé") == 0);
	close(fd);
}

/* Serveur SMTP d'essai : une session (EHLO, MAIL, RCPT, DATA, QUIT) ; *recu vrai si le message
 * est arrivé jusqu'au point final. */
struct smtp_essai {
	int ls;
	bool recu;
};

static bool envoyer(int fd, const char *t)
{
	return write(fd, t, strlen(t)) == (ssize_t)strlen(t);
}

static void *serveur_smtp(void *arg)
{
	struct smtp_essai *e = arg;
	int fd = accept(e->ls, nullptr, nullptr);
	if (fd < 0)
		return nullptr;
	char b[8192];
	size_t n = 0;
	bool data = false;
	if (!envoyer(fd, "220 essai ESMTP\r\n"))
		goto fin;
	for (;;) {
		ssize_t r = read(fd, b + n, sizeof b - 1 - n);
		if (r <= 0)
			break;
		n += (size_t)r;
		b[n] = '\0';
		for (;;) {
			if (data) {
				char *f = strstr(b, "\r\n.\r\n");
				if (!f)
					break;
				data = false;
				e->recu = true;
				size_t k = (size_t)(f + 5 - b);
				memmove(b, b + k, n - k + 1);
				n -= k;
				if (!envoyer(fd, "250 ok\r\n"))
					goto fin;
				continue;
			}
			char *f = strstr(b, "\r\n");
			if (!f)
				break;
			size_t k = (size_t)(f + 2 - b);
			const char *rep = "250 ok\r\n";
			bool quit = false;
			if (strncasecmp(b, "DATA", 4) == 0) {
				rep = "354 suite\r\n";
				data = true;
			} else if (strncasecmp(b, "QUIT", 4) == 0) {
				rep = "221 au revoir\r\n";
				quit = true;
			}
			memmove(b, b + k, n - k + 1);
			n -= k;
			if (!envoyer(fd, rep) || quit)
				goto fin;
		}
		if (n + 1 >= sizeof b)
			break;
	}
fin:
	close(fd);
	return nullptr;
}

/* Courriel : la première adresse refuse, 127.0.0.1 écoute : le message part (rc 0). Comme
 * lettre, une prise impossible à créer (::1 sans IPv6) arrête l'envoi : rc -1 attendu alors. */
static void essai_courriel(const char *nom, int attendu)
{
	struct smtp_essai e = {0};
	uint16_t port = 0;
	e.ls = fr_ecoute_v4(&port);
	CHECK(e.ls >= 0);
	if (e.ls < 0)
		return;
	pthread_t th;
	CHECK(pthread_create(&th, nullptr, serveur_smtp, &e) == 0);
	char url[128];
	snprintf(url, sizeof url, "smtp://%s:%u", nom, port);
	mh_config cfg = {0};
	cfg.smtp_url = url;
	cfg.smtp_from = (char *)"hub@exemple.invalid";
	int rc = mh_mail_send(&cfg, "dest@exemple.invalid", "Essai", "Corps de l'essai.");
	if (rc != attendu)
		fprintf(stderr, "  courriel %s : rc %d, attendu %d\n", nom, rc, attendu);
	CHECK(rc == attendu);
	if (rc != 0) { /* débloque le serveur d'essai */
		int fd = socket(AF_INET, SOCK_STREAM, 0);
		struct sockaddr_storage ss;
		socklen_t sl = sizeof ss;
		if (fd >= 0 && getsockname(e.ls, (struct sockaddr *)&ss, &sl) == 0)
			(void)connect(fd, (struct sockaddr *)&ss, sl);
		if (fd >= 0)
			close(fd);
	}
	pthread_join(th, nullptr);
	CHECK(e.recu == (attendu == 0));
	close(e.ls);
}

int main(void)
{
	essai_ordre();
	essai_deuxieme_adresse(FR_V6_PUIS_V4);
	essai_deuxieme_adresse(FR_REFUS_PUIS_V4);
	essai_tout_refuse(FR_V6_PUIS_V4);
	essai_tout_refuse(FR_REFUS_PUIS_V4);
	essai_nom_absent();
	essai_annule();
	essai_courriel(FR_REFUS_PUIS_V4, 0);
	bool v6 = fr_ipv6();
	if (!v6)
		printf("  (pas de prise IPv6 ici : courriel vers ::1 puis 127.0.0.1 refusé, comme lettre)\n");
	essai_courriel(FR_V6_PUIS_V4, v6 ? 0 : -1);
	printf("test_connexion_adresses : %d contrôles, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
