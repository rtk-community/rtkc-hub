/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Empreinte de la flotte C. Exécutable dédié, sans instrumentation. Les deux
 * extrémités de chaque liaison sont comptées dans le même pic de mémoire. */
#include <arpa/inet.h>
#include <errno.h>
#include <jansson.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#include "gnss_sim_net.h"
#include "sim_flotte_int.h"

typedef struct {
	int fd;
	pthread_t fil;
} client;

typedef struct {
	int ecoute;
	atomic_bool fin;
	size_t n, capacite;
	client *clients;
	int erreur;
} serveur;

static void *servir(void *arg)
{
	client *c = arg;
	(void)mh_sim_factice_session(c->fd, 1000);
	return nullptr;
}

static void *accepter(void *arg)
{
	serveur *s = arg;
	while (!s->fin && s->n < s->capacite) {
		struct pollfd p = {.fd = s->ecoute, .events = POLLIN};
		int pret = poll(&p, 1, 100);
		if (pret == 0 || (pret < 0 && errno == EINTR))
			continue;
		if (pret < 0 || !(p.revents & POLLIN)) {
			s->erreur = 1;
			break;
		}
		int fd = accept(s->ecoute, nullptr, nullptr);
		if (fd < 0) {
			if (errno == EINTR)
				continue;
			s->erreur = 1;
			break;
		}
		client *c = &s->clients[s->n];
		c->fd = fd;
		s->erreur = pthread_create(&c->fil, nullptr, servir, c);
		if (s->erreur) {
			close(fd);
			break;
		}
		s->n++;
	}
	return nullptr;
}

static int configuration(uint16_t port, int n)
{
	FILE *f = fopen("flotte.toml", "wx");
	if (!f)
		return -1;
	int rc = fprintf(f,
			 "[caster]\nhote = \"127.0.0.1\"\nport = %u\n"
			 "[flotte]\ngraine = 9\nechelle_temps = 10\nduree_max_s = 60\nconnexions_par_s = 2000\n"
			 "[garde]\nactif = false\n"
			 "[[groupe]]\nscenario = \"tracteur\"\nnombre = %d\ncentre = [44.0, 4.9]\n"
			 "rayon_km = 30\nmontage = \"NEAR\"\n"
			 "[[groupe]]\nscenario = \"voiture\"\nnombre = %d\ncentre = [43.95, 4.8]\n"
			 "rayon_km = 30\nmontage = \"VBS\"\n"
			 "[[groupe]]\nscenario = \"geometre\"\nnombre = %d\ncentre = [43.95, 4.8]\n"
			 "rayon_km = 20\nmontage = \"NEAR\"\n",
			 (unsigned)port, n / 2, n / 4, n / 4);
	return fclose(f) || rc < 0 ? -1 : 0;
}

static int verifier(int n)
{
	json_t *r = json_load_file("mesure.json", JSON_REJECT_DUPLICATES, nullptr);
	json_int_t demandes, connectes, pic, trames;
	double kio;
	if (!r || json_unpack(r, "{s:{s:I,s:I,s:{s:I}},s:I,s:{s:F}}", "global", "rovers", &demandes,
			     "connectes", &connectes, "premier_rtcm_ms", "n", &trames, "connectes_max", &pic,
			     "simulateur", "kio_par_rover", &kio)) {
		fprintf(stderr, "Mesure incomplète.\n");
		json_decref(r);
		return 1;
	}
	json_decref(r);
	printf("%d rovers, demandes %" JSON_INTEGER_FORMAT ", connectés %" JSON_INTEGER_FORMAT
	       ", pic %" JSON_INTEGER_FORMAT ", première trame %" JSON_INTEGER_FORMAT ", %.6f Kio/rover\n",
	       n, demandes, connectes, pic, trames, kio);
	return !(demandes == n && connectes == n && pic >= n * 9 / 10 && trames >= n * 9 / 10 &&
		 isfinite(kio) && kio >= 0.0 && kio < 64.0);
}

static int mesurer(int fd, mh_buf *err)
{
	int n = 1000;
	fl_rapport rapport = {0};
	if (fl_verifier_descripteurs(2 * (uint64_t)n + 200, &rapport, err)) {
		if (!rapport.d_besoin || rapport.d_souple >= rapport.d_besoin)
			return 1;
		n = 400;
		mh_buf_reset(err);
		fprintf(stderr, "Limite de descripteurs basse, repli à %d rovers.\n", n);
		if (fl_verifier_descripteurs(2 * (uint64_t)n + 200, &rapport, err))
			return 1;
	}
	printf("Essai de %d rovers sur la boucle locale, caster factice inclus.\n", n);
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t taille = sizeof a;
	if (bind(fd, (struct sockaddr *)&a, sizeof a) || listen(fd, 1024) ||
	    getsockname(fd, (struct sockaddr *)&a, &taille) || configuration(ntohs(a.sin_port), n))
		return 1;
	serveur s = {.ecoute = fd, .capacite = (size_t)n};
	s.clients = calloc(s.capacite, sizeof *s.clients);
	pthread_t fil;
	if (!s.clients || pthread_create(&fil, nullptr, accepter, &s)) {
		free(s.clients);
		return 1;
	}
	int code = 1;
	char *args[] = {"flotte.toml", "--rapport", "mesure"};
	int rc = mh_sim_flotte(3, args, &code, err);
	s.fin = true;
	pthread_join(fil, nullptr);
	for (size_t i = 0; i < s.n; i++)
		shutdown(s.clients[i].fd, SHUT_RDWR);
	for (size_t i = 0; i < s.n; i++) {
		pthread_join(s.clients[i].fil, nullptr);
		close(s.clients[i].fd);
	}
	free(s.clients);
	if (s.erreur)
		fprintf(stderr, "Arrêt du caster factice, erreur %d.\n", s.erreur);
	return rc || code || s.erreur || verifier(n);
}

int main(void)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		return 1;
	mh_buf err;
	mh_buf_init(&err, 0);
	int rc = mesurer(fd, &err);
	if (rc && err.len)
		fprintf(stderr, "%s\n", err.data);
	mh_buf_free(&err);
	close(fd);
	return rc;
}
