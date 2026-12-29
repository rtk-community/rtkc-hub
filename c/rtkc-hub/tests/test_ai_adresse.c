/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Adresse d'une IA (src/ai_adresse.c), réseaux du hub, clé liée à son adresse (src/ai_reglages.c) et
 * client HTTP (src/notify.c) : aucune connexion vers une adresse refusée, aucune redirection suivie.
 * Deux faux serveurs sur 127.0.0.1 ; clés manifestement fictives.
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

#include "ai_adresse.h"
#include "ai_reglages.h"
#include "notify.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static void formes(void)
{
	static const struct {
		bool reseau;
		const char *s, *raison, *base, *origine;
	} cas[] = {
		{true, "http://192.168.1.20:11434/v1", nullptr, "http://192.168.1.20:11434/v1", "http://192.168.1.20:11434"},
		{true, " http://192.168.1.20:11434/ ", nullptr, "http://192.168.1.20:11434/v1", "http://192.168.1.20:11434"},
		{true, "http://10.0.0.2", nullptr, "http://10.0.0.2/v1", "http://10.0.0.2:80"},
		{true, "http://10.0.0.2:443", nullptr, "http://10.0.0.2:443/v1", "http://10.0.0.2:443"},
		{true, "http://172.16.0.9:8080/v1/chat/completions", nullptr, "http://172.16.0.9:8080/v1", "http://172.16.0.9:8080"},
		/* fin répétée : retirée jusqu'au bout, l'adresse gardée se relit à l'identique */
		{true, "http://172.16.0.9:8080/api/chat/completions/chat/completions/", nullptr, "http://172.16.0.9:8080/api",
		 "http://172.16.0.9:8080"},
		{true, "HTTPS://IA.Maison.Lan/api", nullptr, "https://ia.maison.lan/api", "https://ia.maison.lan:443"},
		{true, "http://[fd12::1]:8080", nullptr, "http://[fd12::1]:8080/v1", "http://[fd12::1]:8080"},
		{false, "https://ia.exemple.org/v1", nullptr, "https://ia.exemple.org/v1", "https://ia.exemple.org:443"},
		{false, "https://8.8.8.8:8443/v1", nullptr, "https://8.8.8.8:8443/v1", "https://8.8.8.8:8443"},
		{true, "", "vide", nullptr, nullptr},
		{true, "  /", "vide", nullptr, nullptr},
		{true, "192.168.1.20:11434", "forme", nullptr, nullptr},
		{true, "ftp://192.168.1.20", "forme", nullptr, nullptr},
		{true, "http://postgres:5432", "forme", nullptr, nullptr}, /* nom de service interne : un seul mot */
		{true, "http://u:p@192.168.1.20", "identifiant", nullptr, nullptr},
		{true, "http://localhost:11434", "interdite", nullptr, nullptr},
		{true, "http://127.0.0.1:11434", "interdite", nullptr, nullptr},
		{true, "http://[::1]:11434", "interdite", nullptr, nullptr},
		{true, "http://169.254.169.254/latest", "interdite", nullptr, nullptr},
		{true, "http://0.0.0.0", "interdite", nullptr, nullptr},
		{true, "http://100.64.0.1", "interdite", nullptr, nullptr},
		{true, "http://[fd00:ec2::254]", "interdite", nullptr, nullptr},
		{true, "http://[fe80::1]", "interdite", nullptr, nullptr},
		{true, "http://[::ffff:192.168.1.20]", "interdite", nullptr, nullptr},
		{true, "http://8.8.8.8/v1", "publique", nullptr, nullptr},
		{false, "http://ia.exemple.org/v1", "https", nullptr, nullptr},
		{false, "https://192.168.1.20/v1", "privee", nullptr, nullptr},
		{false, "https://127.0.0.1/v1", "interdite", nullptr, nullptr},
		{false, "https://ia.exemple.org/v1?a=1", "forme", nullptr, nullptr},
		{false, "https://ia.exemple.org/a/../b", "forme", nullptr, nullptr},
	};
	for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++) {
		mh_ai_adresse a;
		const char *r = mh_ai_adresse_analyser(cas[i].s, strlen(cas[i].s), cas[i].reseau, false, &a);
		bool ok = cas[i].raison ? r && !strcmp(r, cas[i].raison)
					: !r && !strcmp(a.base, cas[i].base) && !strcmp(a.origine, cas[i].origine);
		if (!ok)
			fprintf(stderr, "« %s » → %s, %s, %s\n", cas[i].s, r ? r : "admise", a.base, a.origine);
		CHECK(ok);
		/* la forme unique se relit à l'identique */
		mh_ai_adresse b;
		if (!r)
			CHECK(!mh_ai_adresse_analyser(a.base, strlen(a.base), cas[i].reseau, false, &b) && !strcmp(a.base, b.base));
	}
	mh_ai_adresse a;
	CHECK(mh_ai_adresse_analyser("http://10.0.0.1\0x", 17, true, false, &a) != nullptr);
	CHECK(!mh_ai_adresse_analyser("http://127.0.0.1:9", 18, true, true, &a));
	CHECK(mh_ai_adresse_fixe("https://api.exemple.org/v1/", &a) && !strcmp(a.base, "https://api.exemple.org/v1") &&
	      !strcmp(a.origine, "https://api.exemple.org:443"));
	CHECK(!mh_ai_adresse_fixe("ftp://x", &a) && !mh_ai_adresse_fixe("{", &a) && !mh_ai_adresse_fixe("", &a));
}

