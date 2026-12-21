/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Outil de construction : écrit sur la sortie l'en-tête rovers_stats_carte.h, requête de
 * GET /api/v1/rovers/stats = SQL_ROVERS_STATS (texte du Rust) avec la carte de chaleur récrite
 * (rovers_carte_sql.h), et la même sans la carte (part=summary), en tableaux constants comme
 * sql_rust.h. Sort en erreur, sans rien écrire, si le morceau du Rust n'est pas celui attendu.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rovers_carte_sql.h"
#include "sql_rust.h"

static void tableau(const char *nom, const char *s)
{
	size_t n = strlen(s);
	printf("[[maybe_unused]] static const char %s[] = {", nom);
	for (size_t i = 0; i <= n; i++)
		printf("%s0x%02x,", i % 16 ? " " : "\n\t", (unsigned char)s[i]);
	printf("\n};\n\n");
}

int main(void)
{
	char *s = mh_rovers_carte_remplacer(SQL_ROVERS_STATS), *r = mh_rovers_carte_resume(SQL_ROVERS_STATS);
	if (!s || !r) {
		fprintf(stderr, "rovers_carte_gen : carte de chaleur ou rs de SQL_ROVERS_STATS changés dans le Rust : "
				"revoir src/rovers_carte_sql.h\n");
		free(s);
		free(r);
		return 1;
	}
	/* Sans la carte, la requête tient en un littéral (moins de 4 000 octets : mh_qt). */
	if (strlen(r) >= 4000) {
		fprintf(stderr, "rovers_carte_gen : requête sans carte trop longue pour un littéral\n");
		free(s);
		free(r);
		return 1;
	}
	printf("/* Produit à la construction par tools/rovers_carte_gen.c : SQL_ROVERS_STATS (src/sql_rust.h, texte\n"
	       " * du Rust) avec la carte de chaleur récrite (src/rovers_carte_sql.h), et la même sans la carte\n"
	       " * (SQL_ROVERS_STATS_RESUME, part=summary, propre au hub C). Ne pas modifier. */\n"
	       "#ifndef MH_ROVERS_STATS_CARTE_H\n#define MH_ROVERS_STATS_CARTE_H\n\n");
	tableau("SQL_ROVERS_STATS_CARTE", s);
	printf("#define SQL_ROVERS_STATS_RESUME \"");
	for (const char *p = r; *p; p++) {
		if (*p == '\n')
			printf("\\n\" \\\n\t\"");
		else if (*p == '"' || *p == '\\')
			printf("\\%c", *p);
		else
			putchar(*p);
	}
	printf("\"\n\n");
	printf("#endif\n");
	free(s);
	free(r);
	return fflush(stdout) == 0 && !ferror(stdout) ? 0 : 1;
}
