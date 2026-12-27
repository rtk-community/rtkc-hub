/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <stddef.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <unistd.h>

#define MH_ESSAI_SESSIONS
static size_t comparaisons, acces_prev;
size_t comparaisons_tri;
#include "../src/poller.c"

typedef struct {
	int fd;
	size_t taille;
	const char *texte;
} reponse;

/* La réponse reste petite en mémoire côté serveur. Les espaces sont du JSON valide. */
static void *servir(void *arg)
{
	const reponse *rep = arg;
	int fd = accept(rep->fd, nullptr, nullptr);
	assert(fd >= 0);
	char b[32768] = {0};
	size_t n = 0;
	while (!strstr(b, "\r\n\r\n")) {
		ssize_t lu = recv(fd, b + n, sizeof b - n - 1, 0);
		assert(lu > 0);
		n += (size_t)lu;
	}
	assert(!strncmp(b, "GET /adm/api/v1/net?", strlen("GET /adm/api/v1/net?")));
	assert(dprintf(fd, "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
		       rep->taille, rep->texte) > 0);
	memset(b, ' ', sizeof b);
	for (n = strlen(rep->texte); n < rep->taille;) {
		size_t reste = rep->taille - n;
		ssize_t k = send(fd, b, reste < sizeof b ? reste : sizeof b, MSG_NOSIGNAL);
		if (k <= 0)
			break;
		n += (size_t)k;
	}
	close(fd);
	return nullptr;
}

static int relever(size_t taille, const char *texte, bool sessions)
{
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	socklen_t len = sizeof a;
	assert(fd >= 0 && !bind(fd, (struct sockaddr *)&a, len) && !listen(fd, 1));
	assert(!getsockname(fd, (struct sockaddr *)&a, &len));
	mh_config cfg = {.caster_host = "127.0.0.1", .caster_adm_port = ntohs(a.sin_port), .mapi_user = "", .mapi_password = ""};
	reponse rep = {fd, taille, texte};
	pthread_t fil;
	assert(!pthread_create(&fil, nullptr, servir, &rep));
	mh_cnet net;
	char err[256];
	int rc;
	if (sessions) {
		rc = mh_mapi_net(&cfg, &net, err, sizeof err);
		mh_cnet_free(&net);
	} else {
		int statut;
		rc = mh_httpc("127.0.0.1", cfg.caster_adm_port, false, "/adm/api/v1/net?", "", 0, &statut, nullptr);
	}
	assert(!pthread_join(fil, nullptr));
	close(fd);
	return rc;
}

/* Les compteurs de travail évitent les seuils de temps dépendants de la machine. */
static bool tri_stable(void)
{
	enum { N = 4096 };
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_buf_putc(&b, '{');
	for (int i = 0; i < N; i++)
		mh_buf_putf(&b, "%s\"k%d\":{\"type\":\"client\",\"id\":%d,\"received_bytes\":%d}",
			    i ? "," : "", i, (N - 1 - i) / 2, i);
	mh_buf_putc(&b, '}');
	mh_cnet net;
	comparaisons_tri = 0;
	assert(!mh_buf_failed(&b) && !mh_cnet_parse(b.data, b.len, &net) && net.n == N);
	mh_buf_free(&b);
	for (int i = 0; i < N; i++) {
		assert(net.v[i].id == i / 2);
		assert(net.v[i].received_bytes == N - 2 - 2 * (i / 2) + i % 2);
	}
	assert(last_of(&net, 0) == 1 && net.v[1].received_bytes == N - 1);
	mh_cnet_free(&net);
	fprintf(stderr, "Tri de %d sessions en ordre inverse, %zu comparaisons\n", N, comparaisons_tri);
	return comparaisons_tri && comparaisons_tri <= 32 * N;
}

/* 131 072 sessions sont lues, une de plus est refusée. Seules les virgules entre sessions comptent,
 * pas celles d'une session ni d'un texte. */
static void sessions_bornees(void)
{
	enum { MAX = 131072 };
	mh_buf b;
	mh_buf_init(&b, 0);
	for (int n = MAX; n <= MAX + 1; n++) {
		mh_buf_reset(&b);
		mh_buf_putc(&b, '{');
		for (int i = 0; i < n; i++)
			mh_buf_putf(&b, "%s\"%d,\\\",]\":{\"type\":\"},{\",\"id\":%d,\"autres\":[1,[2,3]]}", i ? "," : "", i, i);
		mh_buf_putc(&b, '}');
		mh_cnet net;
		assert(!mh_buf_failed(&b));
		int rc = mh_cnet_parse(b.data, b.len, &net);
		assert(n == MAX ? !rc && net.n == MAX && net.v[MAX - 1].id == MAX - 1 : rc != 0 && !net.n);
		mh_cnet_free(&net);
	}
	assert(relever(b.len, b.data, true) != 0);
	mh_buf_free(&b);
}

