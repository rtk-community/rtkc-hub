/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Graine USTAR complète : test-sauvegarde-archive --seed > corpus/valide.tar */
#include <assert.h>

#include "sauvegarde_archive.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (!size)
		return 0;
	FILE *f = fmemopen((void *)data, size, "rb");
	if (!f)
		return 0;
	struct sauvegarde_info info = {0};
	int r = sauvegarde_archive(f, "1.0.0", "196", &info);
	if (!r) {
		assert(feof(f) && !ferror(f));
		assert(info.version[0] && strlen(info.date) == 20 && info.migration <= 196);
	} else {
		assert(r >= SAUVEGARDE_INVALIDE && r <= SAUVEGARDE_ERREUR);
		assert(!info.version[0] && !info.date[0]);
	}
	fclose(f);
	return 0;
}
