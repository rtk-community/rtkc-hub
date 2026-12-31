/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "engine.h"

static const char TABLE[] = "STR;TEST;x;RTCM 3 SSR\r\nENDSOURCETABLE\r\n";

static void longueur(const char *statut, size_t annonce, bool eof, int attendu)
{
	char rep[256];
	int hn = snprintf(rep, sizeof rep, "%s 200 OK\r\nContent-Type: gnss/sourcetable\r\n"
					   "Content-Length: %zu\r\n\r\n", statut, annonce);
	assert(hn > 0 && (size_t)hn < sizeof rep);
	mh_srctab_head h = {.status = -1};
	mh_srctab_body s = {.stage = 1};
	mh_buf body, err;
	mh_buf_init(&body, 0);
	mh_buf_init(&err, 0);
	size_t used;
	assert(mh_srctab_head_parse(rep, (size_t)hn, false, &h, &used, &err) == 1);
	assert(used == (size_t)hn && h.status == 200 && h.has_length && h.content_length == annonce);

	size_t n = sizeof TABLE - 1;
	size_t debut = annonce <= 1 ? 0 : 1;
	if (debut) {
		assert(mh_srctab_body_step(TABLE, debut, false, &h, &s, &body, &used, &err) == 0);
		assert(used == debut);
	}
	assert(mh_srctab_body_step(TABLE + debut, n - debut, eof, &h, &s, &body, &used, &err) == attendu);
	size_t total = annonce < n ? annonce : n;
	assert(used == total - debut && body.len == total);
	assert(!total || memcmp(body.data, TABLE, total) == 0);
	if (attendu == -1)
		assert(err.data && strstr(err.data, "sourcetable tronquée"));
	else
		assert(err.len == 0);
	mh_buf_free(&body);
	mh_buf_free(&err);
}

static void longueur_sans_corps(void)
{
	const char REP[] = "HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\n";
	mh_srctab_head h = {.status = -1};
	mh_buf body, err;
	mh_buf_init(&body, 0);
	mh_buf_init(&err, 0);
	size_t used;
	assert(mh_srctab_head_parse(REP, sizeof REP - 1, true, &h, &used, &err) == 1);
	assert(mh_srctab_body_parse("", 0, true, &h, &body, &err) == -1);
	assert(body.len == 0);
	assert(err.data && strstr(err.data, "0 octets reçus sur 1"));
	mh_buf_free(&body);
	mh_buf_free(&err);
}

static void sans_longueur(const char *statut)
{
	char rep[64];
	int hn = snprintf(rep, sizeof rep, "%s 200 OK\r\n\r\n", statut);
	assert(hn > 0 && (size_t)hn < sizeof rep);
	mh_srctab_head h = {.status = -1};
	mh_buf body, err;
	mh_buf_init(&body, 0);
	mh_buf_init(&err, 0);
	size_t used;
	assert(mh_srctab_head_parse(rep, (size_t)hn, false, &h, &used, &err) == 1);
	assert(!h.has_length && h.status == 200);
	assert(mh_srctab_body_parse(TABLE, sizeof TABLE - 1, false, &h, &body, &err) == 1);
	assert(body.data && strstr(body.data, "ENDSOURCETABLE") && err.len == 0);
	mh_buf_free(&body);
	mh_buf_free(&err);
}

int main(void)
{
	size_t n = sizeof TABLE - 1;
	longueur("HTTP/1.1", n + 1, true, -1);
	longueur("HTTP/1.1", n + 1, false, 0);
	longueur("HTTP/1.1", n, true, 1);
	longueur("HTTP/1.1", n, false, 1);
	longueur("HTTP/1.1", n - 1, false, 1);
	longueur("HTTP/1.1", 0, false, 1);
	longueur_sans_corps();
	longueur("HTTP/1.0", n + 1, true, 1);
	longueur("SOURCETABLE", n + 1, true, 1);
	sans_longueur("SOURCETABLE");
	sans_longueur("HTTP/1.1");
	puts("11 scénarios de lecture de sourcetable vérifiés");
	return 0;
}