static bool permise(mh_ai_filtre *f, const char *ip)
{
	unsigned char b[16];
	bool v6 = strchr(ip, ':') != nullptr;
	if (inet_pton(v6 ? AF_INET6 : AF_INET, ip, b) != 1)
		abort();
	return mh_ai_ip_permise(b, v6 ? 16 : 4, f);
}

static void ips(void)
{
	mh_ai_filtre r = {.reseau = true}, p = {0};
	unsigned char hub[4] = {192, 168, 1, 8}, pont[4] = {172, 18, 0, 1};
	CHECK(permise(&r, "192.168.1.20") && permise(&r, "10.2.3.4") && permise(&r, "172.31.0.1") && permise(&r, "fd12::9"));
	CHECK(!permise(&r, "8.8.8.8") && !permise(&r, "127.0.0.1") && !permise(&r, "169.254.169.254") && !permise(&r, "172.32.0.1"));
	CHECK(!permise(&r, "::1") && !permise(&r, "fd00:ec2::254") && !permise(&r, "::ffff:192.168.1.20") && !permise(&r, "100.64.1.1"));
	CHECK(permise(&p, "8.8.8.8") && !permise(&p, "192.168.1.20") && !permise(&p, "fd12::9") && !permise(&p, "169.254.169.254"));
	/* hub posé sur la machine : sa propre adresse refusée, le reste du réseau local permis ; pont refusé */
	CHECK(mh_ai_interface(&r.hub, "eth0", hub, 4, 24, false) && mh_ai_interface(&r.hub, "br-abc", pont, 4, 16, false));
	CHECK(!permise(&r, "192.168.1.8") && permise(&r, "192.168.1.20") && !permise(&r, "172.18.0.5") && permise(&r, "172.19.0.5"));
	mh_netlist_free(&r.hub);
	/* hub en conteneur : tout le réseau des conteneurs est refusé, le réseau de la maison permis */
	r.hub = (mh_netlist){0};
	CHECK(mh_ai_interface(&r.hub, "eth0", pont, 4, 16, true));
	CHECK(!permise(&r, "172.18.0.5") && permise(&r, "192.168.1.8"));
	mh_netlist_free(&r.hub);
	/* adresses réelles de cette machine */
	mh_config cfg = {.caster_host = (char[]){"192.168.77.7"}, .database_url = (char[]){"postgres://u:p@10.9.8.7:5432/b"}};
	mh_ai_filtre v = {.reseau = true};
	CHECK(mh_ai_reseaux_du_hub(&cfg, &v) == 0 && !permise(&v, "192.168.77.7") && !permise(&v, "10.9.8.7"));
	mh_netlist_free(&v.hub);
}

