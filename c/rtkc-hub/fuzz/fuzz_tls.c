/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing de l'AC du hub (src/tls.c, src/pem.c) : le premier octet choisit la cible, le reste est
 * l'entrée. PEM (pem::parse), base64 STANDARD, clé privée (KeyPair::from_pem), empreinte ; puis
 * tls::ensure sur un vrai dossier (sous TMPDIR) dont un fichier est remplacé par l'entrée :
 * ca-bundle.json, server-bundle.json (AC valide créée une fois), ca.pem (public_info), ou les
 * adresses demandées (une par ligne).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "buf.h"
#include "log.h"
#include "pem.h"
#include "tls.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static char dir[512], bundle[600];
static char *ca_bundle; /* lot de l'AC valide, recopié avant chaque essai */

static void put(const char *f, const void *d, size_t n)
{
	char p[1024];
	snprintf(p, sizeof p, "%s/%s", dir, f);
	FILE *fp = fopen(p, "wb");
	if (!fp)
		abort();
	if (n)
		fwrite(d, 1, n, fp);
	fclose(fp);
}

static void rm(const char *f)
{
	char p[1024];
	snprintf(p, sizeof p, "%s/%s", dir, f);
	unlink(p);
}

static void cleanup(void)
{
	static const char *const fs[] = {"ca-bundle.json", "server-bundle.json", "ca.pem", "ca-bundle.tmp",
					 "server-bundle.tmp", "ca.tmp"};
	for (size_t i = 0; i < sizeof fs / sizeof *fs; i++)
		rm(fs[i]);
	rmdir(dir);
}

static void init(void)
{
	if (dir[0])
		return;
	atexit(cleanup);
	mh_log_off();
	const char *t = getenv("TMPDIR");
	snprintf(dir, sizeof dir, "%s/fuzz-tls-%ld", t && *t ? t : "/tmp", (long)getpid());
	char *sans[] = {"127.0.0.1"};
	mh_tls_material m;
	mh_buf err;
	mh_buf_init(&err, 0);
	if (mh_tls_ensure(dir, sans, 1, &m, &err, nullptr) != 0)
		abort();
	mh_tls_material_free(&m);
	mh_buf_free(&err);
	snprintf(bundle, sizeof bundle, "%s/ca-bundle.json", dir);
	FILE *fp = fopen(bundle, "rb");
	if (!fp)
		abort();
	mh_buf b;
	mh_buf_init(&b, 0);
	char tmp[4096];
	size_t k;
	while ((k = fread(tmp, 1, sizeof tmp, fp)) > 0)
		mh_buf_put(&b, tmp, k);
	fclose(fp);
	size_t l;
	ca_bundle = mh_buf_steal(&b, &l);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	init();
	if (size == 0)
		return 0;
	const char *in = (const char *)data + 1;
	size_t n = size - 1;
	mh_buf out, err;
	mh_buf_init(&out, 0);
	mh_buf_init(&err, 0);
	switch (data[0] % 8) {
	case 0: {
		mh_pem p;
		if (mh_pem_parse(in, n, &p, &err) == 0) {
			mh_buf e2;
			mh_buf_init(&e2, 0);
			mh_pem_encode(p.tag, p.der, p.len, &out);
			/* écrit puis relu : même contenu */
			mh_pem q;
			if (strlen(p.tag) == strcspn(p.tag, "\r\n") && mh_pem_parse(out.data, out.len, &q, &e2) == 0) {
				if (q.len != p.len || memcmp(q.der, p.der, p.len))
					abort();
				mh_pem_free(&q);
			}
			mh_buf_free(&e2);
			mh_pem_free(&p);
		}
		break;
	}
	case 1:
		(void)mh_b64_std_decode_ex((const unsigned char *)in, n, &out, &err);
		break;
	case 2:
		(void)mh_tls_key_check(in, n, &out, &err);
		break;
	case 3: {
		char fp[100];
		(void)mh_pem_fingerprint(in, n, fp);
		break;
	}
	case 4:
	case 5: {
		/* ca-bundle.json (4) ou server-bundle.json (5) remplacé */
		put("ca-bundle.json", data[0] % 8 == 4 ? in : ca_bundle, data[0] % 8 == 4 ? n : strlen(ca_bundle));
		if (data[0] % 8 == 5)
			put("server-bundle.json", in, n);
		char *sans[] = {"127.0.0.1"};
		mh_tls_material m;
		if (mh_tls_ensure(dir, sans, 1, &m, &err, nullptr) == 0)
			mh_tls_material_free(&m);
		break;
	}
	case 6: {
		put("ca.pem", in, n);
		char *ca;
		size_t cal;
		char fp[100];
		bool has;
		mh_tls_meta m;
		if (mh_tls_public(dir, &ca, &cal, fp, &has, &m)) {
			free(ca);
			mh_tls_meta_free(&m);
		}
		break;
	}
	default: {
		/* adresses demandées, une par ligne (sans \0) */
		char *copy = malloc(n + 1);
		char *sans[16];
		size_t ns = 0;
		if (!copy)
			abort();
		memcpy(copy, in, n);
		copy[n] = 0;
		for (char *s = copy; ns < 16 && s;) {
			char *e = strchr(s, '\n');
			if (e)
				*e = 0;
			sans[ns++] = s;
			s = e ? e + 1 : nullptr;
		}
		put("ca-bundle.json", ca_bundle, strlen(ca_bundle));
		rm("server-bundle.json");
		mh_tls_material m;
		if (mh_tls_ensure(dir, sans, ns, &m, &err, nullptr) == 0)
			mh_tls_material_free(&m);
		put("ca.pem", "", 0);
		free(copy);
		break;
	}
	}
	mh_buf_free(&out);
	mh_buf_free(&err);
	return 0;
}
