/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Outil de construction : écrit sur la sortie l'en-tête rovers_stats_carte.h, requête de
 * GET /api/v1/rovers/stats = SQL_ROVERS_STATS (texte du Rust) avec la carte de chaleur récrite
 * (rovers_carte_sql.h), en tableau constant comme sql_rust.h. Sort en erreur, sans rien écrire, si
 * le morceau du Rust n'est pas celui attendu.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rovers_carte_sql.h"
#include "sql_rust.h"

int main(void)
{
	char *s = mh_rovers_carte_remplacer(SQL_ROVERS_STATS);
	if (!s) {
		fprintf(stderr, "rovers_carte_gen : carte de chaleur ou rs de SQL_ROVERS_STATS changés dans le Rust : "
				"revoir src/rovers_carte_sql.h\n");
		return 1;
	}
	size_t n = strlen(s);
	printf("/* Produit à la construction par tools/rovers_carte_gen.c : SQL_ROVERS_STATS (src/sql_rust.h, texte\n"
	       " * du Rust) avec la carte de chaleur récrite (src/rovers_carte_sql.h). Ne pas modifier. */\n"
	       "#ifndef MH_ROVERS_STATS_CARTE_H\n#define MH_ROVERS_STATS_CARTE_H\n\n"
	       "[[maybe_unused]] static const char SQL_ROVERS_STATS_CARTE[] = {");
	for (size_t i = 0; i <= n; i++)
		printf("%s0x%02x,", i % 16 ? " " : "\n\t", (unsigned char)s[i]);
	printf("\n};\n\n#endif\n");
	free(s);
	return fflush(stdout) == 0 && !ferror(stdout) ? 0 : 1;
}
