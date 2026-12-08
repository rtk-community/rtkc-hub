/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * libFuzzer : exemple ssr_corpus (exemples/ssr_corpus.c), lancé sur un enregistrement quelconque.
 * Premier octet : taille de morceau (0 : défaut). Le programme est inclus tel quel, son main
 * renommé ; sa sortie part dans /dev/null.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define main ssr_corpus_main
#include "../exemples/ssr_corpus.c"
#undef main

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static char chemin[64];
	if (!chemin[0]) {
		snprintf(chemin, sizeof chemin, "/tmp/fuzz-ssr-corpus-%ld.rtcm", (long)getpid());
		if (!freopen("/dev/null", "w", stdout))
			abort();
	}
	if (size < 1)
		return 0;
	FILE *f = fopen(chemin, "wb");
	if (!f)
		abort();
	if (size > 1 && fwrite(data + 1, 1, size - 1, f) != size - 1)
		abort();
	fclose(f);
	char morceau[8];
	snprintf(morceau, sizeof morceau, "%u", (unsigned)data[0]);
	char prog[] = "ssr_corpus";
	char *argv[] = {prog, chemin, data[0] ? morceau : nullptr, nullptr};
	(void)ssr_corpus_main(data[0] ? 3 : 2, argv);
	return 0;
}
