// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : requête HTTP/NTRIP lue ligne par ligne comme le fait le service (ligne de
// requête puis en-têtes ; fins de ligne LF ou CRLF), puis décodage Basic et X-Forwarded-For.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "http/requete.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	struct http_requete r;
	http_requete_init(&r);
	const char *p = (const char *)donnees;
	const char *fin = p + taille;
	bool premiere = true;
	while (p < fin) {
		const char *lf = memchr(p, '\n', (size_t)(fin - p));
		size_t n = lf != nullptr ? (size_t)(lf - p) : (size_t)(fin - p);
		size_t l = n > 0 && p[n - 1] == '\r' ? n - 1 : n;
		char *ligne = malloc(l + 1);
		if (ligne == nullptr) {
			break;
		}
		memcpy(ligne, p, l);
		ligne[l] = '\0';
		enum http_resultat e;
		if (premiere) {
			e = http_lire_ligne_requete(&r, ligne, l);
			premiere = false;
			if (e == HTTP_OK && (r.methode == nullptr || r.uri == nullptr || r.protocole == nullptr ||
					     r.nb_mots < 2 || r.nb_mots > 3)) {
				abort();
			}
		} else if (l == 0) {
			free(ligne);
			break;
		} else {
			const char *xff = nullptr;
			e = http_lire_entete(&r, ligne, l, 4000000, "X-Forwarded-For", &xff);
			if (e == HTTP_XFF) {
				char a[64];
				if (xff == nullptr) {
					abort();
				}
				(void)http_xff_dernier(xff, a, sizeof a);
			}
			if (e == HTTP_413 && r.content_length >= 0 && r.content_length <= 4000000) {
				abort();
			}
		}
		free(ligne);
		if (e != HTTP_OK && e != HTTP_XFF) {
			break;
		}
		p = lf != nullptr ? lf + 1 : fin;
	}
	if (r.nb_entetes > HTTP_ENTETES_MAX) {
		abort();
	}
	if (r.authorization != nullptr) {
		char *u;
		char *m;
		size_t lm;
		if (http_basic_decoder(r.authorization, &u, &m, &lm)) {
			if (u == nullptr || m == nullptr || strlen(m) != lm) {
				abort();
			}
			http_identifiants_liberer(u, m, lm);
		}
	}
	http_requete_liberer(&r);
	return 0;
}
