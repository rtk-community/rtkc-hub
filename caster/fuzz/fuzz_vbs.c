// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : réponse d'un caster VBS (src/near/vbs.c, docs/contrats/ntrip.md § 6), lue
// par vbs_reponse_avancer. Premier octet : taille des morceaux (1 à 256 ; 0 : tout d'un coup).
// Oracles : les octets pris ne dépassent jamais ceux donnés ; une fois un résultat rendu
// (flux, refus, illisible), il ne change plus ; le même texte lu d'un coup ou par morceaux donne
// le même résultat, le même code et le même nombre d'octets pris ; un flux a le code 200 et
// tient dans VBS_ENTETES_MAX octets d'en-têtes ; un refus a un code de 100 à 999 autre que 200 ;
// ligne en cours jamais au-delà de sa borne.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "near/vbs.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

[[nodiscard]] static enum vbs_lecture lire(const uint8_t *d, size_t n, size_t morceau, size_t *pris_total, struct vbs_reponse *r)
{
	vbs_reponse_init(r);
	*pris_total = 0;
	enum vbs_lecture l = VBS_ATTENTE;
	size_t k = 0;
	while (k < n && l == VBS_ATTENTE) {
		size_t m = morceau == 0 || n - k < morceau ? n - k : morceau;
		size_t pris;
		l = vbs_reponse_avancer(r, d + k, m, &pris);
		if (pris > m || r->n > sizeof r->ligne || (l == VBS_ATTENTE && pris != m)) {
			abort();
		}
		*pris_total += pris;
		k += pris;
	}
	return l;
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille == 0) {
		return 0;
	}
	size_t morceau = donnees[0];
	const uint8_t *d = donnees + 1;
	size_t n = taille - 1;
	struct vbs_reponse a;
	struct vbs_reponse b;
	size_t pa;
	size_t pb;
	enum vbs_lecture la = lire(d, n, 0, &pa, &a);
	enum vbs_lecture lb = lire(d, n, morceau, &pb, &b);
	if (la != lb || pa != pb || a.code != b.code || a.chunked != b.chunked || pa > n) {
		abort();
	}
	if (la == VBS_FLUX && (a.code != 200 || a.total > VBS_ENTETES_MAX)) {
		abort();
	}
	if (la == VBS_REFUS && (a.code < 100 || a.code > 999 || a.code == 200)) {
		abort();
	}
	return 0;
}