static void coffre(void)
{
	static const char S[] = "secret-du-serveur-factice", C[] = "cle-factice-0123456789";
	mh_buf b;
	mh_buf_init(&b, 0);
	CHECK(mh_ai_cle_sceller(S, "openai", "https://a.exemple.org:443", C, &b) == 0);
	mh_buf_putc(&b, '\0');
	CHECK(!strstr(b.data, "factice"));
	char *k = mh_ai_cle_ouvrir(S, "openai", "https://a.exemple.org:443", b.data);
	CHECK(k && !strcmp(k, C));
	free(k);
	/* autre hôte, autre fournisseur, autre schéma, autre secret : illisible */
	CHECK(!mh_ai_cle_ouvrir(S, "openai", "https://b.exemple.org:443", b.data));
	CHECK(!mh_ai_cle_ouvrir(S, "mistral", "https://a.exemple.org:443", b.data));
	CHECK(!mh_ai_cle_ouvrir(S, "openai", "http://a.exemple.org:443", b.data));
	CHECK(!mh_ai_cle_ouvrir("autre", "openai", "https://a.exemple.org:443", b.data));
	CHECK(!mh_ai_cle_ouvrir(S, "openai", "https://a.exemple.org:443", "v1:") && !mh_ai_cle_ouvrir("", "openai", "x", b.data));
	mh_buf_free(&b);
	CHECK(mh_ai_cle_valide(C, sizeof C - 1) && !mh_ai_cle_valide("court", 5) && !mh_ai_cle_valide("avec espace", 11));
	CHECK(!mh_ai_cle_valide("retour\r\nX: y", 12) && !mh_ai_cle_valide("accentué1", 10));
}

/* ------------------------------------------------------------------ faux serveurs */

typedef struct {
	int fd;
	uint16_t port;
	_Atomic int connexions;
	char recu[4096]; /* dernière requête */
	char reponse[512];
	size_t gros; /* corps sans fin de tant d'octets */
	pthread_t fil;
} serveur;

static void *servir(void *arg)
{
	serveur *s = arg;
	for (;;) {
		int c = accept(s->fd, nullptr, nullptr);
		if (c < 0)
			return nullptr;
		size_t n = 0;
		while (n < sizeof s->recu - 1) {
			ssize_t r = recv(c, s->recu + n, sizeof s->recu - 1 - n, 0);
			if (r <= 0)
				break;
			n += (size_t)r;
			s->recu[n] = '\0';
			const char *t = strstr(s->recu, "\r\n\r\n"), *l = strstr(s->recu, "Content-Length: ");
			if (t && n >= (size_t)(t + 4 - s->recu) + (l && l < t ? strtoul(l + 16, nullptr, 10) : 0))
				break;
		}
		s->connexions++;
		(void)!send(c, s->reponse, strlen(s->reponse), MSG_NOSIGNAL);
		static const char bloc[4096] = {'x'};
		for (size_t k = 0; k < s->gros; k += sizeof bloc)
			if (send(c, bloc, sizeof bloc, MSG_NOSIGNAL) <= 0)
				break;
		close(c);
	}
}

static void demarrer(serveur *s)
{
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t l = sizeof a;
	s->fd = socket(AF_INET, SOCK_STREAM, 0);
	if (s->fd < 0 || bind(s->fd, (struct sockaddr *)&a, l) || listen(s->fd, 8) || getsockname(s->fd, (struct sockaddr *)&a, &l) ||
	    pthread_create(&s->fil, nullptr, servir, s) != 0) {
		fprintf(stderr, "faux serveur impossible\n");
		exit(1);
	}
	s->port = ntohs(a.sin_port);
}

