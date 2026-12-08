/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du rendu Markdown (src/markdown.c), sous assainisseurs (make check). Les sorties
 * attendues sont celles de pulldown-cmark 0.12.2 (oracle-markdown/, `render`) ; l'équivalence
 * complète est prouvée par tools/compare_markdown.py (make compare-markdown).
 *
 *   test-markdown-san [DOSSIER_MANUEL]   (avec le dossier : le manuel réel se rend sans erreur)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "markdown.h"

#include "mh_common.h"

static int fails;

static void check(const char *md, const char *want)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	int rc = mh_markdown_html(md, strlen(md), &b);
	const char *got = b.data ? b.data : "";
	if (rc != 0 || strlen(want) != b.len || memcmp(got, want, b.len)) {
		fprintf(stderr, "ÉCHEC : %s\n  attendu : %s\n  obtenu  : %s\n", md, want, got);
		fails++;
	}
	mh_buf_free(&b);
}

static const char *const CASES[][2] = {
	{"# Titre *em* ##\n\nTexte **fort** et `code` <a@b.c> &eacute; \\* fin  \nligne",
	 "<h1>Titre <em>em</em></h1>\n<p>Texte <strong>fort</strong> et <code>code</code> <a "
	 "href=\"mailto:a@b.c\">a@b.c</a> é * fin<br />\nligne</p>\n"},
	{"- a\n- b\n\n  c\n1. x\n2) y",
	 "<ul>\n<li>\n<p>a</p>\n</li>\n<li>\n<p>b</p>\n<p>c</p>\n</li>\n</ul>\n<ol>\n<li>x</li>\n</ol>\n<ol "
	 "start=\"2\">\n<li>y</li>\n</ol>\n"},
	{"> cit\nparesseux\n\n    code\n\n```rust x\nfn\n```",
	 "<blockquote>\n<p>cit\nparesseux</p>\n</blockquote>\n<pre><code>code\n</code></pre>\n<pre><code "
	 "class=\"language-rust\">fn\n</code></pre>\n"},
	{"| a | :b: | c:|\n|:--|:-:|--:|\n| 1 | `\\|` |\n| x | y | z | w |",
	 "<table><thead><tr><th style=\"text-align: left\">a</th><th style=\"text-align: center\">:b:</th><th "
	 "style=\"text-align: right\">c:</th></tr></thead><tbody>\n<tr><td style=\"text-align: left\">1</td><td "
	 "style=\"text-align: center\"><code>|</code></td><td style=\"text-align: right\"></td></tr>\n<tr><td "
	 "style=\"text-align: left\">x</td><td style=\"text-align: center\">y</td><td style=\"text-align: "
	 "right\">z</td></tr>\n</tbody></table>\n"},
	{"[lien][ẞ] ![img *a*](/i \"t\") <span>h</span>\n\n[SS]: /u%20 'titre'",
	 "<p><a href=\"/u%20\" title=\"titre\">lien</a> <img src=\"/i\" alt=\"img a\" title=\"t\" /> "
	 "<span>h</span></p>\n"},
	{"<div>\n*x*\n</div>\n\n***\nSetext\n===", "<div>\n*x*\n</div>\n<hr />\n<h1>Setext</h1>\n"},
	{"*a **b** c* _x_ __y__ ***z***",
	 "<p><em>a <strong>b</strong> c</em> <em>x</em> <strong>y</strong> <em><strong>z</strong></em></p>\n"},
	{"\t- tab\r\n\r\n&#0; &#x1F600; &bogus;", "<pre><code>- tab\n</code></pre>\n<p>� 😀 &amp;bogus;</p>\n"},
	{"", ""},
};

static char *slurp(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return nullptr;
	mh_buf b;
	mh_buf_init(&b, 0);
	char tmp[65536];
	size_t k;
	while ((k = fread(tmp, 1, sizeof tmp, f)) > 0)
		mh_buf_put(&b, tmp, k);
	fclose(f);
	if (mh_buf_failed(&b) || !b.data) {
		mh_buf_free(&b);
		return nullptr;
	}
	char *d = mh_buf_steal(&b, n);
	mh_buf_free(&b);
	return d;
}

int main(int argc, char **argv)
{
	for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++)
		check(CASES[i][0], CASES[i][1]);

	/* Plafond de sortie atteint : -1, sans fuite. */
	mh_buf small;
	mh_buf_init(&small, 8);
	if (mh_markdown_html("# un titre assez long", 21, &small) != -1) {
		fprintf(stderr, "ÉCHEC : plafond de sortie ignoré\n");
		fails++;
	}
	mh_buf_free(&small);

	/* Entrée hors UTF-8 et octets nuls : rendu sûr. */
	static const char bad[] = "*\xff\xfe* `\x80` [\xc3](\xe2\x82) \0 <a\xf0>";
	mh_buf b;
	mh_buf_init(&b, 0);
	if (mh_markdown_html(bad, sizeof bad - 1, &b) != 0) {
		fprintf(stderr, "ÉCHEC : entrée invalide refusée\n");
		fails++;
	}
	mh_buf_free(&b);

	if (argc > 1) {
		static const char *const docs[] = {"fr/guide-proprietaire.md", "fr/manuel.md", "en/manual.md"};
		for (size_t i = 0; i < 3; i++) {
			char path[4096];
			snprintf(path, sizeof path, "%s/%s", argv[1], docs[i]);
			size_t n;
			char *d = slurp(path, &n);
			mh_buf o;
			mh_buf_init(&o, 0);
			if (!d || mh_markdown_html(d, n, &o) != 0 || !o.data || !strstr(o.data, "<h2>") ||
			    !mh_utf8_valid(o.data, o.len)) {
				fprintf(stderr, "ÉCHEC : manuel %s\n", path);
				fails++;
			}
			mh_buf_free(&o);
			free(d);
		}
	}
	if (fails) {
		fprintf(stderr, "test_markdown : %d échec(s)\n", fails);
		return 1;
	}
	printf("test_markdown : %zu cas, plafond, entrée invalide%s : OK\n", sizeof CASES / sizeof CASES[0],
	       argc > 1 ? ", manuel réel" : "");
	return 0;
}