static bool compteurs(void)
{
	enum { N = 4096 };
	mh_poller p = {0};
	acces_prev = 0;
	for (int i = N - 1; i >= 0; i--)
		assert(!prev_set(&p, i, i, -i));
	size_t ajout = acces_prev;
	acces_prev = 0;
	for (int i = 0; i < N; i++) {
		mh_prev_bytes *e = prev_get(&p, i);
		assert(e && e->rx == i && e->tx == -i);
		assert(!prev_set(&p, i, i + 1, i + 2));
	}
	size_t lecture = acces_prev;
	assert(p.nprev == N);
	acces_prev = 0;
	for (int i = 0; i < N; i += 2)
		prev_remove(&p, i);
	size_t retrait = acces_prev;
	assert(p.nprev == N / 2);
	for (int i = 0; i < N; i++) {
		mh_prev_bytes *e = prev_get(&p, i);
		if (i % 2)
			assert(e && e->rx == i + 1 && e->tx == i + 2);
		else
			assert(!e);
	}
	for (int i = 0; i < N; i++)
		prev_remove(&p, i);
	assert(!p.nprev && !prev_get(&p, 0));
	assert(!prev_set(&p, INT64_MIN, 1, 2) && !prev_set(&p, INT64_MAX, 3, 4));
	assert(!prev_set(&p, INT64_MIN, 5, 6) && p.nprev == 2);
	prev_remove(&p, INT64_MAX);
	assert(prev_get(&p, INT64_MIN)->tx == 6 && !prev_get(&p, INT64_MAX));
	free(p.prev);
	fprintf(stderr, "Compteurs pour %d sessions, ajouts %zu, lectures et mises à jour %zu, retraits %zu\n",
		N, ajout, lecture, retrait);
	return ajout && lecture && retrait && ajout < 16 * N && lecture < 16 * N && retrait < 16 * N;
}

/* Forcer une suite de collisions qui traverse la fin de la table. */
static void collisions(void)
{
	mh_poller p = {0};
	assert(!prev_set(&p, 0, 0, 0));
	prev_remove(&p, 0);
	int64_t ids[12];
	size_t n = 0;
	for (int64_t id = 1; id < 10000 && n < 12; id++) {
		if (prev_depart(id, p.capprev - 1) == p.capprev - 1) {
			ids[n++] = id;
			assert(!prev_set(&p, id, id, -id));
		}
	}
	assert(n == 12);
	for (size_t i = 0; i < n; i += 2)
		prev_remove(&p, ids[i]);
	for (size_t i = 0; i < n; i++) {
		mh_prev_bytes *e = prev_get(&p, ids[i]);
		if (i % 2)
			assert(e && e->tx == -ids[i]);
		else
			assert(!e && !prev_set(&p, ids[i], 0, 0));
	}
	assert(p.nprev == n);
	free(p.prev);
}

int main(void)
{
	bool tri_ok = tri_stable();
	bool prev_ok = compteurs();
	assert(tri_ok && prev_ok);
	collisions();
	sessions_bornees();
	const size_t mio = 1024 * 1024;
	assert(relever(17 * mio, "{}", true) == 0);
	assert(relever(64 * mio, "{}", true) == 0);
	assert(relever(64 * mio + 1, "{}", true) != 0);
	assert(relever(8 * mio, "{}", false) == 0);
	assert(relever(8 * mio + 1, "{}", false) != 0);
	comparaisons = 0;
	static mh_cnet_session v[3000];
	mh_cnet net = {.v = v, .n = 3000};
	for (size_t i = 0; i < net.n; i++)
		v[i].id = (int64_t)(i / 2);
	for (int64_t i = 0; i < 1500; i++)
		assert(last_of(&net, i) == i * 2 + 1);
	assert(last_of(&net, -1) == -1 && last_of(&net, 1500) == -1);
	assert(comparaisons && comparaisons <= 12 * 1502);

	PGresult *r = PQmakeEmptyPGresult(nullptr, PGRES_TUPLES_OK);
	PGresAttDesc a = {.name = "mountpoint", .typid = 25, .typlen = -1};
	assert(r && PQsetResultAttrs(r, 1, &a));
	char nom[32];
	for (int i = 0; i < 2000; i++) {
		snprintf(nom, sizeof nom, "B%d", 1999 - i);
		assert(PQsetvalue(r, i, 0, nom, (int)strlen(nom)));
	}
	mh_ostr *index = index_bases(r);
	assert(index);
	for (int i = 0; i < 2001; i++) {
		snprintf(nom, sizeof nom, "B%d", i);
		mh_ostr mp = {nom, strlen(nom)};
		assert(base_connue(r, index, mp) == (i < 2000));
	}
	assert(!base_connue(r, index, (mh_ostr){"B1\0x", 4}));
	assert(base_connue(r, nullptr, (mh_ostr){"B1", 2}));
	free(index);
	PQclear(r);

	mh_muette m = {0};
	mh_muette_session sessions[] = {{.id = 7}, {.id = 2}, {.id = 7, .rx = 1}};
	size_t nc;
	assert(!mh_muette_tour(&m, sessions, 3, 10, 20, false, nullptr, 0, &nc));
	assert(!nc && m.ns == 2 && m.s[0].id == 7 && m.s[0].rx == 1);
	assert(!mh_muette_tour(&m, sessions + 1, 1, 30, 20, false, nullptr, 0, &nc));
	assert(!nc && m.ns == 1 && m.s[0].id == 2);
	mh_muette_free(&m);
	printf("3 000 sessions, %zu comparaisons, 2 000 noms et doublons vérifiés\n", comparaisons);
	return 0;
}
