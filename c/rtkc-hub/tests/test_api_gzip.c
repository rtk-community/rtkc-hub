/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Compression gzip des réponses JSON de l'API (src/api_gzip.c) : type reconnu, aller-retour exact
 * (décompressé par zlib, pas par le code essayé), et chaque condition qui doit laisser la réponse
 * telle quelle (client sans gzip ou qui le refuse, autre chemin, autre statut, autre type, petit
 * corps, fichier prêté, déjà compressée).
 *
 *   build/test-api-gzip-san
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zlib.h>

#include "api_gzip.h"
#include "http.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool json_de(const char *h)
{
	return mh_api_gzip_json(h, strlen(h));
}

static void types(void)
{
	CHECK(json_de("content-type: application/json\r\n"));
	CHECK(json_de("x-a: b\r\nContent-Type:application/json; charset=utf-8\r\nx-c: d\r\n"));
	CHECK(json_de("CONTENT-TYPE: APPLICATION/JSON \r\n"));
	CHECK(!json_de("content-type: application/jsonx\r\n"));
	CHECK(!json_de("content-type: application/json-seq\r\n"));
	CHECK(!json_de("content-type: text/csv\r\n"));
	CHECK(!json_de("x-content-type: application/json\r\n"));
	CHECK(!json_de("content-type: application/js"));
	CHECK(!json_de(""));
	CHECK(!mh_api_gzip_json(nullptr, 0));
}

/* Décompression par zlib seul : rend le texte (à libérer) et sa longueur. */
static char *gunzip(const char *d, size_t n, size_t *len)
{
	size_t cap = 1 << 20;
	char *o = malloc(cap);
	if (!o)
		return nullptr;
	z_stream z = {0};
	if (inflateInit2(&z, 15 + 16) != Z_OK) {
		free(o);
		return nullptr;
	}
	z.next_in = (Bytef *)(uintptr_t)d;
	z.avail_in = (uInt)n;
	z.next_out = (Bytef *)o;
	z.avail_out = (uInt)cap;
	int rc = inflate(&z, Z_FINISH);
	*len = z.total_out;
	inflateEnd(&z);
	if (rc != Z_STREAM_END) {
		free(o);
		return nullptr;
	}
	return o;
}

static void corps_json(mh_buf *b, int n)
{
	mh_buf_puts(b, "{\"items\":[");
	for (int i = 0; i < n; i++)
		mh_buf_putf(b, "%s{\"mountpoint\":\"BASE%04d\",\"identifier\":\"Lieu %d\",\"lat\":%d.125}", i ? "," : "", i, i,
			    i % 90);
	mh_buf_puts(b, "]}");
}

static void aller_retour(void)
{
	mh_buf in, out;
	mh_buf_init(&in, 0);
	mh_buf_init(&out, 0);
	corps_json(&in, 3000);
	CHECK(mh_api_gzip_compresser(in.data, in.len, &out));
	CHECK(out.len > 18 && out.len * 4 < in.len && (unsigned char)out.data[0] == 0x1f && (unsigned char)out.data[1] == 0x8b);
	size_t n = 0;
	char *d = gunzip(out.data, out.len, &n);
	CHECK(d && n == in.len && !memcmp(d, in.data, n));
	free(d);
	/* Données incompressibles : la version compressée n'est pas plus petite, rien n'est rendu. */
	mh_buf_reset(&in);
	unsigned x = 12345;
	for (int i = 0; i < 4096; i++) {
		x = x * 1103515245u + 12345u;
		mh_buf_putc(&in, (char)(x >> 16));
	}
	CHECK(!mh_api_gzip_compresser(in.data, in.len, &out) && out.len == 0);
	CHECK(!mh_api_gzip_compresser("", 0, &out));
	mh_buf_free(&in);
	mh_buf_free(&out);
}

/* Réponse faite par un gestionnaire, puis passée par mh_api_gzip. */
typedef struct {
	const char *requete;
	int statut;
	const char *type;
	int lignes;     /* taille du corps JSON */
	bool prete;     /* corps prêté (fichier servi) */
	bool deja;      /* déjà « content-encoding » */
	bool compresse; /* attendu */
} cas;

