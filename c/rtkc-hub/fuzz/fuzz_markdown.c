/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : rendu Markdown (src/markdown.c, mh_markdown_html) sur une entrée arbitraire.
 * Propriétés : jamais de plantage ni de fuite ; mémoire et temps bornés (pas d'imbrication
 * quadratique : les garde-fous de pulldown-cmark sont repris) ; rendu déterministe ; une entrée
 * en UTF-8 valide donne une sortie en UTF-8 valide (le Rust produit une String).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "markdown.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	mh_buf a, b;
	mh_buf_init(&a, (size_t)64 * 1024 * 1024);
	mh_buf_init(&b, (size_t)64 * 1024 * 1024);
	int ra = mh_markdown_html((const char *)data, size, &a);
	int rb = mh_markdown_html((const char *)data, size, &b);
	if (ra != rb)
		abort();
	if (ra == 0) {
		if (a.len != b.len || (a.len && memcmp(a.data, b.data, a.len)))
			abort();
		if (mh_utf8_valid((const char *)data, size) && !mh_utf8_valid(a.data ? a.data : "", a.len))
			abort();
	}
	mh_buf_free(&a);
	mh_buf_free(&b);
	return 0;
}
