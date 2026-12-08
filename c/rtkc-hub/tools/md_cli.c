/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Outil de comparaison du rendu Markdown (src/markdown.c) avec l'oracle Rust (oracle-markdown/) :
 * même protocole que hub-markdown-oracle.
 *
 *   md-cli render < doc.md        → HTML sur la sortie standard
 *   md-cli batch ENTRÉE SORTIE    → lot : documents précédés de leur longueur (u32 petit-boutiste),
 *                                   HTML de chacun sous la même forme
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "markdown.h"

#include "mh_common.h"

static char *slurp(FILE *f, size_t *len)
{
	mh_buf b;
	mh_buf_init(&b, (size_t)1 << 30);
	char tmp[65536];
	size_t n;
	while ((n = fread(tmp, 1, sizeof tmp, f)) > 0)
		mh_buf_put(&b, tmp, n);
	if (ferror(f) || mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return nullptr;
	}
	if (!b.data) {
		*len = 0;
		mh_buf_free(&b);
		return calloc(1, 1);
	}
	char *d = mh_buf_steal(&b, len);
	mh_buf_free(&b);
	return d;
}

static int render(void)
{
	size_t n;
	char *d = slurp(stdin, &n);
	if (!d)
		return 1;
	mh_buf out;
	mh_buf_init(&out, (size_t)1 << 30);
	int rc = mh_markdown_html(d, n, &out);
	if (rc == 0 && out.len)
		rc = fwrite(out.data, 1, out.len, stdout) == out.len ? 0 : -1;
	mh_buf_free(&out);
	free(d);
	return rc == 0 ? 0 : 1;
}

static int batch(const char *in, const char *outp)
{
	FILE *f = fopen(in, "rb");
	if (!f)
		return 1;
	size_t n;
	char *d = slurp(f, &n);
	fclose(f);
	if (!d)
		return 1;
	FILE *o = fopen(outp, "wb");
	if (!o) {
		free(d);
		return 1;
	}
	int rc = 0;
	size_t i = 0;
	mh_buf out;
	mh_buf_init(&out, (size_t)1 << 30);
	while (rc == 0 && i + 4 <= n) {
		const unsigned char *u = (const unsigned char *)d + i;
		size_t len = (size_t)u[0] | (size_t)u[1] << 8 | (size_t)u[2] << 16 | (size_t)u[3] << 24;
		i += 4;
		if (len > n - i) {
			rc = 1;
			break;
		}
		mh_buf_reset(&out);
		if (mh_markdown_html(d + i, len, &out) != 0) {
			rc = 1;
			break;
		}
		i += len;
		unsigned char hd[4] = {(unsigned char)out.len, (unsigned char)(out.len >> 8),
				       (unsigned char)(out.len >> 16), (unsigned char)(out.len >> 24)};
		if (fwrite(hd, 1, 4, o) != 4 || (out.len && fwrite(out.data, 1, out.len, o) != out.len))
			rc = 1;
	}
	mh_buf_free(&out);
	if (fclose(o) != 0)
		rc = 1;
	free(d);
	return rc;
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "render"))
		return render();
	if (argc == 4 && !strcmp(argv[1], "batch"))
		return batch(argv[2], argv[3]);
	fprintf(stderr, "usage : md-cli render | batch ENTRÉE SORTIE\n");
	return 2;
}
