/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <stddef.h>

#define MH_ESSAI_SESSIONS
static size_t comparaisons;
#include "../src/poller.c"

int main(void)
{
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
