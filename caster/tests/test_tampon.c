// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de l'effacement des tampons reçus (src/net/tampon.c) et de la requête
// (http_requete_effacer) : les secrets d'une requête sont mis à zéro sur place avant d'être
// rendus à l'allocateur.

#define _POSIX_C_SOURCE 200809L

#include <event2/buffer.h>
#include <string.h>

#include "harnais.h"
#include "http/requete.h"
#include "net/tampon.h"

[[nodiscard]] static bool tout_zero(const unsigned char *p, size_t n)
{
	for (size_t k = 0; k < n; k++) {
		if (p[k] != 0) {
			return false;
		}
	}
	return true;
}

static void essai_effacer_debut(void)
{
	struct evbuffer *e = evbuffer_new();
	VERIFIE(e != nullptr);
	if (e == nullptr) {
		return;
	}
	static const char texte[] = "Authorization: Basic YmFzZTE6c2VjcmV0LWZhY3RpY2U=\r\nX: y\r\n";
	VERIFIE(evbuffer_add(e, texte, sizeof texte - 1) == 0);
	size_t n1 = (size_t)(strchr(texte, '\n') - texte) + 1; // la première ligne et sa fin
	tampon_effacer(e, n1);
	unsigned char copie[sizeof texte];
	VERIFIE_ENTIERS(evbuffer_copyout(e, copie, sizeof texte - 1), sizeof texte - 1);
	VERIFIE(tout_zero(copie, n1));
	VERIFIE(memcmp(copie + n1, "X: y\r\n", 6) == 0);
	tampon_effacer(e, 100000); // borné à la longueur
	VERIFIE_ENTIERS(evbuffer_copyout(e, copie, sizeof texte - 1), sizeof texte - 1);
	VERIFIE(tout_zero(copie, sizeof texte - 1));
	evbuffer_free(e);
}

static void essai_plusieurs_morceaux(void)
{
	// Des centaines de morceaux (evbuffer_add_reference : un morceau par ajout).
	struct evbuffer *e = evbuffer_new();
	VERIFIE(e != nullptr);
	if (e == nullptr) {
		return;
	}
	static unsigned char blocs[300][7];
	for (size_t k = 0; k < 300; k++) {
		memcpy(blocs[k], "secret!", 7);
		VERIFIE(evbuffer_add_reference(e, blocs[k], 7, nullptr, nullptr) == 0);
	}
	tampon_effacer(e, 300 * 7 - 3);
	VERIFIE(tout_zero(&blocs[0][0], 300 * 7 - 3));
	VERIFIE(memcmp(&blocs[299][4], "et!", 3) == 0);
	tampon_vider(e);
	VERIFIE(tout_zero(&blocs[0][0], 300 * 7));
	VERIFIE_ENTIERS(evbuffer_get_length(e), 0);
	evbuffer_free(e);
}

static void essai_requete(void)
{
	struct http_requete r;
	http_requete_init(&r);
	static const char ligne[] = "SOURCE secret-factice /BASE1";
	VERIFIE_ENTIERS(http_lire_ligne_requete(&r, ligne, sizeof ligne - 1), HTTP_OK);
	char entete[] = "Authorization: Basic c2VjcmV0LWZhY3RpY2U=";
	const char *v;
	VERIFIE_ENTIERS(http_lire_entete(&r, entete, sizeof entete - 1, 200, nullptr, &v), HTTP_OK);
	char *l = r.ligne;
	char *a = r.authorization;
	size_t nl = r.longueur_ligne;
	size_t na = r.longueur_authorization;
	VERIFIE_ENTIERS(nl, sizeof ligne - 1);
	http_requete_effacer(&r);
	VERIFIE(tout_zero((const unsigned char *)l, nl + 1));
	VERIFIE(tout_zero((const unsigned char *)a, na));
	http_requete_liberer(&r);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_effacer_debut);
	ESSAI(essai_plusieurs_morceaux);
	ESSAI(essai_requete);
	return harnais_bilan();
}