static mh_http_issue appeler(const serveur *s, bool get, mh_ai_filtre *f, int *st, size_t max)
{
	char url[64];
	snprintf(url, sizeof url, "http://127.0.0.1:%u/v1/x?limit=1", (unsigned)s->port);
	static const char *const H[] = {"Authorization", "Bearer cle-factice-0123456789"};
	mh_buf r;
	mh_buf_init(&r, max);
	mh_http_demande d = {.url = url, .get = get, .filtre = f ? mh_ai_ip_permise : nullptr, .arg = f, .hdrs = H, .nh = 1,
			     .body = "{}", .n = 2, .timeout_s = 5, .max_body = max};
	mh_http_issue i = mh_http_demander(&d, st, &r);
	mh_buf_free(&r);
	return i;
}

static void reseau(void)
{
	static serveur a, b;
	demarrer(&a);
	demarrer(&b);
	int st;
	mh_ai_filtre essai = {.reseau = true, .essai = true}, vrai = {.reseau = true};
	snprintf(a.reponse, sizeof a.reponse, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
	CHECK(appeler(&a, true, &essai, &st, 4096) == MH_HTTP_REPONSE && st == 200);
	CHECK(!strncmp(a.recu, "GET /v1/x?limit=1 HTTP/1.1\r\n", 28) && !strstr(a.recu, "Content-Type"));
	CHECK(appeler(&a, false, &essai, &st, 4096) == MH_HTTP_REPONSE && st == 200);
	CHECK(!strncmp(a.recu, "POST /v1/x", 10) && strstr(a.recu, "\r\n\r\n{}"));
	/* adresse refusée : aucune connexion n'est ouverte */
	int avant = a.connexions;
	CHECK(appeler(&a, true, &vrai, &st, 4096) == MH_HTTP_IP_REFUSEE && st == 0);
	CHECK(appeler(&a, false, &vrai, &st, 4096) == MH_HTTP_IP_REFUSEE && a.connexions == avant);
	/* redirections : rendues telles quelles, le second serveur ne reçoit rien, ni la clé */
	static const int CODES[] = {301, 302, 307, 308};
	for (size_t i = 0; i < 4; i++) {
		snprintf(a.reponse, sizeof a.reponse,
			 "HTTP/1.1 %d Ailleurs\r\nLocation: http://127.0.0.1:%u/v1/x\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
			 CODES[i], (unsigned)b.port);
		CHECK(appeler(&a, true, &essai, &st, 4096) == MH_HTTP_REPONSE && st == CODES[i]);
		CHECK(appeler(&a, false, &essai, &st, 4096) == MH_HTTP_REPONSE && st == CODES[i]);
	}
	CHECK(b.connexions == 0);
	/* réponse plus grosse que la borne : abandonnée */
	snprintf(a.reponse, sizeof a.reponse, "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n");
	a.gros = (size_t)8 << 20;
	CHECK(appeler(&a, true, &essai, &st, 4096) == MH_HTTP_SANS_REPONSE);
	a.gros = 0;
	/* demande reçue, puis coupure sans réponse, ou réponse illisible : partie, résultat inconnu */
	a.reponse[0] = '\0';
	CHECK(appeler(&a, false, &essai, &st, 4096) == MH_HTTP_SANS_REPONSE && st == 0);
	CHECK(!strncmp(a.recu, "POST /v1/x", 10));
	snprintf(a.reponse, sizeof a.reponse, "ceci n'est pas du HTTP\r\n\r\n");
	CHECK(appeler(&a, false, &essai, &st, 4096) == MH_HTTP_SANS_REPONSE);
	/* nom inconnu, puis port fermé */
	mh_http_demande d = {.url = "http://ia.exemple.invalid/v1/x", .get = true, .filtre = mh_ai_ip_permise, .arg = &vrai,
			     .timeout_s = 5, .max_body = 100};
	CHECK(mh_http_demander(&d, &st, nullptr) == MH_HTTP_NOM_INCONNU);
	shutdown(b.fd, SHUT_RDWR);
	pthread_join(b.fil, nullptr);
	close(b.fd);
	CHECK(appeler(&b, true, &essai, &st, 4096) == MH_HTTP_PANNE);
	/* clé du serveur : l'adresse réglée est citée mise en forme (« http » en minuscules, sans « // ») */
	char reglee[64], attendu[128];
	snprintf(reglee, sizeof reglee, "HTTP://127.0.0.1:%u//", (unsigned)b.port);
	snprintf(attendu, sizeof attendu, "error sending request for url (http://127.0.0.1:%u/v1/messages)", (unsigned)b.port);
	mh_ai_regl r = {.f = mh_ai_fournisseur_de("anthropic"), .cle_serveur = true};
	mh_config cfg = {0};
	mh_ai_answer rep;
	mh_buf err;
	mh_buf_init(&err, 0);
	CHECK(mh_ai_adresse_fixe(reglee, &r.adr) && mh_ai_demander(&cfg, &r, "{}", 2, &rep, &err) == -1);
	mh_buf_putc(&err, '\0');
	CHECK(!mh_buf_failed(&err) && !strcmp(err.data, attendu));
	mh_buf_free(&err);
	shutdown(a.fd, SHUT_RDWR);
	pthread_join(a.fil, nullptr);
	close(a.fd);
}

static void affichage(void)
{
	static const struct {
		const char *e, *s;
	} cas[] = {
		{"HTTPS://API.Exemple.ORG/v1/messages", "https://api.exemple.org/v1/messages"},
		{"https://api.exemple.org:443/V1?a=B", "https://api.exemple.org/V1?a=B"},
		{"http://ia.exemple.org:80", "http://ia.exemple.org/"},
		{"http://[2001:DB8::1]:8080/x", "http://[2001:db8::1]:8080/x"},
		{"https://moi:secret@api.exemple.org/v1", "https://api.exemple.org/v1"},
		{"pas une adresse", "pas une adresse"},
	};
	for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++) {
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_ai_url_afficher(cas[i].e, &b);
		mh_buf_putc(&b, '\0');
		if (mh_buf_failed(&b) || strcmp(b.data, cas[i].s) != 0)
			fprintf(stderr, "affichage « %s » → « %s »\n", cas[i].e, mh_buf_failed(&b) ? "?" : b.data);
		CHECK(!mh_buf_failed(&b) && !strcmp(b.data, cas[i].s));
		mh_buf_free(&b);
	}
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	if (evthread_use_pthreads() != 0)
		return 1;
	formes();
	affichage();
	ips();
	coffre();
	/* MH_IA_ESSAI_BASE ne peut désigner que 127.0.0.1 */
	setenv("MH_IA_ESSAI_BASE", "http://192.0.2.1:80", 1);
	CHECK(!mh_ai_essai_base());
	setenv("MH_IA_ESSAI_BASE", "http://127.0.0.1:80@exemple.org", 1);
	CHECK(!mh_ai_essai_base());
	setenv("MH_IA_ESSAI_BASE", "http://127.0.0.1:8080", 1);
	CHECK(mh_ai_essai_base() != nullptr);
	unsetenv("MH_IA_ESSAI_BASE");
	mh_ai_adresse a;
	CHECK(mh_ai_adresse_connue(mh_ai_fournisseur_de("openai"), &a) && !strcmp(a.origine, "https://api.openai.com:443"));
	reseau();
	printf("test_ai_adresse : %d vérifications, %d échecs\n", checks, failures);
	libevent_global_shutdown();
	return failures ? 1 : 0;
}
