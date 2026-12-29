/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Réponses et listes de modèles d'un fournisseur d'IA : octets quelconques. Une clé présente dans le
 * texte ne survit jamais au masquage ; tout modèle rendu est admis par mh_ai_modele_valide. */
#include <stdlib.h>
#include <string.h>

#include "ai_fournisseurs.h"

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
	if (n < 2)
		return 0;
	static const int ST[] = {200, 302, 400, 401, 404, 429, 500, 200};
	int st = ST[d[0] & 7];
	const mh_ai_fournisseur *f = &MH_AI_FOURNISSEURS[d[1] % MH_AI_NB_FOURNISSEURS];
	const char *s = (const char *)d + 2;
	n -= 2;
	mh_ai_answer a;
	mh_buf err, m;
	mh_buf_init(&err, 0);
	mh_buf_init(&m, 0);
	if (mh_ai_lire_reponse(f->format, st, s, n, "m", &a, &err) == 0) {
		if (!a.text[0] || !a.model[0] || a.vide)
			abort();
	} else if (a.vide ? st != 200 || a.text || !a.model || !a.model[0] : a.text || a.model || a.in || a.out) {
		abort(); /* sans texte : seule une réponse reçue porte un modèle et des jetons */
	}
	free(a.text);
	free(a.model);
	static const char CLE[] = "cle-factice-0123";
	mh_ai_masquer(s, n, CLE, &m);
	mh_buf_putc(&m, '\0');
	if (strstr(m.data, CLE))
		abort();
	mh_buf_free(&m);
	mh_buf_free(&err);
	json_t *l;
	char p[MH_AI_MODELE_MAX + 1];
	if (mh_ai_lire_modeles(f, st, s, n, &l, p) == MH_AI_ESSAI_OK) {
		size_t i;
		const json_t *x;
		if (json_array_size(l) > MH_AI_MODELES_MAX || (p[0] && !mh_ai_modele_valide(p, strlen(p))))
			abort();
		json_array_foreach(l, i, x) {
			const json_t *id = json_object_get(x, "id");
			if (!mh_ai_modele_valide(json_string_value(id), json_string_length(id)))
				abort();
		}
	}
	json_decref(l);
	return 0;
}
