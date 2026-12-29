/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Notifications des alertes, canal par canal (src/notify.c, mh_alerts_dispatch), sur une vraie base
 * PostgreSQL jetable (tools/base_jetable.sh, adresse dans MH_PUB_DB_URL ; schéma « essai ») et
 * deux faux services sur 127.0.0.1 : un webhook en HTTP, un Telegram en HTTPS (certificat créé par
 * l'essai ; getaddrinfo est remplacé ici pour le seul nom api.telegram.org). Rien ne sort de la
 * machine.
 *
 * Un canal en panne ne retient ni l'autre canal ni les alertes suivantes ; rien ne part deux fois,
 * redémarrage compris ; un canal qui revient n'est pas inondé, y compris par la vraie boucle de mh-poller.
 */
#define _GNU_SOURCE 1
#include <arpa/inet.h>
#include <assert.h>
#include <dlfcn.h>
#include <netdb.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "alertes_directes.h"
#include "comptes.h"
#include "config.h"
#include "db.h"
#include "log.h"
#include "notify.h"

/* La vraie boucle des notifications (loop_notify), sans le reste de mh-poller. */
int main_de_mh_poller(int argc, char **argv);
#define main main_de_mh_poller
#include "../src/poller_main.c"
#undef main

#define TELEGRAM "api.telegram.org"

static int essais, echecs;

static void verifier(bool ok, const char *quoi)
{
	essais++;
	if (!ok)
		echecs++;
	printf("%s %s\n", ok ? "ok    " : "ÉCHEC ", quoi);
	fflush(stdout);
}

static double chrono(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

/* ------------------------------------------------------------------ faux services */

enum { MUET = -1, RECUS_MAX = 512 };

typedef struct {
	int fd;
	uint16_t port;
	SSL_CTX *tls;
	/* réponse donnée : un statut HTTP, ou MUET (aucune réponse) */
	_Atomic int statut;
	/* statut des adresses en /panne (webhook d'un propriétaire) */
	_Atomic int statut_panne;
	atomic_bool fin;
	pthread_t th;
	pthread_mutex_t mu;
	int demandes;
	/* corps acceptés (2xx), dans l'ordre */
	char *recus[RECUS_MAX];
	int n;
	char tampon[65536];
	double premier; /* instant du premier message accepté depuis vider_recus */
} service;

static service W, T;

static ssize_t lire(SSL *s, int fd, char *b, size_t n)
{
	return s ? SSL_read(s, b, (int)n) : read(fd, b, n);
}

static void repondre(service *v, SSL *s, int fd)
{
	char *b = v->tampon;
	size_t n = 0, attendu = 0;
	char *corps = nullptr;
	while (n + 1 < sizeof v->tampon) {
		ssize_t k = lire(s, fd, b + n, sizeof v->tampon - 1 - n);
		if (k <= 0)
			return;
		n += (size_t)k;
		b[n] = 0;
		corps = strstr(b, "\r\n\r\n");
		if (!corps)
			continue;
		corps += 4;
		const char *l = strcasestr(b, "Content-Length:");
		attendu = l ? strtoul(l + 15, nullptr, 10) : 0;
		if (n >= (size_t)(corps - b) + attendu)
			break;
	}
	if (!corps)
		return;
	int st = strstr(b, "POST /panne") ? v->statut_panne : v->statut;
	if (v == &W && st == 200 && strstr(corps, "REFUSÉE"))
		st = 400;
	pthread_mutex_lock(&v->mu);
	v->demandes++;
	if (st == 200 && v->n < RECUS_MAX) {
		if (v->n == 0)
			v->premier = chrono();
		v->recus[v->n++] = strdup(corps);
	}
	pthread_mutex_unlock(&v->mu);
	if (st == MUET) {
		/* jusqu'à ce que le client renonce, ou la fin de l'essai */
		struct pollfd p = {.fd = fd, .events = POLLIN};
		while (!v->fin && v->statut == MUET && poll(&p, 1, 100) == 0)
			;
		return;
	}
	char r[128];
	int k = snprintf(r, sizeof r, "HTTP/1.1 %d X\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", st);
	if (s)
		(void)SSL_write(s, r, k);
	else
		(void)!write(fd, r, (size_t)k);
}

static void *servir(void *arg)
{
	service *v = arg;
	while (!v->fin) {
		struct pollfd p = {.fd = v->fd, .events = POLLIN};
		if (poll(&p, 1, 100) <= 0)
			continue;
		int c = accept4(v->fd, nullptr, nullptr, SOCK_CLOEXEC);
		if (c < 0)
			continue;
		SSL *s = nullptr;
		if (v->tls) {
			s = SSL_new(v->tls);
			assert(s && SSL_set_fd(s, c) == 1);
			if (SSL_accept(s) != 1) {
				SSL_free(s);
				close(c);
				continue;
			}
		}
		repondre(v, s, c);
		if (s) {
			SSL_shutdown(s);
			SSL_free(s);
		}
		close(c);
	}
	return nullptr;
}

static void demarrer(service *v, SSL_CTX *tls)
{
	*v = (service){.tls = tls, .statut = 200, .statut_panne = 200};
	pthread_mutex_init(&v->mu, nullptr);
	v->fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_in sa = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t sl = sizeof sa;
	assert(v->fd >= 0 && bind(v->fd, (struct sockaddr *)&sa, sizeof sa) == 0 && listen(v->fd, 16) == 0 &&
	       getsockname(v->fd, (struct sockaddr *)&sa, &sl) == 0);
	v->port = ntohs(sa.sin_port);
	assert(pthread_create(&v->th, nullptr, servir, v) == 0);
}

static void vider_recus(service *v)
{
	pthread_mutex_lock(&v->mu);
	for (int i = 0; i < v->n; i++)
		free(v->recus[i]);
	v->n = v->demandes = 0;
	pthread_mutex_unlock(&v->mu);
}

static void arreter(service *v)
{
	v->fin = true;
	pthread_join(v->th, nullptr);
	vider_recus(v);
	close(v->fd);
	SSL_CTX_free(v->tls);
	pthread_mutex_destroy(&v->mu);
}

static int nombre(service *v)
{
	pthread_mutex_lock(&v->mu);
	int n = v->n;
	pthread_mutex_unlock(&v->mu);
	return n;
}

static int demandes(service *v)
{
	pthread_mutex_lock(&v->mu);
	int n = v->demandes;
	pthread_mutex_unlock(&v->mu);
	return n;
}

/* Nombre de messages reçus qui contiennent `mot` ; *rang : place du premier. */
static int portent(service *v, const char *mot, int *rang)
{
	int k = 0;
	pthread_mutex_lock(&v->mu);
	for (int i = 0; i < v->n; i++)
		if (strstr(v->recus[i], mot) && k++ == 0 && rang)
			*rang = i;
	pthread_mutex_unlock(&v->mu);
	return k;
}

/* Certificat d'essai de api.telegram.org, seule autorité connue du programme (SSL_CERT_FILE). */
static SSL_CTX *certificat(char *chemin)
{
	EVP_PKEY *k = EVP_EC_gen("P-256");
	X509 *x = X509_new();
	assert(k && x);
	ASN1_INTEGER_set(X509_get_serialNumber(x), 1);
	X509_gmtime_adj(X509_getm_notBefore(x), -3600);
	X509_gmtime_adj(X509_getm_notAfter(x), 86400);
	X509_set_pubkey(x, k);
	X509_NAME *n = X509_get_subject_name(x);
	X509_NAME_add_entry_by_txt(n, "CN", MBSTRING_ASC, (const unsigned char *)TELEGRAM, -1, -1, 0);
	X509_set_issuer_name(x, n);
	X509_set_version(x, 2);
	X509_EXTENSION *e = X509V3_EXT_conf_nid(nullptr, nullptr, NID_subject_alt_name, "DNS:" TELEGRAM);
	assert(e && X509_add_ext(x, e, -1) == 1);
	X509_EXTENSION_free(e);
	assert(X509_sign(x, k, EVP_sha256()) > 0);
	int fd = mkstemp(chemin);
	FILE *f = fd >= 0 ? fdopen(fd, "w") : nullptr;
	assert(f && PEM_write_X509(f, x) == 1 && fclose(f) == 0);
	SSL_CTX *c = SSL_CTX_new(TLS_server_method());
	assert(c && SSL_CTX_use_certificate(c, x) == 1 && SSL_CTX_use_PrivateKey(c, k) == 1);
	X509_free(x);
	EVP_PKEY_free(k);
	return c;
}

typedef int (*gai_fn)(const char *, const char *, const struct addrinfo *, struct addrinfo **);

/* api.telegram.org : le faux Telegram ; toute autre adresse passe au système. */
int getaddrinfo(const char *node, const char *service_, const struct addrinfo *hints, struct addrinfo **res)
{
	static gai_fn vrai;
	if (!vrai) {
		void *p = dlsym(RTLD_NEXT, "getaddrinfo");
		memcpy(&vrai, &p, sizeof p);
	}
	if (!vrai)
		return EAI_FAIL;
	if (!node || strcmp(node, TELEGRAM) != 0)
		return vrai(node, service_, hints, res);
	char port[8];
	snprintf(port, sizeof port, "%u", T.port);
	return vrai("127.0.0.1", port, hints, res);
}

/* ------------------------------------------------------------------ base */

static mh_db *db;
static mh_config cfg;

static void commande_r(PGresult *r, const char *sql)
{
	if (!mh_db_ok(r))
		fprintf(stderr, "%s : %s\n", sql, PQresultErrorMessage(r));
	assert(mh_db_ok(r));
	PQclear(r);
}
#define commande(SQL) commande_r(mh_q(db, SQL, 0, nullptr, nullptr), SQL)

static int64_t nombre_r(PGresult *r)
{
	assert(mh_db_ok(r));
	int64_t n = mh_db_i64(r, 0, 0);
	PQclear(r);
	return n;
}
#define compte(SQL) nombre_r(mh_q(db, "SELECT count(*) FROM " SQL, 0, nullptr, nullptr))
#define INSCRITS "settings WHERE key LIKE 'alertes:%'"

static void tables(void)
{
	commande("CREATE SCHEMA essai");
	commande("SET search_path = essai");
	commande("CREATE TABLE alerts (id bigserial PRIMARY KEY, key text NOT NULL, level text NOT NULL,"
		 " source text NOT NULL, mountpoint text, message text NOT NULL, data jsonb,"
		 " opened_at timestamptz NOT NULL DEFAULT now(), resolved_at timestamptz, notified_at timestamptz,"
		 " resolve_notified_at timestamptz, owner_notified_at timestamptz, acked_at timestamptz, acked_by text)");
	commande("CREATE UNIQUE INDEX ON alerts (key) WHERE resolved_at IS NULL");
	commande("CREATE TABLE alert_deliveries (id bigserial PRIMARY KEY, alert_id bigint NOT NULL,"
		 " channel text NOT NULL, owner boolean NOT NULL DEFAULT false, resolution boolean NOT NULL DEFAULT false,"
		 " ok boolean NOT NULL, at timestamptz NOT NULL DEFAULT now())");
	commande("CREATE TABLE settings (key text PRIMARY KEY, value jsonb NOT NULL,"
		 " updated_at timestamptz NOT NULL DEFAULT now())");
	commande("CREATE TABLE users (id bigint PRIMARY KEY, email text, telegram_chat_id text, webhook_url text)");
	commande("CREATE TABLE bases (mountpoint text PRIMARY KEY, owner_id bigint)");
	commande("CREATE TABLE watch_config (id int PRIMARY KEY, notify_owner boolean)");
	commande("INSERT INTO watch_config VALUES (1, true)");
}

static int tour(void)
{
	char err[512] = "";
	int rc = mh_alerts_dispatch(db, &cfg, err, sizeof err);
	if (rc != 0)
		printf("       (tour en erreur : %s)\n", err);
	return rc;
}

/* n alertes « <mot> 001 »… ouvertes à l'instant. */
static void lever(const char *mot, int n, const char *niveau)
{
	for (int i = 1; i <= n; i++) {
		char cle[64], msg[64];
		snprintf(cle, sizeof cle, "%s:%03d", mot, i);
		snprintf(msg, sizeof msg, "%s %03d", mot, i);
		assert(mh_alert_raise(db, cle, niveau, "server", msg));
	}
}

static void debut(const char *titre)
{
	printf("--- %s\n", titre);
	W.statut = T.statut = W.statut_panne = 200;
	commande("DELETE FROM alerts");
	commande("DELETE FROM alert_deliveries");
	commande("DELETE FROM settings");
	commande("DELETE FROM users");
	commande("DELETE FROM bases");
	mh_deliv_reset();
	(void)tour(); /* hub en service, rien en attente */
	vider_recus(&W);
	vider_recus(&T);
}

static bool chacun_une_fois(service *v, const char *mot, int n)
{
	for (int i = 1; i <= n; i++) {
		char m[64];
		snprintf(m, sizeof m, "%s %03d", mot, i);
		if (portent(v, m, nullptr) != 1)
			return false;
	}
	return true;
}

/* ------------------------------------------------------------------ cas */

static void en_panne(service *mort, service *sain, const char *titre)
{
	debut(titre);
	mort->statut = 500;
	lever("alerte", 5, "warning");
	(void)tour();
	verifier(nombre(sain) == 5 && chacun_une_fois(sain, "alerte", 5), "les cinq alertes partent aussitôt sur l'autre canal");
	verifier(demandes(mort) == 1, "un seul essai par tour sur le canal en panne");
	verifier(compte("alerts WHERE notified_at IS NOT NULL") == 0, "aucune n'est dite notifiée partout");
	lever("suite", 1, "critical");
	(void)tour();
	(void)tour();
	verifier(nombre(sain) == 6 && portent(sain, "suite 001", nullptr) == 1, "l'alerte critique suivante part, sans rejouer les autres");
	mort->statut = 200;
	(void)tour();
	(void)tour();
	verifier(nombre(mort) == 6 && chacun_une_fois(mort, "alerte", 5) && portent(mort, "suite 001", nullptr) == 1,
		 "au retour, le canal reçoit tout, une seule fois");
	verifier(nombre(sain) == 6, "et l'autre ne reçoit rien de plus");
	verifier(compte("alerts WHERE notified_at IS NULL") == 0 && compte(INSCRITS) == 0,
		 "tout est noté en base, sans reste");
}

static void muet(void)
{
	debut("webhook qui ne répond plus");
	W.statut = MUET;
	lever("alerte", 4, "warning");
	(void)tour();
	verifier(chacun_une_fois(&T, "alerte", 4), "Telegram reçoit les quatre alertes dès le premier tour");
	vider_recus(&T);
	lever("suite", 1, "critical");
	double t0 = chrono();
	(void)tour();
	verifier(nombre(&T) == 1 && T.premier - t0 < 5, "au tour suivant, Telegram est servi avant l'attente du webhook");
	W.statut = 200;
}

static void longue_panne(void)
{
	debut("longue panne, redémarrage, retour");
	W.statut = 503;
	lever("alerte", 70, "warning");
	(void)tour();
	(void)tour();
	verifier(nombre(&T) == 70 && chacun_une_fois(&T, "alerte", 70), "70 alertes reçues par Telegram, une fois chacune");
	commande("UPDATE alerts SET opened_at = now() - interval '3 hours'");
	mh_deliv_reset(); /* mh-poller redémarre : sa mémoire est vide */
	(void)tour();
	verifier(nombre(&T) == 70, "après un redémarrage, Telegram ne reçoit rien une deuxième fois");
	W.statut = 200;
	lever("suite", 1, "critical");
	vider_recus(&W);
	(void)tour();
	int rang = -1;
	verifier(portent(&W, "suite 001", &rang) == 1 && rang == 0, "le webhook qui revient reçoit d'abord l'alerte du moment");
	int max = nombre(&W) - 1;
	verifier(max >= 1 && max <= 3, "puis trois messages d'arriéré au plus");
	for (int i = 0; i < 30 && nombre(&W) < 71; i++) {
		int avant = nombre(&W);
		(void)tour();
		int k = nombre(&W) - avant;
		max = k > max ? k : max;
	}
	verifier(max <= 3, "jamais plus de trois par tour ensuite");
	verifier(nombre(&W) == 71 && chacun_une_fois(&W, "alerte", 70), "l'arriéré arrive en entier, une fois chacune");
	verifier(nombre(&T) == 71, "Telegram n'a reçu que l'alerte du moment");
	verifier(compte("alerts WHERE notified_at IS NULL") == 0 && compte(INSCRITS) == 0, "tout est noté en base, sans reste");
}

static void relevee(void)
{
	debut("alerte relevée pendant la panne");
	W.statut = 500;
	assert(mh_alert_raise(db, "x", "warning", "server", "disque plein à 80 %"));
	(void)tour();
	assert(mh_alert_escalate(db, "x", "critical", "disque plein à 95 %"));
	(void)tour();
	(void)tour();
	verifier(portent(&T, "à 80 %", nullptr) == 1 && portent(&T, "à 95 %", nullptr) == 1,
		 "Telegram reçoit l'avertissement, puis l'alerte critique");
	W.statut = 200;
	(void)tour();
	verifier(nombre(&W) == 1 && portent(&W, "à 95 %", nullptr) == 1, "le webhook qui revient reçoit l'état critique, une fois");
}

/* « Acquittée » vaut pour le niveau qu'on a vu : une hausse l'efface, par les deux chemins qui relèvent une alerte. */
static void acquittee_puis_relevee(void)
{
	debut("alerte acquittée, puis relevée");
	assert(mh_alert_raise(db, "x", "warning", "server", "disque plein à 80 %"));
	assert(mh_alert_raise(db, "y", "info", "server", "mémoire"));
	assert(mh_alert_raise(db, "z", "critical", "server", "caster"));
	commande("UPDATE alerts SET acked_at = now(), acked_by = 'veilleur'");
	(void)mh_alert_raise(db, "x", "critical", "server", "disque plein à 95 %");
	assert(mh_alert_escalate(db, "y", "warning", "mémoire pleine"));
	verifier(compte("alerts WHERE key IN ('x', 'y') AND acked_at IS NULL AND acked_by IS NULL") == 2,
		 "plus grave que ce qui a été vu : à acquitter de nouveau");
	commande("UPDATE alerts SET acked_at = now(), acked_by = 'veilleur'");
	(void)mh_alert_raise(db, "x", "critical", "server", "disque plein à 96 %");
	(void)mh_alert_raise(db, "z", "warning", "server", "caster");
	(void)mh_alert_escalate(db, "y", "warning", "mémoire pleine");
	verifier(compte("alerts WHERE acked_at IS NOT NULL AND acked_by = 'veilleur'") == 3,
		 "au même niveau, ou plus bas : l'acquittement reste");
}

/* Niveau baissé sur place, comme alerte_tenir (DNS dynamique) : l'alerte n'est pas neuve pour autant. */
static void baisser(const char *cle, const char *message)
{
	const char *v[2] = {cle, message};
	commande_r(mh_q(db, "UPDATE alerts SET level = 'warning', message = $2 WHERE key = $1 AND resolved_at IS NULL", 2, v, nullptr),
		   "baisse");
}

static void baissee(void)
{
	debut("alerte baissée pendant la panne de l'autre canal");
	W.statut = 500;
	assert(mh_alert_raise(db, "x", "critical", "server", "serveur en panne"));
	assert(mh_alert_raise(db, "y", "critical", "server", "autre serveur en panne"));
	(void)tour();
	verifier(nombre(&T) == 2, "Telegram reçoit les deux alertes critiques");
	baisser("x", "serveur revenu, pas dans le DNS");
	baisser("y", "autre serveur revenu");
	assert(mh_alert_resolve(db, "y"));
	(void)tour();
	(void)tour();
	verifier(portent(&T, "serveur revenu, pas", nullptr) == 0, "baissée à « avertissement » : pas de deuxième ouverture");
	verifier(nombre(&T) == 3 && portent(&T, "résolu — autre serveur revenu", nullptr) == 1,
		 "baissée puis finie : seule la fin arrive");
	assert(mh_alert_escalate(db, "x", "critical", "serveur en panne, encore"));
	(void)tour();
	(void)tour();
	verifier(nombre(&T) == 4 && portent(&T, "encore", nullptr) == 1, "relevée de nouveau : elle repart, une fois");
	baisser("x", "serveur revenu, pas dans le DNS");
	W.statut = 200;
	(void)tour();
	(void)tour();
	(void)tour();
	verifier(nombre(&W) == 3 && portent(&W, "serveur revenu, pas", nullptr) == 1,
		 "le webhook qui revient reçoit l'état du moment, puis l'autre alerte et sa fin");
	verifier(nombre(&T) == 4 && compte("alerts WHERE notified_at IS NULL") == 0 && compte(INSCRITS) == 0,
		 "Telegram ne reçoit rien de plus, tout est noté en base");
}

static void resolue(void)
{
	debut("alerte résolue pendant la panne");
	W.statut = 500;
	lever("alerte", 1, "warning");
	(void)tour();
	assert(mh_alert_resolve(db, "alerte:001"));
	(void)tour();
	(void)tour();
	verifier(nombre(&T) == 2 && portent(&T, "résolu", nullptr) == 1, "Telegram reçoit l'ouverture et la fin, une fois chacune");
	W.statut = 200;
	(void)tour();
	(void)tour();
	(void)tour();
	int ouverte = -1, finie = -1;
	verifier(nombre(&W) == 2 && portent(&W, "\"resolved\":false", &ouverte) == 1 &&
			 portent(&W, "\"resolved\":true", &finie) == 1 && ouverte < finie,
		 "le webhook qui revient reçoit l'ouverture puis la fin");
	verifier(nombre(&T) == 2, "Telegram ne reçoit rien de plus");
	verifier(compte("alerts WHERE notified_at IS NULL OR resolve_notified_at IS NULL") == 0 && compte(INSCRITS) == 0,
		 "ouverture et fin notées en base, sans reste");
}

static void refusee(void)
{
	debut("une alerte refusée par le webhook");
	assert(mh_alert_raise(db, "r", "critical", "server", "REFUSÉE"));
	lever("alerte", 3, "warning");
	(void)tour();
	(void)tour();
	verifier(chacun_une_fois(&W, "alerte", 3), "elle ne bloque pas les suivantes sur le webhook");
	verifier(nombre(&T) == 4, "Telegram a reçu les quatre");
	int avant = demandes(&W);
	(void)tour();
	verifier(demandes(&W) == avant + 1, "elle est essayée de nouveau, une fois par tour");
}

static void base_coupee(void)
{
	debut("base qui refuse l'inscription juste après l'envoi");
	commande("CREATE FUNCTION pg_temp.non() RETURNS trigger LANGUAGE plpgsql AS"
		 " $$ BEGIN RAISE EXCEPTION 'refus d''essai'; END $$");
	commande("CREATE TRIGGER non BEFORE INSERT ON settings FOR EACH ROW EXECUTE FUNCTION pg_temp.non()");
	commande("CREATE TRIGGER non BEFORE UPDATE ON alerts FOR EACH ROW EXECUTE FUNCTION pg_temp.non()");
	lever("alerte", 2, "warning");
	(void)tour();
	(void)tour();
	commande("DROP TRIGGER non ON settings");
	commande("DROP TRIGGER non ON alerts");
	(void)tour();
	(void)tour();
	verifier(chacun_une_fois(&W, "alerte", 2) && chacun_une_fois(&T, "alerte", 2), "chaque message n'est parti qu'une fois");
	verifier(compte("alerts WHERE notified_at IS NULL") == 0 && compte(INSCRITS) == 0, "tout est noté en base, sans reste");
	verifier(mh_alert_escalate(db, "alerte:001", "critical", "relevée"), "alerte relevée ensuite");
	(void)tour();
	verifier(portent(&W, "relevée", nullptr) == 1 && portent(&T, "relevée", nullptr) == 1, "elle repart sur les deux canaux");
}

/* Base réattribuée, puis compte effacé, pendant qu'un canal est en panne (webhooks « /panne » : 500). */
static void changement_de_mains(void)
{
	printf("--- propriétaire changé pendant la panne\n");
	commande("DELETE FROM alerts");
	commande("DELETE FROM settings");
	commande("UPDATE users SET telegram_chat_id = '22', webhook_url = (SELECT webhook_url FROM users WHERE id = 1), email = NULL"
		 " WHERE id = 2");
	mh_deliv_reset();
	vider_recus(&W);
	vider_recus(&T);
	W.statut_panne = 500;
	commande("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES ('m', 'critical', 'base', 'UN', 'mains')");
	(void)tour();
	verifier(nombre(&T) == 1 && portent(&T, "\"chat_id\":\"11\"", nullptr) == 1, "l'ancien propriétaire est prévenu par Telegram");
	(void)tour();
	verifier(nombre(&T) == 1, "une seule fois");
	verifier(compte("settings, jsonb_object_keys(value) k WHERE key LIKE 'alertes:%' AND k LIKE '%:1'") == 1,
		 "sa marque porte son numéro");
	commande("UPDATE bases SET owner_id = 2 WHERE mountpoint = 'UN'");
	(void)tour();
	(void)tour();
	verifier(nombre(&T) == 2 && portent(&T, "\"chat_id\":\"22\"", nullptr) == 1,
		 "base réattribuée : le nouveau propriétaire est prévenu à son tour, une fois");
	verifier(compte("settings, jsonb_object_keys(value) k WHERE key LIKE 'alertes:%' AND k LIKE '%:1'") == 0 &&
			 compte("settings, jsonb_object_keys(value) k WHERE key LIKE 'alertes:%' AND k LIKE '%:2'") == 1,
		 "la marque de l'ancien est retirée");
	commande("UPDATE bases SET owner_id = NULL WHERE owner_id = 2");
	commande("DELETE FROM users WHERE id = 2");
	(void)tour();
	verifier(compte(INSCRITS) == 0 && nombre(&T) == 2, "compte effacé : plus aucune marque à son numéro");
	W.statut_panne = 200;
}

static void proprietaires(void)
{
	debut("propriétaires");
	char *w = cfg.webhook_url, *chat = cfg.telegram_chat_id;
	cfg.webhook_url = cfg.telegram_chat_id = nullptr; /* rien pour l'administrateur */
	cfg.smtp_url = strdup("smtp://127.0.0.1:1");	  /* courriel en panne */
	cfg.smtp_from = strdup("hub@essai.invalid");
	char panne[64], bon[64];
	snprintf(panne, sizeof panne, "http://127.0.0.1:%u/panne", W.port);
	snprintf(bon, sizeof bon, "http://127.0.0.1:%u/bon", W.port);
	const char *v[2] = {panne, bon};
	commande_r(mh_q(db, "INSERT INTO users VALUES (1, NULL, '11', $1), (2, 'b@essai.invalid', '  ', $2), (3, NULL, NULL, NULL)", 2,
			v, nullptr),
		   "users");
	commande("INSERT INTO bases VALUES ('UN', 1), ('DEUX', 2), ('TROIS', 3)");
	commande("INSERT INTO alerts (key, level, source, mountpoint, message) SELECT m || i, 'warning', 'base', m,"
		 " m || ' 00' || i FROM unnest(ARRAY['UN', 'DEUX', 'TROIS']) m, generate_series(1, 3) i");
	W.statut_panne = 500;
	(void)tour();
	verifier(nombre(&T) == 3 && chacun_une_fois(&T, "UN", 3), "webhook en panne : le propriétaire reçoit toutes ses alertes par Telegram");
	verifier(nombre(&W) == 3 && chacun_une_fois(&W, "DEUX", 3), "courriel en panne : l'autre propriétaire les reçoit toutes par webhook");
	int avant = demandes(&W);
	(void)tour();
	verifier(demandes(&W) == avant && nombre(&T) == 3, "tour suivant : rien de rejoué, le canal en échec attend");
	verifier(compte("alerts WHERE owner_notified_at IS NOT NULL") == 0, "aucune n'est dite notifiée partout");
	W.statut_panne = 200;
	sleep(11); /* première attente : 10 s */
	(void)tour();
	verifier(chacun_une_fois(&W, "UN", 3) && nombre(&W) == 6 && nombre(&T) == 3, "au retour, son webhook reçoit les trois, une fois");
	verifier(compte("alerts WHERE owner_notified_at IS NOT NULL AND mountpoint = 'UN'") == 3, "ses alertes sont notées en base");
	verifier(compte("alerts WHERE notified_at IS NULL") == 0, "sans canal pour l'administrateur, rien ne s'accumule");
	changement_de_mains();
	free(cfg.smtp_url);
	free(cfg.smtp_from);
	cfg.smtp_url = cfg.smtp_from = nullptr;
	cfg.webhook_url = w;
	cfg.telegram_chat_id = chat;
}

/* Deux canaux muets : chaque tour dure 20 s. Au retour, la boucle ne rattrape pas les tours manqués. */
static void boucle(const char *url)
{
	debut("vraie boucle : deux canaux muets, puis le retour");
	W.statut = T.statut = MUET;
	lever("alerte", 30, "warning");
	commande("UPDATE alerts SET opened_at = now() - interval '3 hours'");
	char u[512];
	int k = snprintf(u, sizeof u, "%s%coptions=-csearch_path%%3Dessai", url, strchr(url, '?') ? '&' : '?');
	assert(k > 0 && (size_t)k < sizeof u);
	mh_poller p = {.cfg = &cfg, .pool = mh_db_pool_open(u, 1)};
	assert(p.pool);
	pthread_condattr_t ca;
	assert(pthread_condattr_init(&ca) == 0 && pthread_condattr_setclock(&ca, CLOCK_MONOTONIC) == 0 &&
	       pthread_cond_init(&cv, &ca) == 0);
	pthread_condattr_destroy(&ca);
	pthread_t f;
	assert(pthread_create(&f, nullptr, loop_notify, &p) == 0);
	sleep(50); /* 3e tour en cours, 20 s de retard */
	verifier(demandes(&W) + demandes(&T) >= 4 && nombre(&W) + nombre(&T) == 0, "deux tours longs, rien de reçu");
	W.statut = T.statut = 200;
	double t0 = chrono();
	while (chrono() - t0 < 30 && nombre(&W) + nombre(&T) == 0)
		usleep(50000);
	sleep(7);
	printf("       (webhook %d, Telegram %d messages dans les 7 s)\n", nombre(&W), nombre(&T));
	/* le tour en cours au retour peut servir un canal, le suivant sert les deux */
	verifier(nombre(&W) >= 3 && nombre(&T) >= 3, "les deux canaux sont servis dès le retour");
	verifier(nombre(&W) <= 6 && nombre(&T) <= 6, "sans rafale : les tours manqués ne sont pas rattrapés");
	pthread_mutex_lock(&mu);
	stop = true;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	pthread_join(f, nullptr);
	pthread_cond_destroy(&cv);
	mh_db_pool_close(p.pool);
}

/* ------------------------------------------------------------------ alertes que la base refuse */

enum { BEAUCOUP = 300, GROUPE_MS = 1000 };

/* « place » : la base n'inscrit plus de nouvelle alerte ; ce qui y est déjà reste lisible et modifiable. */
static void place(bool il_y_en_a)
{
	if (il_y_en_a)
		commande("DROP TRIGGER IF EXISTS plein ON alerts");
	else
		commande("CREATE TRIGGER plein AFTER INSERT ON alerts FOR EACH ROW EXECUTE FUNCTION plein()");
}

/* Un tour d'un programme : les alertes de la machine, et `n` bases. */
static void tour_programme(mh_db *b, int n)
{
	(void)mh_alert_raise(b, "host:reserve:8:1", "critical", "serveur", "disque presque plein");
	(void)mh_alert_raise(b, "host:disk_missing:archive", "critical", "serveur", "le disque des enregistrements manque");
	for (int i = 1; i <= n; i++) {
		char cle[32], mp[16], m[64];
		snprintf(cle, sizeof cle, "stale:EA%03d", i);
		snprintf(mp, sizeof mp, "EA%03d", i);
		snprintf(m, sizeof m, "base %03d muette", i);
		(void)mh_alert_raise_mp(b, cle, "warning", "base", mp, m);
	}
}

/* Un autre programme du hub : trois tours sur la même base de données. */
static int autre_programme(const char *url, const char *webhook, int n, bool fin)
{
	mh_log_off();
	mh_config c = {.database_url = strdup(url), .webhook_url = strdup(webhook)};
	mh_db *b = mh_db_connect_single(url);
	assert(b);
	PQclear(mh_q(b, "SET search_path = essai", 0, nullptr, nullptr));
	mh_alertes_directes_regler(&c);
	mh_alertes_directes_delai(GROUPE_MS);
	for (int k = 0; k < 3 && !fin; k++)
		tour_programme(b, n);
	if (fin) {
		(void)mh_alert_resolve(b, "host:reserve:8:1");
		(void)mh_alert_resolve(b, "host:disk_missing:archive");
	}
	for (int i = 1; i <= n && fin; i++) {
		char cle[32];
		snprintf(cle, sizeof cle, "stale:EA%03d", i);
		(void)mh_alert_resolve(b, cle);
	}
	mh_alertes_directes_attendre();
	mh_db_close_single(b);
	free(c.database_url);
	free(c.webhook_url);
	return 0;
}

static void trois_programmes(const char *url, int n, bool fin)
{
	pid_t p[3];
	char nb[16];
	snprintf(nb, sizeof nb, "%d", n);
	for (int i = 0; i < 3; i++)
		if ((p[i] = fork()) == 0) {
			execl("/proc/self/exe", "test", "--programme", url, cfg.webhook_url, nb, fin ? "fin" : "leve", (char *)nullptr);
			_exit(127);
		}
	for (int i = 0; i < 3; i++) {
		int st = -1;
		assert(waitpid(p[i], &st, 0) == p[i]);
		verifier(st == 0, "programme fini sans erreur");
	}
}

static void refusees_par_la_base(const char *url)
{
	char *telegram_jeton = cfg.telegram_token;
	cfg.telegram_token = nullptr;
	cfg.database_url = strdup(url);
	commande("CREATE FUNCTION plein() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'could not extend file'"
		 " USING ERRCODE = '53100'; END $$");
	mh_alertes_directes_regler(&cfg);
	mh_alertes_directes_delai(GROUPE_MS);

	debut("alertes que la base refuse : trois programmes, trois tours chacun");
	place(false);
	trois_programmes(url, 3, false);
	verifier(portent(&W, "disque presque plein", nullptr) == 1, "réserve du disque : une seule alerte pour neuf tours");
	verifier(portent(&W, "enregistrements manque", nullptr) == 1, "disque absent : une seule");
	verifier(portent(&W, "base 001 ", nullptr) == 1 && portent(&W, "base 002 ", nullptr) == 1 &&
			 portent(&W, "base 003 ", nullptr) == 1,
		 "chaque base : une seule");
	verifier(nombre(&W) == 5 && compte("alerts") == 0, "cinq clés, cinq messages, rien en base");

	place(true);
	tour_programme(db, 2);
	(void)tour();
	(void)tour();
	verifier(compte("alerts WHERE notified_at IS NOT NULL") == 4, "la base accepte de nouveau : inscrites, notées envoyées");
	verifier(nombre(&W) == 5, "aucun second envoi");
	verifier(mh_alert_resolve(db, "host:reserve:8:1") && !mh_alert_resolve(db, "stale:EA003"), "une fin en base, une jamais inscrite");
	(void)mh_alert_resolve(db, "stale:EA003");
	mh_alertes_directes_attendre();
	(void)tour();
	(void)tour();
	verifier(nombre(&W) == 7 && portent(&W, "résolu — disque presque plein", nullptr) == 1 &&
			 portent(&W, "résolu — base 003 muette", nullptr) == 1,
		 "chacune des deux fins part une fois");
	tour_programme(db, 0);
	(void)tour();
	verifier(nombre(&W) == 8 && portent(&W, "disque presque plein", nullptr) == 3, "nouvel épisode : une nouvelle alerte");

	/* Ouverte en base et envoyée, puis dite plus grave : le niveau monte une fois. */
	debut("alerte relevée pendant que la base refuse");
	place(false);
	(void)mh_alert_raise(db, "hub:x", "warning", "serveur", "essai de niveau");
	for (int k = 0; k < 3; k++)
		(void)mh_alert_raise(db, "hub:x", "critical", "serveur", "essai de niveau");
	mh_alertes_directes_attendre();
	verifier(nombre(&W) == 2 && portent(&W, "\"critical\"", nullptr) == 1, "un message par niveau, pas plus");
	(void)mh_alert_resolve(db, "hub:x");
	mh_alertes_directes_attendre();
	place(true);

	debut("envoi raté, la base accepte ensuite");
	place(false);
	W.statut = 500;
	(void)mh_alert_raise(db, "hub:y", "critical", "serveur", "webhook en panne");
	mh_alertes_directes_attendre();
	W.statut = 200;
	place(true);
	(void)mh_alert_raise(db, "hub:y", "critical", "serveur", "webhook en panne");
	(void)tour();
	(void)tour();
	verifier(portent(&W, "webhook en panne", nullptr) == 1, "l'alerte que personne n'avait reçue part, une fois");

	debut("300 bases en même temps, trois programmes, trois tours chacun");
	char autre[512];
	snprintf(autre, sizeof autre, "%s%sapplication_name=beaucoup", url, strchr(url, '?') ? "&" : "?");
	place(false);
	trois_programmes(autre, BEAUCOUP, false);
	printf("       (%d messages pour %d alertes refusées neuf fois)\n", nombre(&W), BEAUCOUP + 2);
	verifier(nombre(&W) == 8 && portent(&W, "autres alertes", nullptr) == 1 && portent(&W, "disque presque plein", nullptr) == 1 &&
			 portent(&W, "enregistrements manque", nullptr) == 1 && portent(&W, "muette", nullptr) == 5,
		 "les 2 de la machine, 5 bases, et un seul message pour toutes les autres");
	place(true);
	trois_programmes(autre, BEAUCOUP, false);
	(void)tour();
	(void)tour();
	verifier(compte("alerts") == BEAUCOUP + 2 && compte("alerts WHERE notified_at IS NULL") == 0 &&
			 nombre(&W) == 8 + portent(&W, "inscrit de nouveau", nullptr),
		 "la base accepte de nouveau : toutes inscrites, aucune alerte envoyée de plus");
	sleep(4 * GROUPE_MS / 1000);
	trois_programmes(autre, BEAUCOUP, true);
	(void)tour();
	(void)tour();
	(void)tour();
	verifier(compte("alerts WHERE resolved_at IS NULL OR resolve_notified_at IS NULL") == 0, "toutes résolues");
	verifier(nombre(&W) == 16 && portent(&W, "inscrit de nouveau", nullptr) == 1 && portent(&W, "résolu — base", nullptr) == 5 &&
			 portent(&W, "résolu — disque presque plein", nullptr) == 1,
		 "une fin par alerte détaillée, une pour le message groupé : 16 messages en tout");

	(void)unlink(mh_alertes_directes_registre(url));
	(void)unlink(mh_alertes_directes_registre(autre));
	commande("DROP FUNCTION plein CASCADE");
	mh_alertes_refus = nullptr;
	free(cfg.database_url);
	cfg.database_url = nullptr;
	cfg.telegram_token = telegram_jeton;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	setenv("ALERT_WEBHOOK_PRIVE", "1", 1);
	if (argc == 6 && !strcmp(argv[1], "--programme"))
		return autre_programme(argv[2], argv[3], atoi(argv[4]), !strcmp(argv[5], "fin"));
	mh_log_off();
	char pem[] = "/tmp/essai-canaux-XXXXXX";
	SSL_CTX *c = certificat(pem);
	setenv("SSL_CERT_FILE", pem, 1);
	setenv("ALERT_WEBHOOK_PRIVE", "1", 1);
	demarrer(&W, nullptr);
	demarrer(&T, c);
	const char *url = getenv("MH_PUB_DB_URL");
	db = mh_db_connect_single(url ? url : "");
	assert(db);
	tables();
	char w[64];
	snprintf(w, sizeof w, "http://127.0.0.1:%u/reseau", W.port);
	cfg.webhook_url = strdup(w);
	cfg.telegram_token = strdup("jeton-d-essai");
	cfg.telegram_chat_id = strdup("42");

	en_panne(&W, &T, "webhook en panne");
	en_panne(&T, &W, "Telegram en panne");
	muet();
	longue_panne();
	relevee();
	acquittee_puis_relevee();
	baissee();
	resolue();
	refusee();
	base_coupee();
	proprietaires();
	boucle(url);
	refusees_par_la_base(url ? url : "");

	mh_deliv_reset();
	mh_db_close_single(db);
	free(cfg.webhook_url);
	free(cfg.telegram_token);
	free(cfg.telegram_chat_id);
	arreter(&W);
	arreter(&T);
	unlink(pem);
	printf("test_alertes_canaux : %d vérifications, %d échec(s)\n", essais, echecs);
	return echecs ? 1 : 0;
}
