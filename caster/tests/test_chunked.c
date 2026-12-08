// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du décodage « chunked » (src/http/chunked.c) : règles de la sonde p21 et du banc 02.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harnais.h"
#include "http/chunked.h"

struct resultat {
	char donnees[4096];
	size_t nb;
	int fins_invalides;
	unsigned char derniere_fin[2];
	bool termine;
	bool erreur;
	char ligne[CHUNKED_LIGNE_MAX + 1];
};

// Décode `texte` découpé en morceaux de `pas` octets (1 : octet par octet).
static void decoder(struct chunked *c, const char *texte, size_t n, size_t pas, struct resultat *r)
{
	for (size_t debut = 0; debut < n && !r->termine && !r->erreur; debut += pas) {
		const unsigned char *p = (const unsigned char *)texte + debut;
		size_t reste = n - debut < pas ? n - debut : pas;
		for (;;) {
			size_t pris;
			struct chunked_sortie s;
			enum chunked_evenement e = chunked_avancer(c, p, reste, &pris, &s);
			p += pris;
			reste -= pris;
			if (e == CHUNKED_DONNEES) {
				memcpy(r->donnees + r->nb, s.donnees, s.nb_donnees);
				r->nb += s.nb_donnees;
			} else if (e == CHUNKED_FIN_INVALIDE) {
				r->fins_invalides++;
				memcpy(r->derniere_fin, s.fin, 2);
			} else if (e == CHUNKED_TERMINE) {
				r->termine = true;
				break;
			} else if (e == CHUNKED_TAILLE_INVALIDE) {
				r->erreur = true;
				snprintf(r->ligne, sizeof r->ligne, "%s", s.ligne);
				break;
			} else {
				break; // CHUNKED_BESOIN
			}
		}
	}
}

// Décode d'un bloc puis octet par octet : même résultat attendu.
static void verifier(const char *texte, size_t n, const char *attendu, size_t na, int fins, bool termine,
		     bool erreur)
{
	for (size_t pas = 1; pas <= n; pas = pas == 1 ? n : n + 1) {
		struct chunked c;
		chunked_init(&c);
		struct resultat *r = calloc(1, sizeof *r);
		if (r == nullptr) {
			VERIFIE(false);
			return;
		}
		decoder(&c, texte, n, pas, r);
		VERIFIE_ENTIERS(r->nb, na);
		VERIFIE(r->nb == na && memcmp(r->donnees, attendu, na) == 0);
		VERIFIE_ENTIERS(r->fins_invalides, fins);
		VERIFIE_ENTIERS(r->termine, termine);
		VERIFIE_ENTIERS(r->erreur, erreur);
		free(r);
	}
}

#define V(t, a, f, fin, err) verifier((t), sizeof(t) - 1, (a), sizeof(a) - 1, (f), (fin), (err))

static void essai_forme_normale(void)
{
	// Banc 02 s3 : morceaux puis « 0\r\n\r\n ».
	V("3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n", "abcde", 0, true, false);
	V("3\r\nabc\r\n", "abc", 0, false, false);
	V("A\r\n0123456789\r\n", "0123456789", 0, false, false);
}

static void essai_formes_admises(void)
{
	// p21 : extension, zéros en tête, majuscules, espace finale, « 0x ».
	V("3;x=y\r\nabc\r\n", "abc", 0, false, false);
	V("0003\r\nabc\r\n", "abc", 0, false, false);
	V("3 \r\nabc\r\n", "abc", 0, false, false);
	V("0x3\r\nabc\r\n", "abc", 0, false, false);
	V(" +3\r\nabc\r\n", "abc", 0, false, false);
	// Fin de morceau fausse : signalée, la lecture continue (p21 « Wrong chunk trailer 0x58 0x58 »).
	V("3\r\nabcXX2\r\nde\r\n", "abcde", 1, false, false);
	// Après le morceau 0, deux octets quelconques terminent le flux (p21 : « X- » signalé).
	V("3\r\nabc\r\n0\r\nX-Fin: 1\r\n\r\n", "abc", 1, true, false);
	// Taille négative ou énorme : morceau sans fin, tout est relayé (p21 « -10 » : CRLF compris).
	V("-3\r\nabc\r\nzz", "abc\r\nzz", 0, false, false);
	V("ffffffffffffffffffff\r\nabc", "abc", 0, false, false);
}

static void essai_refus(void)
{
	V("zz\r\nabc\r\n", "", 0, false, true);   // p21 « failed chunk_len: "zz" »
	V("\r\nabc\r\n", "", 0, false, true);     // ligne vide
	V("-\r\n", "", 0, false, true);           // signe seul
	// Fins de ligne « \n » seules : rien n'est terminé, rien n'est relayé (p21 « LF seuls »).
	V("3\nabc\n3\nabc\n", "", 0, false, false);
}

static void essai_ligne_trop_longue(void)
{
	char *t = malloc(CHUNKED_LIGNE_MAX + 16);
	if (t == nullptr) {
		VERIFIE(false);
		return;
	}
	// Ligne de CHUNKED_LIGNE_MAX octets (zéros en tête) : admise.
	memset(t, '0', CHUNKED_LIGNE_MAX - 1);
	memcpy(t + CHUNKED_LIGNE_MAX - 1, "3\r\nabc", 6);
	verifier(t, CHUNKED_LIGNE_MAX + 5, "abc", 3, 0, false, false);
	// Un octet de plus : refusée.
	memset(t, '0', CHUNKED_LIGNE_MAX);
	memcpy(t + CHUNKED_LIGNE_MAX, "3\r\nabc", 6);
	verifier(t, CHUNKED_LIGNE_MAX + 6, "", 0, 0, false, true);
	free(t);
}

static void essai_lire_taille(void)
{
	uint64_t t;
	VERIFIE(chunked_lire_taille("7e", &t));
	VERIFIE_ENTIERS(t, 126);
	VERIFIE(chunked_lire_taille("7E;x", &t));
	VERIFIE_ENTIERS(t, 126);
	VERIFIE(chunked_lire_taille("0", &t));
	VERIFIE_ENTIERS(t, 0);
	VERIFIE(chunked_lire_taille("ffffffffffffffff", &t));
	VERIFIE(t == UINT64_MAX);
	VERIFIE(chunked_lire_taille("1ffffffffffffffff", &t));
	VERIFIE(t == UINT64_MAX);
	VERIFIE(chunked_lire_taille("fffffffffffffffe", &t)); // 16 chiffres : pas de débordement
	VERIFIE(t == UINT64_MAX - 1);
	VERIFIE(chunked_lire_taille("10000000000000000", &t)); // 17 chiffres : 2^64, débordement
	VERIFIE(t == UINT64_MAX);
	VERIFIE(chunked_lire_taille("0000000000000000010", &t)); // zéros en tête : pas de débordement
	VERIFIE_ENTIERS(t, 16);
	VERIFIE(chunked_lire_taille("-10", &t));
	VERIFIE(t == UINT64_MAX - 15);
	VERIFIE(chunked_lire_taille("0x", &t)); // « 0 » puis « x » ignoré, comme strtoul
	VERIFIE_ENTIERS(t, 0);
	VERIFIE(!chunked_lire_taille("x1", &t));
	VERIFIE(!chunked_lire_taille("", &t));
	VERIFIE(!chunked_lire_taille(";1", &t));
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_forme_normale);
	ESSAI(essai_formes_admises);
	ESSAI(essai_refus);
	ESSAI(essai_ligne_trop_longue);
	ESSAI(essai_lire_taille);
	return harnais_bilan();
}
