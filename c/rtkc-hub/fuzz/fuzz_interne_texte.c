/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* IA interne (src/interne_texte.c) : octets quelconques, comme un nom de base ou un message écrit par une
 * Station. Le premier octet donne la longueur gardée. */
#include <stddef.h>
#include <stdint.h>

#include "../tests/interne_citation.h"

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
	if (n)
		citation_verifier((const char *)d + 1, n - 1, d[0]);
	return 0;
}
