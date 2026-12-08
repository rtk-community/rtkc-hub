/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : page d'état publique (src/etat_public.c, propre au hub C).
 * Entrées extérieures : la valeur du réglage lue en base, le paramètre ?lang= du visiteur, et ce
 * qui vient des Stations : ligne STR de la table des sources, types de messages et constellations
 * (JSON du contrôle qualité), âge et débit.
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; lecture du réglage
 * déterministe et bornée ; la page rendue est complète (fin </html>), n'a jamais de « <script »
 * ni d'attribut on…= ni de style en attribut, garde un seul bloc <style>, et chaque « < » y ouvre
 * une balise du rendu (ce qui vient d'une Station est échappé).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "etat_public.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static bool contient(const char *h, size_t n, const char *aig)
{
	size_t k = strlen(aig);
	for (size_t i = 0; i + k <= n; i++)
		if (!memcmp(h + i, aig, k))
			return true;
	return false;
}

static size_t compte(const char *h, size_t n, const char *aig)
{
	size_t c = 0, k = strlen(aig);
	for (size_t i = 0; i + k <= n; i++)
		if (!memcmp(h + i, aig, k))
			c++;
	return c;
}

/* Chaque « < » ouvre une balise écrite par le rendu lui-même (liste fermée), sans gestionnaire
 * on…= : rien de ce qui vient d'une Station n'a pu ouvrir une balise. */
static bool balises_connues(const char *h, size_t n)
{
	static const char *const OK[] = {"!DOCTYPE", "html", "head", "meta", "title", "style", "body",	"main", "h1",
					 "p",	     "strong", "div",  "table", "thead", "tr",	  "th", "tbody", "td",
					 "span",     "nav",    "a"};
	for (size_t i = 0; i < n; i++) {
		if (h[i] != '<')
			continue;
		size_t j = i + 1;
		if (j < n && h[j] == '/')
			j++;
		size_t d = j;
		while (j < n && (h[j] == '!' || (h[j] >= 'a' && h[j] <= 'z') || (h[j] >= 'A' && h[j] <= 'Z') ||
				 (h[j] >= '0' && h[j] <= '9')))
			j++;
		bool connu = false;
		for (size_t k = 0; k < sizeof OK / sizeof OK[0] && !connu; k++)
			connu = strlen(OK[k]) == j - d && !memcmp(OK[k], h + d, j - d);
		if (!connu)
			return false;
		size_t f = j;
		while (f < n && h[f] != '>' && h[f] != '<')
			f++;
		if (f == n || h[f] != '>' || contient(h + j, f - j, " on") || contient(h + j, f - j, "style="))
			return false;
		i = f;
	}
	return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	bool a = true, b = false;
	bool ok1 = mh_etat_reglage_lire(s, size, &a);
	bool ok2 = mh_etat_reglage_lire(s, size, &b);
	if (ok1 != ok2 || (ok1 && a != b) || (!ok1 && (!a || b)))
		abort();
	if (ok1 && (size > MH_ETAT_REGLAGE_MAX || memchr(s, '\0', size)))
		abort();
	mh_etat_langue l = mh_etat_langue_de(s, size < 8 ? size : 8);
	if ((unsigned)l >= MH_ETAT_NLANGUES)
		abort();
	/* Accept-Language venu du visiteur : toujours une langue de la page. */
	if ((unsigned)mh_etat_langue_accept(s, size) >= MH_ETAT_NLANGUES)
		abort();

	/* L'entrée est coupée en morceaux sur l'octet 0x1f : lignes, messages, sats d'une à huit
	 * bases ; les octets de tête règlent les drapeaux et les nombres. */
	mh_etat_base bs[8] = {0};
	size_t nb = 0, debut = 0, champ = 0;
	for (size_t i = 0; i <= size && nb < 8; i++) {
		if (i < size && data[i] != 0x1f)
			continue;
		const char *p = s + debut;
		size_t n = i - debut;
		mh_etat_base *e = &bs[nb];
		if (champ == 0) {
			e->ligne = p;
			e->ligne_len = n;
			uint8_t f = n ? data[debut] : 0;
			e->en_ligne = f & 1;
			e->vue = f & 2;
			e->mesure = f & 4;
			e->age_s = (double)(f >> 3) * 977.3 - 100.0;
			e->kbits = (double)(n % 1000) / 3.0 - 1.0;
		} else if (champ == 1) {
			e->messages = p;
			e->messages_len = n;
		} else {
			e->sats = p;
			e->sats_len = n;
		}
		if (++champ == 3) {
			champ = 0;
			nb++;
		}
		debut = i + 1;
	}
	if (champ && nb < 8)
		nb++;
	for (int lg = 0; lg < MH_ETAT_NLANGUES; lg++) {
		mh_buf out;
		mh_buf_init(&out, 0);
		mh_etat_page((mh_etat_langue)lg, bs, nb, (int64_t)size * 86400, &out);
		if (mh_buf_failed(&out) || !out.data)
			abort();
		const char *h = out.data;
		size_t n = out.len;
		if (n < 8 || memcmp(h + n - 8, "</html>\n", 8) || contient(h, n, "<script") || contient(h, n, "<SCRIPT") ||
		    compte(h, n, "<style") != 1 || !balises_connues(h, n))
			abort();
		mh_buf_free(&out);
	}
	return 0;
}
