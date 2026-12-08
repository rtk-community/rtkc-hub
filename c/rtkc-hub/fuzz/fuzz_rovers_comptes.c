/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : entrées extérieures des comptes des rovers (src/rovers_comptes.c).
 * Identifiant, mot de passe et empreinte lus d'une requête (ou de la base) : contrôles sans
 * plantage, et invariants du fichier rendu : jamais de ligne « user » avec un identifiant, une
 * empreinte ou un point de montage que le caster refuserait, jamais un caractère de contrôle.
 * Octet 0 : sélecteur ; le reste est découpé en champs au premier « \n ».
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "rovers_comptes.h"

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
	if (n < 1 || n > 4096)
		return 0;
	char *s = malloc(n);
	if (!s)
		return 0;
	memcpy(s, d + 1, n - 1);
	s[n - 1] = 0;
	size_t l = n - 1;
	bool nok = mh_rc_nom_ok(s, l);
	bool mok = mh_rc_mdp_ok(s, l);
	if (nok && (memchr(s, ':', l) || memchr(s, ' ', l) || l > MH_RC_NOM_MAX))
		abort();
	if (mok && (l < MH_RC_MDP_MIN || l > MH_RC_MDP_MAX || memchr(s, '\n', l)))
		abort();
	bool eok = mh_rc_empreinte_ok(s, l);
	if (eok && (strncmp(s, "$6$rounds=", 10) != 0 || memchr(s, ':', l) || strlen(s) != l))
		abort();
	/* Vérification d'un mot de passe contre une empreinte lue (tours bornés par la forme). */
	if ((d[0] & 3) == 0 && eok) {
		const char *nl = strchr(s, '\n');
		(void)mh_rc_verifier("mdp-fuzz", 8, nl ? nl + 1 : s);
	}
	/* Rendu : un compte bâti de l'entrée, tel quel. */
	char *nl = memchr(s, '\n', l);
	const char *droits[2] = {nl ? nl + 1 : "", s};
	if (nl)
		*nl = 0;
	mh_rc_compte c = {.nom = s,
			  .empreinte = "$6$rounds=20000$selalice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1",
			  .sessions = (int)(d[0] >> 2) - 2,
			  .tous = (d[0] & 2) != 0,
			  .droits = droits,
			  .nd = 2};
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_rc_rendre(&c, 1, droits, 2, (d[0] & 1) != 0, &b, nullptr);
	if (mh_buf_failed(&b))
		abort();
	for (size_t i = 0; i < b.len; i++) {
		unsigned char ch = (unsigned char)b.data[i];
		if ((ch < 0x20 && ch != '\n') || ch == 0x7F)
			abort();
	}
	/* Chaque ligne hors commentaire : sans espace, type connu. */
	for (size_t a = 0; a < b.len;) {
		const char *e = memchr(b.data + a, '\n', b.len - a);
		size_t k = (size_t)(e - (b.data + a));
		if (!e)
			abort();
		const char *ln = b.data + a;
		if (k && ln[0] != '#') {
			if (memchr(ln, ' ', k))
				abort();
			if (strncmp(ln, "user:", 5) && strncmp(ln, "group:", 6) && strncmp(ln, "public:", 7))
				abort();
		}
		a += k + 1;
	}
	mh_buf_free(&b);
	free(s);
	return 0;
}