static void un_cas(const cas *k)
{
	mh_http_head h;
	char req[512];
	snprintf(req, sizeof req, "%s\r\n\r\n", k->requete);
	CHECK(mh_http_parse_head(req, strlen(req), &h) > 0);
	mh_ctx c = {0};
	c.req = &h;
	mh_buf_init(&c.resp.headers, 0);
	mh_buf_init(&c.resp.body, 0);
	c.resp.status = k->statut;
	if (k->type)
		mh_resp_header(&c.resp, "content-type", k->type);
	if (k->deja)
		mh_resp_header(&c.resp, "content-encoding", "br");
	corps_json(&c.resp.body, k->lignes);
	static const char pret[] = "{\"pret\":true}";
	if (k->prete) {
		c.resp.body_ref = pret;
		c.resp.body_ref_len = sizeof pret - 1;
	}
	mh_buf avant;
	mh_buf_init(&avant, 0);
	mh_buf_put(&avant, c.resp.body.data, c.resp.body.len);
	mh_api_gzip(&c);
	const char *e = c.resp.headers.data ? c.resp.headers.data : "";
	bool gz = strstr(e, "content-encoding: gzip\r\n") != nullptr;
	CHECK(gz == k->compresse);
	if (gz) {
		CHECK(strstr(e, "vary: accept-encoding\r\n") != nullptr);
		size_t n = 0;
		char *d = gunzip(c.resp.body.data, c.resp.body.len, &n);
		CHECK(d && n == avant.len && !memcmp(d, avant.data, n));
		free(d);
	} else {
		CHECK(c.resp.body.len == avant.len && !memcmp(c.resp.body.data, avant.data, avant.len));
		CHECK(!strstr(e, "vary:"));
	}
	if (!gz && k->compresse)
		fprintf(stderr, "  cas : %s\n", k->requete);
	mh_buf_free(&avant);
	mh_buf_free(&c.resp.headers);
	mh_buf_free(&c.resp.body);
}

static void conditions(void)
{
	static const cas l[] = {
		{"GET /api/v1/bases?limit=2000 HTTP/1.1\r\nAccept-Encoding: gzip, deflate, br", 200, "application/json", 400, false, false, true},
		{"GET /api/v1/bases HTTP/1.1\r\naccept-encoding: GZIP;q=0.5", 200, "application/json; charset=utf-8", 400, false, false, true},
		{"GET http://hub.example/api/v1/bases HTTP/1.1\r\nAccept-Encoding: gzip", 200, "application/json", 400, false, false, true},
		{"GET /api/v1/bases HTTP/1.1", 200, "application/json", 400, false, false, false},
		{"GET /api/v1/bases HTTP/1.1\r\nAccept-Encoding: identity", 200, "application/json", 400, false, false, false},
		{"GET /api/v1/bases HTTP/1.1\r\nAccept-Encoding: gzip;q=0", 200, "application/json", 400, false, false, false},
		{"GET /api/v1/bases HTTP/1.1\r\nAccept-Encoding: br", 200, "application/json", 400, false, false, false},
		{"GET /vigie/donnees.json HTTP/1.1\r\nAccept-Encoding: gzip", 200, "application/json", 400, false, false, false},
		{"GET /apix/v1 HTTP/1.1\r\nAccept-Encoding: gzip", 200, "application/json", 400, false, false, false},
		{"GET /api/v1/bases HTTP/1.1\r\nAccept-Encoding: gzip", 404, "application/json", 400, false, false, false},
		{"GET /api/v1/bases HTTP/1.1\r\nAccept-Encoding: gzip", 206, "application/json", 400, false, false, false},
		{"GET /api/v1/stats/export.csv HTTP/1.1\r\nAccept-Encoding: gzip", 200, "text/csv", 400, false, false, false},
		{"GET /api/v1/bases HTTP/1.1\r\nAccept-Encoding: gzip", 200, nullptr, 400, false, false, false},
		{"GET /api/v1/me HTTP/1.1\r\nAccept-Encoding: gzip", 200, "application/json", 3, false, false, false},
		{"GET /api/v1/bases HTTP/1.1\r\nAccept-Encoding: gzip", 200, "application/json", 400, true, false, false},
		{"GET /api/v1/bases HTTP/1.1\r\nAccept-Encoding: gzip", 200, "application/json", 400, false, true, false},
	};
	for (size_t i = 0; i < sizeof l / sizeof l[0]; i++)
		un_cas(&l[i]);
}

int main(void)
{
	types();
	aller_retour();
	conditions();
	printf("test_api_gzip : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
